cmake_minimum_required(VERSION 3.27)

project(PhantomUSD CXX)

ph_plugin_begin(USD)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OpenUSD CONFIG REQUIRED)

# RUNTIME_DIRS: OpenUSD's and TBB's DLLs, which on Windows no rpath leads the
# bundler to.
ph_add_plugin(USD
    LINK OpenUSD::OpenUSD
    RUNTIME_DIRS ${openusd_BIN_DIRS_RELEASE} ${onetbb_BIN_DIRS_RELEASE})

# OpenUSD reads its schemas from a folder named usd beside its library, and
# without them knows no mesh from a light.
add_custom_command(TARGET PhantomUSD POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${openusd_RES_DIRS_RELEASE}" "$<TARGET_FILE_DIR:PhantomUSD>/usd"
    COMMENT "Bundling OpenUSD's schemas"
    VERBATIM)
