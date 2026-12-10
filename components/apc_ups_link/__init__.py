import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import binary_sensor, button, sensor, text_sensor, uart
from esphome.const import CONF_FLOW_CONTROL_PIN, CONF_ID, CONF_UART_ID, CONF_UPDATE_INTERVAL

DEPENDENCIES = ["uart"]
AUTO_LOAD = ["binary_sensor", "button", "sensor", "text_sensor"]
MULTI_CONF = True

ns = cg.esphome_ns.namespace("apc_ups_link")
ApcUpsLink = ns.class_("ApcUpsLink", cg.Component, uart.UARTDevice)
UpsTestButton = ns.class_("UpsTestButton", button.Button)
Reply = ns.enum("Reply", is_class=True)

# YAML key -> (command byte, unit, device class, precision, reply format)
MEASUREMENTS = {
    "input_voltage": ("L", "V", "voltage", 1, Reply.DECIMAL),
    "input_voltage_max": ("M", "V", "voltage", 1, Reply.DECIMAL),
    "input_voltage_min": ("N", "V", "voltage", 1, Reply.DECIMAL),
    "output_voltage": ("O", "V", "voltage", 1, Reply.DECIMAL),
    "frequency": ("F", "Hz", "frequency", 1, Reply.DECIMAL),
    "load": ("P", "%", None, 1, Reply.DECIMAL),
    "battery_charge": ("f", "%", "battery", 1, Reply.DECIMAL),
    "battery_voltage": ("B", "V", "voltage", 2, Reply.DECIMAL),
    "nominal_battery_voltage": ("g", "V", "voltage", 0, Reply.DECIMAL),
    "runtime_remaining": ("j", "min", "duration", 0, Reply.RUNTIME),
    "internal_temperature": ("C", "°C", "temperature", 1, Reply.DECIMAL),
    "battery_packs": (">", None, None, 0, Reply.DECIMAL),
    "bad_battery_packs": ("<", None, None, 0, Reply.DECIMAL),
    "load_current": ("/", "A", "current", 2, Reply.DECIMAL),
    "apparent_load": ("\\", "%", None, 2, Reply.DECIMAL),
    "low_transfer_voltage": ("l", "V", "voltage", 0, Reply.DECIMAL),
    "high_transfer_voltage": ("u", "V", "voltage", 0, Reply.DECIMAL),
    "nominal_output_voltage": ("o", "V", "voltage", 0, Reply.DECIMAL),
    "low_battery_warning": ("q", "min", "duration", 0, Reply.DECIMAL),
    "shutdown_delay": ("p", "s", "duration", 0, Reply.DECIMAL),
    "wakeup_delay": ("r", "s", "duration", 0, Reply.DECIMAL),
    "ambient_temperature": ("t", "°C", "temperature", 2, Reply.DECIMAL),
    "ambient_humidity": ("h", "%", "humidity", 1, Reply.DECIMAL),
}

TEXT = {
    "model": ("\x01", Reply.TEXT),
    "serial_number": ("n", Reply.TEXT),
    "ups_id": ("c", Reply.TEXT),
    "firmware": ("V", Reply.WORD),
    "firmware_decimal": ("b", Reply.WORD),
    "manufacture_date": ("m", Reply.WORD),
    "battery_replacement_date": ("x", Reply.WORD),
    "self_test_result": ("X", Reply.TEST_RESULT),
    "transfer_cause": ("G", Reply.WORD),
    "sensitivity": ("s", Reply.WORD),
    "audible_alarm_setting": ("k", Reply.WORD),
    "automatic_test_interval": ("E", Reply.WORD),
    "minimum_restart_charge_setting": ("e", Reply.WORD),
    "status_register": ("Q", Reply.HEX),
    "state_register": ("~", Reply.HEX),
    "trip_register": ("8", Reply.HEX),
    "trip1_register": ("'", Reply.HEX),
    "dip_switch_register": ("7", Reply.HEX),
    "measure_ups_firmware": ("v", Reply.WORD),
    "measure_ups_alarm_register": ("J", Reply.HEX),
    "measure_ups_contact_register": ("i", Reply.HEX),
}

# YAML key -> (command byte, bit mask, device class)
FLAGS = {
    "online": ("Q", 0x08, None),
    "on_battery": ("Q", 0x10, None),
    "low_battery": ("Q", 0x40, "battery"),
    "replace_battery": ("Q", 0x80, "problem"),
    "overloaded": ("Q", 0x20, "problem"),
    "smart_boost": ("Q", 0x04, None),
    "smart_trim": ("Q", 0x02, None),
    "calibrating": ("Q", 0x01, None),
    "line_quality_ok": ("9", 0x01, None),
    "bypass": ("~", 0x2A, None),
    "contact_1": ("i", 0x10, None),
    "contact_2": ("i", 0x20, None),
    "contact_3": ("i", 0x40, None),
    "contact_4": ("i", 0x80, None),
    "contact_1_alarm": ("J", 0x01, "problem"),
    "contact_2_alarm": ("J", 0x02, "problem"),
    "contact_3_alarm": ("J", 0x04, "problem"),
    "contact_4_alarm": ("J", 0x08, "problem"),
    "humidity_low_alarm": ("J", 0x10, "problem"),
    "humidity_high_alarm": ("J", 0x20, "problem"),
    "temperature_low_alarm": ("J", 0x40, "problem"),
    "temperature_high_alarm": ("J", 0x80, "problem"),
}

BUTTONS = {"test_panel": "A", "start_self_test": "W"}
STATUS_INTERVAL = "status_interval"
COMMAND_INTERVAL = "command_interval"
RESPONSE_TIMEOUT = "response_timeout"
RECONNECT_INTERVAL = "reconnect_interval"
UNSUPPORTED_RETRY_INTERVAL = "unsupported_retry_interval"


def time_option(minimum, maximum):
    return cv.All(
        cv.positive_time_period_milliseconds,
        cv.Range(min=cv.TimePeriod(milliseconds=minimum), max=cv.TimePeriod(milliseconds=maximum)),
    )


def measurement_schema(unit, device_class, precision):
    options = {"accuracy_decimals": precision, "state_class": "measurement"}
    if unit is not None:
        options["unit_of_measurement"] = unit
    if device_class is not None:
        options["device_class"] = device_class
    return sensor.sensor_schema(**options)


def flag_schema(device_class):
    options = {"entity_category": "diagnostic"}
    if device_class is not None:
        options["device_class"] = device_class
    return binary_sensor.binary_sensor_schema(**options)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ApcUpsLink),
            cv.Optional(CONF_UPDATE_INTERVAL, default="30s"): time_option(500, 3600000),
            cv.Optional(STATUS_INTERVAL, default="5s"): time_option(500, 60000),
            cv.Optional(COMMAND_INTERVAL, default="500ms"): time_option(250, 3000),
            cv.Optional(RESPONSE_TIMEOUT, default="1s"): time_option(500, 5000),
            cv.Optional(RECONNECT_INTERVAL, default="5s"): time_option(1000, 60000),
            cv.Optional(UNSUPPORTED_RETRY_INTERVAL, default="5min"): time_option(1000, 3600000),
            cv.Optional("connected"): flag_schema("connectivity"),
            cv.Optional("last_alert"): text_sensor.text_sensor_schema(entity_category="diagnostic"),
            cv.Optional("last_test_command"): text_sensor.text_sensor_schema(entity_category="diagnostic"),
            **{
                cv.Optional(key): measurement_schema(unit, device_class, precision)
                for key, (_, unit, device_class, precision, _) in MEASUREMENTS.items()
            },
            **{
                cv.Optional(key): text_sensor.text_sensor_schema(entity_category="diagnostic")
                for key in TEXT
            },
            **{cv.Optional(key): flag_schema(device_class) for key, (_, _, device_class) in FLAGS.items()},
            **{
                cv.Optional(key): button.button_schema(UpsTestButton, entity_category="diagnostic")
                for key in BUTTONS
            },
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)


def no_flow_control(config):
    full_config = fv.full_config.get()
    hub = full_config.get_config_for_path(full_config.get_path_for_id(config[CONF_UART_ID])[:-1])
    if CONF_FLOW_CONTROL_PIN in hub:
        raise cv.Invalid("UPS-Link requires UART without flow control")
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    no_flow_control,
    uart.final_validate_device_schema(
        "apc_ups_link", baud_rate=2400, require_rx=True, require_tx=True,
        data_bits=8, parity="NONE", stop_bits=1,
    ),
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
    for option in (
        CONF_UPDATE_INTERVAL, STATUS_INTERVAL, COMMAND_INTERVAL, RESPONSE_TIMEOUT,
        RECONNECT_INTERVAL, UNSUPPORTED_RETRY_INTERVAL,
    ):
        cg.add(getattr(var, f"set_{option}")(config[option]))

    for key, (command, _, _, _, reply) in MEASUREMENTS.items():
        if key in config:
            entity = await sensor.new_sensor(config[key])
            cg.add(var.add_measurement(ord(command), reply, entity))
    for key, (command, reply) in TEXT.items():
        if key in config:
            entity = await text_sensor.new_text_sensor(config[key])
            cg.add(var.add_text(ord(command), reply, entity))
    for key, (command, mask, _) in FLAGS.items():
        if key in config:
            entity = await binary_sensor.new_binary_sensor(config[key])
            cg.add(var.add_flag(ord(command), mask, entity))

    if "connected" in config:
        cg.add(var.set_connected(await binary_sensor.new_binary_sensor(config["connected"])))
    if "last_alert" in config:
        cg.add(var.set_last_alert(await text_sensor.new_text_sensor(config["last_alert"])))
    if "last_test_command" in config:
        cg.add(var.set_last_test_command(await text_sensor.new_text_sensor(config["last_test_command"])))

    for key, command in BUTTONS.items():
        if key in config:
            entity = await button.new_button(config[key])
            cg.add(entity.set_parent(var, ord(command)))
