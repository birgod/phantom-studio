#pragma once

#include "core/PhColor.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhFurRoots.hpp"
#include "render/PhMark.hpp"
#include "render/PhMeshVertices.hpp"
#include "render/PhParticleSystem.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;
struct PhMotionView;

// The strands that grow on a mesh, on the GPU: they follow it as it bends, and
// swing as their guides do, which go on as strings that are drawn back to where
// they lie. Where each of them is is worked out once a frame and drawn from by
// all: pictures, maps of shadows, how far each came.
//
// All of it is in the world and in metres, whatever the mesh's scale.
class PH_API PhFur {
public:
  // Points of a strand that are drawn.
  static constexpr uint32_t LeastPoints = 3;
  static constexpr uint32_t MostPoints = 64;
  // Of all strands together: 16 bytes each, twice.
  static constexpr uint64_t MostInAll = 16000000;

  struct Style {
    float length = 0.08f;      // where no lines say how long it is
    float lengthScale = 1.0f;  // of those that do
    float lengthSpread = 0.3f; // how much shorter one may be, of 1
    uint32_t points = 8;
    // How near to the middle of its clump a strand is at its tip, and whether
    // it is so there alone (a large number) or soon.
    float clump = 0.0f;
    float clumpShape = 1.5f;
    float curl = 0.0f; // metres
    float curlTurns = 3.0f;
    float curlSpread = 0.3f; // 0: those of a clump curl as one
    float frizz = 0.0f;      // metres
    float colorSpread = 0.15f;
    bool operator==(const Style &) const = default;
  };
  struct Swing {
    bool isOn = false;
    // How many times a second a strand would swing to and fro, near the skin
    // and at its tip: the more, the stiffer.
    float stiffness = 8.0f;
    float tipStiffness = 4.0f;
    float damping = 6.0f; // how fast that dies down, a second
    PhVector3f gravity{0.0f, -9.80665f, 0.0f};
    float thickness = 0.002f; // to what it touches
    std::vector<PhParticleSystem::Collider> colliders;
    std::vector<PhParticleSystem::Force> forces;
  };
  // What it grows on as it is now. Whoever fills it holds the buffer until
  // update() is over.
  struct Skin {
    PhGpuBuffer *vertices = nullptr;
    PhMeshVertexLayout layout = PhMeshVertexLayout::Full;
    uint64_t version = 0; // another whenever they may be elsewhere
    PhMatrix4f matrix = PhMatrix4f::Identity();
    PhAABB bounds; // in the world
  };
  // By the mesh's texture coordinates. Its red is how long the fur is there, of
  // 1, and none grows where it is black; or the colour it has.
  struct Map {
    PhGpuTexture *texture = nullptr;
    PhGpuSampler *sampler = nullptr;
    uint64_t version = 0;
    bool operator==(const Map &) const = default;
  };

  PhFur();
  ~PhFur();
  PhFur(const PhFur &) = delete;
  PhFur &operator=(const PhFur &) = delete;

  // Others swing from the start again.
  void setRoots(std::shared_ptr<const PhFurRoots> roots);
  const std::shared_ptr<const PhFurRoots> &roots() const;

  // To the moment `time`, in seconds, `passed` after the last; outside any
  // render pass. Nothing where nothing is another. False when the GPU would
  // not.
  bool update(const Skin &skin, const Style &style, const Swing &swing,
              const Map &lengths, const Map &colors, double time,
              double passed);
  // It lies as it was combed until it swings again.
  void rest();
  // Another number whenever a strand is elsewhere.
  uint64_t version() const;
  uint32_t strandCount() const; // none before update()
  uint32_t pointCount() const;
  // How many strands a straight way through the fur meets that are `width`
  // wide, and how far it stands out at most, with all it may swing.
  float thickness(float width) const;
  float height() const; // of the middle of it
  float reach() const;
  // Where in the world all of it is.
  PhAABB bounds() const;

  // For one that hangs down over the body: how much of it light meets, from
  // each place out along the axes of the world (fur_light.comp.hlsl).
  struct Depths {
    PhGpuTexture *ahead = nullptr, *behind = nullptr;
    PhGpuSampler *sampler = nullptr;
    PhVector3f corner = PhVector3f::Zero(), size = PhVector3f::Ones();
    bool isThere = false; // else the textures are there to be bound alone
  };
  Depths depths() const;

  // ── Drawing ───────────────────────────────────────────────────────────────
  // How a view has it.
  struct View {
    PhMatrix4f viewProjection = PhMatrix4f::Identity();
    float height = 0.0f;     // pixels
    float leastWidth = 1.0f; // of a strand, in pixels: fewer are drawn else
    float width = 0.0002f;   // of one at the skin, in metres
    float tip = 0.1f;        // and at its tip, of that
    PhAABB bounds;           // in the world, for how many are drawn at all
  };
  // fur.vert.hlsl's.
  struct ViewBlock {
    float viewProjection[16];
    float eye[4];
    float picture[4];
    float widths[4];
  };
  static_assert(sizeof(ViewBlock) == 112);
  ViewBlock blockOf(const View &view) const;
  // The points and the strands, for a vertex shader that is bound.
  void bindStrands(PhGpuCommandBuffer &commands) const;
  void draw(PhGpuCommandBuffer &commands, const View &view) const;
  // Into a depth map, a light's or a view's.
  void drawDepth(PhGpuCommandBuffer &commands, const View &view) const;
  // Whether update() has it somewhere else at the moment `time` than at
  // `before`, the one it was called for last.
  bool hasMoved(double time, double before) const;
  // How far each point came, as phDrawMeshMotion.
  void drawMotion(PhGpuCommandBuffer &commands, const View &view,
                  const PhMotionView &motion) const;

  // ⚠️ Waits for the GPU: for tests. The points of each strand, one after the
  // other, and how high in the fur they are; and each strand's own.
  struct Strand {
    PhVector3f skin;
    float length = 0.0f;
    uint32_t color = 0;
    float number = 0.0f;
    uint32_t unused[2]{};
  };
  static_assert(sizeof(Strand) == 32);
  std::vector<PhVector4f> readPoints() const;
  std::vector<Strand> readStrands() const;

  void release();

private:
  // How many strands a view has, and of each every how manyth point.
  struct Share {
    uint32_t strands, stride;
  };
  Share shareOf(const View &view) const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
