if(USE_CONAN)
    conan_bool(CONAN_USE_SYSTEM_QT ${USE_SYSTEM_QT})
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        conan_install(
            SETTINGS
                qt/*:compiler.cppstd=gnu${CMAKE_CXX_STANDARD}
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
            OPTIONS
                &:use_system_qt=${CONAN_USE_SYSTEM_QT}
        )
    else()
        conan_install(
            OPTIONS
                &:use_system_qt=${CONAN_USE_SYSTEM_QT}
        )
    endif()
endif()

# Find packages
find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickWidgets Svg REQUIRED)

# Debian packages Qt's private targets with their public module instead of
# providing a separate Qt6QuickPrivateConfig.cmake. Loading Quick above still
# defines Qt6::QuickPrivate when qt6-declarative-private-dev is installed.
if(NOT TARGET Qt6::QuickPrivate)
    message(FATAL_ERROR
        "Qt Quick private headers are required (install "
        "qt6-declarative-private-dev when using system Qt).")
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
)

target_link_libraries(PhEditor PUBLIC Qt6::Widgets Qt6::Quick Qt6::QuickWidgets Qt6::Svg)
# QSGPlainTexture (in-place viewport texture updates) lives in Quick private API.
target_link_libraries(PhEditor PRIVATE Qt6::QuickPrivate)
target_link_libraries(PhEditor PUBLIC PhEngine)
target_link_libraries(PhEditor PRIVATE qtadvanceddocking-qt6)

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
endif()
