cmake_minimum_required(VERSION 3.27)

project(PhantomPSN CXX)

ph_plugin_begin(PSN)

# No dependencies: UDP is the engine's.
ph_add_plugin(PSN NO_VENDOR_DEPS)
