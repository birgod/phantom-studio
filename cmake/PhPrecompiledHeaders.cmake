# Precompiled headers.
#
# An engine source spends 2-3 of its ~9 seconds reading the same headers: the
# standard library (~1 s), Eigen (~1.4 s, through math/PhVector.hpp) and the
# reflection templates. Compiled once, they make the engine's build 30% shorter
# (measured on 60 sources: 404 -> 281 s of CPU).
#
# Who gets one:
#   PhEngine, PhEditor   their own (the editor's adds Qt): each has hundreds of
#                        sources, and compiles with its own export macro
#   everything else      one of three shared ones: Qt's users (the editor's
#                        tests, the launcher), and the rest by whether it is
#                        position-independent (plugins, libraries) or not
#                        (tests, tools). Most of these have one to three
#                        sources, and a GCC header image is ~190 MB, so one per
#                        target would cost more than it saves.
#
# A precompiled header is included ahead of every source, so a source that
# forgets an #include of something in it still compiles. Configure with
# PH_PRECOMPILE_HEADERS=OFF to check that (a CI job should).

option(PH_PRECOMPILE_HEADERS "Compile the common headers once per target" ON)

# What nearly every source reads (counted from the engine's sources: a header
# here is read by most of them, directly or not).
set(PH_PCH_HEADERS
    <algorithm> <array> <atomic> <chrono> <cmath> <cstdint> <cstring>
    <format> <functional> <iostream> <map> <memory> <mutex> <optional>
    <set> <span> <string> <string_view> <thread> <unordered_map>
    <unordered_set> <utility> <variant> <vector>
    <Eigen/Dense>
    "${CMAKE_SOURCE_DIR}/engine/src/reflection/PhReflection.hpp"
    "${CMAKE_SOURCE_DIR}/engine/src/core/PhObject.hpp"
    "${CMAKE_SOURCE_DIR}/engine/src/math/PhMatrix.hpp"
)
set(PH_PCH_QT_HEADERS
    <QObject> <QString> <QVariant> <QList> <QHash> <QPointer> <QQuickItem>
)

# C++ only: a C source given C++ headers does not compile.
function(_ph_pch_cxx OUT)
    set(ITEMS "")
    foreach(HEADER IN LISTS ARGN)
        list(APPEND ITEMS "$<$<COMPILE_LANGUAGE:CXX>:${HEADER}>")
    endforeach()
    set(${OUT} "${ITEMS}" PARENT_SCOPE)
endfunction()

function(_ph_collect_targets DIR OUT)
    set(FOUND "")
    get_property(TARGETS DIRECTORY "${DIR}" PROPERTY BUILDSYSTEM_TARGETS)
    list(APPEND FOUND ${TARGETS})
    get_property(SUBDIRS DIRECTORY "${DIR}" PROPERTY SUBDIRECTORIES)
    foreach(SUBDIR IN LISTS SUBDIRS)
        # Vendored code is built as its authors wrote it.
        if(SUBDIR MATCHES "/3rdparty(/|$)")
            continue()
        endif()
        _ph_collect_targets("${SUBDIR}" MORE)
        list(APPEND FOUND ${MORE})
    endforeach()
    set(${OUT} "${FOUND}" PARENT_SCOPE)
endfunction()

# The targets of this repository's own code, vendored code left out.
function(ph_own_targets OUT)
    set(TARGETS "")
    foreach(DIR engine editor runtime studio plugins)
        if(EXISTS "${CMAKE_SOURCE_DIR}/${DIR}/CMakeLists.txt")
            _ph_collect_targets("${CMAKE_SOURCE_DIR}/${DIR}" FOUND)
            list(APPEND TARGETS ${FOUND})
        endif()
    endforeach()
    set(${OUT} "${TARGETS}" PARENT_SCOPE)
endfunction()

# Which shared header fits TARGET, by what it reaches through what it links:
# "engine" (the headers above are the engine's, and only its users have them on
# their include path), "qt" (Qt adds flags of its own to its users, which a
# header compiled without them does not match), or "" for neither.
function(_ph_pch_kind TARGET OUT)
    set(KIND "")
    set(QUEUE ${TARGET})
    set(SEEN "")
    while(QUEUE)
        list(POP_FRONT QUEUE CURRENT)
        if(CURRENT IN_LIST SEEN)
            continue()
        endif()
        list(APPEND SEEN ${CURRENT})
        get_target_property(LINKS ${CURRENT} LINK_LIBRARIES)
        get_target_property(INTERFACE ${CURRENT} INTERFACE_LINK_LIBRARIES)
        foreach(LINK IN LISTS LINKS INTERFACE)
            if(LINK STREQUAL "PhEditor" OR LINK MATCHES "^Qt6?::")
                set(${OUT} qt PARENT_SCOPE)
                return()
            endif()
            if(LINK STREQUAL "PhEngine")
                set(KIND engine)
            endif()
            if(LINK MATCHES "^Ph" AND TARGET ${LINK})
                # What a target opts out for (a public define) reaches those
                # that link it.
                get_target_property(OPT_OUT ${LINK} PH_NO_SHARED_PCH)
                if(OPT_OUT)
                    set(${OUT} "" PARENT_SCOPE)
                    return()
                endif()
                list(APPEND QUEUE ${LINK})
            endif()
        endforeach()
    endwhile()
    set(${OUT} "${KIND}" PARENT_SCOPE)
endfunction()

# What a package asks of whoever links it that a shared header compiled without
# it does not fit: OpenMP defines _OPENMP (LightGBM), and a package built for
# the old string ABI has its users define _GLIBCXX_USE_CXX11_ABI (Open3D).
set(PH_PCH_MISMATCH "openmp|_GLIBCXX_USE_CXX11_ABI")

# Whether TARGET, or anything it links (a genex-wrapped name included), asks
# for PH_PCH_MISMATCH. GCC would only warn and read the header as text.
# ⚠️ A package's targets are imported, seen only in the directory that found
# them and below: ask from there (ph_pch_mark_mismatches), not from the top.
function(_ph_pch_mismatches TARGET OUT)
    set(QUEUE ${TARGET})
    set(SEEN "")
    while(QUEUE)
        list(POP_FRONT QUEUE CURRENT)
        if(CURRENT IN_LIST SEEN)
            continue()
        endif()
        list(APPEND SEEN ${CURRENT})
        set(PROPERTIES INTERFACE_COMPILE_OPTIONS INTERFACE_COMPILE_DEFINITIONS
            INTERFACE_LINK_LIBRARIES)
        if(CURRENT STREQUAL TARGET)
            list(APPEND PROPERTIES COMPILE_OPTIONS COMPILE_DEFINITIONS LINK_LIBRARIES)
        endif()
        foreach(PROPERTY IN LISTS PROPERTIES)
            get_target_property(VALUE ${CURRENT} ${PROPERTY})
            if(NOT VALUE)
                continue()
            endif()
            if(PROPERTY MATCHES "LINK_LIBRARIES$")
                string(REGEX MATCHALL "[A-Za-z0-9_.+-]+(::[A-Za-z0-9_.+-]+)*"
                    NAMES "${VALUE}")
                foreach(NAME IN LISTS NAMES)
                    if(TARGET ${NAME})
                        list(APPEND QUEUE ${NAME})
                    endif()
                endforeach()
            elseif(VALUE MATCHES "${PH_PCH_MISMATCH}")
                set(${OUT} TRUE PARENT_SCOPE)
                return()
            endif()
        endforeach()
    endwhile()
    set(${OUT} FALSE PARENT_SCOPE)
endfunction()

# Deferred to the end of a plugin's directory (ph_plugin_begin), where its
# packages' targets are still in sight: marks what does not fit the shared
# header as a target that says so itself.
function(ph_pch_mark_mismatches)
    if(NOT PH_PRECOMPILE_HEADERS)
        return()
    endif()
    _ph_collect_targets("${CMAKE_CURRENT_SOURCE_DIR}" TARGETS)
    foreach(CANDIDATE IN LISTS TARGETS)
        _ph_pch_mismatches(${CANDIDATE} MISMATCH)
        if(MISMATCH)
            set_target_properties(${CANDIDATE} PROPERTIES PH_NO_SHARED_PCH ON)
        endif()
    endforeach()
endfunction()

# A C++ source compiled as Objective-C++ (-xobjective-c++, for AppKit/Metal)
# cannot read a header precompiled as C++: clang refuses it. Such a source goes
# without, whichever target it is in.
function(_ph_pch_skip_objcxx TARGET)
    get_target_property(SOURCES ${TARGET} SOURCES)
    get_target_property(SOURCE_DIR ${TARGET} SOURCE_DIR)
    foreach(SOURCE IN LISTS SOURCES)
        if(SOURCE MATCHES "^\\$<")
            continue()
        endif()
        if(NOT IS_ABSOLUTE "${SOURCE}")
            set(SOURCE "${SOURCE_DIR}/${SOURCE}")
        endif()
        get_source_file_property(OPTIONS "${SOURCE}"
            TARGET_DIRECTORY ${TARGET} COMPILE_OPTIONS)
        if(OPTIONS MATCHES "-xobjective-c\\+\\+")
            set_source_files_properties("${SOURCE}" TARGET_DIRECTORY ${TARGET}
                PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
        endif()
    endforeach()
endfunction()

function(_ph_pch_has_cxx TARGET OUT)
    get_target_property(SOURCES ${TARGET} SOURCES)
    foreach(SOURCE IN LISTS SOURCES)
        if(SOURCE MATCHES "\\.(cpp|cxx|cc)$")
            set(${OUT} TRUE PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${OUT} FALSE PARENT_SCOPE)
endfunction()

# A target that only holds a precompiled header for others to use. It compiles
# like they do: linked to what they link, position-independent or not.
function(_ph_pch_host NAME LINK PIC)
    set(SOURCE "${CMAKE_BINARY_DIR}/precompiled/${NAME}.cpp")
    file(CONFIGURE OUTPUT "${SOURCE}" CONTENT "// Holds ${NAME}'s precompiled header.\n")
    add_library(${NAME} OBJECT "${SOURCE}")
    target_link_libraries(${NAME} PRIVATE ${LINK})
    set_target_properties(${NAME} PROPERTIES POSITION_INDEPENDENT_CODE ${PIC})
    target_precompile_headers(${NAME} PRIVATE ${ARGN})
endfunction()

# Called once, after every target is defined.
function(ph_precompile_headers)
    if(NOT PH_PRECOMPILE_HEADERS)
        return()
    endif()

    _ph_pch_cxx(HEADERS ${PH_PCH_HEADERS})
    target_precompile_headers(PhEngine PRIVATE ${HEADERS})
    _ph_pch_skip_objcxx(PhEngine)
    _ph_pch_cxx(QT_HEADERS ${PH_PCH_QT_HEADERS})
    if(TARGET PhEditor)
        target_precompile_headers(PhEditor PRIVATE ${HEADERS} ${QT_HEADERS})
        _ph_pch_skip_objcxx(PhEditor)
    endif()

    ph_own_targets(TARGETS)

    set(HOSTS_MADE FALSE)
    foreach(CANDIDATE IN LISTS TARGETS)
        if(CANDIDATE STREQUAL "PhEngine" OR CANDIDATE STREQUAL "PhEditor")
            continue()
        endif()
        get_target_property(TYPE ${CANDIDATE} TYPE)
        if(NOT TYPE MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY|STATIC_LIBRARY|OBJECT_LIBRARY)$")
            continue()
        endif()
        # Said by a target that compiles differently from its kind (a define
        # the shared header would have to agree with).
        get_target_property(OPT_OUT ${CANDIDATE} PH_NO_SHARED_PCH)
        if(OPT_OUT)
            continue()
        endif()
        _ph_pch_has_cxx(${CANDIDATE} HAS_CXX)
        if(NOT HAS_CXX)
            continue()
        endif()
        _ph_pch_kind(${CANDIDATE} KIND)
        if(KIND STREQUAL "")
            continue()
        endif()
        if(NOT HOSTS_MADE)
            _ph_pch_host(PhPrecompiledLibrary PhEngine ON ${HEADERS})
            _ph_pch_host(PhPrecompiledExecutable PhEngine OFF ${HEADERS})
            if(TARGET PhEditor)
                # Qt's users are executables, and Qt makes them
                # position-independent: -fPIE, which no library target is.
                _ph_pch_host(PhPrecompiledEditor PhEditor OFF
                    ${HEADERS} ${QT_HEADERS})
                if(NOT MSVC)
                    target_compile_options(PhPrecompiledEditor PRIVATE -fPIE)
                endif()
            endif()
            set(HOSTS_MADE TRUE)
        endif()
        get_target_property(PIC ${CANDIDATE} POSITION_INDEPENDENT_CODE)
        if(KIND STREQUAL "qt")
            # The one Qt library among them (a test's editor module) is not
            # worth a header of its own.
            if(NOT TARGET PhEditor OR NOT TYPE STREQUAL "EXECUTABLE")
                continue()
            endif()
            set(HOST PhPrecompiledEditor)
        elseif(TYPE MATCHES "^(SHARED|MODULE)_LIBRARY$" OR PIC)
            set(HOST PhPrecompiledLibrary)
        else()
            set(HOST PhPrecompiledExecutable)
        endif()
        target_precompile_headers(${CANDIDATE} REUSE_FROM ${HOST})
        _ph_pch_skip_objcxx(${CANDIDATE})
        # Says when the shared header does not fit (it is then read as text).
        if(NOT MSVC)
            target_compile_options(${CANDIDATE} PRIVATE
                $<$<COMPILE_LANGUAGE:CXX>:-Winvalid-pch>)
        endif()
    endforeach()
endfunction()
