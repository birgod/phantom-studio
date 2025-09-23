file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
source_group("" FILES ${INCLUDES})

add_library(PhMath OBJECT ${INCLUDES})

# Set as header-only
set_target_properties(PhMath PROPERTIES LINKER_LANGUAGE CXX)

target_compile_definitions(PhMath
    PUBLIC
        PH_CORE_STATIC
    PRIVATE
        $<$<BOOL:${PH_BUILD_ENGINE_DLL}>:PH_ENGINE_BUILD_DLL>
)

target_include_directories(PhMath
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(PhMath PUBLIC cxx_std_20)

target_link_libraries(PhMath PUBLIC Eigen3::Eigen)

if(NOT WIN32)
    set_property(TARGET PhMath PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()
