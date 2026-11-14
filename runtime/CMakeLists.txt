# PhantomRuntime: a project run as a show with the engine alone. Links nothing
# of Qt or the editor, so a machine that only plays shows needs neither.
file(GLOB SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

add_executable(PhantomRuntime ${SOURCES})
target_compile_definitions(PhantomRuntime PRIVATE PH_ENGINE_USE_DLL)
target_link_libraries(PhantomRuntime PRIVATE PhEngine)
set_target_properties(PhantomRuntime PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

if(WIN32)
    add_custom_command(TARGET PhantomRuntime POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:PhantomRuntime>
            $<TARGET_FILE_DIR:PhantomRuntime>
        COMMAND_EXPAND_LISTS
    )
endif()

ph_install_target(PhantomRuntime)

if(PH_ENABLE_TESTING)
    add_subdirectory(test)
endif()
