cmake_minimum_required(VERSION 3.16)

project(PhantomLogicalAccess CXX)

ph_plugin_begin(LogicalAccess)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Boost REQUIRED CONFIG)
find_package(OpenSSL REQUIRED CONFIG)
find_package(nlohmann_json REQUIRED CONFIG)

# liblogicalaccess is LGPL, so it stays a shared library the plugin links
# against and ships beside -- never absorbed the way the MIT-licensed vendored
# code elsewhere in the tree is. (Compare PhantomCPeriphery / PhantomHap, which
# do absorb theirs.)
set(LLA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/liblogicalaccess")
if(NOT EXISTS ${LLA_DIR}/CMakeLists.txt)
    message(FATAL_ERROR "liblogicalaccess submodule missing: run `git submodule update --init plugins/PhantomLogicalAccess/3rdparty/liblogicalaccess`")
endif()

# Their build reads these from the conan recipe, which is not how it is being
# built here. Keep the version in step with the submodule.
set(LIBLOGICALACCESS_VERSION_STRING "3.8.0")
set(LIBLOGICALACCESS_WINDOWS_VERSION "3,8,0,0")
# PKCS#11 is a smart-card-credential feature nothing here reaches, and it pulls
# in another dependency (cppkcs11).
set(LLA_BUILD_PKCS OFF CACHE BOOL "" FORCE)

# Their CMakeLists adds its own test tree unless BUILD_TESTING is exactly OFF,
# and ours is on. Shadow it for the subdirectory only -- this plugin's own tests
# still register below.
set(PH_SAVED_BUILD_TESTING "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
add_subdirectory(${LLA_DIR} EXCLUDE_FROM_ALL)
set(BUILD_TESTING "${PH_SAVED_BUILD_TESTING}")

# The reader and card backends are loaded at runtime by LLA's own
# LibraryManager, not linked -- so nothing here refers to them and they would
# never be built. Collect them from the subdirectory rather than listing them:
# a hand-kept list is a place to forget one, and the rule is already written
# down in LLA itself, which decides what to dlopen by the same name suffixes.
set(PH_LLA_BACKEND_GROUPS
    "${LLA_DIR}/plugins/logicalaccess/plugins/cards"
    "${LLA_DIR}/plugins/logicalaccess/plugins/readers")
set(PH_LLA_RUNTIME_PLUGINS "")
foreach(GROUP IN LISTS PH_LLA_BACKEND_GROUPS)
    get_property(BACKEND_DIRS DIRECTORY "${GROUP}" PROPERTY SUBDIRECTORIES)
    foreach(BACKEND_DIR IN LISTS BACKEND_DIRS)
        get_property(BACKEND_TARGETS DIRECTORY "${BACKEND_DIR}"
                     PROPERTY BUILDSYSTEM_TARGETS)
        foreach(BACKEND IN LISTS BACKEND_TARGETS)
            if(BACKEND MATCHES "(readers|cards|unified)$")
                list(APPEND PH_LLA_RUNTIME_PLUGINS "${BACKEND}")
            endif()
        endforeach()
    endforeach()
endforeach()

message(STATUS "PhantomLogicalAccess: bundling ${PH_LLA_RUNTIME_PLUGINS}")

# ph_add_plugin does not export where the bundle lands, so recompute it the way
# it does. Before the call, not after: ph_add_plugin adds test/, and the test
# asserts that this is the folder liblogicalaccess loads its backends from.
ph_platform_tag(PH_LLA_PLATFORM_TAG)
set(PH_LLA_BACKEND_DIR "${PH_PLUGIN_DIR}/LogicalAccess/bin/${PH_LLA_PLATFORM_TAG}")

# ⚠️ mifarecards / mifareultralightcards are linked, not just bundled, even
# though LLA dlopens them itself: the reader resolves a card's command set with
# dynamic_pointer_cast, and that needs their typeinfo at link time. Loading them
# twice is not a problem -- dlopen of an already-loaded soname returns the same
# handle -- but leaving them out is: the module would fail to resolve
# `typeinfo for logicalaccess::MifareCommands` the moment it is mapped.
ph_add_plugin(LogicalAccess
    LINK logicalaccess llacommon mifarecards mifareultralightcards)

foreach(LLA_PLUGIN IN LISTS PH_LLA_RUNTIME_PLUGINS)
    add_dependencies(PhantomLogicalAccess ${LLA_PLUGIN})
    # ⚠️ Copied under the *unversioned* name. LLA's scan matches filenames
    # ending in "readers.so" / "cards.so", and their own CMake gives these
    # targets a VERSION -- so $<TARGET_FILE> is libpcscreaders.so.3.8.0, which
    # that test rejects. Nothing would fail; the readers would just never
    # appear.
    add_custom_command(TARGET PhantomLogicalAccess POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:${LLA_PLUGIN}>
                "${PH_LLA_BACKEND_DIR}/$<TARGET_LINKER_FILE_NAME:${LLA_PLUGIN}>"
        COMMENT "Bundling LLA backend ${LLA_PLUGIN}"
        VERBATIM)
endforeach()
