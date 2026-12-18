import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv

from . import CONF_DATAPOINT, CONF_TUYA_LP_ID, TuyaLP

DEPENDENCIES = ["tuya_lp"]

CONFIG_SCHEMA = sensor.sensor_schema(accuracy_decimals=0).extend(
    {
        cv.GenerateID(CONF_TUYA_LP_ID): cv.use_id(TuyaLP),
        cv.Required(CONF_DATAPOINT): cv.uint8_t,
    }
)


async def to_code(config):
    var = await sensor.new_sensor(config)
    parent = await cg.get_variable(config[CONF_TUYA_LP_ID])
    cg.add(parent.add_sensor(config[CONF_DATAPOINT], var))
