cmake_minimum_required(VERSION 3.27)

project(PhantomVMC CXX)

ph_plugin_begin(VMC)

# No dependencies: OSC and UDP are the engine's.
ph_add_plugin(VMC NO_VENDOR_DEPS)
