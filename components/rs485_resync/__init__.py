"""rs485_resync: drop line noise in front of Modbus RTU replies.

Sits between a `uart:` bus and `modbus:`. After every request it discards received
bytes until the reply's address + function code appear. Fixes RS485 links whose idle
bus is not biased (e.g. MAX485 modules with a 120 ohm terminator), where the
transceiver produces a few garbage bytes each time it switches from send to receive.

    uart:
      id: rs485_uart
      rx_full_threshold: 1   # the idle line is low, so the UART idle timeout never fires
      ...
    rs485_resync:
      id: rs485_clean
      uart_id: rs485_uart
    modbus:
      uart_id: rs485_clean
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart
from esphome.const import CONF_ID, CONF_UART_ID

CODEOWNERS = []
DEPENDENCIES = ["uart"]

rs485_resync_ns = cg.esphome_ns.namespace("rs485_resync")
RS485Resync = rs485_resync_ns.class_("RS485Resync", uart.UARTComponent, cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(RS485Resync),
        cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    inner = await cg.get_variable(config[CONF_UART_ID])
    cg.add(var.set_inner(inner))
