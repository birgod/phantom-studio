add_executable(PhantomPDFTest
    PhPdfDocumentCodecTest.cpp
    ../src/PhPdfDocumentCodec.cpp
)

target_include_directories(PhantomPDFTest PRIVATE ../src)
target_link_libraries(PhantomPDFTest PRIVATE
    PhEngine pdfium::pdfium GTest::gtest GTest::gtest_main)
set_target_properties(PhantomPDFTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomPDFTest PhantomPDF)
ph_gtest_discover_tests(PhantomPDFTest)
