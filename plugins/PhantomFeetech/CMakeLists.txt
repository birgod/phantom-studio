cmake_minimum_required(VERSION 3.16)

project(PhantomFeetech CXX)

ph_plugin_begin(Feetech)

# No dependencies: the protocol is written here, and the serial port is the
# engine's (PhSerialPort).
ph_add_plugin(Feetech)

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
