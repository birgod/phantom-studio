# In place of Cycles' own, which looks for Blender's prebuilt libraries: those
# of this recipe, as Conan has them.

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED CONFIG)
find_package(zstd REQUIRED CONFIG)
find_package(TBB REQUIRED CONFIG)
find_package(OpenEXR REQUIRED CONFIG)
find_package(OpenColorIO REQUIRED CONFIG)
find_package(OpenImageIO REQUIRED CONFIG)
find_package(OpenVDB REQUIRED CONFIG)
find_package(OpenImageDenoise REQUIRED CONFIG)

set(WITH_TBB ON)
set(WITH_OPENVDB ON)
set(WITH_NANOVDB ON)
include_directories(SYSTEM "${CMAKE_SOURCE_DIR}/third_party/vdb")
set(WITH_OPENIMAGEDENOISE ON)

# Some of its directories ask for these by name.
get_target_property(TBB_INCLUDE_DIRS TBB::tbb INTERFACE_INCLUDE_DIRECTORIES)

include(CheckCXXSourceCompiles)
check_cxx_source_compiles(
    "#include <arm_neon.h>
     int main() { return vaddvq_s32(vdupq_n_s32(1)); }"
    SUPPORTS_NEON_BUILD)
if(SUPPORTS_NEON_BUILD)
    find_package(sse2neon REQUIRED CONFIG)
    set(SSE2NEON_FOUND ON)
    get_target_property(SSE2NEON_INCLUDE_DIRS sse2neon::sse2neon INTERFACE_INCLUDE_DIRECTORIES)
endif()

if(WITH_CYCLES_DEVICE_METAL)
    find_library(METAL_LIBRARY Metal REQUIRED)
endif()
set(PLATFORM_LIB_INSTALL_DIR "lib")
