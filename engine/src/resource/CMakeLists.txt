file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhResource STATIC ${SOURCES} ${INCLUDES})

target_compile_definitions(PhResource
    PUBLIC
        PH_RESOURCE_STATIC
    PRIVATE
        $<$<BOOL:${PH_BUILD_ENGINE_DLL}>:PH_ENGINE_BUILD_DLL>
)

target_include_directories(PhResource
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(PhResource PUBLIC cxx_std_20)

target_link_libraries(PhResource PUBLIC PhCore)

if(NOT WIN32)
    set_property(TARGET PhResource PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()
