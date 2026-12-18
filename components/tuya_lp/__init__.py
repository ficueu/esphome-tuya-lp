import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_ID

DEPENDENCIES = ["uart"]
MULTI_CONF = True

CONF_TUYA_LP_ID = "tuya_lp_id"
CONF_DATAPOINT = "datapoint"
CONF_ACK_DELAY = "ack_delay"

tuya_lp_ns = cg.esphome_ns.namespace("tuya_lp")
TuyaLP = tuya_lp_ns.class_("TuyaLP", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TuyaLP),
            cv.Optional(
                CONF_ACK_DELAY, default="250ms"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "tuya_lp", baud_rate=9600, require_tx=True, require_rx=True
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
    cg.add(var.set_ack_delay(config[CONF_ACK_DELAY]))
