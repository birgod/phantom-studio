# Linux: an installed tree carries the Qt it was built against, as Windows and
# macOS do, so one package runs on any distribution new enough for its C
# library. cmake/PhLinuxQtDeploy.cmake does it once the editor is installed.
#
# Included from studio/, where Qt is found, after the executable's install
# rule: install rules run in the order they were declared.

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    return()
endif()
if(PH_USE_SYSTEM_QT)
    message(STATUS "The system's Qt does not travel with an installed tree")
    return()
endif()
if(NOT TARGET Qt6::qmlimportscanner)
    message(WARNING "qmlimportscanner was not found: an installed tree will lack Qt")
    return()
endif()

set_property(TARGET PhantomStudio PhEditor APPEND PROPERTY
    INSTALL_RPATH "$ORIGIN/qt/lib")

install(CODE "
    set(PH_APP_DIR \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${PH_INSTALL_DIR}\")
    set(PH_QT_PREFIX \"${QT6_INSTALL_PREFIX}\")
    set(PH_QT_PLUGINS \"${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}\")
    set(PH_QT_QML \"${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}\")
    set(PH_QML_SCANNER \"$<TARGET_FILE:Qt6::qmlimportscanner>\")
    set(PH_QML_DIRS
        \"${CMAKE_SOURCE_DIR}/editor/src\"
        \"${CMAKE_SOURCE_DIR}/editor/styles\")
    set(PH_EXECUTABLE \"$<TARGET_FILE:PhantomStudio>\")
    set(PH_LIBRARIES \"$<TARGET_FILE:PhEditor>\")
    set(PH_OBJDUMP \"${CMAKE_OBJDUMP}\")
    include(\"${CMAKE_SOURCE_DIR}/cmake/PhLinuxQtDeploy.cmake\")
    "
    COMPONENT ${PH_INSTALL_COMPONENT}
)
