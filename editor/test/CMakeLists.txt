# A test that runs Qt on the "offscreen" platform needs that plugin next to it.
# On Windows the Qt libraries may be deployed into the bin directory beside the
# editor, and Qt then looks for its plugins there rather than in its install,
# where a deployment only brings the "windows" platform: without "offscreen"
# the test aborts before it starts.
function(ph_test_use_offscreen_platform target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${PH_BIN_DIR}/platforms"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>"
                "${PH_BIN_DIR}/platforms"
        )
    endif()
endfunction()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/asset)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/common)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/console)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/extension)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/outliner)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/property)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/script)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/settings)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/timeline)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/viewport)
