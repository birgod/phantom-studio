cmake_minimum_required(VERSION 3.27)

project(PhantomShaderGraph CXX)

ph_plugin_begin(ShaderGraph)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# What compiles GLSL, for shaders that are not of nodes: one program, with
# nothing beside it. Conan names its folder by the configuration.
find_package(glslang CONFIG REQUIRED)
foreach(CONFIG RELEASE RELWITHDEBINFO MINSIZEREL DEBUG)
    if(NOT PH_GLSLANG_ROOT AND glslang_PACKAGE_FOLDER_${CONFIG})
        set(PH_GLSLANG_ROOT "${glslang_PACKAGE_FOLDER_${CONFIG}}")
    endif()
endforeach()
set(PH_GLSLANG "${PH_GLSLANG_ROOT}/bin/glslang${CMAKE_EXECUTABLE_SUFFIX}")
if(NOT EXISTS "${PH_GLSLANG}")
    message(FATAL_ERROR "No glslang program in ${PH_GLSLANG_ROOT}")
endif()

# The tool the engine's own shaders are built with, now part of the bundle:
# tools/bin/shadercross and the library it loads, laid out as its package has
# them (its rpath says ../lib; on Windows the DLL is beside it).
get_target_property(PH_SHADERCROSS shadercross::shadercross IMPORTED_LOCATION)
file(REAL_PATH "${PH_SHADERCROSS}" PH_SHADERCROSS)
get_filename_component(PH_SHADERCROSS_BIN "${PH_SHADERCROSS}" DIRECTORY)
get_filename_component(PH_SHADERCROSS_ROOT "${PH_SHADERCROSS_BIN}" DIRECTORY)
file(GLOB PH_DXCOMPILER
     "${PH_SHADERCROSS_ROOT}/lib/libdxcompiler.*"
     "${PH_SHADERCROSS_BIN}/dxcompiler.dll")
if(NOT PH_DXCOMPILER)
    message(FATAL_ERROR "No dxcompiler with ${PH_SHADERCROSS}")
endif()

# SPIRV-Cross is linked into the tool, whose package does not credit it.
ph_add_plugin(ShaderGraph NO_VENDOR_DEPS
    LICENSES
        "shadercross=${PH_SHADERCROSS_ROOT}"
        "glslang=${PH_GLSLANG_ROOT}"
        "SPIRV-Cross=${CMAKE_CURRENT_SOURCE_DIR}/third_party/SPIRV-Cross-LICENSE.txt")

set(PH_BUNDLE "${PH_PLUGIN_DIR}/ShaderGraph")
if(WIN32)
    set(PH_DXCOMPILER_DIR "${PH_BUNDLE}/tools/bin")
else()
    set(PH_DXCOMPILER_DIR "${PH_BUNDLE}/tools/lib")
endif()
# What a generated shader includes: this plugin's functions and the engine's
# lighting, in one folder because shadercross searches one.
file(GLOB PH_SHADER_HEADERS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.hlsli"
     "${CMAKE_SOURCE_DIR}/engine/src/shader/*.hlsli")
set(PH_STAMP "${CMAKE_CURRENT_BINARY_DIR}/tools.stamp")
add_custom_command(OUTPUT "${PH_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${PH_BUNDLE}/shaders" "${PH_BUNDLE}/tools"
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${PH_BUNDLE}/shaders" "${PH_BUNDLE}/tools/bin" "${PH_DXCOMPILER_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy ${PH_SHADER_HEADERS} "${PH_BUNDLE}/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy "${PH_SHADERCROSS}" "${PH_GLSLANG}" "${PH_BUNDLE}/tools/bin"
    COMMAND ${CMAKE_COMMAND} -E copy ${PH_DXCOMPILER} "${PH_DXCOMPILER_DIR}"
    COMMAND ${CMAKE_COMMAND} -E touch "${PH_STAMP}"
    DEPENDS ${PH_SHADER_HEADERS} "${PH_SHADERCROSS}" "${PH_GLSLANG}" ${PH_DXCOMPILER}
    COMMENT "Bundling the shader compilers and headers"
    VERBATIM)
add_custom_target(PhantomShaderGraphTools ALL DEPENDS "${PH_STAMP}")
add_dependencies(PhantomShaderGraph PhantomShaderGraphTools)
