add_executable(PhantomPdfiumTest
    PhPdfDocumentCodecTest.cpp
    ../src/PhPdfDocumentCodec.cpp
)

target_include_directories(PhantomPdfiumTest PRIVATE ../src)
target_link_libraries(PhantomPdfiumTest PRIVATE
    PhEngine pdfium::pdfium GTest::gtest GTest::gtest_main)
set_target_properties(PhantomPdfiumTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomPdfiumTest PhantomPdfium)
ph_gtest_discover_tests(PhantomPdfiumTest)
