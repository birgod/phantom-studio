cmake_minimum_required(VERSION 3.27)

project(PhantomPython)

ph_plugin_begin(Python)

# Which Python scripts run in. By default the plugin carries python.org's own
# build (Windows; conan/recipes/cpython); PythonSettings can add the packages
# of an installation or virtual environment of the same version. ON builds
# against the system's Python and carries none; elsewhere than Windows that
# is the only way for now.
if(WIN32)
    set(PH_PYTHON_USE_SYSTEM_DEFAULT OFF)
else()
    set(PH_PYTHON_USE_SYSTEM_DEFAULT ON)
endif()
option(PH_PYTHON_USE_SYSTEM
    "Build PhantomPython against the system's Python instead of carrying one"
    ${PH_PYTHON_USE_SYSTEM_DEFAULT})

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
    set(Python_FIND_VIRTUALENV STANDARD)
endif()
find_package(Python REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)

# Python's library is not vendored beside the module: it runs from among its
# standard library (runtime/<platform>/, PyConfig's home), so it is preloaded
# from there. Built against the system's, it is preloaded from where that is.
ph_platform_tag(PH_PYTHON_PLATFORM)
set(PH_PYTHON_PRELOADS "")
if(WIN32)
    set(PH_PYTHON_DLL "python${Python_VERSION_MAJOR}${Python_VERSION_MINOR}.dll")
    if(PH_PYTHON_USE_SYSTEM)
        set(PH_PYTHON_PRELOADS "${Python_RUNTIME_LIBRARY_DIRS}/${PH_PYTHON_DLL}")
    else()
        set(PH_PYTHON_PRELOADS "runtime/${PH_PYTHON_PLATFORM}/${PH_PYTHON_DLL}")
    endif()
endif()

ph_add_plugin(Python
    NO_VENDOR_DEPS
    PRELOADS ${PH_PYTHON_PRELOADS}
    LINK Python::Python pybind11::embed
    INCLUDE ${Python_INCLUDE_DIRS})

target_compile_definitions(PhantomPython PRIVATE
    PH_PYTHON_VERSION="${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}")
if(WIN32)
    target_compile_definitions(PhantomPython PRIVATE
        PH_PYTHON_DLL=L"${PH_PYTHON_DLL}")
endif()

if(NOT PH_PYTHON_USE_SYSTEM)
    # Carried as installed, under runtime/<platform>/: the interpreter and what
    # it needs to run and to install packages, not what builds against it.
    set(PH_PYTHON_BUNDLE "${PH_PLUGIN_DIR}/Python")
    set(PH_PYTHON_RUNTIME "${PH_PYTHON_BUNDLE}/runtime/${PH_PYTHON_PLATFORM}")
    add_custom_command(TARGET PhantomPython POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${PH_PYTHON_RUNTIME}" "${PH_PYTHON_BUNDLE}/licenses/third_party/python"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CPYTHON_HOME}/${PH_PYTHON_DLL}" "${CPYTHON_HOME}/python3.dll"
            "${CPYTHON_HOME}/python.exe" "${CPYTHON_HOME}/pythonw.exe"
            "${PH_PYTHON_RUNTIME}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CPYTHON_HOME}/DLLs" "${PH_PYTHON_RUNTIME}/DLLs"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CPYTHON_HOME}/Lib" "${PH_PYTHON_RUNTIME}/Lib"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CPYTHON_LICENSE}" "${PH_PYTHON_BUNDLE}/licenses/third_party/python"
        COMMENT "Carrying Python ${Python_VERSION} in the Python bundle"
        VERBATIM
    )
endif()
