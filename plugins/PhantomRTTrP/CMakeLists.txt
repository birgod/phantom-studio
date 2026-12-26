cmake_minimum_required(VERSION 3.27)

project(PhantomRTTrP CXX)

ph_plugin_begin(RTTrP)

# No dependencies: UDP is the engine's.
ph_add_plugin(RTTrP NO_VENDOR_DEPS)
