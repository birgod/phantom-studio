cmake_minimum_required(VERSION 3.27)

project(PhantomDMX CXX)

ph_plugin_begin(DMX)

# No dependencies of its own: the protocols are written here, UDP and serial
# ports are the engine's. A GDTF file is XML: pugixml::pugixml is the engine's
# (found there, globally).
ph_add_plugin(DMX NO_VENDOR_DEPS LINK pugixml::pugixml)
