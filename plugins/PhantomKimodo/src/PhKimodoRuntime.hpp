#pragma once

#include <codec/3d/PhBvh.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhVector.hpp>
#include "PhKimodoSkeleton.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// What a generation runs with, taken from PhKimodoSettings on the graph
// thread (phKimodoConfig) so that the worker never reads settings.
struct PhKimodoConfig {
  std::string motionModel; // resolved paths
  std::string textEncoder;
  int device = 0; // PhKimodoSettings::Device
  int cpuThreads = 0;
  int diffusionSteps = 20;
};

PhKimodoConfig phKimodoConfig();

// One prompt of a motion, and how long it lasts.
struct PhKimodoSegment {
  std::string prompt;
  double seconds = 4.0;
};

// What a moment of the motion is held to, in the engine's frame and the
// motion's own space: where a generated take is, its root starting at the
// origin and facing -Z (Kimodo's +Z, mirrored through depth like every take).
//
//   FullBody     the whole pose: `rotations` (one per skeleton joint, from the
//                rest, as a take holds them) with the root at `root`.
//   Root2d       where the root is on the ground (`root` x and z), and which
//                way it faces when `facing` is given.
//   Left/Right   that hand or foot of the pose given as for FullBody, with
//   Hand/Foot    where the root is and which way it faces.
enum class PhKimodoConstraintKind {
  FullBody,
  Root2d,
  LeftHand,
  RightHand,
  LeftFoot,
  RightFoot
};

struct PhKimodoConstraint {
  PhKimodoConstraintKind kind = PhKimodoConstraintKind::Root2d;
  double seconds = 0.0; // from the motion's start
  std::vector<PhQuaternionf> rotations;
  PhVector3f root = PhVector3f::Zero();
  std::optional<PhVector3f> facing; // Root2d only
};

// Where a canonical motion goes to continue from a pose: turned by `turn`
// about its start, then moved by `offset` on the ground.
struct PhKimodoPlacement {
  PhQuaternionf turn = PhQuaternionf::Identity();
  PhVector3f offset = PhVector3f::Zero();
};

// The pose a take has at `frame`, as a constraint of `kind` at `seconds`.
// With `canonical`, turned and moved so that its root stands at the origin
// facing -Z, as a motion starts: what continuing from it needs. `placement`
// is then told where a motion generated from it goes to continue the take.
PhKimodoConstraint
phKimodoPoseConstraint(const PhBvhTake &take, size_t frame, double seconds,
                       PhKimodoConstraintKind kind, bool canonical = false,
                       PhKimodoPlacement *placement = nullptr);

// `take` put where `placement` says, in place.
void phKimodoPlace(PhBvhTake &take, const PhKimodoPlacement &placement);

// A prompt's parts: one per non-empty line, each `seconds` long.
std::vector<PhKimodoSegment> phKimodoSegments(const std::string &prompt,
                                              double seconds);

struct PhKimodoRequest {
  // Played one after another, each continuing from the one before.
  std::vector<PhKimodoSegment> segments;
  uint64_t seed = 0;
  int diffusionSteps = 0; // 0 = the config's
  float textGuidance = 2.0f;
  int transitionFrames = 5;
  // Held to these (a motion of one part only, for now).
  std::vector<PhKimodoConstraint> constraints;
};

struct PhKimodoResult {
  PhBvhTake take; // empty on failure
  std::string error;
};

// Kimodo in this process: the model loaded on first use and kept (a motion
// model is a gigabyte; the text encoder streams its layers from disk per
// prompt), reloaded when the config names other files or another device.
// Prompts are encoded once: their embeddings are kept in memory and under
// cache://kimodo/embeddings, keyed by the prompt and the text encoder.
//
// generate() blocks for seconds to a minute and runs one at a time; call it
// off the graph thread.
class PhKimodoRuntime {
public:
  static constexpr double kFps = 30.0;
  static constexpr double kMaxSegmentSeconds = 10.0;

  static std::shared_ptr<PhKimodoRuntime> instance();

  PhKimodoRuntime();
  ~PhKimodoRuntime();
  PhKimodoRuntime(const PhKimodoRuntime &) = delete;
  PhKimodoRuntime &operator=(const PhKimodoRuntime &) = delete;

  PhKimodoResult generate(const PhKimodoConfig &config,
                          const PhKimodoRequest &request);
  void unload();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
