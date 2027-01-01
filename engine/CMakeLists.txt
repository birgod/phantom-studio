if(PH_USE_CONAN)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
        ph_conan_install(
            CONFIGS
                tools.system.package_manager:mode=install
                tools.system.package_manager:sudo=True
        )
    else()
        ph_conan_install()
    endif()
endif()

# Find required packages
find_package(Eigen3 REQUIRED CONFIG)
find_package(libjpeg-turbo REQUIRED CONFIG)
find_package(PNG REQUIRED CONFIG)
find_package(WebP REQUIRED CONFIG)
find_package(Imath REQUIRED CONFIG)
find_package(OpenEXR REQUIRED CONFIG)
find_package(libyuv REQUIRED CONFIG)
find_package(SDL3 REQUIRED CONFIG)
find_package(TinyGLTF REQUIRED CONFIG)
find_package(tomlplusplus REQUIRED CONFIG)
find_package(nlohmann_json REQUIRED CONFIG)
find_package(yaml-cpp REQUIRED CONFIG)
# Global: the plugins that read XML themselves (URDF, MJCF) link this target;
# their conanfiles do not carry pugixml.
find_package(pugixml REQUIRED CONFIG GLOBAL)
find_package(freetype REQUIRED CONFIG)
find_package(harfbuzz REQUIRED CONFIG)
find_package(sheenbidi REQUIRED CONFIG)
find_package(libunibreak REQUIRED CONFIG)
find_package(budoux REQUIRED CONFIG)
# Linux uses the system's fontconfig: Qt loads it into the same process, and it
# reads the system's fonts.conf and cache, which a copy of another version
# misreads. Through pkg-config: find_package would also take a Conan-generated
# config a dependency brought.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PH_FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
    add_library(Fontconfig::Fontconfig ALIAS PkgConfig::PH_FONTCONFIG)
    # A screen to capture is asked for over D-Bus, and comes through PipeWire,
    # whose library is opened when it is needed (PhPipeWire).
    pkg_check_modules(PH_DBUS REQUIRED IMPORTED_TARGET dbus-1)
    find_package(pipewire-headers REQUIRED CONFIG)
else()
    find_package(Fontconfig REQUIRED CONFIG)
endif()
find_package(spdlog REQUIRED CONFIG)
find_package(MbedTLS REQUIRED CONFIG)
find_package(httplib REQUIRED CONFIG)
find_package(miniaudio REQUIRED CONFIG)
find_package(ufbx REQUIRED CONFIG)
find_package(libtess2 REQUIRED CONFIG)
find_package(thorvg REQUIRED CONFIG)
find_package(meshoptimizer REQUIRED CONFIG)
find_package(manifold REQUIRED CONFIG)
find_package(mcap REQUIRED CONFIG)
find_package(zstd REQUIRED CONFIG)
find_package(lz4 REQUIRED CONFIG)
find_package(highway REQUIRED CONFIG)
find_package(miniz REQUIRED CONFIG)
find_package(bc7enc_rdo REQUIRED CONFIG)
find_package(convection-kernels REQUIRED CONFIG)
find_package(bcdec REQUIRED CONFIG)

# The shader compiler (shadercross::shadercross), a Conan tool: HLSL to SPIR-V,
# DXIL or MSL with SDL GPU's bindings, on every platform alike.
find_package(shadercross REQUIRED CONFIG)

# Sources compiled more than once, each time with different defines. One source
# per material family beats one file per variant: the lighting loop and the
# surface inputs are written once, and a new variant is a line here rather than
# another copy that drifts.
ph_compile_shaders(PhEngineShaders
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/shader
    OUTPUT_DIR ${PH_SHADER_DIR}
    VARIANTS
        "surface.vert|surface.vert.hlsl|"
        "surface_instanced.vert|surface.vert.hlsl|PH_INSTANCED"
        "surface_placed.vert|surface.vert.hlsl|PH_PLACED"
        "surface_object.vert|surface.vert.hlsl|PH_SURFACE_OBJECT"
        "surface_object_instanced.vert|surface.vert.hlsl|PH_SURFACE_OBJECT PH_INSTANCED"
        "surface_object_placed.vert|surface.vert.hlsl|PH_SURFACE_OBJECT PH_PLACED"
        "surface_object_uv2.vert|surface.vert.hlsl|PH_SURFACE_OBJECT PH_SURFACE_UV2"
        "surface_object_uv2_instanced.vert|surface.vert.hlsl|PH_SURFACE_OBJECT PH_SURFACE_UV2 PH_INSTANCED"
        "surface_object_uv2_placed.vert|surface.vert.hlsl|PH_SURFACE_OBJECT PH_SURFACE_UV2 PH_PLACED"
        "surface_uv2.vert|surface.vert.hlsl|PH_SURFACE_UV2"
        "surface_uv2_instanced.vert|surface.vert.hlsl|PH_SURFACE_UV2 PH_INSTANCED"
        "surface_uv2_placed.vert|surface.vert.hlsl|PH_SURFACE_UV2 PH_PLACED"
        "surface_pbr_uv2.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_UV2"
        "surface_lit_uv2.frag|surface.frag.hlsl|PH_SURFACE_LIT PH_SURFACE_UV2"
        "movie_add.frag|movie_samples.frag.hlsl|PH_ADD"
        "movie_mean.frag|movie_samples.frag.hlsl|"
        "surface_pbr.frag|surface.frag.hlsl|PH_SURFACE_PBR"
        "surface_pbr_plain.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_PLAIN"
        "surface_pbr_plain_uv2.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_PLAIN PH_SURFACE_UV2"
        "surface_pbr_subsurface.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_SUBSURFACE"
        "surface_pbr_subsurface_uv2.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_SUBSURFACE PH_SURFACE_UV2"
        "surface_pbr_transmission.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_TRANSMISSION"
        "surface_pbr_transmission_uv2.frag|surface.frag.hlsl|PH_SURFACE_PBR PH_SURFACE_TRANSMISSION PH_SURFACE_UV2"
        "surface_lit.frag|surface.frag.hlsl|PH_SURFACE_LIT"
        "surface_unlit.frag|surface.frag.hlsl|PH_SURFACE_UNLIT"
        "surface_solid.frag|surface_solid.frag.hlsl|"
        "projector.frag|projector.frag.hlsl|"
        "projector_moved.frag|projector.frag.hlsl|PH_ON_MOVED"
        "projector_depth.vert|projector_depth.vert.hlsl|"
        "mesh_motion.vert|mesh_motion.vert.hlsl|"
        "mesh_motion_placed.vert|mesh_motion.vert.hlsl|PH_PLACED"
        "mesh_motion_bent.vert|mesh_motion.vert.hlsl|PH_BENT"
        "mesh_motion.frag|mesh_motion.frag.hlsl|"
        "projector_depth.frag|projector_depth.frag.hlsl|"
        "copy_poses.comp|copy_poses.comp.hlsl|"
        "fur_swing.comp|fur.comp.hlsl|PH_FUR_SWING"
        "fur_place.comp|fur.comp.hlsl|PH_FUR_PLACE"
        "fur_light_clear.comp|fur_light.comp.hlsl|PH_FUR_LIGHT_CLEAR"
        "fur_light_fill.comp|fur_light.comp.hlsl|PH_FUR_LIGHT_FILL"
        "fur_light_sum.comp|fur_light.comp.hlsl|PH_FUR_LIGHT_SUM"
        "fur_light_show.comp|fur_light.comp.hlsl|PH_FUR_LIGHT_SHOW"
        "fur.vert|fur.vert.hlsl|"
        "fur_depth.vert|fur.vert.hlsl|PH_FUR_DEPTH"
        "fur_motion.vert|fur.vert.hlsl|PH_FUR_MOTION"
        "fur.frag|fur.frag.hlsl|"
        "depth_put.frag|depth_put.frag.hlsl|"
        "depth_wipe.frag|depth_put.frag.hlsl|PH_WIPE"
        "depth_stretch.frag|depth_put.frag.hlsl|PH_STRETCH"
        "point_cloud.frag|point_cloud.frag.hlsl|"
        "point_cloud_depth.frag|point_cloud.frag.hlsl|PH_DEPTH"
        "gaussian_splat.vert|gaussian_splat.vert.hlsl|"
        "gaussian_splat_mark.vert|gaussian_splat.vert.hlsl|PH_MARK"
        "gaussian_splat.frag|gaussian_splat.frag.hlsl|"
        "gaussian_splat_mark.frag|gaussian_splat.frag.hlsl|PH_MARK"
        "point_link.vert|point_link.vert.hlsl|"
        "point_link_mark.vert|point_link.vert.hlsl|PH_MARK"
        "particle_mark.frag|particle.frag.hlsl|PH_MARK"
        "particle_soft_mark.frag|particle.frag.hlsl|PH_MARK PH_PARTICLE_SOFT"
        "particle_textured_mark.frag|particle.frag.hlsl|PH_MARK PH_PARTICLE_TEXTURED"
        "particle_textured_soft_mark.frag|particle.frag.hlsl|PH_MARK PH_PARTICLE_TEXTURED PH_PARTICLE_SOFT"
        "particle.vert|particle.vert.hlsl|"
        "particle_mark.vert|particle.vert.hlsl|PH_MARK"
        "particle_trail_mark.vert|particle_band.vert.hlsl|PH_MARK PH_BAND_TRAIL"
        "particle_ribbon_mark.vert|particle_band.vert.hlsl|PH_MARK"
        "volume_mark.frag|volume.frag.hlsl|PH_MARK"
        "surface_mark.frag|surface_mark.frag.hlsl|"
        "surface_mark_uv2.frag|surface_mark.frag.hlsl|PH_SURFACE_UV2"
        "projector_depth_cutout.vert|projector_depth.vert.hlsl|PH_CUTOUT"
        "projector_depth_instanced.vert|projector_depth.vert.hlsl|PH_INSTANCED"
        "projector_depth_cutout_instanced.vert|projector_depth.vert.hlsl|PH_CUTOUT PH_INSTANCED"
        "projector_depth_placed.vert|projector_depth.vert.hlsl|PH_PLACED"
        "projector_depth_cutout_placed.vert|projector_depth.vert.hlsl|PH_CUTOUT PH_PLACED"
        "projector_depth_cutout.frag|projector_depth.frag.hlsl|PH_CUTOUT"
        "sprite.frag|sprite.frag.hlsl|"
        "sprite_grade.frag|sprite.frag.hlsl|PH_SPRITE_GRADE"
        "sprite_grade_lut.frag|sprite.frag.hlsl|PH_SPRITE_GRADE PH_SPRITE_LUT"
        "sprite_view.frag|sprite.frag.hlsl|PH_SPRITE_VIEW"
        "tonemap.frag|tonemap.frag.hlsl|"
        "tonemap_edl.frag|tonemap.frag.hlsl|PH_TONEMAP_EDL"
        "tonemap_effects.frag|tonemap.frag.hlsl|PH_TONEMAP_EDL PH_TONEMAP_EFFECTS"
        "fog_shafts.frag|fog_shafts.frag.hlsl|"
        "fog_shafts_march.frag|fog_shafts.frag.hlsl|PH_SHAFTS_MARCH"
        "fog_shafts_smooth.frag|fog_shafts.frag.hlsl|PH_SHAFTS_SMOOTH"
        "ao_half.frag|ambient_occlusion.frag.hlsl|PH_AO_HALF"
        "ao_trace.frag|ambient_occlusion.frag.hlsl|PH_AO_TRACE"
        "ao_smooth.frag|ambient_occlusion.frag.hlsl|PH_AO_SMOOTH"
        "area_picture_take.frag|area_picture.frag.hlsl|PH_AREA_PICTURE_TAKE"
        "area_picture_smooth.frag|area_picture.frag.hlsl|PH_AREA_PICTURE_SMOOTH"
        "bloom_bright.frag|bloom.frag.hlsl|PH_BLOOM_BRIGHT"
        "bloom_down.frag|bloom.frag.hlsl|PH_BLOOM_DOWN"
        "bloom_up.frag|bloom.frag.hlsl|PH_BLOOM_UP"
        "bloom_wide.frag|bloom.frag.hlsl|PH_BLOOM_WIDE"
        "bloom_flare.frag|bloom_lens.frag.hlsl|PH_BLOOM_FLARE"
        "bloom_ray.frag|bloom_lens.frag.hlsl|PH_BLOOM_RAY"
        "bloom_whole.frag|bloom_lens.frag.hlsl|PH_BLOOM_WHOLE"
        "dof_split.frag|depth_of_field.frag.hlsl|PH_DOF_SPLIT"
        "dof_tiles.frag|depth_of_field.frag.hlsl|PH_DOF_TILES"
        "dof_reach.frag|depth_of_field.frag.hlsl|PH_DOF_REACH"
        "dof_gather.frag|depth_of_field.frag.hlsl|PH_DOF_GATHER"
        "dof_smooth.frag|depth_of_field.frag.hlsl|PH_DOF_SMOOTH"
        "dof_mix.frag|depth_of_field.frag.hlsl|PH_DOF_MIX"
        "temporal.frag|temporal.frag.hlsl|"
        "ssr_trace.frag|reflections.frag.hlsl|PH_SSR_TRACE"
        "ssr_smooth.frag|reflections.frag.hlsl|PH_SSR_SMOOTH"
        "ssr_keep.frag|reflections.frag.hlsl|PH_SSR_KEEP"
        "bounce_half.frag|bounced_light.frag.hlsl|PH_BOUNCE_HALF"
        "bounce_trace.frag|bounced_light.frag.hlsl|PH_BOUNCE_TRACE"
        "bounce_blend.frag|bounced_light.frag.hlsl|PH_BOUNCE_BLEND"
        "bounce_smooth.frag|bounced_light.frag.hlsl|PH_BOUNCE_SMOOTH"
        "bounce_whole.frag|bounced_light.frag.hlsl|PH_BOUNCE_WHOLE"
        "motion_speed.frag|motion_blur.frag.hlsl|PH_MOTION_SPEED"
        "motion_tiles.frag|motion_blur.frag.hlsl|PH_MOTION_TILES"
        "motion_reach.frag|motion_blur.frag.hlsl|PH_MOTION_REACH"
        "motion_gather.frag|motion_blur.frag.hlsl|PH_MOTION_GATHER"
        "particles.comp|particles.comp.hlsl|"
        "particles_mesh.comp|particles.comp.hlsl|PH_PARTICLES_FROM_MESH"
        "particles_points.comp|particles.comp.hlsl|PH_PARTICLES_FROM_POINTS"
        "particles_texture.comp|particles.comp.hlsl|PH_PARTICLES_FROM_TEXTURE"
        "mesh_copies.comp|mesh_copies.comp.hlsl|"
        "mesh_copies_mesh.comp|mesh_copies.comp.hlsl|PH_COPIES_ON_MESH"
        "mesh_copies_points.comp|mesh_copies.comp.hlsl|PH_COPIES_ON_POINTS"
        "mesh_copies_particles.comp|mesh_copies.comp.hlsl|PH_COPIES_ON_PARTICLES"
        "mesh_copies_again.comp|mesh_copies.comp.hlsl|PH_COPIES_AGAIN"
        "points_cloud.comp|points.comp.hlsl|PH_POINTS_FROM_CLOUD"
        "points_depth.comp|points.comp.hlsl|PH_POINTS_FROM_DEPTH"
        "points_surface.comp|points.comp.hlsl|PH_POINTS_FROM_MESH PH_POINTS_ON_SURFACE"
        "points_vertices.comp|points.comp.hlsl|PH_POINTS_FROM_MESH"
        "points_transform.comp|points.comp.hlsl|PH_POINTS_TRANSFORM"
        "points_noise.comp|points.comp.hlsl|PH_POINTS_NOISE"
        "points_filter.comp|points.comp.hlsl|PH_POINTS_FILTER"
        "points_color.comp|points.comp.hlsl|PH_POINTS_COLOR"
        "point_grid.comp|point_grid.comp.hlsl|"
        "point_grid_gather.comp|point_grid.comp.hlsl|PH_GRID_GATHER"
        "point_grid_particles.comp|point_grid.comp.hlsl|PH_GRID_OF_PARTICLES"
        "particle_events.comp|particle_events.comp.hlsl|"
        "particle_events_clear.comp|particle_events.comp.hlsl|PH_EVENTS_CLEAR"
        "particle_events_count.comp|particle_events.comp.hlsl|PH_EVENTS_COUNT"
        "particle_events_tally.comp|particle_events.comp.hlsl|PH_EVENTS_TALLY"
        "particle_events_bear.comp|particle_events.comp.hlsl|PH_EVENTS_BEAR"
        "tally.comp|tally.comp.hlsl|"
        "tally_count.comp|tally.comp.hlsl|PH_TALLY_COUNT"
        "tally_sum.comp|tally.comp.hlsl|PH_TALLY_SUM"
        "tally_bits.comp|tally.comp.hlsl|PH_TALLY_BITS"
        "tally_bits_count.comp|tally.comp.hlsl|PH_TALLY_BITS PH_TALLY_COUNT"
        "liquid_surface_clear.comp|liquid_surface.comp.hlsl|PH_SURFACE_CLEAR"
        "liquid_surface_mark.comp|liquid_surface.comp.hlsl|PH_SURFACE_MARK"
        "liquid_surface_level.comp|liquid_surface.comp.hlsl|PH_SURFACE_LEVEL"
        "liquid_surface_smooth.comp|liquid_surface.comp.hlsl|PH_SURFACE_SMOOTH"
        "liquid_surface_count.comp|liquid_surface.comp.hlsl|PH_SURFACE_COUNT"
        "liquid_surface_vertices.comp|liquid_surface.comp.hlsl|PH_SURFACE_VERTICES"
        "liquid_surface_faces.comp|liquid_surface.comp.hlsl|PH_SURFACE_FACES"
        "particle_liquid.comp|particle_liquid.comp.hlsl|"
        "particle_liquid_find.comp|particle_liquid.comp.hlsl|PH_LIQUID_FIND"
        "particle_liquid_push.comp|particle_liquid.comp.hlsl|PH_LIQUID_PUSH"
        "particle_liquid_end.comp|particle_liquid.comp.hlsl|PH_LIQUID_END"
        "particle_liquid_stir.comp|particle_liquid.comp.hlsl|PH_LIQUID_STIR"
        "particle_float.comp|particle_float.comp.hlsl|"
        "particle_matter_claim.comp|particle_matter.comp.hlsl|PH_MATTER_CLAIM"
        "particle_matter_give.comp|particle_matter.comp.hlsl|PH_MATTER_GIVE"
        "particle_matter_grid.comp|particle_matter.comp.hlsl|PH_MATTER_GRID"
        "particle_matter_take.comp|particle_matter.comp.hlsl|PH_MATTER_TAKE"
        "particle_matter_clear.comp|particle_matter.comp.hlsl|PH_MATTER_CLEAR"
        "particle_matter_wipe.comp|particle_matter.comp.hlsl|PH_MATTER_WIPE"
        "point_grid_particles_gather.comp|point_grid.comp.hlsl|PH_GRID_OF_PARTICLES PH_GRID_GATHER"
        "point_survey.comp|point_survey.comp.hlsl|"
        "point_survey_parts.comp|point_survey.comp.hlsl|PH_SURVEY_PARTS"
        "point_cloud.vert|point_cloud.vert.hlsl|"
        "point_cloud_full.vert|point_cloud.vert.hlsl|PH_POINTS_IN_FULL"
        "volume.vert|volume.vert.hlsl|"
        "volume.frag|volume.frag.hlsl|"
        "particle.frag|particle.frag.hlsl|"
        "particle_textured.frag|particle.frag.hlsl|PH_PARTICLE_TEXTURED"
        "particle_soft.frag|particle.frag.hlsl|PH_PARTICLE_SOFT"
        "particle_textured_soft.frag|particle.frag.hlsl|PH_PARTICLE_TEXTURED PH_PARTICLE_SOFT"
        "particle_trail.vert|particle_band.vert.hlsl|PH_BAND_TRAIL"
        "particle_ribbon.vert|particle_band.vert.hlsl|"
        "particle_lit.vert|particle.vert.hlsl|PH_PARTICLE_LIT"
        "particle_trail_lit.vert|particle_band.vert.hlsl|PH_PARTICLE_LIT PH_BAND_TRAIL"
        "particle_ribbon_lit.vert|particle_band.vert.hlsl|PH_PARTICLE_LIT"
        "particle_lit.frag|particle.frag.hlsl|PH_PARTICLE_LIT"
        "particle_textured_lit.frag|particle.frag.hlsl|PH_PARTICLE_LIT PH_PARTICLE_TEXTURED"
        "particle_soft_lit.frag|particle.frag.hlsl|PH_PARTICLE_LIT PH_PARTICLE_SOFT"
        "particle_textured_soft_lit.frag|particle.frag.hlsl|PH_PARTICLE_LIT PH_PARTICLE_TEXTURED PH_PARTICLE_SOFT"
        "particle_shadow.vert|particle.vert.hlsl|PH_PARTICLE_SHADOW"
        "particle_trail_shadow.vert|particle_band.vert.hlsl|PH_PARTICLE_SHADOW PH_BAND_TRAIL"
        "particle_ribbon_shadow.vert|particle_band.vert.hlsl|PH_PARTICLE_SHADOW"
        "particle_shadow.frag|particle.frag.hlsl|PH_PARTICLE_SHADOW"
        "particle_textured_shadow.frag|particle.frag.hlsl|PH_PARTICLE_SHADOW PH_PARTICLE_TEXTURED"
        "particle_ends.frag|particle.frag.hlsl|PH_PARTICLE_SHADOW PH_SHADOW_ENDS"
        "particle_textured_ends.frag|particle.frag.hlsl|PH_PARTICLE_SHADOW PH_SHADOW_ENDS PH_PARTICLE_TEXTURED"
        "particle_shadow_put.frag|particle_shadow_put.frag.hlsl|"
        "particle_shadow_put_ends.frag|particle_shadow_put.frag.hlsl|PH_ENDS"
        "picture_mix.frag|picture_mix.frag.hlsl|"
        "picture_blend.frag|picture_mix.frag.hlsl|PH_PICTURE_BLEND"
        "sort_blocks.comp|sort.comp.hlsl|PH_SORT_BLOCKS"
        "sort_fold.comp|sort.comp.hlsl|PH_SORT_FOLD"
        "sort_halve.comp|sort.comp.hlsl|PH_SORT_HALVE"
        "sort_finish.comp|sort.comp.hlsl|PH_SORT_FINISH"
        "shape2d_gradient.frag|shape2d_gradient.frag.hlsl|"
        "shape2d_sdf_gradient.frag|shape2d_gradient.frag.hlsl|PH_SHAPE_FADE"
        "shape2d_mixed_gradient.frag|shape2d_gradient.frag.hlsl|PH_SHAPE_MIX"
        "vector_layer.frag|vector_layer.frag.hlsl|"
        "vector_blend.frag|vector_layer.frag.hlsl|PH_VECTOR_BLEND"
        "air_field.comp|air_field.comp.hlsl|"
        "volume_gaps.comp|volume_gaps.comp.hlsl|"
        "volume_gaps_record.comp|volume_gaps.comp.hlsl|PH_GAPS_OF_RECORD"
        "volume_light.comp|volume_light.comp.hlsl|"
        "smoke_shadow.frag|smoke_shadow.frag.hlsl|"
        "volume_clear.comp|volume_solver.comp.hlsl|PH_VOLUME_CLEAR"
        "volume_solid.comp|volume_solver.comp.hlsl|PH_VOLUME_SOLID"
        "volume_spin.comp|volume_solver.comp.hlsl|PH_VOLUME_SPIN"
        "volume_flow.comp|volume_solver.comp.hlsl|PH_VOLUME_FLOW"
        "volume_gain.comp|volume_solver.comp.hlsl|PH_VOLUME_GAIN"
        "volume_pressure.comp|volume_solver.comp.hlsl|PH_VOLUME_PRESSURE"
        "volume_project.comp|volume_solver.comp.hlsl|PH_VOLUME_PROJECT"
        "volume_smoke.comp|volume_solver.comp.hlsl|PH_VOLUME_SMOKE"
        "volume_flow_ahead.comp|volume_solver.comp.hlsl|PH_VOLUME_FLOW_AHEAD"
        "volume_smoke_ahead.comp|volume_solver.comp.hlsl|PH_VOLUME_SMOKE_AHEAD"
        "volume_flow_in.comp|volume_solver.comp.hlsl|PH_VOLUME_FLOW_IN"
        "volume_smoke_in.comp|volume_solver.comp.hlsl|PH_VOLUME_SMOKE_IN"
        "volume_blocks_wipe.comp|volume_blocks.comp.hlsl|PH_BLOCKS_WIPE"
        "volume_blocks_wipe_marks.comp|volume_blocks.comp.hlsl|PH_BLOCKS_WIPE_MARKS"
        "volume_blocks_reach.comp|volume_blocks.comp.hlsl|PH_BLOCKS_REACH"
        "volume_blocks_contents.comp|volume_blocks.comp.hlsl|PH_BLOCKS_CONTENTS"
        "volume_blocks_air.comp|volume_blocks.comp.hlsl|PH_BLOCKS_AIR"
        "volume_blocks_smoke.comp|volume_blocks.comp.hlsl|PH_BLOCKS_SMOKE"
        "volume_blocks_finish.comp|volume_blocks.comp.hlsl|PH_BLOCKS_FINISH"
        "volume_scatter_clear.comp|volume_scatter.comp.hlsl|PH_SCATTER_CLEAR"
        "volume_scatter_points.comp|volume_scatter.comp.hlsl|"
        "volume_scatter_surface.comp|volume_scatter.comp.hlsl|PH_SCATTER_SURFACE"
        "volume_unpack.comp|volume_unpack.comp.hlsl|"
        "water.frag|water.frag.hlsl|"
        "water_mesh.comp|water_mesh.comp.hlsl|"
        "water_churn.comp|water_churn.comp.hlsl|"
        "water_float.comp|particle_float.comp.hlsl|PH_FLOAT_ON_SURFACE"
        "water_ripples_clear.comp|water_ripples.comp.hlsl|PH_RIPPLES_CLEAR"
        "water_ripples_points.comp|water_ripples.comp.hlsl|PH_RIPPLES_POINTS"
        "water_ripples_press.comp|water_ripples.comp.hlsl|PH_RIPPLES_PRESS"
        "water_ripples_blur.comp|water_ripples.comp.hlsl|PH_RIPPLES_BLUR"
        "water_ripples_step.comp|water_ripples.comp.hlsl|PH_RIPPLES_STEP"
        "water_ripples_show.comp|water_ripples.comp.hlsl|PH_RIPPLES_SHOW"
        "water_waves_go.comp|water_waves.comp.hlsl|PH_WAVES_GO"
        "water_waves_sum.comp|water_waves.comp.hlsl|PH_WAVES_SUM"
        "water_waves_show.comp|water_waves.comp.hlsl|PH_WAVES_SHOW"
        "ycocg_resolve.frag|ycocg_resolve.frag.hlsl|"
        "ycocg_resolve_alpha.frag|ycocg_resolve.frag.hlsl|PH_YCOCG_ALPHA"
)

# Collect all source files recursively
file(GLOB_RECURSE ENGINE_SOURCES
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)

file(GLOB_RECURSE ENGINE_HEADERS
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp
)

# Group files for IDE
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${ENGINE_SOURCES} ${ENGINE_HEADERS})

# Create single DLL
add_library(PhEngine SHARED ${ENGINE_SOURCES} ${ENGINE_HEADERS})
add_dependencies(PhEngine PhEngineShaders)
if(MSVC)
    target_compile_options(PhEngine
        PRIVATE /FS
        PUBLIC /utf-8
    )
endif()

# DLL export/import definitions
target_compile_definitions(PhEngine
    PRIVATE
        PH_ENGINE_BUILD_DLL      # Building the DLL
    INTERFACE
        PH_ENGINE_USE_DLL        # Using the DLL
)

# Build stamp, read back through PhVersion.
#
# A generated header, not compile definitions. A definition belongs to the
# whole target, and every object depends on the target's flags, so a new commit
# (or a version bump) rebuilt all of PhEngine to restamp the one file that
# reads it. file(GENERATE) rewrites only when the content differs, and
# CMAKE_INCLUDE_CURRENT_DIR already has this target's binary dir on the
# include path.
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/PhBuildStamp.hpp"
    CONTENT "#define PH_APP_NAME \"Phantom Studio\"
#define PH_GIT_COMMIT \"${PH_GIT_COMMIT}\"
#define PH_APP_COPYRIGHT \"${PH_APP_COPYRIGHT}\"
#define PH_PLUGIN_INDEX_URL \"${PH_PLUGIN_INDEX_URL}\"
"
)
# The version on its own, on the public include path: every plugin stamps the
# engine it was built against into its ABI descriptor (PhPluginAbi.hpp). Apart
# from the build stamp because that one changes with every commit, and this
# only with a version bump.
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/PhAppVersion.hpp"
    CONTENT "#pragma once
#define PH_APP_VERSION \"${PH_VERSION}\"
"
)

# The static libraries linked in here export nothing: the engine's API is its
# own code. ELF symbol lookup is global, so an exported copy would win for every
# library loaded afterwards -- a plugin's own yaml-cpp or mbedtls, the zstd
# GStreamer loads -- and two versions over one allocation crash. Anything that
# must be one instance across modules is the engine's API or a shared library:
# a test that calls SDL on the engine's windows talks to another SDL. A Windows
# DLL exports only what it marks; macOS (-load_hidden) is not done yet.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhEngine PRIVATE "LINKER:--exclude-libs,ALL")
endif()

# One include root: a header is reached by its path from src/
# (#include "scene/3d/PhNode3d.hpp"), so a line that crosses a layer says so,
# and adding a folder changes no compiler flags -- with every folder on the
# path, a new one rebuilt everything that links the engine.
target_include_directories(PhEngine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>
        $<INSTALL_INTERFACE:include>
)

# libjpeg-turbo target name depends on whether it was built as shared or static
if(TARGET libjpeg-turbo::jpeg)
    set(JPEG_TARGET libjpeg-turbo::jpeg)
else()
    set(JPEG_TARGET libjpeg-turbo::jpeg-static)
endif()

# Link external dependencies
target_link_libraries(PhEngine
    PUBLIC
        Eigen3::Eigen
    PRIVATE
        # What writes the log is PhLog's business: PhLog.hpp formats with
        # std::format and hands sinks its own Record.
        spdlog::spdlog
        # The document formats are PhArchive's to speak: no engine header
        # names one of these, so nothing outside the engine reaches them. A
        # plugin that needs a format's own API (URDF's XML) links it itself.
        nlohmann_json::nlohmann_json
        tomlplusplus::tomlplusplus
        yaml-cpp::yaml-cpp
        pugixml::pugixml
        SDL3::SDL3
        libyuv::libyuv
        ${JPEG_TARGET}
        PNG::PNG
        WebP::webp
        WebP::webpdemux
        # The C library alone: files are read chunk by chunk, by threads of
        # ours, and none of the C++ one's stay behind. Its headers read
        # Imath's configuration without its target saying so.
        OpenEXR::OpenEXRCore
        Imath::ImathConfig
        tinygltf::tinygltf
        ufbx::ufbx
        libtess2::libtess2
        meshoptimizer::meshoptimizer
        manifold::manifold
        mcap::mcap
        zstd::libzstd_static
        LZ4::lz4_static
        highway::hwy
        miniz::miniz
        bc7enc_rdo::bc7enc_rdo
        convection-kernels::convection-kernels
        bcdec::bcdec
        Freetype::Freetype
        harfbuzz::harfbuzz
        sheenbidi::sheenbidi
        # Its headers are only for the file below.
        $<LINK_ONLY:libunibreak::libunibreak>
        budoux::budoux
        Fontconfig::Fontconfig
        # Its headers are only for the two files below.
        $<LINK_ONLY:thorvg::internal>
        avbridge
        httplib::httplib
        miniaudio::miniaudio
        MbedTLS::mbedtls
        MbedTLS::mbedx509
        MbedTLS::tfpsacrypto
        $<$<PLATFORM_ID:Windows>:ws2_32>
        $<$<PLATFORM_ID:Windows>:dxgi>
        $<$<PLATFORM_ID:Windows>:powrprof>
        # PhGlobalInput: the devices' names, the screens' scale
        $<$<PLATFORM_ID:Windows>:hid>
        $<$<PLATFORM_ID:Windows>:shcore>
        # PhScreenCapture: Windows.Graphics.Capture, by way of C++/WinRT
        $<$<PLATFORM_ID:Windows>:d3d11>
        $<$<PLATFORM_ID:Windows>:dwmapi>
        $<$<PLATFORM_ID:Windows>:ole32>
        $<$<PLATFORM_ID:Windows>:oleaut32>
        $<$<PLATFORM_ID:Windows>:runtimeobject>
        $<$<PLATFORM_ID:Linux>:PkgConfig::PH_DBUS>
        $<$<PLATFORM_ID:Linux>:PipeWire::Headers>
        $<$<PLATFORM_ID:Linux>:${CMAKE_DL_LIBS}>
)

# ThorVG reads Lottie files and works out their frames, which PhLottie takes
# from its tree of paints. Only its internal headers show that, and they have
# names like config.h: no other source is to come across them.
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animation/PhLottie.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animation/PhLottieFonts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/animation/PhLottieFontReader.cpp
    PROPERTIES
        INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:thorvg::thorvg,INTERFACE_INCLUDE_DIRECTORIES>;$<TARGET_PROPERTY:thorvg::internal,INTERFACE_INCLUDE_DIRECTORIES>"
        COMPILE_DEFINITIONS "TVG_STATIC;NOMINMAX")
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/src/font/PhTextLayout.cpp
    PROPERTIES
        INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:libunibreak::libunibreak,INTERFACE_INCLUDE_DIRECTORIES>")
# Without type information, as ThorVG is (see its header). The precompiled
# header has it.
if(NOT MSVC)
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/src/animation/PhLottieFontReader.cpp
        PROPERTIES
            COMPILE_OPTIONS "-fno-rtti"
            SKIP_PRECOMPILE_HEADERS ON)
endif()

# The display link a display's refresh is taken from (PhDisplayClock) is
# AppKit's, and a screen is captured by ScreenCaptureKit; both are spoken in
# Objective-C: those files are compiled as Objective-C++, the rest stays C++.
if(APPLE)
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/src/device/screen/PhScreenCaptureMac.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/output/PhDisplayClock.cpp
        PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    # PhCharset: macOS's iconv is a library of its own (glibc's is in libc).
    target_link_libraries(PhEngine PRIVATE
        "-framework AppKit"
        "-framework ColorSync"
        "-framework CoreGraphics"
        "-framework CoreMedia"
        "-framework CoreVideo"
        "-framework Foundation"
        "-framework QuartzCore"
        "-framework ScreenCaptureKit"
        iconv
    )
endif()

# Platform-specific DLL settings
if(WIN32)
    set_target_properties(PhEngine PROPERTIES
        WINDOWS_EXPORT_ALL_SYMBOLS OFF   # Use explicit PH_API only
        PREFIX ""                         # PhEngine.dll not libPhEngine.dll
    )

    # A path in a std::string is UTF-8 everywhere. Windows reads one in the
    # machine's own code page -- std::filesystem, CreateProcessA, fopen -- and
    # throws on a character that page lacks, unless the executable says UTF-8.
    # Every executable that links the engine says so.
    target_sources(PhEngine INTERFACE
        "$<BUILD_INTERFACE:$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:${CMAKE_SOURCE_DIR}/cmake/PhUtf8.manifest>>")

    # Windows specific compile options
    target_compile_definitions(PhEngine PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
elseif(UNIX)
    set_target_properties(PhEngine PROPERTIES
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
    )
    # Functions and variables stay inside the library unless marked PH_API.
    # Types are another matter: a type is not something a library can keep to
    # itself. The editor, a plugin and a test all name the engine's vectors,
    # enums and structs in code of their own, and hand them over in a
    # PhVariant -- and what the engine does with one starts from its typeid.
    #
    # Apple's C++ library takes a hidden type to live in one binary, and tells
    # two such apart by address rather than by name. So hidden along with
    # everything else, the engine's PhVector3f and the editor's were two
    # types: the registry knew nothing of the one that came from outside, and
    # a property holding one could be neither read nor set. libstdc++ and
    # MSVC compare names, which is why only macOS has to be told: types are
    # visible, as on Windows they always are.
    if(APPLE)
        target_compile_options(PhEngine PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-fvisibility-ms-compat>)
    else()
        set_target_properties(PhEngine PROPERTIES CXX_VISIBILITY_PRESET hidden)
    endif()
endif()

# Output directories
set_target_properties(PhEngine PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The engine and the shaders it loads from exe://shader. The shaders are named
# one by one rather than taken as a directory: bin/shader keeps whatever an
# earlier build compiled, and only this build's set should ship.
ph_install_target(PhEngine)
get_target_property(SHADER_BINARIES PhEngineShaders PH_SHADER_BINARIES)
install(FILES ${SHADER_BINARIES}
    DESTINATION "${PH_INSTALL_DIR}/shader"
    COMPONENT ${PH_INSTALL_COMPONENT}
)

# Export compile commands for IDE support
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PH_ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
