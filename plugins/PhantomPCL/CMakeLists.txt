cmake_minimum_required(VERSION 3.16)

project(PhantomPCL)

ph_plugin_begin(PCL)

if(PH_USE_CONAN)
    ph_conan_install(
        CONFIGS
            "tools.cmake.cmaketoolchain:extra_variables={\"WITH_RSSDK\":\"OFF\",\"WITH_RSSDK2\":\"OFF\"}"
    )
endif()

find_package(PCL CONFIG REQUIRED COMPONENTS common io)

ph_add_plugin(PCL)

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

# PCL hands its consumers /arch:AVX2, under which Eigen aligns a Matrix4f to
# 32 bytes; the engine is built without it and aligns to 16. The engine's
# types (PhPointCloud holds a PhMatrix4f) must have one layout on both sides,
# so this module keeps the engine's. PCL's own types used here hold nothing
# wider than 16 bytes, so they are laid out the same either way.
target_compile_definitions(PhantomPCL PRIVATE EIGEN_MAX_STATIC_ALIGN_BYTES=16)
