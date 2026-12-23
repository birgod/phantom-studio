cmake_minimum_required(VERSION 3.27)

project(PhantomPJLink CXX)

ph_plugin_begin(PJLink)

# No dependencies: sockets are the engine's.
ph_add_plugin(PJLink NO_VENDOR_DEPS)
