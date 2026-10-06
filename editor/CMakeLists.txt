if(PH_USE_CONAN)
    ph_conan_bool(PH_CONAN_USE_SYSTEM_QT ${PH_USE_SYSTEM_QT})
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        ph_conan_install(
            SETTINGS
                qt/*:compiler.cppstd=gnu${CMAKE_CXX_STANDARD}
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
            OPTIONS
                &:use_system_qt=${PH_CONAN_USE_SYSTEM_QT}
        )
    else()
        ph_conan_install(
            OPTIONS
                &:use_system_qt=${PH_CONAN_USE_SYSTEM_QT}
        )
    endif()
endif()

# Find packages
find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickControls2 QuickWidgets Svg REQUIRED)

# Qt Quick private headers. Two packaging layouts must both work:
#   - upstream / Arch ship a separate Qt6QuickPrivate component config, which
#     defines Qt6::QuickPrivate only when that component is requested;
#   - Debian folds the private target into the public Quick module, so it is
#     already defined above and has no component config to find.
# Requesting it as an OPTIONAL_COMPONENT loads the config where it exists and is
# a no-op where it does not, so the target-existence check below covers both.
find_package(Qt6 6.8 QUIET OPTIONAL_COMPONENTS QuickPrivate)
if(NOT TARGET Qt6::QuickPrivate)
    message(FATAL_ERROR
        "Qt Quick private headers are required (install qt6-declarative-private-dev "
        "on Debian/Ubuntu; on Arch they ship with qt6-declarative).")
endif()

file(GLOB_RECURSE INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB_RECURSE QML_FILES CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} src/*.qml)

source_group("" FILES ${SOURCES} ${INCLUDES} ${QML_FILES})

qt6_standard_project_setup(REQUIRES 6.8)

qt6_add_library(PhEditor SHARED ${SOURCES} ${INCLUDES})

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
target_link_libraries(PhEditor PRIVATE qtadvanceddocking-qt6)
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
    OSX_DEPLOYMENT_TARGET "11.0"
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

install(TARGETS PhEditor
    RUNTIME DESTINATION . COMPONENT ${PH_INSTALL_COMPONENT}
    LIBRARY DESTINATION . COMPONENT ${PH_INSTALL_COMPONENT}
)

if(PH_ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
