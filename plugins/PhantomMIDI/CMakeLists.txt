cmake_minimum_required(VERSION 3.27)

project(PhantomMIDI CXX)

ph_plugin_begin(MIDI)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(RtMidi CONFIG REQUIRED)

# The conan package's ALSA is for its headers and for linking: it looks for its
# configuration in a folder that is not there. The build tree runs with the
# system's, as an installed plugin does, so its folder comes first in the run
# path (also of the test, which ph_add_plugin adds).
set(PH_MIDI_RPATH "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_library(PH_SYSTEM_ALSA NAMES libasound.so.2)
    mark_as_advanced(PH_SYSTEM_ALSA)
    if(PH_SYSTEM_ALSA)
        get_filename_component(PH_MIDI_RPATH "${PH_SYSTEM_ALSA}" DIRECTORY)
    else()
        message(WARNING "PhantomMIDI: no libasound.so.2 on this system; "
                        "MIDI will find no ports when run here.")
    endif()
endif()

ph_add_plugin(MIDI LINK RtMidi::rtmidi)

if(PH_MIDI_RPATH)
    get_target_property(PH_MIDI_BUILD_RPATH PhantomMIDI BUILD_RPATH)
    set_property(TARGET PhantomMIDI PROPERTY
        BUILD_RPATH "${PH_MIDI_RPATH}" ${PH_MIDI_BUILD_RPATH})
endif()
