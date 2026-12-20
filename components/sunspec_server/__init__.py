"""SunSpec Modbus TCP server for ESPHome.

Publishes ESPHome sensor values as a SunSpec PV inverter (models 1, 101, 120
and 160) on Modbus TCP, so that a Victron GX device (dbus-fronius) can detect
and read the inverter.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import CONF_ID, CONF_PORT

CODEOWNERS = []
DEPENDENCIES = ["network"]
AUTO_LOAD = ["sensor"]

CONF_UNIT_ID = "unit_id"
CONF_MANUFACTURER = "manufacturer"
CONF_MODEL = "model"
CONF_OPTIONS = "options"
CONF_VERSION = "version"
CONF_SERIAL_NUMBER = "serial_number"
CONF_MAX_POWER = "max_power"
CONF_STALE_TIMEOUT = "stale_timeout"
CONF_MAX_CLIENTS = "max_clients"
CONF_PERSIST_ENERGY = "persist_energy"
CONF_PUBLISH_OFFLINE_VALUES = "publish_offline_values"

# YAML key -> C++ setter suffix
SENSOR_KEYS = [
    "ac_power",  # W
    "ac_voltage",  # V
    "ac_current",  # A
    "ac_frequency",  # Hz
    "energy_total",  # kWh (lifetime yield)
    "temperature",  # degC
    "run_mode",  # Solax run mode: 0 waiting, 1 checking, 2 normal, 3 fault, 4 permanent fault
    "pv1_voltage",  # V
    "pv1_current",  # A
    "pv1_power",  # W
    "pv2_voltage",  # V
    "pv2_current",  # A
    "pv2_power",  # W
]

sunspec_server_ns = cg.esphome_ns.namespace("sunspec_server")
SunSpecServer = sunspec_server_ns.class_("SunSpecServer", cg.Component)


def sunspec_string(registers: int, allow_empty: bool = True):
    """SunSpec strings are ASCII, 2 characters per register."""

    def validator(value):
        value = cv.string(value)
        if not value.isascii():
            raise cv.Invalid("SunSpec strings must be ASCII")
        if len(value) > registers * 2:
            raise cv.Invalid(f"Maximum length is {registers * 2} characters")
        if not allow_empty and not value.strip():
            raise cv.Invalid("Value must not be empty")
        return value

    return validator


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SunSpecServer),
        cv.Optional(CONF_PORT, default=502): cv.port,
        # Victron probes unit id 126 by default. 0 = answer every unit id.
        cv.Optional(CONF_UNIT_ID, default=126): cv.int_range(min=0, max=247),
        cv.Optional(CONF_MANUFACTURER, default="SolaX"): sunspec_string(16),
        cv.Optional(CONF_MODEL, default="X1-Mini"): sunspec_string(16),
        cv.Optional(CONF_OPTIONS, default="ESPHome"): sunspec_string(8),
        cv.Optional(CONF_VERSION, default="1.0.0"): sunspec_string(8),
        # Victron uses the serial number as the device's unique id: keep it stable.
        cv.Required(CONF_SERIAL_NUMBER): sunspec_string(16, allow_empty=False),
        cv.Required(CONF_MAX_POWER): cv.int_range(min=1, max=32767),
        cv.Optional(
            CONF_STALE_TIMEOUT, default="60s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_MAX_CLIENTS, default=4): cv.int_range(min=1, max=8),
        cv.Optional(CONF_PERSIST_ENERGY, default=True): cv.boolean,
        # While the inverter does not answer: power/current 0, voltage/frequency unknown
        cv.Optional(CONF_PUBLISH_OFFLINE_VALUES, default=True): cv.boolean,
        cv.Required("ac_power"): cv.use_id(sensor.Sensor),
        **{
            cv.Optional(key): cv.use_id(sensor.Sensor)
            for key in SENSOR_KEYS
            if key != "ac_power"
        },
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_unit_id(config[CONF_UNIT_ID]))
    cg.add(var.set_manufacturer(config[CONF_MANUFACTURER]))
    cg.add(var.set_model(config[CONF_MODEL]))
    cg.add(var.set_options(config[CONF_OPTIONS]))
    cg.add(var.set_version(config[CONF_VERSION]))
    cg.add(var.set_serial_number(config[CONF_SERIAL_NUMBER]))
    cg.add(var.set_max_power(config[CONF_MAX_POWER]))
    cg.add(var.set_stale_timeout(config[CONF_STALE_TIMEOUT].total_milliseconds))
    cg.add(var.set_max_clients(config[CONF_MAX_CLIENTS]))
    cg.add(var.set_persist_energy(config[CONF_PERSIST_ENERGY]))
    cg.add(var.set_publish_offline_values(config[CONF_PUBLISH_OFFLINE_VALUES]))

    for key in SENSOR_KEYS:
        if key in config:
            sens = await cg.get_variable(config[key])
            cg.add(getattr(var, f"set_{key}_sensor")(sens))
