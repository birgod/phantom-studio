cmake_minimum_required(VERSION 3.16)

project(PhantomFreeD CXX)

ph_plugin_begin(FreeD)

# No dependencies: UDP is the engine's.
ph_add_plugin(FreeD NO_VENDOR_DEPS)
