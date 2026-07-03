import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate, remote_base
from esphome.const import CONF_ID

CODEOWNERS = ["@christianweinmayr"]
DEPENDENCIES = ["remote_receiver"]

CONF_RECEIVER_ID = "receiver_id"
CONF_TRANSMITTER_ID = "transmitter_id"

jhs_ac_ns = cg.esphome_ns.namespace("jhs_ac")
JhsAcClimate = jhs_ac_ns.class_(
    "JhsAcClimate", climate.Climate, cg.Component, remote_base.RemoteReceiverListener
)

CONFIG_SCHEMA = climate.climate_schema(JhsAcClimate).extend(
    {
        cv.Required(CONF_RECEIVER_ID): cv.use_id(remote_base.RemoteReceiverBase),
        cv.Optional(CONF_TRANSMITTER_ID): cv.use_id(remote_base.RemoteTransmitterBase),
    }
)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    receiver = await cg.get_variable(config[CONF_RECEIVER_ID])
    cg.add(receiver.register_listener(var))
    if CONF_TRANSMITTER_ID in config:
        transmitter = await cg.get_variable(config[CONF_TRANSMITTER_ID])
        cg.add(var.set_transmitter(transmitter))
