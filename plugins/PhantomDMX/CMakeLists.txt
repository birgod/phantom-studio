cmake_minimum_required(VERSION 3.27)

project(PhantomDMX CXX)

ph_plugin_begin(DMX)

# No dependencies: the protocols are written here, and UDP is the engine's.
ph_add_plugin(DMX NO_VENDOR_DEPS)
