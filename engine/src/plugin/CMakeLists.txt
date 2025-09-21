file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhPlugin STATIC ${SOURCES} ${INCLUDES})

target_compile_definitions(PhPlugin
    PUBLIC
        PH_PLUGIN_STATIC
    PRIVATE
        $<$<BOOL:${PH_BUILD_ENGINE_DLL}>:PH_ENGINE_BUILD_DLL>
)

target_include_directories(PhPlugin
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(PhPlugin PUBLIC cxx_std_20)

# Link against SDL for plugin loading functions
target_link_libraries(PhPlugin PUBLIC PhCore PRIVATE SDL3::SDL3)

if(NOT WIN32)
    set_property(TARGET PhPlugin PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()
