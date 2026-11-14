if(PH_USE_CONAN)
    ph_conan_bool(PH_CONAN_USE_SYSTEM_QT ${PH_USE_SYSTEM_QT})
    ph_conan_install(
        OPTIONS
            &:use_system_qt=${PH_CONAN_USE_SYSTEM_QT}
    )
    include("${CMAKE_BINARY_DIR}/conan_qt.cmake")
    if(PH_CONAN_QT_PREFIX)
        list(PREPEND CMAKE_PREFIX_PATH "${PH_CONAN_QT_PREFIX}")
    endif()
    # A found package is cached as <Package>_DIR and found there again, so a
    # build tree that switches Qt would go on using the one it found first.
    # The features that Qt caches are that Qt's too.
    if(NOT "${PH_CONAN_QT_PREFIX}" STREQUAL "${PH_QT_PREFIX_FOUND}")
        get_cmake_property(cached CACHE_VARIABLES)
        foreach(variable IN LISTS cached)
            if(variable MATCHES "^(Qt6.*_DIR|QT_FEATURE_.*)$")
                unset(${variable} CACHE)
            endif()
        endforeach()
        set(PH_QT_PREFIX_FOUND "${PH_CONAN_QT_PREFIX}" CACHE INTERNAL
            "The Conan Qt the cached Qt packages were found in")
    endif()
endif()

# Find packages
find_package(Qt6 6.9 COMPONENTS Widgets Quick QuickControls2 QuickWidgets Svg REQUIRED)

# Qt Quick private headers. Two packaging layouts must both work:
#   - upstream / Arch ship a separate Qt6QuickPrivate component config, which
#     defines Qt6::QuickPrivate only when that component is requested;
#   - Debian folds the private target into the public Quick module, so it is
#     already defined above and has no component config to find.
# Requesting it as an OPTIONAL_COMPONENT loads the config where it exists and is
# a no-op where it does not, so the target-existence check below covers both.
find_package(Qt6 6.9 QUIET OPTIONAL_COMPONENTS QuickPrivate)
if(NOT TARGET Qt6::QuickPrivate)
    message(FATAL_ERROR
        "Qt Quick private headers are required (install qt6-declarative-private-dev "
        "on Debian/Ubuntu; on Arch they ship with qt6-declarative).")
endif()

file(GLOB_RECURSE INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE QML_FILES CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} src/*.qml src/*.js)

source_group("" FILES ${SOURCES} ${INCLUDES} ${QML_FILES})

qt6_standard_project_setup(REQUIRES 6.9)

qt6_add_library(PhEditor SHARED ${SOURCES} ${INCLUDES})

# The Ph* palette is the QML module PhantomEditor (qrc:/qt/qml is on every
# engine's import path): what the editor's own QML and a plugin's QML import
# alike, the one way to look like the rest of the editor.
file(GLOB CONTROL_FILES CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    src/common/controls/*.qml src/common/controls/*.js)
list(REMOVE_ITEM QML_FILES ${CONTROL_FILES})
set(CONTROL_QMLDIR "module PhantomEditor\n")
foreach(file ${CONTROL_FILES})
    get_filename_component(name ${file} NAME)
    get_filename_component(type ${file} NAME_WE)
    set_source_files_properties(${file} PROPERTIES QT_RESOURCE_ALIAS ${name})
    if(name MATCHES "\\.qml$")
        string(APPEND CONTROL_QMLDIR "${type} 1.0 ${name}\n")
    endif()
endforeach()
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/PhantomEditor/qmldir
    CONTENT "${CONTROL_QMLDIR}")
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/PhantomEditor/qmldir
    PROPERTIES QT_RESOURCE_ALIAS qmldir)
qt_add_resources(PhEditor "controls"
    PREFIX "/qt/qml/PhantomEditor"
    FILES ${CONTROL_FILES} ${CMAKE_CURRENT_BINARY_DIR}/PhantomEditor/qmldir
)

qt_add_resources(PhEditor "qml"
    PREFIX "/"
    FILES ${QML_FILES}
)

# Bundled themes. dark.toml is the canonical token set (every other theme is
# merged over it); user themes live outside the bundle, see PhTheme.
file(GLOB THEME_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/themes/*.toml)
qt_add_resources(PhEditor "themes"
    PREFIX "/themes"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/themes"
    FILES ${THEME_FILES}
)

# "Phantom" Qt Quick Controls style: plain QtQuick.Controls types pick up the
# theme without every call site restyling them.
#
# A style is resolved by name to a QML module of that same name, so the files
# ship as the "PhantomStyle" module on a QML import path.
# ":/qt-project.org/imports" is one of Qt's built-in import paths, which is why
# no extra import path has to be registered. The qmldir is what makes the
# directory a module, so it must be listed in FILES.
file(GLOB STYLE_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/styles/PhantomStyle/*.qml)
qt_add_resources(PhEditor "styles"
    PREFIX "/qt-project.org/imports/PhantomStyle"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/styles/PhantomStyle"
    FILES ${STYLE_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/styles/PhantomStyle/qmldir
)

# Application identity: the logo and its rendered icon sizes (tools/branding).
# Multiple PNG sizes rather than the SVG alone, so PhBranding::appIcon() can
# hand the window manager art that is legible at 16px.
file(GLOB BRANDING_FILES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/branding/icons/icon-*.png)
qt_add_resources(PhEditor "branding"
    PREFIX "/branding"
    BASE "${CMAKE_SOURCE_DIR}/branding"
    FILES ${BRANDING_FILES} ${CMAKE_SOURCE_DIR}/branding/icon.svg
)

# Tree-shaken Tabler icon set (added via tools/icon/add.py).
file(GLOB ICON_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/icons/*.svg)
qt_add_resources(PhEditor "icons"
    PREFIX "/icons"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/icons"
    FILES ${ICON_FILES}
)

target_compile_definitions(PhEditor
    PRIVATE
        PH_ENGINE_USE_DLL
        PH_EDITOR_BUILD_DLL
    INTERFACE
        PH_EDITOR_USE_DLL
)

target_include_directories(PhEditor
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/window>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/property>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/timeline>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/outliner>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/graph>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/asset>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/log>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/history>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/console>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/output>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/viewport>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/common>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/agent>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/theme>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/settings>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/script>
)

target_link_libraries(PhEditor PUBLIC Qt6::Widgets Qt6::Quick Qt6::QuickControls2 Qt6::QuickWidgets Qt6::Svg)
# QSGPlainTexture (in-place viewport texture updates) lives in Quick private API.
target_link_libraries(PhEditor PRIVATE Qt6::QuickPrivate)
target_link_libraries(PhEditor PUBLIC PhEngine)
target_link_libraries(PhEditor PRIVATE QFlexDock::QFlexDock)
if(WIN32)
    # The textures a scene view shares with the engine are made with Direct3D
    # 12 directly, on the device Qt Quick draws with (PhSharedFrameSurface).
    target_link_libraries(PhEditor PRIVATE d3d12 dxgi)
elseif(APPLE)
    # On macOS they are made with Metal, which is spoken in Objective-C: that
    # one file is compiled as Objective-C++, the rest stays C++.
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/src/viewport/PhSharedFrameSurface.cpp
        PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_link_libraries(PhEditor PRIVATE
        "-framework Metal"
        "-framework CoreVideo"
        "-framework Foundation"
    )
endif()

set_target_properties(PhEditor PROPERTIES
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

if(UNIX AND NOT APPLE)
    set_target_properties(PhEditor PROPERTIES
        POSITION_INDEPENDENT_CODE ON
    )
endif()

if(WIN32)
    set_target_properties(PhEditor PROPERTIES
        WINDOWS_EXPORT_ALL_SYMBOLS ON
        PREFIX ""
    )
    if(MSVC)
        target_link_options(PhEditor PRIVATE /IGNORE:4197)
    endif()
endif()

ph_install_target(PhEditor)

if(PH_ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
