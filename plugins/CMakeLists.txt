# Every directory here holding a plugin.toml is a plugin, including ones dropped
# in for development (see .gitignore). Options, dependency propagation and
# configure order all come out of the manifests -- see cmake/PhPlugin.cmake.
ph_add_plugin_directory(${CMAKE_CURRENT_SOURCE_DIR})
