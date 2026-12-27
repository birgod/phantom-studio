#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuPipeline;
class PhGpuShader;
class PhTextureResource;
struct PhGpuGraphicsPipelineDesc;
struct PhMeshPlacements;

// Has a pipeline, whose vertices are PhMesh3d's so far, take the second texture
// coordinates as attribute 4: from a buffer of their own at binding 1, or the
// first ones for a mesh that has none.
PH_API void phTakeSecondTexCoords(PhGpuGraphicsPipelineDesc &pipeline,
                                  bool hasThem);

// How a material moves the vertices of the mesh it is on (a shader graph's
// offset), for whoever draws the shape of that mesh with a fragment shader of
// their own: a light's depth, a projector. That one gets surface_vertex.hlsli's
// outputs.
//
// With no parameters it moves nothing: surface.vert.hlsl, for those outputs
// alone (kStill).
struct PH_API PhVertexOffset {
  static constexpr const char *kStill = "exe://shader/surface";
  // With the model matrix among the outputs
  // (PhShaderGraphProgram::tellsObject).
  static constexpr const char *kStillObject = "exe://shader/surface_object";
  // Those two with the second texture coordinates, too (`secondTexCoords`).
  static constexpr const char *kStillSecond = "exe://shader/surface_uv2";
  static constexpr const char *kStillObjectSecond =
      "exe://shader/surface_object_uv2";

  // PhShaderGraphOffset::shader.
  std::string shader;
  // It takes the mesh's second texture coordinates (phTakeSecondTexCoords).
  bool secondTexCoords = false;
  // The vertex shader's block at slot 1.
  std::vector<uint8_t> parameters;
  // What it reads, in order; white where there is none.
  std::vector<std::shared_ptr<PhTextureResource>> textures;
  // The furthest a vertex goes, in metres.
  float reach = 0.0f;

  // Of a pipeline's shader, the vertex half.
  bool load(PhGpuShader &shader, bool placed) const;
  // With a pipeline made with it bound: all its vertex half reads, for one mesh
  // or for all the copies there are.
  void bind(PhGpuCommandBuffer &commands, const PhMatrix4f &viewProjection,
            const PhMatrix4f &model) const;
  void bind(PhGpuCommandBuffer &commands, const PhMatrix4f &viewProjection,
            const PhMeshPlacements &placements) const;
  // Into a signature of what is drawn: what changes where vertices go.
  void combine(uint64_t &signature) const;

  // The pipeline `name` with this vertex shader, kept until the shader is
  // dropped or the device goes; `make` gives one that is not there yet, null
  // when it cannot. Under the GPU lock.
  struct Made {
    std::unique_ptr<PhGpuShader> shader;
    std::unique_ptr<PhGpuPipeline> pipeline;
  };
  PhGpuPipeline *pipeline(const std::string &name,
                          const std::function<Made()> &make) const {
    return pipelineOf(shader, name, make);
  }
  // The same for any shader of a graph.
  static PhGpuPipeline *pipelineOf(const std::string &shader,
                                   const std::string &name,
                                   const std::function<Made()> &make);
  // Lets go of every pipeline made with a shader that is replaced.
  static void drop(const std::string &shader);

  // What is bound for a texture: white until it is there; null with no GPU.
  static std::shared_ptr<PhTextureResource>
  bound(const std::shared_ptr<PhTextureResource> &texture);
  // What a shader reads, into a signature.
  static void
  combine(uint64_t &signature, const std::string &shader,
          const std::vector<uint8_t> &parameters,
          const std::vector<std::shared_ptr<PhTextureResource>> &textures);
};
