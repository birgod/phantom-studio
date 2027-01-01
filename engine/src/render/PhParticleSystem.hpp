#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhMark.hpp"
#include "render/PhMeshVertices.hpp"
#include "render/PhParticleForce.hpp"
#include "render/PhParticleSettings.hpp"
#include "render/PhPointLinks.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "render/PhVolumeFlow.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhGpuBuffer;
struct PhAirGrid;
struct PhDistanceField;
struct PhHeightField;
struct PhFogUniform;
struct PhFrameLighting;
struct PhMeshPlacements;
struct PhShaderGraphProgram;
class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;
class PhWaterRipples;
class PhWaterWaves;

// Particles that live on the GPU: a compute shader brings them forth and moves
// them, the vertex shader places them, and nothing comes back.
//
// A particle's place in the buffer is its number, counted from the first ever
// born, modulo the buffer's size. How many are born when follows from the
// settings and no particle outlives the longest lifetime, so the CPU knows
// which numbers can be alive without asking the GPU.
//
// Time goes in steps of a fixed length whatever the picture's rate, and what a
// particle draws at random follows from its number and the seed: the same
// moment is the same particles, played to or sought.
class PH_API PhParticleSystem {
public:
  // The length of a step, in seconds. A fine liquid's is a part of it.
  static constexpr double Step = 1.0 / 60.0;

  // Something they run into, with a collision among the settings.
  struct Collider {
    // Across and along are its own x, y and z.
    enum class Shape {
      Plane,     // solid below y = 0, without end
      Box,       // `size` is half of each side
      Capsule,   // x: the radius; y: half the way between the ends' middles
      Cylinder,  // x: the radius; y: half the height
      Ellipsoid, // half of each axis
      Field,     // a mesh's; `size` counts for nothing
      Heights,   // the ground, solid below; nor does it here
    };
    // The same from one moment to the next: how it moved is how it meets them.
    uint64_t id = 0;
    Shape shape = Shape::Plane;
    PhVector3f size{0.5f, 0.5f, 0.5f};
    // Without one a Field is not there.
    std::shared_ptr<const PhDistanceField> field;
    // Nor are Heights.
    std::shared_ptr<const PhHeightField> heights;
    // From its own frame, in metres, to the space the particles move in.
    PhMatrix4f matrix = PhMatrix4f::Identity();
  };
  static constexpr size_t MaxColliders = 32;

  // Something that moves them, or ends them, where it is.
  struct Force {
    // As a collider's.
    uint64_t id = 0;
    PhParticleForce force;
    // Half the way through a box, a sphere's radius, along its own x, y and z.
    PhVector3f halfSize{1.0f, 1.0f, 1.0f};
    // What a wind blows along and a vortex goes round, in its own frame.
    PhVector3f axis{0.0f, 1.0f, 0.0f};
    // Its own z counts for nothing: how far in front of a canvas they are.
    bool flat = false;
    // What a Surface draws them to: without one it does nothing. Its frame is
    // then the mesh's own, and `metre` how long one is where they move.
    std::shared_ptr<const PhDistanceField> field;
    float metre = 1.0f;
    // What a Field takes them along with: without one it does nothing. Its
    // frame is the volume's, and `halfSize` half of its box. Whoever fills it
    // holds the texture until prepare() is over.
    PhVolumeFlow flow;
    // The same for PhForceSampler, which has no other way to know it; nor does
    // anything but that go by the two.
    std::shared_ptr<const PhAirGrid> air;
    // How its frame goes, a second: the difference of two of its matrices.
    PhMatrix4f pace{PhMatrix4f::Zero()};
    // From its own frame, in metres, to the space the particles move in.
    PhMatrix4f matrix = PhMatrix4f::Identity();
  };
  static constexpr size_t MaxForces = 32;

  // What the one showing them adds to the settings.
  struct Emitter {
    // From the emitter to the space the particles move in.
    PhMatrix4f matrix = PhMatrix4f::Identity();
    float rateScale = 1.0f;
    float speedScale = 1.0f;
    uint32_t seed = 0;
    // How long it emits for, and whether it begins again then (the burst
    // comes at each beginning).
    double duration = 5.0;
    bool loop = true;
    // From the source, when there is one, to that space too.
    PhMatrix4f sourceMatrix = PhMatrix4f::Identity();
    // The first MaxColliders count.
    std::vector<Collider> colliders;
    // How many metres across one of size 1 is, to them.
    float metres = 1.0f;
    // And how many one of the space they move in is.
    float unit = 1.0f;
    // The first MaxForces count.
    std::vector<Force> forces;
    // Of a Source::Kind::Water, how many places it has.
    uint32_t places = 0;
  };

  // What they are born on in place of the settings' shape. Whoever fills it
  // holds what it names until prepare() is over.
  struct Source {
    enum class Kind {
      None, // the shape
      Mesh, // evenly over its surface, setting off along its normals
      Points,
      // A picture over the square from (0, 0) to (1, 1), its top at y = 1:
      // the more, the more opaque it is there.
      Texture,
      Water,
    };
    // A water surface: as of a Splash (see Follower), `rate` a second come of
    // each square metre that is whipped up so, and they float on it.
    struct Water {
      // PhWaterChurn's; without them none come.
      PhGpuBuffer *places = nullptr;
      PhGpuBuffer *stirred = nullptr;
      uint32_t count = 0;
      const PhWaterWaves *waves = nullptr;
      const PhWaterRipples *ripples = nullptr;
      PhVector2f size{1.0f, 1.0f}; // metres along x and z
      float splashFrom = 1.0f;     // metres a second
      float inherit = 0.0f;
      // The emitter's.
      float rateScale = 1.0f;
      float speedScale = 1.0f;
    };
    Kind kind = Kind::None;
    Water water;
    PhGpuBuffer *vertices = nullptr; // a mesh's, which lie so:
    PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;
    PhGpuBuffer *triangles = nullptr; // PhMeshSurfaceTable
    PhGpuBuffer *points = nullptr;
    // In full they set off the way each point is turned, and none from one that
    // is not shown.
    PhPointLayout layout = PhPointLayout::Packed;
    uint32_t count = 0; // of triangles, or of points
    PhGpuTexture *texture = nullptr;
    PhGpuSampler *sampler = nullptr;
    bool premultiplied = false;
    bool byBrightness = false; // and the more, the brighter
    bool colored = true;       // they take the colour of where they are born

    // Whether there is something to be born on now. Without it none are.
    bool isReady() const;
  };

  // Particles that are born of this system's: each step of theirs comes right
  // after one of this one's, so they need no moveTo() nor prepare() of their
  // own. `burst` of them come at each event, times the emitter's rateScale, or
  // `rate` a second while one lives.
  //
  // Of a Splash, which only a liquid makes, `rate` a second come of each that
  // is whipped up three times as fast as `splashFrom`, and none of one that is
  // slower than that. They float: see PhParticleFloat.
  struct Follower {
    PhParticleSystem *system = nullptr;
    // Its `sourceMatrix` is from the space this system's move in to theirs;
    // `duration` and `loop` count for nothing.
    Emitter emitter;
    PhParticleEvent event = PhParticleEvent::Alive;
    float inherit = 0.0f;    // how much of the velocity of what bore them
    float splashFrom = 1.0f; // in the space this system's move in, a second
    bool colored = true;     // they take its colour
    std::vector<Follower> followers;
  };

  struct Picture {
    PhGpuTexture *texture = nullptr; // a soft disc without one
    PhGpuSampler *sampler = nullptr;
    bool premultiplied = false;
  };

  struct View {
    // The pass that is open. Without a depth buffer nothing hides them.
    PhGpuTextureFormat colorFormat = PhPostProcessChain::HdrFormat;
    bool hasDepth = true;
    // From the space the particles move in to the world.
    PhMatrix4f model = PhMatrix4f::Identity();
    PhMatrix4f viewProjection = PhMatrix4f::Identity();
    PhVector3f cameraPosition{0.0f, 0.0f, 0.0f};
    float viewportHeight = 0.0f; // pixels
    PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
    float sizeScale = 1.0f;
    PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
    // How far what is behind them is (PhSceneDepth), which the settings'
    // softness needs.
    PhGpuTexture *sceneDepth = nullptr;
    const PhFogUniform *fog = nullptr;
    // The settings' lighting is by it; without it they shine by themselves.
    const PhFrameLighting *lighting = nullptr;
    // Their trails and the lines between them alone, for those shown some
    // other way (place()).
    bool bandsOnly = false;
    // Of a view's masks in place of its picture (PhViewPasses::mark). An R8 and
    // a depth buffer are open then.
    std::optional<PhMark> mark;
    // A light's, for what they hide of it (PhParticleShadows): a pass on a
    // ShadowFormat and no depth buffer is open. Those that add their light and
    // the lines between them hide nothing.
    bool forShadow = false;
    // Null in the first of two passes, which finds where they begin and end;
    // the second reads that here, and has how much they hide up to where.
    PhGpuTexture *shadowEnds = nullptr;
  };
  // Sums of many small numbers, which a half would lose.
  static constexpr PhGpuTextureFormat ShadowFormat =
      PhGpuTextureFormat::RGBA32F;

  // A particle as it is on the GPU.
  struct Particle {
    float position[3];
    float age;
    float velocity[3];
    float life;
    float size;
    uint32_t number;   // of a follower, one that follows from what bore it
    uint32_t color[2]; // four halves
  };
  static_assert(sizeof(Particle) == 48);

  PhParticleSystem();
  ~PhParticleSystem();

  PhParticleSystem(const PhParticleSystem &) = delete;
  PhParticleSystem &operator=(const PhParticleSystem &) = delete;

  // Those alive go on under the new ones.
  void setSettings(std::shared_ptr<const PhParticleSettings> settings);

  // What has a say in how they are born and move, on top of the settings: the
  // shader of a particle graph (PhParticleGraphResource) and what it is given.
  // None without a program. Those alive go on under a new one.
  struct Graph {
    std::shared_ptr<const PhShaderGraphProgram> program;
    std::shared_ptr<const PhShaderGraphInputs::Given> given;
  };
  void setGraph(Graph graph);
  // PhCompiledGraphResource::Drawing, for a graph they are moved by.
  static void prepareGraph(const PhShaderGraphProgram &program);
  static void dropGraph(const std::string &shader);

  // The particles as they are `seconds` after the emitter began. Later than
  // the last time goes on from there; earlier, or so much later that nothing
  // of the last is left, begins again from as far back as anything alive then
  // was born. Decides the steps; prepare() runs them.
  // One of `followers` that is new comes in with the next step.
  void moveTo(double seconds, const Emitter &emitter) {
    moveTo(seconds, emitter, {});
  }
  void moveTo(double seconds, const Emitter &emitter,
              std::vector<Follower> followers);
  // None, and the next moveTo() begins again.
  void clear();
  // There is a moment it is at.
  bool hasBegun() const;

  // Runs the steps moveTo() left, as many as fit in a frame, in `commands`
  // or a command buffer of its own; outside any render pass. False
  // when the GPU would not.
  bool prepare() { return prepare(Source()); }
  bool prepare(const Source &source, PhGpuCommandBuffer *commands = nullptr);
  // Steps are still left: what is drawn is behind the time asked for.
  bool isBehind() const;

  // Puts them in order from the back for `view`, for those that cover one
  // another; the draws keep to it until the next sort or step. Without it the
  // oldest are drawn first. Outside any render pass.
  bool sort(PhGpuCommandBuffer &commands, const View &view);

  // Inside a render pass of `view`'s formats. A float target takes linear
  // light, any other the signal of a display (phHoldsLinearLight).
  void draw(PhGpuCommandBuffer &commands, const View &view,
            const Picture &picture);

  // For showing them as copies of a mesh in place of drawing them here.
  struct Placing {
    // From the space the particles move in to the world.
    PhMatrix4f model = PhMatrix4f::Identity();
    float sizeScale = 1.0f;
    PhColor tint{1.0f, 1.0f, 1.0f, 1.0f};
  };
  // Works out where each has its copy: as many times the mesh's own size as
  // the particle is large, turned about an axis of its own, or with
  // PhParticleFacing::Stretched its front (+Z) the way it flies. After
  // prepare(), and `commands` as there.
  bool place(const Placing &placing, PhGpuCommandBuffer *commands = nullptr);
  // What that came to, in the order of the last sort; none before it.
  PhMeshPlacements placements() const;
  // A particle keeps its slot for as long as it lives. Which the oldest has,
  // and how many there are: the one after the last is the first again.
  struct Slots {
    uint32_t oldest = 0;
    uint32_t count = 0;
  };
  Slots slots() const;
  // Different whenever the placements may be.
  uint64_t placementsVersion() const;

  // Finds which are near enough to one another for a line between them, as
  // they are at the moment drawn: draw() then draws it. Nothing when the
  // settings have none. After prepare(), and `commands` as there.
  bool link(PhGpuCommandBuffer *commands = nullptr);
  // ⚠️ Waits for the GPU, as read().
  std::vector<PhPointLinks::Line> readLinks() const;

  // Them as they are at the moment drawn, for what takes points: PhGpuPoint in
  // the space they move in, those that have died not shown. After prepare(),
  // and `commands` as there. The buffer is this system's, and other after the
  // next prepare().
  struct Points {
    PhGpuBuffer *buffer = nullptr; // null when there are none
    uint32_t count = 0;
  };
  Points points(PhGpuCommandBuffer *commands = nullptr);
  // Different whenever they may be.
  uint64_t pointsVersion() const;

  // How many numbers can be alive in what is drawn: some of them have died
  // already, where lifetimes differ. Of a follower, as many as there is room
  // for: only the GPU knows.
  uint32_t liveCount() const;
  // More were alive than there is room for: the oldest went early.
  bool isOverflowing() const;

  // Those alive now, oldest first. ⚠️ Waits for the GPU: for tests and
  // diagnosis.
  std::vector<Particle> read() const;

  // All that is drawn of one moment, to be written down and shown again without
  // working it out.
  struct State {
    uint32_t capacity = 0;
    uint32_t first = 0; // slot: what the oldest is in
    uint32_t count = 0; // slots(), of which some may have died
    uint32_t seed = 0;
    uint64_t steps = 0;       // since it began
    double stepSeconds = 0.0; // how long each was
    float since = 0.0f;       // seconds since the last
    // By slot, up to the last that is in use.
    std::vector<Particle> particles;
    // TrailPoints for each of those, or none.
    std::vector<PhVector3f> trails;
  };
  static constexpr uint32_t TrailPoints = 16;
  // ⚠️ Waits for the GPU, as read().
  State takeState() const;
  // Shows that in place of what there is, `later` seconds after it was: they go
  // on the way they went. Of the settings and the graph it takes how they look.
  // The next moveTo() begins again. Outside any render pass.
  bool showState(const State &state, float later = 0.0f);

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
