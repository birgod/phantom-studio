cmake_minimum_required(VERSION 3.16)

project(PhantomOpenCV)

ph_plugin_begin(OpenCV)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OpenCV CONFIG REQUIRED)

ph_add_plugin(OpenCV
    LINK opencv::opencv)

# The Haar cascade the face detector uses ships in the bundle: resources/.
set(PH_OPENCV_RES_DIR "${opencv_RES_DIRS_RELEASE}")
string(TOUPPER "${CMAKE_BUILD_TYPE}" _ph_build_type)
if(opencv_RES_DIRS_${_ph_build_type})
    set(PH_OPENCV_RES_DIR "${opencv_RES_DIRS_${_ph_build_type}}")
endif()
set(PH_OPENCV_HAAR_DIR "${PH_OPENCV_RES_DIR}/haarcascades" CACHE INTERNAL "")
add_custom_command(TARGET PhantomOpenCV POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PH_OPENCV_HAAR_DIR}/haarcascade_frontalface_default.xml"
            "${PH_PLUGIN_DIR}/OpenCV/resources/haarcascade_frontalface_default.xml"
    COMMENT "Bundling the Haar face cascade"
    VERBATIM)
