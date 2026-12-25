# PhantomRuntime: a project run as a show with the engine alone. Links nothing
# of Qt or the editor, so a machine that only plays shows needs neither.
file(GLOB SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

if(WIN32)
    set(PH_WINDOWS_ICON "${CMAKE_SOURCE_DIR}/branding/dist/windows/icon.ico")
    # Resource compilers disagree on code pages; ASCII reads the same in all.
    string(REPLACE "©" "(C)" PH_APP_COPYRIGHT_ASCII "${PH_APP_COPYRIGHT}")
    set(PH_WINDOWS_PROGRAM "PhantomRuntime")
    set(PH_WINDOWS_DESCRIPTION "Phantom Studio Runtime")
    configure_file(${CMAKE_SOURCE_DIR}/branding/dist/windows/Program.rc.in
        ${CMAKE_CURRENT_BINARY_DIR}/PhantomRuntime.rc @ONLY)
    list(APPEND SOURCES ${CMAKE_CURRENT_BINARY_DIR}/PhantomRuntime.rc)
endif()

add_executable(PhantomRuntime ${SOURCES})
target_compile_definitions(PhantomRuntime PRIVATE PH_ENGINE_USE_DLL)
target_link_libraries(PhantomRuntime PRIVATE PhEngine)
set_target_properties(PhantomRuntime PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    # Beside itself first, even in a build tree: an export copied out of one
    # finds the engine it was copied with, not this tree's. On macOS that is in
    # the bundle's Frameworks when it is an application.
    BUILD_RPATH "$<IF:$<BOOL:${APPLE}>,@loader_path;@executable_path/../Frameworks,$ORIGIN>"
)

ph_copy_runtime_dlls(PhantomRuntime)

ph_install_target(PhantomRuntime)

# The runtime's own files, relative to the application directory: what a
# project export copies (engine/src/plugin/PhProjectExport.cpp). Everything
# else beside it -- the editor, Qt, tests in a build tree -- stays behind.
# Plugins are not listed; the export picks those.
set(PH_RUNTIME_FILES
    "$<TARGET_FILE_NAME:PhantomRuntime>"
    "$<TARGET_FILE_NAME:PhEngine>"
    "$<$<BOOL:${WIN32}>:$<PATH:GET_FILENAME,$<TARGET_RUNTIME_DLLS:PhantomRuntime>>>"
    "shader"
    "licenses"
    "LICENSE"
    "NOTICE")
file(GENERATE OUTPUT "${PH_BIN_DIR}/runtime.files"
    CONTENT "$<JOIN:$<REMOVE_DUPLICATES:${PH_RUNTIME_FILES}>,\n>\n")
install(FILES "${CMAKE_BINARY_DIR}/bin/runtime.files"
    DESTINATION "${PH_INSTALL_DIR}"
    COMPONENT ${PH_INSTALL_COMPONENT})
# An export from a build tree carries the licence too, as an installed copy
# does.
foreach(PH_NOTICE_FILE LICENSE NOTICE)
    configure_file("${CMAKE_SOURCE_DIR}/${PH_NOTICE_FILE}"
        "${CMAKE_BINARY_DIR}/bin/${PH_NOTICE_FILE}" COPYONLY)
endforeach()

if(PH_ENABLE_TESTING)
    add_subdirectory(test)
endif()
