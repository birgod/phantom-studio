# In place of the file Cycles shares with Blender, whose licence is another: the
# names its libraries are linked by, and nothing for what it is built without.

function(ph_dependency name)
    string(REPLACE "::" "_" target "${name}")
    add_library(${target} INTERFACE)
    target_link_libraries(${target} INTERFACE ${ARGN})
    add_library(bf::dependencies::${name} ALIAS ${target})
endfunction()

ph_dependency(pthreads Threads::Threads)
ph_dependency(zlib ZLIB::ZLIB)
ph_dependency(zstd $<IF:$<TARGET_EXISTS:zstd::libzstd_static>,zstd::libzstd_static,zstd::libzstd_shared>)
ph_dependency(openexr OpenEXR::OpenEXR)
ph_dependency(opencolorio OpenColorIO::OpenColorIO)
ph_dependency(openimageio OpenImageIO::OpenImageIO)
ph_dependency(optional::tbb TBB::tbb)
ph_dependency(optional::openvdb OpenVDB::openvdb)
ph_dependency(optional::nanovdb OpenVDB::openvdb)
ph_dependency(optional::openimagedenoise OpenImageDenoise::OpenImageDenoise)
foreach(name embree openpgl opensubdiv osl pugixml python sdl usd)
    ph_dependency(optional::${name})
endforeach()
ph_dependency(epoxy)
