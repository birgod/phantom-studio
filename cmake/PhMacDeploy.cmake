# Makes an installed application bundle complete: Qt copied in, and the result
# signed. Run by the install step cmake/PhMacBundle.cmake declares, against the
# installed copy and with these set for it:
#
#   PH_BUNDLE        the .app
#   PH_MACDEPLOYQT   Qt's deployment tool
#   PH_QML_DIRS      where our QML is, for the modules it imports

set(FRAMEWORKS_DIR "${PH_BUNDLE}/Contents/Frameworks")
set(PLUGINS_DIR "${PH_BUNDLE}/Contents/PlugIns")

# The Mach-O files under a directory. By content: a framework's binary has no
# extension to go by, and a link to one is the same file again.
function(ph_binaries OUTPUT_VARIABLE DIRECTORY)
    file(GLOB_RECURSE ENTRIES LIST_DIRECTORIES false "${DIRECTORY}/*")
    set(BINARIES "")
    foreach(ENTRY ${ENTRIES})
        if(IS_SYMLINK "${ENTRY}")
            continue()
        endif()
        file(READ "${ENTRY}" MAGIC LIMIT 4 HEX)
        if(MAGIC MATCHES "^(cffaedfe|cafebabe)$")
            list(APPEND BINARIES "${ENTRY}")
        endif()
    endforeach()
    set(${OUTPUT_VARIABLE} "${BINARIES}" PARENT_SCOPE)
endfunction()

# What a binary links that will not be there on another machine: anything that
# is neither the system's nor in the bundle. A run path is Frameworks, the one
# cmake/PhInstall.cmake gives the executable.
function(ph_missing_libraries OUTPUT_VARIABLE BINARY)
    execute_process(COMMAND otool -D "${BINARY}" OUTPUT_VARIABLE OWN_NAME)
    execute_process(COMMAND otool -L "${BINARY}" OUTPUT_VARIABLE LINKED)
    # Both start with a line naming the file. A library's own name follows in
    # the first, and comes back as the first thing it "links" in the second.
    if(OWN_NAME MATCHES "\n([^\n]+)")
        set(OWN_NAME "${CMAKE_MATCH_1}")
    else()
        set(OWN_NAME "")
    endif()
    string(REGEX MATCHALL "\n\t[^\n]+ \\(" LINKED "${LINKED}")
    get_filename_component(BINARY_DIR "${BINARY}" DIRECTORY)

    set(MISSING "")
    foreach(LIBRARY ${LINKED})
        string(REGEX REPLACE "^\n\t(.+) \\($" "\\1" LIBRARY "${LIBRARY}")
        if(LIBRARY STREQUAL OWN_NAME OR
           LIBRARY MATCHES "^(/System/Library/|/usr/lib/)")
            continue()
        endif()
        set(LOCATION "")
        if(LIBRARY MATCHES "^@rpath/(.+)$")
            set(LOCATION "${FRAMEWORKS_DIR}/${CMAKE_MATCH_1}")
        elseif(LIBRARY MATCHES "^@executable_path/(.+)$")
            set(LOCATION "${PH_BUNDLE}/Contents/MacOS/${CMAKE_MATCH_1}")
        elseif(LIBRARY MATCHES "^@loader_path/(.+)$")
            set(LOCATION "${BINARY_DIR}/${CMAKE_MATCH_1}")
        endif()
        if(NOT LOCATION OR NOT EXISTS "${LOCATION}")
            list(APPEND MISSING "${LIBRARY}")
        endif()
    endforeach()
    set(${OUTPUT_VARIABLE} "${MISSING}" PARENT_SCOPE)
endfunction()

# Qt, and whatever else the binaries link from outside the system, copied in
# and the references to it rewritten. macdeployqt finds our own libraries by
# itself -- it reads everything in Frameworks -- so only the QML has to be
# pointed at. It is kept from signing, because the bundle is not finished when
# it is done. What it prints is held back unless it fails: the libraries it
# says it could not place are looked for below, and answered for there.
set(DEPLOY_OPTIONS -no-codesign)
foreach(QML_DIR ${PH_QML_DIRS})
    list(APPEND DEPLOY_OPTIONS "-qmldir=${QML_DIR}")
endforeach()
execute_process(
    COMMAND "${PH_MACDEPLOYQT}" "${PH_BUNDLE}" ${DEPLOY_OPTIONS}
    RESULT_VARIABLE DEPLOY_RESULT
    OUTPUT_VARIABLE DEPLOY_OUTPUT
    ERROR_VARIABLE DEPLOY_OUTPUT
)
if(NOT DEPLOY_RESULT EQUAL 0)
    message(FATAL_ERROR "macdeployqt failed: ${DEPLOY_OUTPUT}")
endif()

# A QML module comes as its whole directory, the modules nested in it
# included: importing QtQuick brings QtQuick.Pdf, QtQuick.VirtualKeyboard and
# every other one that is installed. With a Qt that is one tree the libraries
# behind those come too, and all it costs is size. Homebrew's is a tree per
# module, where macdeployqt finds the plugin and not the library it links, and
# leaves a plugin that cannot load. Nothing of ours imports those, so they go
# -- named, for the day one of them is wanted.
ph_binaries(PLUGINS "${PLUGINS_DIR}")
set(DROPPED "")
foreach(PLUGIN ${PLUGINS})
    ph_missing_libraries(MISSING "${PLUGIN}")
    if(MISSING)
        file(REMOVE "${PLUGIN}")
        file(RELATIVE_PATH PLUGIN_NAME "${PLUGINS_DIR}" "${PLUGIN}")
        list(APPEND DROPPED "${PLUGIN_NAME}")
    endif()
endforeach()
if(DROPPED)
    # Each QML plugin is reached through a link in its module's directory,
    # which now points at nothing. The module goes with it.
    file(GLOB_RECURSE ENTRIES LIST_DIRECTORIES false
        "${PH_BUNDLE}/Contents/Resources/qml/*")
    foreach(ENTRY ${ENTRIES})
        if(IS_SYMLINK "${ENTRY}" AND NOT EXISTS "${ENTRY}")
            get_filename_component(MODULE_DIR "${ENTRY}" DIRECTORY)
            file(REMOVE_RECURSE "${MODULE_DIR}")
        endif()
    endforeach()
    list(JOIN DROPPED ", " DROPPED)
    message(STATUS
        "Qt plugins left out, their libraries not being in the bundle: "
        "${DROPPED}")
endif()

# What is left has to be whole. macdeployqt reports a library it could not
# place and exits as if it had; the application then runs on this machine,
# where the library still is, and on no other.
ph_binaries(BINARIES "${PH_BUNDLE}/Contents")
foreach(BINARY ${BINARIES})
    ph_missing_libraries(MISSING "${BINARY}")
    if(MISSING)
        list(JOIN MISSING ", " MISSING)
        message(FATAL_ERROR "${BINARY} links ${MISSING}: not in the bundle")
    endif()
endforeach()

# The oldest macOS this will start on is the newest one anything in it was
# built for, which need not be ours: Homebrew builds its libraries for the
# macOS it is running on. Info.plist says so, and Finder then declines to open
# the application on an older one instead of letting it fall over.
set(MINIMUM_SYSTEM "0")
foreach(BINARY ${BINARIES})
    execute_process(COMMAND otool -l "${BINARY}" OUTPUT_VARIABLE LOAD_COMMANDS)
    if(LOAD_COMMANDS MATCHES "minos ([0-9.]+)" AND
       CMAKE_MATCH_1 VERSION_GREATER MINIMUM_SYSTEM)
        set(MINIMUM_SYSTEM "${CMAKE_MATCH_1}")
        set(MINIMUM_SYSTEM_BINARY "${BINARY}")
    endif()
endforeach()
execute_process(
    COMMAND plutil -extract LSMinimumSystemVersion raw
        "${PH_BUNDLE}/Contents/Info.plist"
    OUTPUT_VARIABLE DECLARED_SYSTEM
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(MINIMUM_SYSTEM VERSION_GREATER DECLARED_SYSTEM)
    get_filename_component(MINIMUM_SYSTEM_BINARY "${MINIMUM_SYSTEM_BINARY}" NAME)
    message(STATUS
        "Needs macOS ${MINIMUM_SYSTEM} rather than ${DECLARED_SYSTEM}: "
        "${MINIMUM_SYSTEM_BINARY} was built for it")
    execute_process(
        COMMAND plutil -replace LSMinimumSystemVersion
            -string "${MINIMUM_SYSTEM}" "${PH_BUNDLE}/Contents/Info.plist"
    )
endif()

# Signed ad hoc: a signature that names nobody, which is all an Apple silicon
# Mac asks for before it runs something -- and it does ask, of every binary
# macdeployqt has just rewritten. Gatekeeper asks more of a download, a
# Developer ID and a notarization, and without them whoever receives the
# application has to allow it by hand.
#
# --deep covers the code in Frameworks, PlugIns and MacOS. The plugins of ours
# under Resources are sealed as they are, with the signature the linker gave
# them.
execute_process(
    COMMAND codesign --force --deep --sign - "${PH_BUNDLE}"
    RESULT_VARIABLE SIGN_RESULT
    ERROR_VARIABLE SIGN_ERROR
)
if(SIGN_RESULT EQUAL 0)
    execute_process(
        COMMAND codesign --verify --deep --strict "${PH_BUNDLE}"
        RESULT_VARIABLE SIGN_RESULT
        ERROR_VARIABLE SIGN_ERROR
    )
endif()
if(NOT SIGN_RESULT EQUAL 0)
    message(FATAL_ERROR "Cannot sign ${PH_BUNDLE}: ${SIGN_ERROR}")
endif()
