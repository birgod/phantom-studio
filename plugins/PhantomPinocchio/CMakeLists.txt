cmake_minimum_required(VERSION 3.16)

project(PhantomPinocchio CXX)

ph_plugin_begin(Pinocchio)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# The plugin's own recipe (conan/recipes/pinocchio): Pinocchio's headers, the
# algorithms being templates. Nothing is linked or carried along.
find_package(pinocchio CONFIG REQUIRED)

ph_add_plugin(Pinocchio NO_VENDOR_DEPS)

target_link_libraries(PhantomPinocchio PRIVATE pinocchio::pinocchio)
