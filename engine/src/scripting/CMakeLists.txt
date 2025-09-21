file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhScripting STATIC ${SOURCES} ${INCLUDES})

target_compile_definitions(PhScripting
    PUBLIC
        PH_RESOURCE_STATIC
    PRIVATE
        $<$<BOOL:${PH_BUILD_ENGINE_DLL}>:PH_ENGINE_BUILD_DLL>
)

target_include_directories(PhScripting
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(PhScripting PUBLIC cxx_std_20)

target_link_libraries(PhScripting PUBLIC PhCore)

if(NOT WIN32)
    set_property(TARGET PhScripting PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()
