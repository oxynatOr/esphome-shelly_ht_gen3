"""Simulated UC8119 for the host tests: same API, no hardware, refreshes can fail."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID

uc8119_ns = cg.esphome_ns.namespace("uc8119")
UC8119 = uc8119_ns.class_("UC8119", cg.Component)

CONF_FAIL_FIRST = "fail_first"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(UC8119),
        cv.Optional(CONF_FAIL_FIRST, default=0): cv.uint32_t,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_fail_first(config[CONF_FAIL_FIRST]))
