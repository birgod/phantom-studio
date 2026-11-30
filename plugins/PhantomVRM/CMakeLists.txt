cmake_minimum_required(VERSION 3.27)

project(PhantomVRM CXX)

ph_plugin_begin(VRM)

# No dependencies: glTF and JSON are the engine's.
ph_add_plugin(VRM NO_VENDOR_DEPS)
