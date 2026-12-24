cmake_minimum_required(VERSION 3.27)

project(PhantomHomeAssistant CXX)

ph_plugin_begin(HomeAssistant)

# No dependencies: the WebSocket and the JSON are the engine's.
ph_add_plugin(HomeAssistant NO_VENDOR_DEPS)
