cmake_minimum_required(VERSION 3.16)

project(PhantomFeetech CXX)

ph_plugin_begin(Feetech)

# No dependencies: the protocol is written here, and the serial port is the
# engine's (PhSerialPort). So nothing to vendor -- which would also clear the
# guard from beside the module.
ph_add_plugin(Feetech NO_VENDOR_DEPS LINK ${CMAKE_DL_LIBS})

# Setting servos up before they go on a robot: finding them, giving each its
# id, watching where they are. Built beside the application.
add_executable(PhFeetechTool
    ${CMAKE_CURRENT_SOURCE_DIR}/tool/PhFeetechTool.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhStsProtocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhStsBus.cpp
)
target_include_directories(PhFeetechTool PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(PhFeetechTool PRIVATE PhEngine)
set_target_properties(PhFeetechTool PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Stops the servos when the program driving them dies. Beside the plugin, which
# starts it, and without the engine: see the top of its source.
add_executable(PhFeetechGuard
    ${CMAKE_CURRENT_SOURCE_DIR}/tool/PhFeetechGuard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhStsProtocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/PhStsBus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../engine/src/io/serial/PhSerialPort.cpp
)
target_include_directories(PhFeetechGuard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../../engine/src/io/serial
    ${CMAKE_CURRENT_SOURCE_DIR}/../../engine/src/reflection
)
get_target_property(PH_FEETECH_BUNDLE_BIN PhantomFeetech RUNTIME_OUTPUT_DIRECTORY)
set_target_properties(PhFeetechGuard PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_FEETECH_BUNDLE_BIN}"
    PDB_OUTPUT_DIRECTORY "${PH_FEETECH_BUNDLE_BIN}"
)
add_dependencies(PhantomFeetech PhFeetechGuard)
