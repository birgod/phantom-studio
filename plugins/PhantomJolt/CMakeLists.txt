cmake_minimum_required(VERSION 3.27)

project(PhantomJolt)

ph_plugin_begin(Jolt)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# Global: the VRM plugin's physics tests compile this backend's provider and
# link what it links, from their own directory.
find_package(Jolt CONFIG REQUIRED GLOBAL)

ph_add_plugin(Jolt
    LINK Jolt::Jolt)

# The Jolt package hands GCC/Clang consumers -mavx2, under which Eigen aligns a
# Matrix4f to 32 bytes; the engine is built without it and aligns to 16. The
# engine's types (the physics snapshot) must have one layout on both sides, so
# this module keeps the engine's. Public so tests inherit it.
target_compile_definitions(PhantomJolt PUBLIC EIGEN_MAX_ALIGN_BYTES=16)
# Those flags do not match the shared precompiled header (PhPrecompiledHeaders).
set_target_properties(PhantomJolt PROPERTIES PH_NO_SHARED_PCH ON)

# MSVC gets no flags from the package; Jolt's headers use SSE4.2 intrinsics.
if(MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    target_compile_options(PhantomJolt PUBLIC /arch:SSE4.2)
endif()
