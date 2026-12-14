cmake_minimum_required(VERSION 3.27)

project(PhantomPython)

ph_plugin_begin(Python)

# Which Python scripts run in. By default the plugin carries its own
# (python-build-standalone, conan/recipes/cpython), the same version on every
# platform; PythonSettings can add the packages of an installation or virtual
# environment of that version. ON builds against the system's Python and
# carries none: the bundle then loads only where that very Python is.
option(PH_PYTHON_USE_SYSTEM
    "Build PhantomPython against the system's Python instead of carrying one" OFF)

if(PH_USE_CONAN)
    ph_conan_bool(PH_PYTHON_USE_SYSTEM_CONAN PH_PYTHON_USE_SYSTEM)
    ph_conan_install(OPTIONS "&:use_system_python=${PH_PYTHON_USE_SYSTEM_CONAN}")
endif()

if(NOT PH_PYTHON_USE_SYSTEM)
    find_package(cpython CONFIG REQUIRED)
    # FindPython then finds that one and nothing else: not one on PATH, not
    # one in the registry, not an active virtual environment.
    set(Python_ROOT_DIR "${CPYTHON_HOME}")
    set(Python_FIND_STRATEGY LOCATION)
    set(Python_FIND_REGISTRY NEVER)
    set(Python_FIND_FRAMEWORK NEVER)
    set(Python_FIND_VIRTUALENV STANDARD)
endif()
find_package(Python REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)
set(PH_PYTHON_XY "${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}")
# What installs the Python packages other plugins carry (ph_python_packages):
# configured after this one, as they depend on it.
set_property(GLOBAL PROPERTY PH_PYTHON_INSTALLER "${Python_EXECUTABLE}")

# The carried interpreter runs from among its standard library (runtime/
# <platform>/, PyConfig's home), so its library is preloaded from there rather
# than vendored beside the module. Built against the system's, Windows still
# preloads it from where that is; elsewhere the loader finds it.
ph_platform_tag(PH_PYTHON_PLATFORM)
if(WIN32)
    set(PH_PYTHON_LIBRARY "python${Python_VERSION_MAJOR}${Python_VERSION_MINOR}.dll")
elseif(APPLE)
    set(PH_PYTHON_LIBRARY "lib/libpython${PH_PYTHON_XY}.dylib")
else()
    set(PH_PYTHON_LIBRARY "lib/libpython${PH_PYTHON_XY}.so.1.0")
endif()
set(PH_PYTHON_PRELOADS "")
if(NOT PH_PYTHON_USE_SYSTEM)
    set(PH_PYTHON_PRELOADS "runtime/${PH_PYTHON_PLATFORM}/${PH_PYTHON_LIBRARY}")
elseif(WIN32)
    set(PH_PYTHON_PRELOADS "${Python_RUNTIME_LIBRARY_DIRS}/${PH_PYTHON_LIBRARY}")
endif()

ph_add_plugin(Python
    NO_VENDOR_DEPS
    PRELOADS ${PH_PYTHON_PRELOADS}
    LINK Python::Python pybind11::embed
    INCLUDE ${Python_INCLUDE_DIRS})

target_compile_definitions(PhantomPython PRIVATE
    PH_PYTHON_VERSION="${PH_PYTHON_XY}")
# macOS names the library @rpath/libpython3.X.dylib: the preload alone does not
# promise the loader takes the copy already in memory for it.
if(APPLE AND NOT PH_PYTHON_USE_SYSTEM)
    set_property(TARGET PhantomPython APPEND PROPERTY INSTALL_RPATH
        "@loader_path/../../runtime/${PH_PYTHON_PLATFORM}/lib")
    set_property(TARGET PhantomPython APPEND PROPERTY BUILD_RPATH
        "@loader_path/../../runtime/${PH_PYTHON_PLATFORM}/lib")
endif()
if(WIN32)
    target_compile_definitions(PhantomPython PRIVATE
        PH_PYTHON_DLL=L"${PH_PYTHON_LIBRARY}")
endif()

if(NOT PH_PYTHON_USE_SYSTEM)
    # Carried as installed, under runtime/<platform>/: the interpreter, its
    # library and standard library (pip included, for installing packages),
    # not what builds against it.
    set(PH_PYTHON_BUNDLE "${PH_PLUGIN_DIR}/Python")
    set(PH_PYTHON_RUNTIME "${PH_PYTHON_BUNDLE}/runtime/${PH_PYTHON_PLATFORM}")
    if(WIN32)
        set(PH_PYTHON_COPY
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CPYTHON_HOME}/${PH_PYTHON_LIBRARY}" "${CPYTHON_HOME}/python3.dll"
                "${CPYTHON_HOME}/python.exe" "${CPYTHON_HOME}/pythonw.exe"
                "${PH_PYTHON_RUNTIME}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${CPYTHON_HOME}/DLLs" "${PH_PYTHON_RUNTIME}/DLLs"
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${CPYTHON_HOME}/Lib" "${PH_PYTHON_RUNTIME}/Lib")
    else()
        # By their real names: a .phplugin is a zip, which keeps no symlinks.
        set(PH_PYTHON_COPY
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "${PH_PYTHON_RUNTIME}/bin" "${PH_PYTHON_RUNTIME}/lib"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CPYTHON_HOME}/bin/python${PH_PYTHON_XY}" "${PH_PYTHON_RUNTIME}/bin"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CPYTHON_HOME}/${PH_PYTHON_LIBRARY}" "${PH_PYTHON_RUNTIME}/lib"
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${CPYTHON_HOME}/lib/python${PH_PYTHON_XY}"
                "${PH_PYTHON_RUNTIME}/lib/python${PH_PYTHON_XY}")
    endif()
    add_custom_command(TARGET PhantomPython POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${PH_PYTHON_RUNTIME}"
        ${PH_PYTHON_COPY}
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CPYTHON_LICENSES}" "${PH_PYTHON_BUNDLE}/licenses/third_party/python"
        COMMENT "Carrying Python ${Python_VERSION} in the Python bundle"
        VERBATIM
    )
endif()
