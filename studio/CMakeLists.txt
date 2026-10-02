find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickWidgets Svg REQUIRED)

file(GLOB INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

source_group("" FILES ${SOURCES} ${INCLUDES})

# Executable icon (Explorer / shortcuts). The runtime window icon is separate,
# see PhBranding::appIcon() in main.cpp.
if(WIN32)
    list(APPEND SOURCES ${CMAKE_SOURCE_DIR}/branding/dist/windows/PhantomStudio.rc)
endif()

qt6_add_executable(PhantomStudio ${SOURCES} ${INCLUDES})

target_compile_definitions(PhantomStudio PRIVATE PH_ENGINE_USE_DLL PH_EDITOR_USE_DLL)

target_link_libraries(PhantomStudio PRIVATE PhEditor)

set_target_properties(PhantomStudio PROPERTIES
    AUTOMOC ON
    # A window application: no console opens with it. What it logs goes to the
    # log file (PhLog) and the editor's Log panel, both written as it happens.
    WIN32_EXECUTABLE ON
    OSX_DEPLOYMENT_TARGET "13.0"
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

    if(TARGET Qt6::windeployqt)
        add_custom_command(TARGET PhantomStudio POST_BUILD
            COMMAND $<TARGET_FILE:Qt6::windeployqt>
                --no-translations
                --no-opengl-sw
                --no-system-d3d-compiler
                --no-system-dxc-compiler
                --no-compiler-runtime
                --qmldir "${CMAKE_SOURCE_DIR}/editor/src"
                "$<TARGET_FILE:PhantomStudio>"
            COMMENT "Deploying Qt runtime for PhantomStudio"
        )
    endif()
endif()
