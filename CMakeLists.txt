cmake_minimum_required(VERSION 3.27)

# install() destinations normalized: on Windows PH_INSTALL_DIR is ".", so they
# read "./shader" and the like, which name the same place either way. Set here,
# ahead of include(PhPlugin), so the functions defined there keep it when a
# plugin's own cmake_minimum_required() resets its directory's policies.
if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)
endif()

# PhantomStudio already runs Conan through cmake/PhConanInstall.cmake.
# This hook is loaded by Qt Creator before the top-level CMakeLists.txt, so the
# setting must live here rather than in the project file.
set(QT_CREATOR_SKIP_CONAN_SETUP ON CACHE BOOL
    "Use PhantomStudio's Conan integration instead of Qt Creator's auto-setup"
    FORCE
)

# Header dependencies from CMake's own scanner, not from cl's /showIncludes.
# Parsing that output breaks with a localized MSVC (the Japanese one, at least):
# the dependency files come out empty, so editing a header rebuilds nothing that
# includes it, and objects built against an old layout get linked with new ones.
# Decided before project() because the Makefile generator reads it that early,
# which is also why it cannot wait to see what language the compiler speaks.
if(CMAKE_HOST_WIN32 AND CMAKE_GENERATOR MATCHES "Makefiles" AND
   NOT DEFINED CMAKE_DEPENDS_USE_COMPILER)
    set(CMAKE_DEPENDS_USE_COMPILER OFF)
endif()

# The oldest macOS the application runs on, for everything built here and for
# the dependencies Conan builds (ph_conan_install). 26 is where libc++ gives
# std::from_chars for floating point and the std::chrono time zone database
# (current_zone, zoned_time); a screen's display link (PhDisplayClock) needs 14.
# Before project(), which is when the compilers are told; a value given on the
# command line or by a toolchain stands.
if(CMAKE_HOST_APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "26.0" CACHE STRING
        "Minimum macOS version to build for" FORCE)
endif()

project(PhantomStudio VERSION 0.2.0 LANGUAGES C CXX)

# What follows the number in a prerelease or a nightly ("rc.1", "nightly"):
# VERSION takes numbers only. The About dialog and the file names carry it; the
# file properties of Windows and macOS take numbers only, and keep the number.
set(PH_VERSION_SUFFIX "" CACHE STRING "Prerelease suffix of the version, without the dash")
set(PH_VERSION "${PROJECT_VERSION}")
if(PH_VERSION_SUFFIX)
    string(APPEND PH_VERSION "-${PH_VERSION_SUFFIX}")
endif()
# Where the plugins built with this version are listed (plugins.json, written
# beside them by tools/ci/release.py): the release of its tag, and the nightly's
# for a nightly.
set(PH_RELEASES_URL "https://github.com/birgod/phantom-studio/releases/download"
    CACHE STRING "Where the releases' files are downloaded from")
if(PH_VERSION_SUFFIX STREQUAL "nightly")
    set(PH_PLUGIN_INDEX_URL "${PH_RELEASES_URL}/nightly/plugins.json")
else()
    set(PH_PLUGIN_INDEX_URL "${PH_RELEASES_URL}/v${PH_VERSION}/plugins.json")
endif()

# Who makes it. The About dialog, the package vendor and the copyright the
# macOS / Windows file properties show all read these; NOTICE says the same.
set(PH_APP_VENDOR "birgod.com")
set(PH_APP_COPYRIGHT "Copyright © 2025-2027 birgod.com and Phantom Studio contributors")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# No multiply and add fused into one rounding: the same float results on every
# platform. GCC fuses by default in C++ and Clang within an expression,
# wherever the instruction set has FMA (every arm64 build, AVX2), and a result
# that differs in the last bit changes what a SIMD kernel's plain loop, a
# recording played back or a physics step gives. MSVC fuses only when told.
add_compile_options("$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>"
                    "$<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-ffp-contract=off>")

# ⚠️ GCC 14's arm64 load/store pair fusion (new in 14, on from -O2) drops a
# store: assigning a QString into a QVariantMap's new entry left the entry's
# data pointers zero and its length set (PhOutputBindingModelTest crashed on
# reading it). Without the pass the same code is right. Everything built here
# goes without it, the vendored code too; the Conan packages do not. Bound the
# version once a GCC that fixes it is the one CI builds with.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
   CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 14 AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    add_compile_options(-mno-early-ldp-fusion -mno-late-ldp-fusion)
endif()

# GCC on arm64 notes, for every function passing a small vector by value
# (PhVector, Eigen's fixed sizes), that GCC 9 and 10 changed how such
# arguments are passed: thousands of lines that matter only when linking with
# code built by an older GCC, and every library here is built by this one.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    add_compile_options(-Wno-psabi)
endif()

# Conan packages name libc++ among their system libraries, and clang links it
# anyway: Apple's linker warns about the second -lc++ on every such target.
if(APPLE)
    add_link_options(LINKER:-no_warn_duplicate_libraries)
endif()

option(PH_USE_CONAN "Enable this to run 'conan install' automatically." ON)
option(PH_USE_SYSTEM_QT "Use system-installed Qt instead of conan's Qt" OFF)
option(PH_ENABLE_TESTING "Build and enable tests" ON)

# The faster tools where this machine has them. Nothing depends on them: a
# machine without them builds as before. Said here, not in a preset, so every
# build directory gets them without being told.
#
# Linking is 671 steps and the GNU linker spent 456 s of a clean build on them.
# mold, then lld; set CMAKE_LINKER_TYPE to choose (DEFAULT for the compiler's).
if(NOT DEFINED CMAKE_LINKER_TYPE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(PH_MOLD mold)
    find_program(PH_LLD ld.lld)
    if(PH_MOLD)
        set(CMAKE_LINKER_TYPE MOLD)
    elseif(PH_LLD)
        set(CMAKE_LINKER_TYPE LLD)
    endif()
elseif(NOT DEFINED CMAKE_LINKER_TYPE AND APPLE AND
       CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # mold links for the Mac under this name; a mold without it cannot. By its
    # path: clang looks for -fuse-ld=mold on PATH, which need not have
    # Homebrew's directory. And not as CMAKE_LINKER_TYPE: configure's checks
    # take that without the path, and each would quietly fail.
    find_program(PH_LD64_MOLD ld64.mold)
    if(PH_LD64_MOLD)
        add_link_options("--ld-path=${PH_LD64_MOLD}")
    endif()
endif()
# A compile already done for these exact inputs is fetched rather than redone
# (switching branches, a clean build directory).
if(NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(PH_CCACHE ccache)
    if(PH_CCACHE)
        # A precompiled header is a compiler input ccache cannot hash, so it
        # is told which of its checks to relax for one.
        set(PH_CCACHE_SLOPPINESS pch_defines,time_macros,include_file_mtime,include_file_ctime)
        execute_process(COMMAND "${PH_CCACHE}" --version
            OUTPUT_VARIABLE PH_CCACHE_VERSION ERROR_QUIET)
        string(REGEX MATCH "[0-9]+\\.[0-9]+(\\.[0-9]+)?" PH_CCACHE_VERSION "${PH_CCACHE_VERSION}")
        if(PH_CCACHE_VERSION VERSION_GREATER_EQUAL 4.8)
            # Its settings on its own command line (4.8), rather than through a
            # cmake -E env started for every compile. inode_cache keeps the
            # headers' hashes from one compile to the next: ccache's default
            # on Linux and macOS but not on Windows, where every hit hashed
            # every header again -- 0.31 s a hit there, 0.06 s with both.
            set(PH_CCACHE_LAUNCHER "${PH_CCACHE}"
                "sloppiness=${PH_CCACHE_SLOPPINESS}" inode_cache=true)
        else()
            set(PH_CCACHE_LAUNCHER "${CMAKE_COMMAND}" -E env
                "CCACHE_SLOPPINESS=${PH_CCACHE_SLOPPINESS}" "${PH_CCACHE}")
        endif()
        set(CMAKE_C_COMPILER_LAUNCHER ${PH_CCACHE_LAUNCHER})
        set(CMAKE_CXX_COMPILER_LAUNCHER ${PH_CCACHE_LAUNCHER})
        # Clang writes the headers' times into a PCH, and ccache caches no
        # compile that makes or uses one with them: every file built again.
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            add_compile_options(
                "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-Xclang -fno-pch-timestamp>")
        endif()
    endif()
endif()

list(APPEND CMAKE_MODULE_PATH
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Modules"
)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
# Build stamp: the commit the binaries were built from, for the About dialog and
# for anything reporting a build (logs, bug reports, an AI asked what it is
# driving). Read once per configure -- a released build configures from scratch,
# so what it stamps is always the commit being packaged. No git, no repository
# and no commit all answer the same way.
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE PH_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT PH_GIT_COMMIT)
    set(PH_GIT_COMMIT "unknown")
endif()

# Restamp on the next build after a commit. HEAD itself does not move when you
# commit on a branch -- only the ref it points at does -- but the reflog is
# appended to by commits, checkouts and resets alike. Ask git where it is: a
# worktree keeps it outside .git. Nothing to watch (reflog off, no repository)
# just leaves the stamp waiting for the next configure, which is what a release
# build does anyway.
execute_process(
    COMMAND git rev-parse --git-path logs/HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE PH_GIT_REFLOG
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(PH_GIT_REFLOG)
    get_filename_component(PH_GIT_REFLOG "${PH_GIT_REFLOG}" ABSOLUTE
        BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(EXISTS "${PH_GIT_REFLOG}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${PH_GIT_REFLOG}")
    endif()
endif()
message(STATUS "Build stamp: ${PROJECT_NAME} ${PH_VERSION} (${PH_GIT_COMMIT})")

set(PH_BIN_DIR "${CMAKE_BINARY_DIR}/bin/$<0:>")
set(PH_PLUGIN_DIR "${CMAKE_BINARY_DIR}/bin/plugins/$<0:>")
set(PH_SHADER_DIR "${CMAKE_BINARY_DIR}/bin/shader")

include(PhInstall)
include(PhConanInstall)
include(PhWindowsQt)
include(PhPlugin)
include(PhPrecompiledHeaders)
include(PhRuntimeDlls)
include(PhSanitize)
include(PhShaders)

if(PH_USE_SYSTEM_QT)
    ph_detect_windows_qt(MIN_VERSION 6.9)
endif()

if(PH_USE_CONAN)
    ph_conan_bool(PH_CONAN_ENABLE_TESTING ${PH_ENABLE_TESTING})
    ph_conan_install(
        OPTIONS
            &:build_tests=${PH_CONAN_ENABLE_TESTING}
    )
endif()

if(${PH_ENABLE_TESTING})
    find_package(GTest REQUIRED CONFIG)
    include(GoogleTest)
    enable_testing()

    option(PH_GPU_TESTS_BY_PROGRAM
        "Run all cases of a render test program in one process" OFF)

    function(ph_gtest_discover_tests target)
        # PRE_TEST, not the default POST_BUILD: enumerating at build time runs
        # the freshly linked binary while a parallel build may still be
        # relinking libPhEngine under it. That fails quietly -- the target's
        # test list is written from whatever ran, so tests go missing and, worse,
        # another target's names get registered against this binary and pass
        # vacuously. Enumerating at `ctest` time cannot race the build at all.
        #
        # With PH_GPU_TESTS_BY_PROGRAM a program under the GPU's lock
        # (PH_GPU_TEST) is one test: its cases then share the pipelines, which
        # each process otherwise compiles anew.
        cmake_parse_arguments(PARSE_ARGV 1 TEST "" "" "PROPERTIES")
        if(PH_GPU_TESTS_BY_PROGRAM AND "${TEST_PROPERTIES}" MATCHES "RESOURCE_LOCK;gpu")
            add_test(NAME ${target} COMMAND ${target}
                WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>")
            set_tests_properties(${target} PROPERTIES ${TEST_PROPERTIES})
        else()
            gtest_discover_tests(${target}
                WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>"
                DISCOVERY_MODE PRE_TEST
                ${ARGN}
            )
        endif()
        # Every test runs against user and cache directories of its own rather
        # than the developer's.
        target_sources(${target} PRIVATE
            "${CMAKE_SOURCE_DIR}/engine/test/PhTestDirectories.cpp")
        # Its timeBeginPeriod.
        if(WIN32)
            target_link_libraries(${target} PRIVATE winmm)
        endif()
        # The helpers tests share (PhTestProviders.hpp, PhTestScripts.hpp), included
        # by name.
        target_include_directories(${target} PRIVATE
            "${CMAKE_SOURCE_DIR}/engine/test")
        # The DLLs it links beside it (cmake/PhRuntimeDlls.cmake).
        ph_copy_runtime_dlls(${target})
    endfunction()

    # A test that runs Python runs the one the build found (cmake/PhPlugin.cmake)
    # and not whichever python3 comes first on the path, which may be too old
    # for what it is fed: macOS ships 3.9, and the scripting stubs are written
    # in the syntax of 3.12. Given to the test as PH_TEST_PYTHON. It goes into
    # command lines without quotes, so only when its path needs none; without
    # it a test falls back on "python3".
    function(ph_test_use_python target)
        if(Python3_Interpreter_FOUND AND NOT Python3_EXECUTABLE MATCHES "[ \t]")
            file(TO_CMAKE_PATH "${Python3_EXECUTABLE}" python)
            target_compile_definitions(${target} PRIVATE
                PH_TEST_PYTHON="${python}")
        endif()
    endfunction()
endif()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/engine)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/editor)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/runtime)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/studio)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/plugins)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/3rdparty)

# The project templates, at exe://templates (PhProject::templates). Copied
# afresh each build: a template removed here must not linger in bin/. A
# dependency of the engine, so that its tests find them.
add_custom_target(PhTemplates ALL
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${PH_BIN_DIR}/templates"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/templates" "${PH_BIN_DIR}/templates"
    COMMENT "Copying the project templates"
    VERBATIM
)
add_dependencies(PhEngine PhTemplates)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/templates/"
    DESTINATION "${PH_INSTALL_DIR}/templates"
    COMPONENT ${PH_INSTALL_COMPONENT}
)

# The parts that come with the application, at exe://library (PhPartLibrary).
add_custom_target(PhParts ALL
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${PH_BIN_DIR}/library"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/library" "${PH_BIN_DIR}/library"
    COMMENT "Copying the library's parts"
    VERBATIM
)
add_dependencies(PhEngine PhParts)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/library/"
    DESTINATION "${PH_INSTALL_DIR}/library"
    COMPONENT ${PH_INSTALL_COMPONENT}
)

# CI names the plugins it builds (tools/ci/pr.cmake). One that skips itself
# when its SDK or toolchain is not found would otherwise pass, built and tested
# nowhere. A plugin with only its tests here says so (PH_TESTS_ONLY_PLUGINS).
if(PH_CI_PLUGINS)
    get_property(_ph_built GLOBAL PROPERTY PH_ENABLED_PLUGINS)
    get_property(_ph_tests_only GLOBAL PROPERTY PH_TESTS_ONLY_PLUGINS)
    set(_ph_unbuilt ${PH_CI_PLUGINS})
    list(REMOVE_ITEM _ph_unbuilt ${_ph_built} ${_ph_tests_only})
    if(_ph_unbuilt)
        message(FATAL_ERROR "Planned and not built: ${_ph_unbuilt} (see each plugin's message above)")
    endif()
endif()

ph_precompile_headers()
ph_sanitize()

# The licences of everything the application links against: the engine's and
# the editor's, each resolved from its own conanfile's install. Derived, never
# hand-kept -- a list maintained by hand is wrong the moment a dependency
# changes and nobody notices. A plugin is not in it: it ships on its own, and
# its bundle carries its licences (cmake/PhPluginBundle.cmake).
if(Python3_Interpreter_FOUND)
    add_custom_target(PhLicenses ALL
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/licenses/collect.py" app
                "${CMAKE_BINARY_DIR}"
                -s "${CMAKE_CURRENT_SOURCE_DIR}"
                -o "${CMAKE_BINARY_DIR}/bin"
                --qt "${Qt6_DIR}"
        COMMENT "Collecting third-party licences"
        VERBATIM
    )
    # What the About dialog reads back through exe://licenses/index.toml.
    install(DIRECTORY "${CMAKE_BINARY_DIR}/bin/licenses"
        DESTINATION "${PH_INSTALL_DIR}"
        COMPONENT ${PH_INSTALL_COMPONENT}
    )
endif()

# Apache-2.0: the NOTICE travels with the LICENSE, and with anything built
# from this.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
              "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
    DESTINATION "${PH_INSTALL_DIR}"
    COMPONENT ${PH_INSTALL_COMPONENT}
)

include(PhMacBundle)
include(PhPackage)
