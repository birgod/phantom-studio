cmake_minimum_required(VERSION 3.27)

project(PhantomFirmata CXX)

ph_plugin_begin(Firmata)

# No dependencies: the protocol is written here, and the serial port is the
# engine's.
ph_add_plugin(Firmata NO_VENDOR_DEPS)
