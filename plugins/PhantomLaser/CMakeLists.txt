cmake_minimum_required(VERSION 3.27)

project(PhantomLaser CXX)

ph_plugin_begin(Laser)

# No dependencies: the protocols are written here, UDP and TCP are the engine's.
ph_add_plugin(Laser NO_VENDOR_DEPS)
