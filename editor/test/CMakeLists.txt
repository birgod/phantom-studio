# A test that runs Qt on the "offscreen" platform needs that plugin next to it.
# On Windows the Qt libraries may be deployed into the bin directory beside the
# editor, and Qt then looks for its plugins there rather than in its install,
# where a deployment only brings the "windows" platform: without "offscreen"
# the test aborts before it starts.
#
# Every such test copies the same file into the same folder, so it is copied
# the way that survives two of them at once (cmake/PhRuntimeDlls.cmake).
function(ph_test_use_offscreen_platform target)
    if(WIN32)
        ph_copy_after_build(${target} "${PH_BIN_DIR}/platforms"
            "$<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>")
    endif()
endfunction()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/agent)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/asset)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/common)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/export)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/extension)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/graph)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/log)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/onlineassets)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/outliner)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/output)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/partlibrary)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/pianoroll)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/cuegrid)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/property)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/script)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/settings)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/performance)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/showgroup)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/statusbar)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/text)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/timeline)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/viewport)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/window)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/workbench)
