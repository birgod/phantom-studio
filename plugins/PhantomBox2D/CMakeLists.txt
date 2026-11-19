cmake_minimum_required(VERSION 3.27)

project(PhantomBox2D CXX)

ph_plugin_begin(Box2D)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# The plugin's own recipe (conan/recipes/box2d): Box2D 3.2, a static C library
# taken into the module.
find_package(box2d CONFIG REQUIRED)

ph_add_plugin(Box2D NO_VENDOR_DEPS)

target_link_libraries(PhantomBox2D PRIVATE box2d::box2d)
