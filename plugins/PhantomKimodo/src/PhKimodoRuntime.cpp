#include "PhKimodoRuntime.hpp"

#include <os/PhFilePath.hpp>
#include <os/PhThread.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhKimodoSettings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>

#include <kimodo/kimodo_capi.h>

namespace {

constexpr uint32_t kEmbeddingWidth = 4096;
using Embedding = std::vector<float>;

// FNV-1a, 64 bits: a cache key, not a checksum.
uint64_t fnv1a(std::string_view text, uint64_t hash = 0xcbf29ce484222325ull) {
  for (const unsigned char c : text) {
    hash ^= c;
    hash *= 0x100000001b3ull;
  }
  return hash;
}

// Which text encoder made an embedding: its file's name and size, so that
// another quantization (another file) keys apart and a moved copy does not.
std::string encoderIdentity(const std::string &path) {
  std::error_code error;
  const std::filesystem::path file = PhFilePath::fromUtf8(path);
  const auto size = std::filesystem::file_size(file, error);
  return PhFilePath::toUtf8(file.filename()) + ":" +
         std::to_string(error ? 0 : size);
}

struct ModelDeleter {
  void operator()(kimodo_model *model) const { kimodo_model_free(model); }
};
struct MotionDeleter {
  void operator()(kimodo_motion *motion) const { kimodo_motion_free(motion); }
};

// A take's joint, by the names a Kimodo skeleton's right and left hip go by
// in it (SOMA's as VRM's, G1's own).
int jointNamed(const PhBvhTake &take,
               std::initializer_list<std::string_view> names) {
  for (const std::string_view name : names)
    for (size_t j = 0; j < take.joints.size(); ++j)
      if (take.joints[j].name == name)
        return static_cast<int>(j);
  return -1;
}

// Where each joint of a take is at `frame`, in the take's frame.
std::vector<PhVector3f> posedJoints(const PhBvhTake &take, size_t frame) {
  const auto &rotations = take.rotations[frame];
  const auto &positions = take.positions[frame];
  std::vector<PhQuaternionf> global(take.joints.size());
  std::vector<PhVector3f> where(take.joints.size());
  for (size_t j = 0; j < take.joints.size(); ++j) {
    const int parent = take.joints[j].parent;
    if (parent < 0) {
      global[j] = rotations[j];
      where[j] = positions[j];
    } else {
      global[j] = global[parent] * rotations[j];
      where[j] = where[parent] + global[parent] * positions[j];
    }
  }
  return where;
}

// The engine's frame -> Kimodo's: the mirror through depth, undone.
std::array<float, 3> toKimodo(const PhVector3f &p) {
  return {p.x(), p.y(), -p.z()};
}
void toKimodo(const PhQuaternionf &q, float *xyzw) {
  xyzw[0] = -q.x();
  xyzw[1] = -q.y();
  xyzw[2] = q.z();
  xyzw[3] = q.w();
}

} // namespace

PhKimodoConstraint phKimodoPoseConstraint(const PhBvhTake &take, size_t frame,
                                          double seconds,
                                          PhKimodoConstraintKind kind,
                                          bool canonical,
                                          PhKimodoPlacement *placement) {
  PhKimodoConstraint constraint;
  constraint.kind = kind;
  constraint.seconds = seconds;
  if (frame >= take.frameCount())
    return constraint;
  constraint.rotations = take.rotations[frame];
  for (size_t j = 0; j < take.joints.size(); ++j)
    if (take.joints[j].parent < 0) {
      constraint.root = take.positions[frame][j];
      break;
    }
  if (!canonical)
    return constraint;

  // Which way the pose faces, from its hips as Kimodo reads it: its right hip
  // to its left is the facing turned a quarter (the engine's frame faces -Z
  // where Kimodo's faces +Z).
  const int right =
      jointNamed(take, {"rightUpperLeg", "right_hip_pitch_skel", "RightLeg"});
  const int left =
      jointNamed(take, {"leftUpperLeg", "left_hip_pitch_skel", "LeftLeg"});
  if (right < 0 || left < 0)
    return constraint;
  const std::vector<PhVector3f> where = posedJoints(take, frame);
  const std::array<float, 3> across = toKimodo(where[right] - where[left]);
  const float heading = std::atan2(across[2], -across[0]);
  // Kimodo turns by -heading about +Y; mirrored, that is +heading here.
  const PhQuaternionf turn(PhVector3f::UnitY(), heading);
  for (size_t j = 0; j < take.joints.size(); ++j)
    if (take.joints[j].parent < 0)
      constraint.rotations[j] = (turn * constraint.rotations[j]).normalized();
  if (placement) {
    placement->turn = turn.inverse();
    placement->offset =
        PhVector3f(constraint.root.x(), 0.0f, constraint.root.z());
  }
  constraint.root = PhVector3f(0.0f, constraint.root.y(), 0.0f);
  return constraint;
}

void phKimodoPlace(PhBvhTake &take, const PhKimodoPlacement &placement) {
  for (size_t f = 0; f < take.frameCount(); ++f)
    for (size_t j = 0; j < take.joints.size(); ++j) {
      if (take.joints[j].parent >= 0)
        continue;
      take.rotations[f][j] =
          (placement.turn * take.rotations[f][j]).normalized();
      take.positions[f][j] =
          placement.turn * take.positions[f][j] + placement.offset;
    }
}

std::vector<PhKimodoSegment> phKimodoSegments(const std::string &prompt,
                                              double seconds) {
  std::vector<PhKimodoSegment> segments;
  std::istringstream lines(prompt);
  std::string line;
  while (std::getline(lines, line)) {
    const auto begin = line.find_first_not_of(" \t\r");
    if (begin == std::string::npos)
      continue;
    const auto end = line.find_last_not_of(" \t\r");
    segments.push_back({line.substr(begin, end - begin + 1), seconds});
  }
  return segments;
}

PhKimodoConfig phKimodoConfig() {
  PhKimodoConfig config;
  if (const auto *s = PhSettingsServer::section<PhKimodoSettings>()) {
    config.motionModel = PhFilePath::resolveString(s->motionModel);
    config.textEncoder = PhFilePath::resolveString(s->textEncoder);
    config.device = static_cast<int>(s->device);
    config.cpuThreads = s->cpuThreads;
    config.diffusionSteps = s->diffusionSteps;
  }
  return config;
}

struct PhKimodoRuntime::Impl {
  std::mutex mutex;
  std::unique_ptr<kimodo_model, ModelDeleter> model;
  // What the loaded model was loaded with.
  std::string motionModel;
  std::string textEncoder;
  int device = -1;
  int threads = -1;
  PhKimodoSkeleton skeleton;
  std::map<uint64_t, Embedding> embeddings;

  bool load(const PhKimodoConfig &config, std::string &error) {
    const int threads =
        config.cpuThreads > 0
            ? config.cpuThreads
            : static_cast<int>(PhThread::backgroundComputeThreads());
    if (model && motionModel == config.motionModel &&
        textEncoder == config.textEncoder && device == config.device &&
        threads == this->threads)
      return true;
    model.reset();
    embeddings.clear();
    if (config.motionModel.empty()) {
      error = "No Kimodo model yet: Download Models on a Kimodo Motion asset, "
              "or choose the motion model in the Kimodo settings.";
      return false;
    }
    if (config.textEncoder.empty()) {
      error = "No Kimodo text encoder yet: Download Models on a Kimodo Motion "
              "asset, or choose it in the Kimodo settings.";
      return false;
    }
    kimodo_runtime_options options{};
    options.size = sizeof(options);
    options.threads = static_cast<uint32_t>(threads);
    options.device = config.device == 1   ? KIMODO_DEVICE_CPU
                     : config.device == 2 ? KIMODO_DEVICE_VULKAN
                                          : KIMODO_DEVICE_AUTO;
    char message[512] = {};
    model.reset(kimodo_model_load(config.motionModel.c_str(),
                                  config.textEncoder.c_str(), nullptr, &options,
                                  message, sizeof(message)));
    if (!model) {
      error = std::string("Kimodo could not load: ") + message;
      return false;
    }
    motionModel = config.motionModel;
    textEncoder = config.textEncoder;
    device = config.device;
    this->threads = threads;

    skeleton = {};
    skeleton.key = kimodo_model_skeleton(model.get());
    const int joints = kimodo_model_joint_count(model.get());
    for (int j = 0; j < joints; ++j) {
      const char *name = kimodo_model_joint_name(model.get(), j);
      skeleton.names.emplace_back(name ? name : "");
      skeleton.parents.push_back(kimodo_model_joint_parent(model.get(), j));
      std::array<float, 3> offset{};
      kimodo_model_joint_offset(model.get(), j, offset.data());
      skeleton.offsets.push_back(offset);
    }
    return true;
  }

  std::filesystem::path cacheFile(uint64_t key) const {
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx.f32",
                  static_cast<unsigned long long>(key));
    return PhFilePath::cacheRoot() / "kimodo" / "embeddings" / name;
  }

  const Embedding *embed(const std::string &prompt, std::string &error) {
    const uint64_t key =
        fnv1a(prompt, fnv1a(encoderIdentity(textEncoder) + "\n"));
    if (auto found = embeddings.find(key); found != embeddings.end())
      return &found->second;

    Embedding values(kEmbeddingWidth);
    const auto file = cacheFile(key);
    {
      std::ifstream in(file, std::ios::binary);
      if (in && in.read(reinterpret_cast<char *>(values.data()),
                        values.size() * sizeof(float)))
        return &(embeddings[key] = std::move(values));
    }
    char message[512] = {};
    if (!kimodo_encode_text(model.get(), prompt.c_str(), values.data(),
                            kEmbeddingWidth, message, sizeof(message))) {
      error = std::string("Kimodo could not read the prompt: ") + message;
      return nullptr;
    }
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(values.data()),
              static_cast<std::streamsize>(values.size() * sizeof(float)));
    return &(embeddings[key] = std::move(values));
  }
};

std::shared_ptr<PhKimodoRuntime> PhKimodoRuntime::instance() {
  static std::mutex mutex;
  static std::weak_ptr<PhKimodoRuntime> current;
  const std::lock_guard lock(mutex);
  auto runtime = current.lock();
  if (!runtime) {
    runtime = std::make_shared<PhKimodoRuntime>();
    current = runtime;
  }
  return runtime;
}

PhKimodoRuntime::PhKimodoRuntime() : _impl(std::make_unique<Impl>()) {}
PhKimodoRuntime::~PhKimodoRuntime() = default;

void PhKimodoRuntime::unload() {
  const std::lock_guard lock(_impl->mutex);
  _impl->model.reset();
  _impl->embeddings.clear();
}

PhKimodoResult PhKimodoRuntime::generate(const PhKimodoConfig &config,
                                         const PhKimodoRequest &request) {
  PhKimodoResult result;
  std::vector<PhKimodoSegment> segments;
  for (const auto &segment : request.segments)
    if (!segment.prompt.empty())
      segments.push_back(segment);
  if (segments.empty()) {
    result.error = "Say what the motion is.";
    return result;
  }
  if (segments.size() > 16) {
    result.error = "A motion has at most 16 prompts.";
    return result;
  }

  const std::lock_guard lock(_impl->mutex);
  if (!_impl->load(config, result.error))
    return result;

  std::vector<const Embedding *> embeddings;
  for (const auto &segment : segments) {
    const Embedding *embedding = _impl->embed(segment.prompt, result.error);
    if (!embedding)
      return result;
    embeddings.push_back(embedding);
  }

  const int transition = std::clamp(request.transitionFrames, 1, 60);
  std::vector<kimodo_segment> parts;
  for (size_t i = 0; i < segments.size(); ++i) {
    const double seconds =
        std::clamp(segments[i].seconds, 0.1, kMaxSegmentSeconds);
    auto frames = static_cast<uint32_t>(std::lround(seconds * kFps));
    frames = std::max<uint32_t>(frames, i == 0 ? 2u : transition + 1u);
    parts.push_back({embeddings[i]->data(), kEmbeddingWidth, frames});
  }

  kimodo_generation_options options{};
  options.size = sizeof(options);
  options.seed = request.seed;
  options.frames = parts.front().frames;
  options.diffusion_steps = static_cast<uint32_t>(
      std::clamp(request.diffusionSteps > 0 ? request.diffusionSteps
                                            : config.diffusionSteps,
                 1, 1000));
  options.text_cfg_weight = request.textGuidance;
  options.constraint_cfg_weight = 2.0f;

  // The constraints, in Kimodo's frame. Their rotations live here while the
  // C structs borrow them.
  if (!request.constraints.empty() && parts.size() > 1) {
    result.error = "Constraints hold a motion of one part only, for now.";
    return result;
  }
  const size_t skeletonJoints = _impl->skeleton.names.size();
  std::vector<std::vector<float>> poses;
  std::vector<kimodo_constraint> constraints;
  poses.reserve(request.constraints.size());
  for (const PhKimodoConstraint &c : request.constraints) {
    kimodo_constraint out{};
    out.size = sizeof(out);
    switch (c.kind) {
    case PhKimodoConstraintKind::FullBody:
      out.kind = KIMODO_CONSTRAINT_FULL_BODY;
      break;
    case PhKimodoConstraintKind::Root2d:
      out.kind = KIMODO_CONSTRAINT_ROOT_2D;
      break;
    case PhKimodoConstraintKind::LeftHand:
      out.kind = KIMODO_CONSTRAINT_LEFT_HAND;
      break;
    case PhKimodoConstraintKind::RightHand:
      out.kind = KIMODO_CONSTRAINT_RIGHT_HAND;
      break;
    case PhKimodoConstraintKind::LeftFoot:
      out.kind = KIMODO_CONSTRAINT_LEFT_FOOT;
      break;
    case PhKimodoConstraintKind::RightFoot:
      out.kind = KIMODO_CONSTRAINT_RIGHT_FOOT;
      break;
    }
    const auto last = static_cast<double>(parts.front().frames - 1);
    out.frame = static_cast<uint32_t>(
        std::clamp(std::round(c.seconds * kFps), 0.0, last));
    const auto root = toKimodo(c.root);
    std::copy(root.begin(), root.end(), out.root_position);
    if (c.kind == PhKimodoConstraintKind::Root2d) {
      if (c.facing && c.facing->norm() > 0.0f) {
        const auto facing = toKimodo(*c.facing);
        out.has_heading = 1;
        out.heading = std::atan2(facing[0], facing[2]);
      }
    } else {
      if (c.rotations.size() != skeletonJoints) {
        result.error = "A pose to hold the motion to has another skeleton.";
        return result;
      }
      auto &pose = poses.emplace_back(skeletonJoints * 4);
      for (size_t j = 0; j < skeletonJoints; ++j)
        toKimodo(c.rotations[j], pose.data() + j * 4);
      out.local_rotations_xyzw = pose.data();
    }
    constraints.push_back(out);
  }

  char message[512] = {};
  const kimodo_embedding first{parts[0].embedding, kEmbeddingWidth};
  std::unique_ptr<kimodo_motion, MotionDeleter> motion(
      !constraints.empty() ? kimodo_generate_constrained_embedding(
                                 _impl->model.get(), &first, constraints.data(),
                                 static_cast<uint32_t>(constraints.size()),
                                 &options, message, sizeof(message))
      : parts.size() == 1
          ? kimodo_generate_embedding(_impl->model.get(), &first, &options,
                                      message, sizeof(message))
          : kimodo_generate_sequence_embedding(
                _impl->model.get(), parts.data(),
                static_cast<uint32_t>(parts.size()),
                static_cast<uint32_t>(transition), &options, message,
                sizeof(message)));
  if (!motion) {
    result.error = std::string("Kimodo could not generate: ") + message;
    return result;
  }

  const int frames = kimodo_motion_frames(motion.get());
  const int joints = kimodo_motion_joints(motion.get());
  const float *rotations = kimodo_motion_local_rotations_xyzw(motion.get());
  const float *roots = kimodo_motion_root_positions(motion.get());
  if (frames <= 0 || joints != static_cast<int>(_impl->skeleton.names.size()) ||
      !rotations || !roots) {
    result.error = "Kimodo generated a motion this skeleton does not fit.";
    return result;
  }
  const auto count = static_cast<size_t>(frames);
  result.take =
      phKimodoTake(_impl->skeleton, count,
                   {rotations, count * static_cast<size_t>(joints) * 4},
                   {roots, count * 3}, kFps);
  if (result.take.frameCount() == 0)
    result.error = "Kimodo generated a motion this skeleton does not fit.";
  return result;
}
