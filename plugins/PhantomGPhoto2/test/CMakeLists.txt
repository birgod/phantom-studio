add_executable(PhantomGPhoto2Test
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomGPhoto2Test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhGPhoto2Camera.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhGPhoto2Library.cpp
)

target_include_directories(PhantomGPhoto2Test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomGPhoto2Test PRIVATE
    PhEngine
    libgphoto2::libgphoto2
    libusb::libusb
    GTest::gtest
    GTest::gtest_main
)

# Each camera is its own USB device: one at a time.
target_compile_definitions(PhantomGPhoto2Test PRIVATE
    PH_GPHOTO2_CAMLIBS="${LIBGPHOTO2_CAMLIBS_DIR}"
    PH_GPHOTO2_IOLIBS="${LIBGPHOTO2_IOLIBS_DIR}"
    PH_GPHOTO2_VIRTUAL_IOLIBS="${LIBGPHOTO2_VIRTUAL_IOLIBS_DIR}")

set_target_properties(PhantomGPhoto2Test PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the module's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomGPhoto2Test PhantomGPhoto2)

ph_gtest_discover_tests(PhantomGPhoto2Test PROPERTIES RUN_SERIAL TRUE)

ph_platform_tag(PH_PLATFORM_TAG_FOR_TEST)

# The built bundle, loaded as the engine loads it. An executable of its own: one
# that compiles the plugin's sources in already has its types.
add_executable(PhantomGPhoto2BundleTest PhGPhoto2BundleTest.cpp)
target_link_libraries(PhantomGPhoto2BundleTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhantomGPhoto2BundleTest PRIVATE
    PH_GPHOTO2_BUNDLE="${PH_PLUGIN_DIR}/GPhoto2"
    PH_GPHOTO2_PLATFORM="${PH_PLATFORM_TAG_FOR_TEST}"
    PH_GPHOTO2_VIRTUAL_IOLIBS="${LIBGPHOTO2_VIRTUAL_IOLIBS_DIR}")
set_target_properties(PhantomGPhoto2BundleTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomGPhoto2BundleTest PhantomGPhoto2)
ph_gtest_discover_tests(PhantomGPhoto2BundleTest PROPERTIES RUN_SERIAL TRUE)
