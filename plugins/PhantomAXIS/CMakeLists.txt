cmake_minimum_required(VERSION 3.27)

project(PhantomAXIS CXX)

ph_plugin_begin(AXIS)

# No dependencies: HTTP and JPEG are the engine's.
ph_add_plugin(AXIS NO_VENDOR_DEPS)
