#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshVertices.hpp"
#include "render/PhParticleSystem.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuDevice;
class PhGpuTexture;

// Smoke in a box, worked out on the GPU: air that carries it along, turned
// aside by its own pressure and driven by warmth and by sources. Nothing comes
// back; what is drawn samples the textures.
//
// Each cell takes what was where its air comes from (Stam, "Stable Fluids",
// 1999), which holds at any speed but does not count: smoke that is stirred
// loses some, a tenth in a few seconds.
//
// Time goes in steps of a fixed length whatever the picture's rate, from still
// air: the same moment is the same smoke, as long as no step was skipped and
// the sources were the same at each.
class PH_API PhVolumeSolver {
public:
  // The length of a step, in seconds.
  static constexpr double Step = 1.0 / 60.0;
  // Cells of smoke along the longest side. Finer than that is made coarser.
  static constexpr uint32_t MaxCells = 256;
  // The same with Settings::onlyNearSmoke, as long as there are no more
  // altogether than in a cube of MaxCells: of a narrow box.
  static constexpr uint32_t MaxCellsNearSmoke = 512;
  static constexpr size_t MaxSources = 16;

  struct Settings {
    // Of the box, in metres.
    PhVector3f size{2.0f, 2.0f, 2.0f};
    // How large a cell of smoke is, in metres.
    float cellSize = 1.0f / 32.0f;
    // How many of those go into one of the flow's along each side, 1 to 4.
    uint32_t flowRatio = 2;
    // Rounds the pressure is worked out in: the more, the less the air comes
    // from nowhere or goes there.
    uint32_t pressureRounds = 30;
    // Walls all round. Otherwise the air is free to come and go.
    bool closed = false;
    // Which way warm air rises, in the box's frame.
    PhVector3f up{0.0f, 1.0f, 0.0f};
    // How fast it does, in metres per second squared for a temperature of 1.
    float lift = 1.0f;
    // How smoke sinks, the same for a density of 1.
    float weight = 0.0f;
    // What is lost of each in a second: 1 leaves 1/e.
    float drag = 0.0f;
    float cooling = 0.5f;
    float fading = 0.2f;
    // How much of the swirls that cells this large smooth out is given back, a
    // second.
    float swirl = 0.0f;
    // Pushes smoke and warm air here and there, in metres per second squared:
    // how large the swirls of it are, in metres, and how fast they change.
    float turbulence = 0.0f;
    float turbulenceSize = 0.5f;
    float turbulenceSpeed = 0.5f;
    // Puts back what is spread out as the air takes it along, so that fine
    // detail stays fine; for nearly twice the time, and another texture of
    // the smoke and of the flow.
    bool sharp = false;
    // Works out the air only round where there is smoke or warmth, a source
    // too, for the box to be large at no cost. Further off it stands still and
    // is as if it was open: what it would do there by itself is missing.
    bool onlyNearSmoke = false;

    bool operator==(const Settings &) const = default;
  };

  // What the settings come to: cells that are cubes, as many as cover the box.
  struct PH_API Grid {
    std::array<uint32_t, 3> flow{};
    std::array<uint32_t, 3> smoke{};
    uint32_t ratio = 1;
    float flowCell = 0.0f; // metres
    // What the cells cover together, which is no less than the box.
    PhVector3f size() const;
    bool operator==(const Grid &) const = default;
  };
  static Grid gridOf(const Settings &settings);

  // Something that lets smoke and warmth into the box, or blows.
  struct Source {
    enum class Shape {
      Ellipsoid,
      Box,
      Field,   // where a PhDistanceField is below 0
      Points,  // a small ball round each
      Surface, // the same all over a mesh
    };
    Shape shape = Shape::Ellipsoid;
    PhVector3f halfSize{0.25f, 0.25f, 0.25f}; // of the first three: a
    // Field's is how deep it is, each way
    // From its own frame, in metres, to the box's, whose middle is 0.
    PhMatrix4f matrix = PhMatrix4f::Identity();
    // How far its edge fades, as a part of its smallest half. It fades over a
    // cell at least.
    float softness = 0.0f;
    float density = 1.0f;                  // let in per second
    PhColor color{1.0f, 1.0f, 1.0f, 1.0f}; // linear light
    float heat = 1.0f;                     // per second
    // The air in it takes up this, in metres per second in the box's frame, by
    // so much a second. 0 leaves it alone.
    PhVector3f velocity{0.0f, 0.0f, 0.0f};
    float grip = 0.0f;

    std::shared_ptr<const PhDistanceField> field; // a Field's, in metres

    // The last two's. Whoever fills it holds what it names until prepare() is
    // over; without it nothing comes.
    PhGpuBuffer *points = nullptr;
    // In full, one that is not shown lets nothing in, and one that lets light
    // through less.
    PhPointLayout layout = PhPointLayout::Packed;
    PhGpuBuffer *vertices = nullptr; // a mesh's, which lie so:
    PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;
    PhGpuBuffer *triangles = nullptr; // PhMeshSurfaceTable
    uint32_t count = 0;               // of points, or of triangles
    float area = 0.0f; // of the surface, in square metres in the box
    // A ball's radius, in metres: a cell of smoke at least, three at most. A
    // cell many of them reach is in the source, and no more than that.
    float reach = 0.05f;
    // On top of `velocity`: how much of its own a point in full has, or how
    // fast out of the surface or the Field, in metres per second.
    float along = 0.0f;
    bool isScattered() const {
      return shape == Shape::Points || shape == Shape::Surface;
    }
  };
  // Balls of one source at most. Of more points, one in so many counts.
  static constexpr uint32_t MostBalls = 1u << 17;

  PhVolumeSolver();
  ~PhVolumeSolver();

  PhVolumeSolver(const PhVolumeSolver &) = delete;
  PhVolumeSolver &operator=(const PhVolumeSolver &) = delete;

  // Whether this GPU can write the textures it takes.
  static bool isSupported(const PhGpuDevice &device);

  // What is in the box goes on under the new ones, unless they come to other
  // cells: then it begins again.
  void setSettings(const Settings &settings);
  const Settings &settings() const;
  const Grid &grid() const;

  // The smoke as it is `seconds` after it began. Later than the last time goes
  // on from there; earlier begins again from still air. Decides the steps;
  // prepare() runs them.
  void moveTo(double seconds);
  // Still air, and the next moveTo() begins again.
  void clear();

  // What pushes the air, and what it goes round, where they are as of the last
  // moveTo(), as particles have them (PhParticleSystem::Emitter) in the box's
  // frame. Those that move take the air along. A wind blows all of the air, the
  // other forces push smoke and warm air; one that ends particles clears it,
  // and a Field does nothing. The first MaxForces and MaxColliders count; what
  // is thinner than a cell of the flow may be missed.
  void setForces(std::vector<PhParticleSystem::Force> forces);
  void setColliders(std::vector<PhParticleSystem::Collider> colliders);

  // Runs the steps moveTo() left, `mostSteps` at most, in `commands` or a
  // command buffer of its own; outside any pass. The first MaxSources count.
  // False when the GPU would not.
  bool prepare(std::span<const Source> sources, uint32_t mostSteps = 4,
               PhGpuCommandBuffer *commands = nullptr);
  // How many steps are left.
  uint64_t behind() const;
  // Lets go of those: time goes on, the smoke stays as it is. For a picture
  // that is shown live, and would otherwise never catch up.
  void skipBehind();

  // To sample: the smoke is rgba, its colour times how much there is and that;
  // the flow as volume_solver.comp.hlsl has it. Null before the first
  // prepare(). Others after each.
  PhGpuTexture *smoke() const;
  PhGpuTexture *flow() const;
  // Where there is none of it (PhVolumeDraw::gaps), and for that how many cells
  // of smoke are in a block each way.
  PhGpuTexture *gaps() const;
  uint32_t gapBlock() const;

  // What is there now, x first, then y. ⚠️ Waits for the GPU: for tests and
  // diagnosis.
  using Cell = std::array<float, 4>;
  std::vector<Cell> readSmoke() const;
  // One more each way than the flow has cells.
  std::vector<Cell> readFlow() const;

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
