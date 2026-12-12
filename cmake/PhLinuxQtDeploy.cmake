# Puts Qt into an installed tree on Linux, as windeployqt and macdeployqt do on
# the other two. Run by the install (see cmake/PhLinuxQt.cmake), with:
#
#   PH_APP_DIR        the installed application's directory ($DESTDIR included)
#   PH_QT_PREFIX      the Qt it was built against
#   PH_QT_PLUGINS     its plugins directory
#   PH_QT_QML         its QML directory
#   PH_QML_SCANNER    its qmlimportscanner
#   PH_QML_DIRS       the directories of QML the editor loads
#   PH_EXECUTABLE     the build tree's executable
#   PH_LIBRARIES      and its libraries that link Qt
#   PH_OBJDUMP        what reads their dependencies
#
# Qt goes under qt/ with Qt's own layout (lib/, plugins/, qml/): every plugin
# finds its libraries through a run path relative to itself, which then holds
# without rewriting, and exe://plugins stays ours. qt.conf beside the
# executable points Qt there; the executable and the editor look in qt/lib.

set(QT_DIR "${PH_APP_DIR}/qt")
file(REMOVE_RECURSE "${QT_DIR}")

# What draws a window under X11 and Wayland (and nowhere, for a machine with no
# display), what reads the editor's SVG icons, keyboard input methods, and the
# desktop's own file dialogs. Not the GTK theme: it would make the package ask
# for GTK.
set(PLUGIN_PATTERNS
    platforms/libqxcb.so
    platforms/libqwayland.so
    platforms/libqoffscreen.so
    "xcbglintegrations/*.so"
    "wayland-decoration-client/*.so"
    "wayland-graphics-integration-client/*.so"
    "wayland-shell-integration/*.so"
    "platforminputcontexts/*.so"
    platformthemes/libqxdgdesktopportal.so
    "imageformats/*.so"
    "iconengines/*.so"
)
set(MODULES "")
foreach(PATTERN ${PLUGIN_PATTERNS})
    file(GLOB MATCHES "${PH_QT_PLUGINS}/${PATTERN}")
    if(NOT MATCHES)
        message(FATAL_ERROR "No Qt plugin ${PATTERN} in ${PH_QT_PLUGINS}")
    endif()
    foreach(PLUGIN ${MATCHES})
        file(RELATIVE_PATH RELATIVE "${PH_QT_PLUGINS}" "${PLUGIN}")
        get_filename_component(RELATIVE_DIR "${RELATIVE}" DIRECTORY)
        file(COPY "${PLUGIN}" DESTINATION "${QT_DIR}/plugins/${RELATIVE_DIR}")
        list(APPEND MODULES "${PLUGIN}")
    endforeach()
endforeach()

# The QML modules the editor imports: each one's qmldir and plugin, as Qt's own
# deployment takes them. The rest of a module's directory (its .qml) is
# compiled into the libraries, which the qmldir points to with "prefer".
set(SCANNER_ARGUMENTS "")
foreach(QML_DIR ${PH_QML_DIRS})
    list(APPEND SCANNER_ARGUMENTS -rootPath "${QML_DIR}")
endforeach()
execute_process(
    COMMAND "${PH_QML_SCANNER}" ${SCANNER_ARGUMENTS} -importPath "${PH_QT_QML}"
    OUTPUT_VARIABLE IMPORTS
    RESULT_VARIABLE RESULT
)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "qmlimportscanner failed: ${RESULT}")
endif()
string(JSON COUNT LENGTH "${IMPORTS}")
math(EXPR LAST "${COUNT} - 1")
set(MODULE_COUNT 0)
foreach(INDEX RANGE ${LAST})
    # The editor's own modules have no path: they are in its resources.
    string(JSON MODULE_DIR ERROR_VARIABLE NO_PATH GET "${IMPORTS}" ${INDEX} path)
    if(NO_PATH OR NOT EXISTS "${MODULE_DIR}/qmldir")
        continue()
    endif()
    file(RELATIVE_PATH RELATIVE "${PH_QT_QML}" "${MODULE_DIR}")
    if(RELATIVE MATCHES "^\\.\\.")
        continue()
    endif()
    file(COPY "${MODULE_DIR}/qmldir" DESTINATION "${QT_DIR}/qml/${RELATIVE}")
    math(EXPR MODULE_COUNT "${MODULE_COUNT} + 1")
    string(JSON PLUGIN ERROR_VARIABLE NO_PLUGIN GET "${IMPORTS}" ${INDEX} plugin)
    if(NO_PLUGIN OR NOT PLUGIN)
        continue()
    endif()
    file(GLOB PLUGIN_FILES "${MODULE_DIR}/lib${PLUGIN}.so")
    foreach(PLUGIN_FILE ${PLUGIN_FILES})
        file(COPY "${PLUGIN_FILE}" DESTINATION "${QT_DIR}/qml/${RELATIVE}")
        list(APPEND MODULES "${PLUGIN_FILE}")
    endforeach()
endforeach()
if(MODULE_COUNT EQUAL 0)
    message(FATAL_ERROR "qmlimportscanner found no Qt module in ${PH_QT_QML}")
endif()

# The Qt libraries all of that links, and nothing else: the rest is the
# system's (the .deb asks for it), or ours and installed already. Read from
# the build tree's binaries, whose run paths lead to this Qt; the installed
# ones look in qt/lib, which is still empty.
set(CMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM "linux+elf")
set(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL "objdump")
set(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND "${PH_OBJDUMP}")
file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES ${PH_EXECUTABLE}
    LIBRARIES ${PH_LIBRARIES}
    MODULES ${MODULES}
    RESOLVED_DEPENDENCIES_VAR RESOLVED
    # Not fatal: what is unresolved or found twice is the system's.
    UNRESOLVED_DEPENDENCIES_VAR UNRESOLVED
    CONFLICTING_DEPENDENCIES_PREFIX CONFLICTING
)
# Compared once resolved: a plugin reaches them as plugins/<type>/../../lib.
file(REAL_PATH "${PH_QT_PREFIX}/lib" QT_LIB_DIR)
set(QT_LIBRARIES "")
foreach(LIBRARY ${RESOLVED})
    get_filename_component(LIBRARY_DIR "${LIBRARY}" DIRECTORY)
    file(REAL_PATH "${LIBRARY_DIR}" LIBRARY_DIR)
    if(LIBRARY_DIR STREQUAL QT_LIB_DIR)
        list(APPEND QT_LIBRARIES "${LIBRARY}")
    endif()
endforeach()
if(NOT QT_LIBRARIES)
    message(FATAL_ERROR "No library of ${PH_QT_PREFIX} found in ${PH_EXECUTABLE}")
endif()
file(COPY ${QT_LIBRARIES} DESTINATION "${QT_DIR}/lib" FOLLOW_SYMLINK_CHAIN)

file(WRITE "${PH_APP_DIR}/qt.conf" "[Paths]\nPrefix = qt\n")
list(LENGTH QT_LIBRARIES LIBRARY_COUNT)
message(STATUS "Qt deployed: ${LIBRARY_COUNT} libraries, ${MODULE_COUNT} QML modules")
