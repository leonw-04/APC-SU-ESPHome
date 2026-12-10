#pragma once

#include <array>
#include <string_view>
#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

namespace esphome::apc_ups_link {

enum class Reply : uint8_t { DECIMAL, RUNTIME, HEX, TEXT, WORD, TEST_RESULT };

class ApcUpsLink : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_update_interval(uint32_t value) { this->update_interval_ = value; }
  void set_status_interval(uint32_t value) { this->status_interval_ = value; }
  void set_command_interval(uint32_t value) { this->command_interval_ = value; }
  void set_response_timeout(uint32_t value) { this->response_timeout_ = value; }
  void set_reconnect_interval(uint32_t value) { this->reconnect_interval_ = value; }
  void set_unsupported_retry_interval(uint32_t value) { this->unsupported_retry_interval_ = value; }
  void set_connected(binary_sensor::BinarySensor* entity) { this->connected_ = entity; }
  void set_last_alert(text_sensor::TextSensor* entity) { this->last_alert_ = entity; }
  void set_last_test_command(text_sensor::TextSensor* entity) { this->last_test_command_ = entity; }

  void add_measurement(uint8_t command, Reply format, sensor::Sensor* entity);
  void add_text(uint8_t command, Reply format, text_sensor::TextSensor* entity);
  void add_flag(uint8_t command, uint8_t mask, binary_sensor::BinarySensor* entity);
  void request_test(uint8_t command);

 protected:
  struct Flag {
    uint8_t mask;
    binary_sensor::BinarySensor* entity;
  };

  struct Query {
    uint8_t command;
    Reply format;
    sensor::Sensor* measurement{nullptr};
    text_sensor::TextSensor* text{nullptr};
    std::vector<Flag> flags;
    uint32_t last_attempt{0};
    bool attempted{false};
    bool unavailable{false};

    Query(uint8_t command, Reply format) : command(command), format(format) {}
  };

  Query& query_for_(uint8_t command, Reply format);
  void send_(uint8_t command, Query* query, uint32_t now);
  void consume_(uint8_t value, uint32_t now);
  void handle_alert_(char value);
  void finish_(std::string_view reply, uint32_t now);
  bool publish_reply_(Query& query, std::string_view reply);
  void invalidate_(Query& query);
  void status_failed_(uint32_t now);
  void set_disconnected_(uint32_t now);
  void report_test_(const char* state);

  std::vector<Query> queries_;
  Query* pending_query_{nullptr};
  Query* status_query_{nullptr};
  Query* test_result_query_{nullptr};

  binary_sensor::BinarySensor* connected_{nullptr};
  text_sensor::TextSensor* last_alert_{nullptr};
  text_sensor::TextSensor* last_test_command_{nullptr};

  std::array<char, 128> line_{};
  size_t line_size_{0};
  size_t next_query_{0};
  bool discard_line_{false};
  bool saw_cr_{false};
  bool smart_mode_{false};
  bool link_up_{false};
  bool status_requested_{true};
  bool test_result_due_{false};
  uint8_t pending_command_{0};
  uint8_t last_command_{0};
  uint8_t requested_test_{0};
  uint8_t status_{0};
  uint8_t failed_statuses_{0};

  uint32_t last_tx_{0};
  uint32_t last_rx_{0};
  uint32_t last_handshake_{0};
  uint32_t test_started_{0};

  uint32_t update_interval_{30000};
  uint32_t status_interval_{5000};
  uint32_t command_interval_{500};
  uint32_t response_timeout_{1000};
  uint32_t reconnect_interval_{5000};
  uint32_t unsupported_retry_interval_{300000};
};

class UpsTestButton : public button::Button {
 public:
  void set_parent(ApcUpsLink* parent, uint8_t command) {
    this->parent_ = parent;
    this->command_ = command;
  }

 protected:
  void press_action() override { this->parent_->request_test(this->command_); }

  ApcUpsLink* parent_{nullptr};
  uint8_t command_{0};
};

}  // namespace esphome::apc_ups_link
