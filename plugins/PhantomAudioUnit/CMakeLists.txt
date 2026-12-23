cmake_minimum_required(VERSION 3.27)

project(PhantomAudioUnit CXX)

ph_plugin_begin(AudioUnit)

# Nothing but what macOS has.
ph_add_plugin(AudioUnit NO_VENDOR_DEPS
    LINK "-framework AudioToolbox" "-framework CoreAudioKit" "-framework AppKit")

# The windows are Objective-C++, compiled from .cpp the way the editor's Metal
# code is.
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/PhAudioUnitView.cpp PROPERTIES
    COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
