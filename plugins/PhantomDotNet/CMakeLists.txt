cmake_minimum_required(VERSION 3.27)

project(PhantomDotNet)

ph_plugin_begin(DotNet)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(FindDotNetHost)

if(NOT DOTNET_HOST_FOUND)
    message(STATUS "PhantomDotNet: no .NET hosting API, skipping")
    return()
endif()

if(NOT DOTNET_EXECUTABLE)
    message(STATUS "PhantomDotNet: no dotnet CLI to build the managed side, "
                   "skipping")
    return()
endif()

# The managed assembly the host loads. Built by the SDK, not by CMake: only the
# SDK knows how to produce an assembly plus its runtimeconfig.json.
set(PH_DOTNET_MANAGED_DIR ${CMAKE_CURRENT_BINARY_DIR}/managed)
file(GLOB PH_DOTNET_MANAGED_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/managed/*.cs)
add_custom_command(
    OUTPUT ${PH_DOTNET_MANAGED_DIR}/PhantomDotNet.dll
    COMMAND ${DOTNET_EXECUTABLE} build
            ${CMAKE_CURRENT_SOURCE_DIR}/managed/PhantomDotNet.csproj
            -c Release -o ${PH_DOTNET_MANAGED_DIR}
            # Intermediates go to the build tree too. The SDK writes obj/ next
            # to the csproj by default, which would put generated files -- and a
            # copy of the assembly -- in the source tree, against the same
            # out-of-source rule the rest of the build follows.
            -p:BaseIntermediateOutputPath=${CMAKE_CURRENT_BINARY_DIR}/obj/
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/managed/PhantomDotNet.csproj
            ${PH_DOTNET_MANAGED_SOURCES}
    COMMENT "Building the PhantomDotNet managed assembly"
    VERBATIM)
add_custom_target(PhantomDotNetManaged ALL
                  DEPENDS ${PH_DOTNET_MANAGED_DIR}/PhantomDotNet.dll)

# libnethost on Windows is the import library of nethost.dll (MIT), which sits
# beside it in the host pack and is vendored from there: a DLL has no rpath.
ph_add_plugin(DotNet
    LINK ${DOTNET_HOST_LIBRARY}
    INCLUDE ${DOTNET_HOST_INCLUDE_DIR}
    RUNTIME_DIRS ${DOTNET_HOST_INCLUDE_DIR})

add_dependencies(PhantomDotNet PhantomDotNetManaged)

# Where the assembly ended up and which CLI built it, so the plugin can find
# both at runtime without guessing.
target_compile_definitions(PhantomDotNet
    PRIVATE PH_DOTNET_MANAGED_DIR="${PH_DOTNET_MANAGED_DIR}"
            PH_DOTNET_CLI="${DOTNET_EXECUTABLE}")
