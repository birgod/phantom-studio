cmake_minimum_required(VERSION 3.27)

project(PhantomAlembic)

ph_plugin_begin(Alembic)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Alembic CONFIG REQUIRED)

ph_add_plugin(Alembic LINK Alembic::Alembic)
# Its half is Imath's, which the shared precompiled header has settings of its
# own for (PhPrecompiledHeaders).
set_target_properties(PhantomAlembic PROPERTIES PH_NO_SHARED_PCH ON)
