#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhCopyEffector.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhMeshCopySettings.hpp"
#include "render/PhMeshPlacements.hpp"
#include "render/PhMeshVertices.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// Copies of a mesh on the GPU: how each stands in its place comes from the CPU
// (PhMeshCopySettings::place), and a compute shader takes them all into the
// world -- where the places are on a mesh or a cloud, to where those are now,
// bent as they are drawn -- and has the effectors about them work on them
// there.
class PH_API PhMeshCopies {
public:
  // What they stand on. Whoever fills it holds what it names until place() is
  // over.
  struct Source {
    enum class Kind { None, Mesh, Points, Particles };
    Kind kind = Kind::None;
    PhGpuBuffer *vertices = nullptr; // a mesh's, which lie so:
    PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;
    PhGpuBuffer *triangles = nullptr; // PhMeshSurfaceTable
    PhGpuBuffer *points = nullptr;
    // In full they are turned and sized as well, and some are not shown.
    PhPointLayout layout = PhPointLayout::Packed;
    uint32_t count = 0; // of triangles, or of points
    // Of a system's particles (PhParticleSystem::placements), oldest first, and
    // in the world already: `count` is how many it has room for, and each keeps
    // the copy its slot has for as long as it lives.
    PhGpuBuffer *particles = nullptr;
    uint32_t oldest = 0; // its slot
    uint32_t alive = 0;
    // Another number whenever what the buffers hold is another.
    uint64_t version = 0;
    // From it to the world.
    PhMatrix4f matrix = PhMatrix4f::Identity();
    bool colored = false; // they take the colour of where they stand
    bool upright = true;  // +Y along the surface's normal
    uint32_t stride = 1;  // every how manyth point or slot has one
    uint32_t seed = 0;    // of where on the surface

    bool isReady() const;
  };

  // Something that works on those near it.
  struct Effector {
    PhCopyEffector effector;
    // Half the way through a box, a sphere's radius, along its own x, y and z.
    PhVector3f halfSize{1.0f, 1.0f, 1.0f};
    // From its own frame, in metres and without a scale, to the world.
    PhMatrix4f matrix = PhMatrix4f::Identity();
    // Seconds its noise or its waves have gone on for; of a spring, the moment
    // it is.
    double time = 0.0;
    // Sound: how loud each band is, -1 to 1, the lowest first.
    std::shared_ptr<const std::vector<float>> levels;
    // Picture: what it looks at, held by whoever fills this until place() is
    // over. Another version whenever the same texture shows something else.
    PhGpuTexture *texture = nullptr;
    PhGpuSampler *sampler = nullptr;
    bool premultiplied = false;
    uint64_t version = 0;
  };
  // Of those that look at a picture only the first so many do anything.
  static constexpr size_t MaxPictures = 4;
  // Of the springs too: each remembers every copy, 96 bytes.
  static constexpr size_t MaxSprings = 4;
  static constexpr size_t MaxEffectors = 32;

  PhMeshCopies();
  ~PhMeshCopies();

  PhMeshCopies(const PhMeshCopies &) = delete;
  PhMeshCopies &operator=(const PhMeshCopies &) = delete;

  // `numbers`: which each is of all there are, in rising order, where these are
  // not all of them; its place on a source and what effectors draw for it go by
  // that. Empty: the first is 0.
  void setCopies(std::vector<PhMeshCopy> copies,
                 std::vector<uint32_t> numbers = {});
  const std::vector<PhMeshCopy> &copies() const;
  const std::vector<uint32_t> &numbers() const;
  // Which of all there are the `i`th of those placed is.
  uint32_t numberOf(size_t i) const;

  // Works out the first `count` of them, turned and sized by `node`, and
  // without a source placed by it too; outside any render pass, and nothing
  // when they are where they were. The first MaxEffectors work on them, one
  // after the other. `own` takes the mesh into the copy it is a part of; the
  // effectors see the copy. False when the GPU would not.
  bool place(const PhMatrix4f &node, uint32_t count) {
    return place(node, count, Source());
  }
  bool place(const PhMatrix4f &node, uint32_t count, const Source &source,
             std::span<const Effector> effectors = {},
             const PhMatrix4f &own = PhMatrix4f::Identity());

  // Whether springs still have some way to go though nothing else changes: then
  // they are to be placed again as time goes on.
  bool isSettling() const;

  // Puts them in order from the back for a view, for those one sees through;
  // the draws keep to it until they are placed or sorted anew.
  bool sort(PhGpuCommandBuffer &commands, const PhMatrix4f &viewProjection,
            const PhVector3f &cameraPosition);

  // What to draw: none before place().
  PhMeshPlacements placements() const;
  // Different whenever they are somewhere else, or others.
  uint64_t version() const;

  // Those of the last place(). ⚠️ Waits for the GPU: for tests and diagnosis.
  std::vector<PhMeshCopy> read() const;

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
