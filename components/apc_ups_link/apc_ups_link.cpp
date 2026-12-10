#include "apc_ups_link.h"

#include <algorithm>
#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::apc_ups_link {
namespace {
constexpr char TAG[] = "apc_ups_link";
constexpr uint32_t RX_QUIET_MS = 100;
constexpr uint32_t SELF_TEST_MS = 10000;
constexpr uint8_t STATUS_ONLINE = 0x08;
constexpr uint8_t STATUS_TEST_BLOCKED = 0x01 | 0x10 | 0x20 | 0x40;

std::string_view trim(std::string_view reply) {
  const size_t start = reply.find_first_not_of(' ');
  if (start == std::string_view::npos) return {};
  return reply.substr(start, reply.find_last_not_of(' ') - start + 1);
}

int hex_digit(char value) {
  if (value >= '0' && value <= '9') return value - '0';
  if (value >= 'A' && value <= 'F') return value - 'A' + 10;
  if (value >= 'a' && value <= 'f') return value - 'a' + 10;
  return -1;
}

int hex_byte(std::string_view reply) {
  if (reply.size() != 2) return -1;
  const int high = hex_digit(reply[0]);
  const int low = hex_digit(reply[1]);
  return high < 0 || low < 0 ? -1 : high * 16 + low;
}

bool parse_decimal(std::string_view value, float& out, bool integer_only) {
  if (value.empty() || value.size() > 12) return false;
  const bool negative = !integer_only && value.front() == '-';
  if (negative) value.remove_prefix(1);

  float number = 0;
  float divisor = 1;
  bool seen_point = false;
  bool seen_digit = false;
  for (char c : value) {
    if (!integer_only && !seen_point && c == '.' && seen_digit) {
      seen_point = true;
      continue;
    }
    if (c < '0' || c > '9') return false;
    seen_digit = true;
    number = number * 10 + (c - '0');
    if (seen_point) divisor *= 10;
  }
  if (!seen_digit || (seen_point && divisor == 1)) return false;

  out = (negative ? -number : number) / divisor;
  return true;
}

const char* alert_name(char value) {
  switch (value) {
    case '!':
      return "line_failure";
    case '$':
      return "line_restored";
    case '%':
      return "low_battery";
    case '+':
      return "battery_recovered";
    case '?':
      return "abnormal_condition";
    case '=':
      return "condition_cleared";
    case '*':
      return "output_shutting_down";
    case '#':
      return "replace_battery";
    case '&':
      return "environment_alarm";
    case '|':
      return "settings_changed";
    default:
      return nullptr;
  }
}
}  // namespace

ApcUpsLink::Query& ApcUpsLink::query_for_(uint8_t command, Reply format) {
  const auto found = std::find_if(this->queries_.begin(), this->queries_.end(),
                                  [command](const Query& query) { return query.command == command; });
  if (found != this->queries_.end()) return *found;
  return this->queries_.emplace_back(command, format);
}

void ApcUpsLink::add_measurement(uint8_t command, Reply format, sensor::Sensor* entity) {
  this->query_for_(command, format).measurement = entity;
}

void ApcUpsLink::add_text(uint8_t command, Reply format, text_sensor::TextSensor* entity) {
  this->query_for_(command, format).text = entity;
}

void ApcUpsLink::add_flag(uint8_t command, uint8_t mask, binary_sensor::BinarySensor* entity) {
  this->query_for_(command, Reply::HEX).flags.push_back({mask, entity});
}

void ApcUpsLink::setup() {
  // Register mandatory queries before taking pointers into the vector.
  this->query_for_('Q', Reply::HEX);
  this->query_for_('X', Reply::TEST_RESULT);
  this->status_query_ = &this->query_for_('Q', Reply::HEX);
  this->test_result_query_ = &this->query_for_('X', Reply::TEST_RESULT);
  const uint32_t now = millis();
  this->last_tx_ = now - std::max(this->command_interval_, this->response_timeout_ + RX_QUIET_MS);
  this->last_rx_ = now - RX_QUIET_MS;
  this->set_disconnected_(now - this->reconnect_interval_);
}

void ApcUpsLink::dump_config() {
  ESP_LOGCONFIG(TAG, "APC UPS-Link (2400 baud, 8N1)");
  ESP_LOGCONFIG(TAG, "  Status interval: %u ms", static_cast<unsigned>(this->status_interval_));
  ESP_LOGCONFIG(TAG, "  Telemetry interval: %u ms", static_cast<unsigned>(this->update_interval_));
  ESP_LOGCONFIG(TAG, "  Command spacing: %u ms", static_cast<unsigned>(this->command_interval_));
}

void ApcUpsLink::loop() {
  const uint32_t now = millis();

  uint8_t value;
  for (size_t count = 0; count < 256 && this->available() && this->read_byte(&value); ++count) {
    this->last_rx_ = now;
    this->consume_(value, now);
  }

  if (this->pending_command_ != 0) {
    if (now - this->last_tx_ >= this->response_timeout_) {
      this->last_rx_ = now;
      this->finish_({}, now);
    }
    return;
  }
  const uint32_t since_tx = now - this->last_tx_;
  const bool rx_active = this->available() || now - this->last_rx_ < RX_QUIET_MS;
  // Give late bytes time to drain without letting a noisy RX line prevent a retry indefinitely.
  if (since_tx < this->command_interval_ || (rx_active && since_tx < this->response_timeout_ + RX_QUIET_MS)) return;

  if (!this->smart_mode_) {
    if (now - this->last_handshake_ >= this->reconnect_interval_) {
      this->last_handshake_ = now;
      this->send_('Y', nullptr, now);
    }
    return;
  }

  const bool status_due = now - this->status_query_->last_attempt >= this->status_interval_;
  if (this->status_requested_ || (status_due && this->last_command_ != 'Q')) {
    this->status_requested_ = false;
    this->send_('Q', this->status_query_, now);
    return;
  }

  if (this->requested_test_ != 0) {
    const uint8_t command = this->requested_test_;
    this->requested_test_ = 0;
    if (command == 'W' && (!(this->status_ & STATUS_ONLINE) || (this->status_ & STATUS_TEST_BLOCKED))) {
      this->report_test_("blocked_by_ups_status");
      return;
    }
    this->send_(command, nullptr, now);
    return;
  }

  if (this->test_result_due_ && now - this->test_started_ >= SELF_TEST_MS) {
    this->test_result_due_ = false;
    this->send_('X', this->test_result_query_, now);
    return;
  }

  // Check each query at most once per loop and rotate so slow devices cannot starve the later commands.
  for (size_t checked = 0; checked < this->queries_.size(); ++checked) {
    Query& query = this->queries_[this->next_query_];
    this->next_query_ = (this->next_query_ + 1) % this->queries_.size();
    if (&query == this->status_query_ ||
        (&query == this->test_result_query_ && (this->test_result_due_ || query.text == nullptr)))
      continue;
    const uint32_t interval = query.unavailable ? this->unsupported_retry_interval_ : this->update_interval_;
    if (!query.attempted || now - query.last_attempt >= interval) {
      this->send_(query.command, &query, now);
      return;
    }
  }
  if (status_due) this->send_('Q', this->status_query_, now);
}

void ApcUpsLink::send_(uint8_t command, Query* query, uint32_t now) {
  this->pending_command_ = command;
  this->last_command_ = command;
  this->pending_query_ = query;
  this->last_tx_ = now;
  this->line_size_ = 0;
  this->discard_line_ = false;
  this->saw_cr_ = false;
  if (query != nullptr) {
    query->attempted = true;
    query->last_attempt = now;
  }
  ESP_LOGVV(TAG, "TX 0x%02X", command);
  this->write_byte(command);
}

void ApcUpsLink::consume_(uint8_t value, uint32_t now) {
  // User-entered IDs and model strings may include punctuation that is also used for alerts.
  const bool text_reply = this->pending_query_ != nullptr && this->pending_query_->format == Reply::TEXT;
  if (!text_reply && alert_name(static_cast<char>(value)) != nullptr) {
    this->handle_alert_(static_cast<char>(value));
    return;
  }
  if (this->pending_command_ == 0) return;
  if (value == '\n') {
    if (this->discard_line_ || this->line_size_ != 0)
      this->finish_(this->discard_line_ ? std::string_view{} : std::string_view(this->line_.data(), this->line_size_),
                    now);
    this->saw_cr_ = false;
    return;
  }
  if (value == '\r') {
    this->saw_cr_ = true;
    return;
  }
  if (this->discard_line_) return;
  if (this->saw_cr_ || value < ' ' || value > '~' || this->line_size_ == this->line_.size()) {
    this->discard_line_ = true;
    return;
  }
  this->line_[this->line_size_++] = static_cast<char>(value);
}

void ApcUpsLink::handle_alert_(char value) {
  const char* name = alert_name(value);
  ESP_LOGD(TAG, "UPS alert %c (%s)", value, name);
  if (this->last_alert_ != nullptr) this->last_alert_->publish_state(name);
  this->status_requested_ = true;
  if (value == '&') {
    for (auto& query : this->queries_) {
      if (query.command == 'i' || query.command == 'J') query.attempted = false;
    }
  }
}

void ApcUpsLink::finish_(std::string_view reply, uint32_t now) {
  const uint8_t command = this->pending_command_;
  Query* query = this->pending_query_;
  this->pending_command_ = 0;
  this->pending_query_ = nullptr;
  reply = trim(reply);

  if (command == 'Y') {
    if (reply == "SM") {
      this->smart_mode_ = true;
      this->status_requested_ = true;
    }
    return;
  }

  if (command == 'W' || command == 'A') {
    const bool acknowledged = reply == "OK";
    if (command == 'W' && (acknowledged || reply.empty())) {
      // Some legacy models do not acknowledge a self-test. Ask for the result once without resending W.
      this->test_started_ = now;
      this->test_result_due_ = true;
    }
    this->report_test_(acknowledged ? "accepted" : (reply.empty() ? "no_acknowledgement" : "rejected"));
    this->status_requested_ = true;
    return;
  }

  if (query == nullptr) return;
  if (!this->publish_reply_(*query, reply)) {
    if (query == this->status_query_) {
      this->status_failed_(now);
    } else {
      this->invalidate_(*query);
      query->unavailable = true;
      this->status_requested_ = true;
      ESP_LOGV(TAG, "Unavailable reply for command 0x%02X", command);
    }
    return;
  }

  query->unavailable = false;
  if (query == this->status_query_) {
    this->failed_statuses_ = 0;
    if (!this->link_up_) {
      this->link_up_ = true;
      this->status_clear_warning();
      if (this->connected_ != nullptr) this->connected_->publish_state(true);
      ESP_LOGI(TAG, "UPS-Link connected");
    }
  }
}

bool ApcUpsLink::publish_reply_(Query& query, std::string_view reply) {
  if (reply.empty() || reply == "NA") return false;

  switch (query.format) {
    case Reply::RUNTIME:
    case Reply::DECIMAL: {
      float value = NAN;
      if (query.format == Reply::RUNTIME) {
        if (reply.back() != ':') return false;
        reply.remove_suffix(1);
        if (reply != ">>>>" && !parse_decimal(reply, value, true)) return false;
      } else if (!parse_decimal(reply, value, false)) {
        return false;
      }
      query.measurement->publish_state(value);
      return true;
    }

    case Reply::HEX: {
      const int bits = hex_byte(reply);
      if (bits < 0 || (query.command == '9' && bits != 0 && bits != 0xFF)) return false;
      if (&query == this->status_query_) this->status_ = static_cast<uint8_t>(bits);
      for (const auto& flag : query.flags) flag.entity->publish_state((bits & flag.mask) != 0);
      break;
    }

    case Reply::TEST_RESULT:
      if (reply != "OK" && reply != "BT" && reply != "NG" && reply != "NO" && reply != "IP") return false;
      ESP_LOGV(TAG, "Self-test result %.*s", static_cast<int>(reply.size()), reply.data());
      break;

    case Reply::WORD:
    case Reply::TEXT:
      break;
  }

  if (query.text != nullptr) query.text->publish_state(reply.data(), reply.size());
  return true;
}

void ApcUpsLink::invalidate_(Query& query) {
  if (query.measurement != nullptr && query.measurement->has_state() && !std::isnan(query.measurement->get_state()))
    query.measurement->publish_state(NAN);
  if (query.text != nullptr && query.text->has_state() && query.text->get_state() != "unknown")
    query.text->publish_state("unknown");
  for (const auto& flag : query.flags) {
    if (flag.entity->has_state()) flag.entity->invalidate_state();
  }
}

void ApcUpsLink::status_failed_(uint32_t now) {
  this->status_requested_ = true;
  if (++this->failed_statuses_ >= 2) this->set_disconnected_(now);
}

void ApcUpsLink::set_disconnected_(uint32_t now) {
  if (this->link_up_) ESP_LOGW(TAG, "UPS-Link lost; retrying the handshake");
  if (this->requested_test_ != 0 || this->test_result_due_) this->report_test_("link_lost");
  this->smart_mode_ = false;
  this->link_up_ = false;
  this->last_handshake_ = now;
  this->status_ = 0;
  this->failed_statuses_ = 0;
  this->requested_test_ = 0;
  this->test_result_due_ = false;
  this->next_query_ = 0;
  if (this->connected_ != nullptr) this->connected_->publish_state(false);
  for (auto& query : this->queries_) {
    this->invalidate_(query);
    query.attempted = false;
    query.unavailable = false;
  }
  this->status_set_warning();
}

void ApcUpsLink::request_test(uint8_t command) {
  if (!this->link_up_) {
    this->report_test_("link_unavailable");
    return;
  }
  if (this->requested_test_ != 0 || this->pending_command_ == 'W' || this->pending_command_ == 'A' ||
      (command == 'W' && this->test_result_due_)) {
    this->report_test_("test_busy");
    return;
  }
  this->requested_test_ = command;
  this->status_requested_ = true;
  this->report_test_("queued");
}

void ApcUpsLink::report_test_(const char* state) {
  ESP_LOGI(TAG, "UPS test command: %s", state);
  if (this->last_test_command_ != nullptr) this->last_test_command_->publish_state(state);
}
}  // namespace esphome::apc_ups_link
