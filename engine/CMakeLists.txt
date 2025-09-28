conan_install(
    ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py
    SETTINGS
            compiler.cppstd=20
)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
