# The part of a .deb's dependencies that no binary records. Run by CPack as it
# makes each package (CPACK_PROJECT_CONFIG_FILE), with the CPACK_PH_* variables
# cmake/PhPackage.cmake left for it.
#
# dpkg-shlibdeps finds what the binaries link. Qt also loads things by name:
# the QML modules the editor's .qml files import, and the plugins that draw a
# window and decode an SVG. Miss one of those and the package installs cleanly
# and then starts without a window.
#
# Asked of the machine rather than written down: the import scanner says which
# modules, and dpkg says which package each of them came from. Package names
# differ between Debian and Ubuntu and from one release to the next, and a list
# kept by hand is right for one of them.

if(NOT CPACK_GENERATOR STREQUAL "DEB")
    return()
endif()

set(LOADED_FILES "")

# Both window systems, whichever the build machine happens to run, and SVG:
# every icon in the editor is one.
foreach(PATTERN
        "platforms/libqxcb.so"
        "platforms/libqwayland*.so"
        "imageformats/libqsvg.so"
        "iconengines/libqsvgicon.so")
    file(GLOB MATCHES "${CPACK_PH_QT_PLUGINS_DIR}/${PATTERN}")
    if(NOT MATCHES)
        message(WARNING
            "No Qt plugin ${PATTERN} on this machine: the package will not "
            "ask for the one it needs.")
    endif()
    list(APPEND LOADED_FILES ${MATCHES})
endforeach()

if(CPACK_PH_QML_IMPORT_SCANNER)
    set(SCANNER_ARGUMENTS "")
    foreach(SOURCE_DIR ${CPACK_PH_QML_SOURCES})
        list(APPEND SCANNER_ARGUMENTS -rootPath "${SOURCE_DIR}")
    endforeach()
    execute_process(
        COMMAND "${CPACK_PH_QML_IMPORT_SCANNER}" ${SCANNER_ARGUMENTS}
                -importPath "${CPACK_PH_QT_QML_DIR}"
        OUTPUT_VARIABLE IMPORTS
        ERROR_QUIET
        RESULT_VARIABLE SCANNER_RESULT
    )
    if(NOT SCANNER_RESULT EQUAL 0)
        message(FATAL_ERROR "qmlimportscanner failed: ${SCANNER_RESULT}")
    endif()

    string(JSON IMPORT_COUNT LENGTH "${IMPORTS}")
    math(EXPR LAST_IMPORT "${IMPORT_COUNT} - 1")
    foreach(INDEX RANGE ${LAST_IMPORT})
        # Only a module that is installed has a path. The editor's own
        # directories have one too, and belong to no package.
        string(JSON MODULE_DIR ERROR_VARIABLE NO_PATH
               GET "${IMPORTS}" ${INDEX} path)
        if(NOT NO_PATH AND EXISTS "${MODULE_DIR}/qmldir")
            list(APPEND LOADED_FILES "${MODULE_DIR}/qmldir")
        endif()
    endforeach()
else()
    message(WARNING
        "qmlimportscanner was not found: the package will not ask for the "
        "QML modules the editor imports.")
endif()

find_program(DPKG_QUERY dpkg-query)
set(PACKAGES "")
set(UNOWNED "")
foreach(LOADED_FILE ${LOADED_FILES})
    execute_process(
        COMMAND "${DPKG_QUERY}" --search "${LOADED_FILE}"
        OUTPUT_VARIABLE OWNER
        ERROR_QUIET
        RESULT_VARIABLE QUERY_RESULT
    )
    # "qml6-module-qtquick:arm64: /usr/lib/.../qmldir"
    if(QUERY_RESULT EQUAL 0 AND OWNER MATCHES "^([^:, \n]+)")
        list(APPEND PACKAGES "${CMAKE_MATCH_1}")
    else()
        list(APPEND UNOWNED "${LOADED_FILE}")
    endif()
endforeach()

if(UNOWNED)
    list(JOIN UNOWNED "\n  " UNOWNED_TEXT)
    message(WARNING
        "No package owns these, so the .deb cannot ask for them. This is what "
        "a Qt that is not the distribution's looks like, and the package does "
        "not carry Qt along:\n  ${UNOWNED_TEXT}")
endif()

list(REMOVE_DUPLICATES PACKAGES)
list(SORT PACKAGES)
list(JOIN PACKAGES ", " CPACK_DEBIAN_PACKAGE_DEPENDS)
message(STATUS "Qt loaded by name: ${CPACK_DEBIAN_PACKAGE_DEPENDS}")
