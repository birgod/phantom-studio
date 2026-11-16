cmake_minimum_required(VERSION 3.16)

project(PhantomPCL)

ph_plugin_begin(PCL)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(PCL CONFIG REQUIRED COMPONENTS common io octree filters search
    segmentation tracking)

ph_add_plugin(PCL)
# PCL's package hands its users -mcrc32, which the shared precompiled header
# (PhPrecompiledHeaders) was not built with.
set_target_properties(PhantomPCL PROPERTIES PH_NO_SHARED_PCH ON)

# PCL's package exports a different target name depending on how it was built,
# and older ones export none at all.
if(TARGET pcl::pcl)
    target_link_libraries(PhantomPCL PRIVATE pcl::pcl)
elseif(TARGET PCL::PCL)
    target_link_libraries(PhantomPCL PRIVATE PCL::PCL)
else()
    target_include_directories(PhantomPCL PRIVATE ${PCL_INCLUDE_DIRS})
    target_link_libraries(PhantomPCL PRIVATE ${PCL_LIBRARIES})
    target_compile_definitions(PhantomPCL PRIVATE ${PCL_DEFINITIONS})
endif()
