cmake_minimum_required(VERSION 3.27)

project(PhantomMQTT CXX)

ph_plugin_begin(MQTT)

# No dependencies: the protocol is written here, and TCP and TLS are the
# engine's.
ph_add_plugin(MQTT NO_VENDOR_DEPS)
