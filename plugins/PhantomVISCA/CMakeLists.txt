cmake_minimum_required(VERSION 3.16)

project(PhantomVISCA CXX)

ph_plugin_begin(VISCA)

# No dependencies: UDP and the serial line are the engine's.
ph_add_plugin(VISCA NO_VENDOR_DEPS)
