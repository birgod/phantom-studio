cmake_minimum_required(VERSION 3.27)

project(PhantomOnlineAssets CXX)

ph_plugin_begin(OnlineAssets)

# No dependencies: HTTP is the engine's.
ph_add_plugin(OnlineAssets NO_VENDOR_DEPS)
