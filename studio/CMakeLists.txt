find_package(Qt6 6.9 COMPONENTS Widgets Quick QuickControls2 QuickWidgets Svg REQUIRED)

file(GLOB INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

source_group("" FILES ${SOURCES} ${INCLUDES})

# Executable icon and version details (Explorer / shortcuts). The runtime
# window icon is separate, see PhBranding::appIcon() in main.cpp.
if(WIN32)
    set(PH_WINDOWS_ICON "${CMAKE_SOURCE_DIR}/branding/dist/windows/icon.ico")
    # Resource compilers disagree on code pages; ASCII reads the same in all.
    string(REPLACE "©" "(C)" PH_APP_COPYRIGHT_ASCII "${PH_APP_COPYRIGHT}")
    configure_file(${CMAKE_SOURCE_DIR}/branding/dist/windows/PhantomStudio.rc.in
        ${CMAKE_CURRENT_BINARY_DIR}/PhantomStudio.rc @ONLY)
    list(APPEND SOURCES ${CMAKE_CURRENT_BINARY_DIR}/PhantomStudio.rc)
endif()

qt6_add_executable(PhantomStudio ${SOURCES} ${INCLUDES})

target_compile_definitions(PhantomStudio PRIVATE PH_ENGINE_USE_DLL PH_EDITOR_USE_DLL)

target_link_libraries(PhantomStudio PRIVATE PhEditor)

set_target_properties(PhantomStudio PROPERTIES
    AUTOMOC ON
    # A window application: no console opens with it. What it logs goes to the
    # log file (PhLog) and the editor's Log panel, both written as it happens.
    WIN32_EXECUTABLE ON
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

if(WIN32)
    add_custom_command(TARGET PhantomStudio POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:PhantomStudio>
            $<TARGET_FILE_DIR:PhantomStudio>
        COMMAND_EXPAND_LISTS
        COMMENT "Copying PhantomStudio runtime DLLs"
    )

    # One set of options for the build tree and for an installed copy, so what
    # ships is deployed the way the build a developer ran was.
    set(PH_WINDEPLOYQT_OPTIONS
        --no-translations
        --no-opengl-sw
        --no-system-d3d-compiler
        --no-system-dxc-compiler
        --no-compiler-runtime
        --qmldir "${CMAKE_SOURCE_DIR}/editor/src"
    )

    if(TARGET Qt6::windeployqt)
        add_custom_command(TARGET PhantomStudio POST_BUILD
            COMMAND $<TARGET_FILE:Qt6::windeployqt>
                ${PH_WINDEPLOYQT_OPTIONS}
                "$<TARGET_FILE:PhantomStudio>"
            COMMENT "Deploying Qt runtime for PhantomStudio"
        )
    endif()
endif()

ph_install_target(PhantomStudio)

if(UNIX AND NOT APPLE)
    # The command, and what a desktop needs to list the application: its entry
    # and the icons the entry names. The names are tied together -- see
    # tools/branding/README.md.
    install(CODE "
        set(ph_bin_dir \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin\")
        file(MAKE_DIRECTORY \"\${ph_bin_dir}\")
        file(CREATE_LINK
            \"../${PH_INSTALL_DIR}/$<TARGET_FILE_NAME:PhantomStudio>\"
            \"\${ph_bin_dir}/$<TARGET_FILE_NAME:PhantomStudio>\"
            SYMBOLIC)
        "
        COMPONENT ${PH_INSTALL_COMPONENT}
    )
    install(FILES "${CMAKE_SOURCE_DIR}/branding/dist/linux/phantomstudio.desktop"
        DESTINATION share/applications
        COMPONENT ${PH_INSTALL_COMPONENT}
    )
    install(FILES "${CMAKE_SOURCE_DIR}/branding/icon.svg"
        DESTINATION share/icons/hicolor/scalable/apps
        RENAME phantomstudio.svg
        COMPONENT ${PH_INSTALL_COMPONENT}
    )
    foreach(PH_ICON_SIZE 16 24 32 48 64 128 256 512)
        install(FILES "${CMAKE_SOURCE_DIR}/branding/icons/icon-${PH_ICON_SIZE}.png"
            DESTINATION share/icons/hicolor/${PH_ICON_SIZE}x${PH_ICON_SIZE}/apps
            RENAME phantomstudio.png
            COMPONENT ${PH_INSTALL_COMPONENT}
        )
    endforeach()
endif()

if(WIN32)
    if(TARGET Qt6::windeployqt)
        # Qt, deployed onto the installed copy. The editor is named as well as
        # the executable: windeployqt follows a binary's imports only through
        # Qt's own libraries, and it is PhEditor that uses most of Qt. The
        # build tree gets away without it because the step above has already
        # copied every Qt library the editor links.
        install(CODE "
            set(ph_install_dir \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
            set(ph_deploy_options \"${PH_WINDEPLOYQT_OPTIONS}\")
            execute_process(
                COMMAND \"$<TARGET_FILE:Qt6::windeployqt>\"
                    \${ph_deploy_options}
                    \"\${ph_install_dir}/$<TARGET_FILE_NAME:PhantomStudio>\"
                    \"\${ph_install_dir}/$<TARGET_FILE_NAME:PhEditor>\"
                RESULT_VARIABLE ph_deploy_result
            )
            if(NOT ph_deploy_result EQUAL 0)
                message(FATAL_ERROR \"windeployqt failed: \${ph_deploy_result}\")
            endif()
            "
            COMPONENT ${PH_INSTALL_COMPONENT}
        )
    else()
        message(WARNING
            "windeployqt was not found: an installed PhantomStudio will be "
            "missing the Qt runtime")
    endif()

    # The C++ runtime, beside the executable. windeployqt is told to leave it
    # alone above; it would bring the redistributable's installer, which only
    # an installer could then run, where these work in an unpacked archive too.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT ${PH_INSTALL_COMPONENT})
    include(InstallRequiredSystemLibraries)
endif()
