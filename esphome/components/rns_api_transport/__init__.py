import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import api
from esphome.const import CONF_ID

DEPENDENCIES = ["api", "esp8266"]

CONF_API_ID = "api_id"

ns = cg.esphome_ns.namespace("rns_api_transport")
ReticulumAPIComponent = ns.class_("ReticulumAPIComponent", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ReticulumAPIComponent),
        cv.Required(CONF_API_ID): cv.use_id(api.APIServer),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    server = await cg.get_variable(config[CONF_API_ID])
    cg.add(server.set_listener_enabled(False))
    var = cg.new_Pvariable(config[CONF_ID], server)
    await cg.register_component(var, config)
