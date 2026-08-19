import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import api, binary_sensor, sensor, switch
from esphome.const import CONF_ID

DEPENDENCIES = ["api"]

CONF_API_ID = "api_id"
CONF_SENSOR_ID = "sensor_id"
CONF_BINARY_SENSOR_ID = "binary_sensor_id"
CONF_SWITCH_ID = "switch_id"

probe_ns = cg.esphome_ns.namespace("api_transport_probe")
APITransportProbe = probe_ns.class_("APITransportProbe", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(APITransportProbe),
        cv.Required(CONF_API_ID): cv.use_id(api.APIServer),
        cv.Required(CONF_SENSOR_ID): cv.use_id(sensor.Sensor),
        cv.Required(CONF_BINARY_SENSOR_ID): cv.use_id(binary_sensor.BinarySensor),
        cv.Required(CONF_SWITCH_ID): cv.use_id(switch.Switch),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    server = await cg.get_variable(config[CONF_API_ID])
    controlled_sensor = await cg.get_variable(config[CONF_SENSOR_ID])
    controlled_binary_sensor = await cg.get_variable(config[CONF_BINARY_SENSOR_ID])
    controlled_switch = await cg.get_variable(config[CONF_SWITCH_ID])

    # The listener policy belongs to the connection provider. This proof uses
    # only an injected in-memory message transport.
    cg.add(server.set_listener_enabled(False))

    var = cg.new_Pvariable(
        config[CONF_ID], server, controlled_sensor, controlled_binary_sensor, controlled_switch
    )
    await cg.register_component(var, config)
