file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhCore STATIC ${SOURCES} ${INCLUDES})

target_compile_definitions(PhCore
    PUBLIC
        PH_CORE_STATIC
    PRIVATE
        $<$<BOOL:${PH_BUILD_ENGINE_DLL}>:PH_ENGINE_BUILD_DLL>
)

target_include_directories(PhCore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(PhCore PRIVATE reflectcpp::reflectcpp)

target_compile_features(PhCore PUBLIC cxx_std_20)

if(NOT WIN32)
    set_property(TARGET PhCore PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()
