cmake_minimum_required(VERSION 3.27)

project(PhantomOpenMVG)

ph_plugin_begin(OpenMVG)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# OpenMVG's export names Ceres's, cereal's and Threads' targets: they come first.
find_package(Threads REQUIRED)
find_package(Ceres CONFIG REQUIRED)
find_package(cereal CONFIG REQUIRED)
find_package(OpenMVG CONFIG REQUIRED)

ph_add_plugin(OpenMVG
    LINK OpenMVG::openMVG_sfm OpenMVG::openMVG_matching_image_collection
         OpenMVG::openMVG_features OpenMVG::openMVG_exif)

# On MSVC, OpenMVG's targets define _USE_MATH_DEFINES for M_PI, which the
# shared precompiled header read <cmath> without.
if(MSVC)
    set_target_properties(PhantomOpenMVG PROPERTIES PH_NO_SHARED_PCH ON)
endif()
