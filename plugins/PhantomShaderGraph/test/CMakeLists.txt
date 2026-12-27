file(GLOB PH_SHADER_GRAPH_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)
list(FILTER PH_SHADER_GRAPH_SOURCES EXCLUDE REGEX "PhShaderGraphPlugin\\.cpp$")

foreach(test IN ITEMS PhantomShaderGraphTest PhantomShaderOffsetTest PhantomShaderTextureTest PhantomShaderLightTest PhantomShaderObjectTest PhantomShaderToolsTest PhantomShaderViewTest PhantomShaderInsideTest PhantomShaderSecondUvTest PhantomMaterialValuesTest
        PhantomLayerShaderTest PhantomShaderPartsTest PhantomShaderCodeTest PhantomPointCodeTest PhantomParticleGraphTest
        PhantomSolidGraphTest PhantomSolidRenderTest PhantomSolidFieldTest PhantomGlslShaderTest)
    add_executable(${test}
        ${CMAKE_CURRENT_SOURCE_DIR}/${test}.cpp
        ${PH_SHADER_GRAPH_SOURCES}
    )

    target_include_directories(${test} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src)

    target_link_libraries(${test} PRIVATE
        PhEngine GTest::gtest GTest::gtest_main)

    set_target_properties(${test} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )

    # The test compiles the plugin's sources rather than linking the module (a
    # Windows plugin exports nothing), and runs the bundle's compiler.
    add_dependencies(${test} PhantomShaderGraph)

    ph_gtest_discover_tests(${test})
endforeach()
