cmake_minimum_required(VERSION 3.16)

project(PhantomPanasonicPTZ CXX)

ph_plugin_begin(PanasonicPTZ)

# No dependencies: HTTP is the engine's.
ph_add_plugin(PanasonicPTZ NO_VENDOR_DEPS)
