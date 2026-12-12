# Makes a .phplugin of every plugin a build tree built: its bundle installed
# alone (its own component, stripped as the application is) and zipped by
# tools/plugin/package.py. Run by the package_plugins target, with:
#
#   BUILD_DIR    the build tree
#   CONFIG       the configuration, for a multi-configuration generator
#   PLUGIN_LIST  a file that sets PLUGINS, the plugins' ids
#   PLUGINS_DIR  where a bundle installs, relative to the prefix
#   OUT_DIR      where the archives go
#   PYTHON       what runs PACKAGER
#   PACKAGER     tools/plugin/package.py

include("${PLUGIN_LIST}")
if(NOT PLUGINS)
    message(STATUS "No plugin to package")
    return()
endif()

set(STAGE_ROOT "${BUILD_DIR}/phplugin-stage")
file(MAKE_DIRECTORY "${OUT_DIR}")
foreach(ID ${PLUGINS})
    set(STAGE "${STAGE_ROOT}/${ID}")
    file(REMOVE_RECURSE "${STAGE}")
    set(CONFIG_ARGUMENTS "")
    if(CONFIG)
        set(CONFIG_ARGUMENTS --config "${CONFIG}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" ${CONFIG_ARGUMENTS}
            --component "Plugin${ID}" --prefix "${STAGE}" --strip
        OUTPUT_QUIET
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND "${PYTHON}" "${PACKAGER}" "${STAGE}/${PLUGINS_DIR}/${ID}"
            -o "${OUT_DIR}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endforeach()
file(REMOVE_RECURSE "${STAGE_ROOT}")
