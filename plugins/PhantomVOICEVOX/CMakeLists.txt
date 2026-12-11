cmake_minimum_required(VERSION 3.27)

project(PhantomVOICEVOX)

ph_plugin_begin(VOICEVOX)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# The core is linked, and the bundle step vendors it beside the module; the
# engine provider needs nothing, talking HTTP with PhHttpClient.
find_package(voicevox_core CONFIG REQUIRED)
find_package(voicevox_onnxruntime CONFIG REQUIRED)
find_package(open_jtalk_dic CONFIG REQUIRED)

# Conan names its folders per configuration; the plugin needs only one.
foreach(CONFIG RELEASE RELWITHDEBINFO MINSIZEREL DEBUG)
    if(NOT VOICEVOX_CORE_DIR AND voicevox_core_PACKAGE_FOLDER_${CONFIG})
        set(VOICEVOX_CORE_DIR "${voicevox_core_PACKAGE_FOLDER_${CONFIG}}")
    endif()
    if(NOT VOICEVOX_ONNXRUNTIME_DIR AND voicevox_onnxruntime_PACKAGE_FOLDER_${CONFIG})
        set(VOICEVOX_ONNXRUNTIME_DIR "${voicevox_onnxruntime_PACKAGE_FOLDER_${CONFIG}}")
    endif()
    if(NOT OPEN_JTALK_DIC_DIR AND open_jtalk_dic_RES_DIRS_${CONFIG})
        set(OPEN_JTALK_DIC_DIR "${open_jtalk_dic_RES_DIRS_${CONFIG}}")
    endif()
endforeach()

# The release's Linux library has no SONAME, so linking it by its path (as
# conan's target does) writes that path into the module: it would not load
# anywhere else, and the bundle step refuses it. Linked by name instead.
add_library(PhVoicevoxCoreLibrary SHARED IMPORTED GLOBAL)
set_target_properties(PhVoicevoxCoreLibrary PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${VOICEVOX_CORE_DIR}/include")
if(WIN32)
    set_target_properties(PhVoicevoxCoreLibrary PROPERTIES
        IMPORTED_LOCATION "${VOICEVOX_CORE_DIR}/bin/voicevox_core.dll"
        IMPORTED_IMPLIB "${VOICEVOX_CORE_DIR}/lib/voicevox_core.lib")
elseif(APPLE)
    # The recipe names it by @rpath; told so, CMake puts its folder in the
    # build's rpath (the test runs from there).
    set_target_properties(PhVoicevoxCoreLibrary PROPERTIES
        IMPORTED_LOCATION "${VOICEVOX_CORE_DIR}/lib/libvoicevox_core.dylib"
        IMPORTED_SONAME "@rpath/libvoicevox_core.dylib")
else()
    set_target_properties(PhVoicevoxCoreLibrary PROPERTIES
        IMPORTED_LOCATION "${VOICEVOX_CORE_DIR}/lib/libvoicevox_core.so"
        IMPORTED_NO_SONAME TRUE)
endif()

# The CPU build of the ONNX Runtime ships beside the module: the core opens it
# by path, so it is a runtime file rather than a link, with its terms.
file(GLOB VOICEVOX_ONNXRUNTIME_FILES "${VOICEVOX_ONNXRUNTIME_DIR}/lib/*")

ph_add_plugin(VOICEVOX
    LINK PhVoicevoxCoreLibrary
    RUNTIME_DIRS "${VOICEVOX_CORE_DIR}/lib" "${VOICEVOX_CORE_DIR}/bin"
    RUNTIME_FILES ${VOICEVOX_ONNXRUNTIME_FILES})

# The dictionary ships in the bundle (BSD, 103 MB): resources/
# open_jtalk_dic_utf_8-<version>, where the provider looks first.
add_custom_command(TARGET PhantomVOICEVOX POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${OPEN_JTALK_DIC_DIR}" "${PH_PLUGIN_DIR}/VOICEVOX/resources"
    COMMENT "Bundling the Open JTalk dictionary"
    VERBATIM)

