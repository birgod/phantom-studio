foreach(test PhAnimationChannelTest PhAnimationClipTest PhAnimationAdapterTest PhAnimationPlayerTest PhAnimationHostTest PhAnimationPreviewTest PhAnimationResourceTest PhAnimationAuthoringTest PhAnimationNodeTest PhBlendSpaceTest PhTimelineAnimationClipsTest PhTimelineTest PhNestedTimelineTest PhLottiePlaybackTest PhLottieMachineTest)
    add_executable(${test} ${CMAKE_CURRENT_SOURCE_DIR}/${test}.cpp)
    target_link_libraries(${test} PRIVATE PhEngine GTest::gtest GTest::gtest_main)
    set_target_properties(${test} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )
    ph_gtest_discover_tests(${test})
endforeach()

# miniz writes the archives.
add_executable(PhLottieFileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLottieFileTest.cpp)
target_link_libraries(PhLottieFileTest PRIVATE PhEngine miniz::miniz GTest::gtest GTest::gtest_main)
set_target_properties(PhLottieFileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLottieFileTest)

# Of ThorVG as conan/recipes/thorvg patches it.
add_executable(PhLottieExpressionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLottieExpressionTest.cpp)
target_link_libraries(PhLottieExpressionTest PRIVATE PhEngine thorvg::internal GTest::gtest GTest::gtest_main)
set_target_properties(PhLottieExpressionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLottieExpressionTest)
