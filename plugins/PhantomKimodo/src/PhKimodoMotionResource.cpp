#include "PhKimodoMotionResource.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <codec/3d/PhBvh.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/PhResourceServer.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhKimodoDownload.hpp"
#include "PhKimodoRuntime.hpp"
#include "PhKimodoSettings.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>

namespace fs = std::filesystem;

// What a generation shares with the thread that runs it and the task that
// finishes it on the engine's thread. The resource may be gone by then:
// `owner` says whether it is still there to be told.
struct KimodoMotionJob {
  std::mutex mutex;
  PhKimodoMotionResource *owner = nullptr;
  PhDiagnostic status = PhDiagnostic::info("Not generated.");
};

struct PhKimodoMotionResource::Impl {
  std::string prompt;
  double seconds = 4.0;
  int seed = 0;
  int diffusionSteps = 0;
  std::vector<PhVector2f> waypoints;
  std::string motion;

  std::shared_ptr<KimodoMotionJob> job = std::make_shared<KimodoMotionJob>();
  std::jthread worker;
  std::atomic<bool> generating = false;
};

PhKimodoMotionResource::PhKimodoMotionResource()
    : _impl(std::make_unique<Impl>()) {
  _impl->job->owner = this;
}

PhKimodoMotionResource::~PhKimodoMotionResource() {
  {
    const std::lock_guard lock(_impl->job->mutex);
    _impl->job->owner = nullptr;
  }
  // A generation cannot be cut short: wait for the one running, so the
  // plugin is not unloaded under it.
  if (_impl->worker.joinable())
    _impl->worker.join();
}

const std::string &PhKimodoMotionResource::getPrompt() const {
  return _impl->prompt;
}
void PhKimodoMotionResource::setPrompt(const std::string &prompt) {
  if (_impl->prompt == prompt)
    return;
  _impl->prompt = prompt;
  markDirty();
  notifyPropertyChanged("prompt");
}

double PhKimodoMotionResource::getSeconds() const { return _impl->seconds; }
void PhKimodoMotionResource::setSeconds(double seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, 0.5, PhKimodoRuntime::kMaxSegmentSeconds);
  if (_impl->seconds == seconds)
    return;
  _impl->seconds = seconds;
  markDirty();
  notifyPropertyChanged("seconds");
}

int PhKimodoMotionResource::getSeed() const { return _impl->seed; }
void PhKimodoMotionResource::setSeed(int seed) {
  seed = std::max(0, seed);
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  markDirty();
  notifyPropertyChanged("seed");
}

std::vector<PhVector2f> PhKimodoMotionResource::getWaypoints() const {
  return _impl->waypoints;
}
void PhKimodoMotionResource::setWaypoints(std::vector<PhVector2f> waypoints) {
  if (_impl->waypoints == waypoints)
    return;
  _impl->waypoints = std::move(waypoints);
  markDirty();
  notifyPropertyChanged("waypoints");
}

int PhKimodoMotionResource::getDiffusionSteps() const {
  return _impl->diffusionSteps;
}
void PhKimodoMotionResource::setDiffusionSteps(int steps) {
  steps = std::max(0, steps);
  if (_impl->diffusionSteps == steps)
    return;
  _impl->diffusionSteps = steps;
  markDirty();
  notifyPropertyChanged("diffusionSteps");
}

const std::string &PhKimodoMotionResource::getMotion() const {
  return _impl->motion;
}
void PhKimodoMotionResource::setMotion(const std::string &assetPath) {
  if (_impl->motion == assetPath)
    return;
  _impl->motion = assetPath;
  markDirty();
  notifyPropertyChanged("motion");
}

PhDiagnostic PhKimodoMotionResource::getStatus() const {
  const std::lock_guard lock(_impl->job->mutex);
  return _impl->job->status;
}

bool PhKimodoMotionResource::isGenerating() const { return _impl->generating; }

namespace {
// One download at a time, whichever motion asked.
std::atomic<bool> gDownloading = false;
} // namespace

bool PhKimodoMotionResource::downloadModels() {
  const auto job = _impl->job;
  const auto say = [this, job](PhDiagnostic status) {
    {
      const std::lock_guard lock(job->mutex);
      job->status = std::move(status);
    }
    notifyPropertyChanged("status");
  };
  if (_impl->generating)
    return false;
  if (gDownloading.exchange(true)) {
    say(PhDiagnostic::warning("Kimodo's models are being downloaded already."));
    return false;
  }

  PhKimodoTextQuantization quantization = PhKimodoTextQuantization::Q8_0;
  if (const auto *s = PhSettingsServer::section<PhKimodoSettings>())
    quantization = s->textQuantization;
  const PhKimodoModelSet set = phKimodoModelSet(quantization);
  const fs::path directory = PhFilePath::fromUtf8(phKimodoModelDirectory());

  if (_impl->worker.joinable())
    _impl->worker.join();
  _impl->generating = true;
  notifyPropertyChanged("generating");
  say(PhDiagnostic::info("Downloading Kimodo's models..."));

  _impl->worker = std::jthread([job, set, directory] {
    const PhKimodoModelFile files[] = {set.motion, set.tokenizer, set.text};
    const char *names[] = {"the motion model", "the tokenizer",
                           "the text encoder"};
    uint64_t total = 0;
    for (const auto &file : files)
      total += file.bytes;
    uint64_t done = 0;
    std::string error;
    auto lastTold = std::chrono::steady_clock::now();
    for (size_t i = 0; i < std::size(files) && error.empty(); ++i) {
      error = phKimodoDownload(files[i], directory, [&](uint64_t received) {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastTold < std::chrono::milliseconds(500))
          return true;
        lastTold = now;
        const double gb = 1024.0 * 1024.0 * 1024.0;
        PhKimodoMotionResource *owner = nullptr;
        {
          const std::lock_guard lock(job->mutex);
          job->status = PhDiagnostic::info(std::format(
              "Downloading {}: {:.1f} of {:.1f} GB in all ({:.0f}%).", names[i],
              (done + received) / gb, total / gb,
              100.0 * (done + received) / total));
          owner = job->owner;
        }
        if (owner)
          owner->notifyPropertyChanged("status");
        return owner != nullptr; // the asset went away: stop
      });
      done += files[i].bytes;
    }
    // Forward slashes, as the settings write paths everywhere else.
    const auto settingsPath = [&](const PhKimodoModelFile &file) {
      std::string path = PhFilePath::toUtf8(phKimodoModelPath(file, directory));
      std::replace(path.begin(), path.end(), '\\', '/');
      return path;
    };
    const std::string motion = settingsPath(set.motion);
    const std::string text = settingsPath(set.text);

    // The settings are edited where the engine updates.
    PhEngine::getInstance().post([job, error, motion, text] {
      gDownloading = false;
      std::string status = error;
      if (status.empty()) {
        if (auto *settings =
                PhEngine::getInstance().findSubsystem<PhSettingsServer>()) {
          PhTypeInfo *type = PhTypeRegistry::getType<PhKimodoSettings>();
          settings->setValue(type, "motionModel", PhVariant(motion));
          settings->setValue(type, "textEncoder", PhVariant(text));
          settings->saveScope(PhSettingsScope::User);
        }
        status = "Kimodo's models are ready: Generate.";
      }
      const PhDiagnostic said = error.empty() ? PhDiagnostic::ok(status)
                                              : PhDiagnostic::error(status);
      PhKimodoMotionResource *owner = nullptr;
      {
        const std::lock_guard lock(job->mutex);
        job->status = said;
        owner = job->owner;
      }
      if (owner) {
        owner->_impl->generating = false;
        owner->notifyPropertyChanged("generating");
        owner->notifyPropertyChanged("status");
      }
    });
  });
  return true;
}

bool PhKimodoMotionResource::generateVariation() {
  if (_impl->generating)
    return false;
  std::random_device random;
  setSeed(static_cast<int>(random() % 1000000));
  return generate();
}

bool PhKimodoMotionResource::generate() {
  const auto job = _impl->job;
  const auto say = [this, job](PhDiagnostic status) {
    {
      const std::lock_guard lock(job->mutex);
      job->status = std::move(status);
    }
    notifyPropertyChanged("status");
  };
  if (_impl->generating)
    return false;

  // Where this asset is: the motion goes beside it, by its name.
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  const std::string assetPath = assets ? assets->pathForId(getId()) : "";
  if (assetPath.empty()) {
    say(PhDiagnostic::info(
        "Save this motion in the project first: the BVH goes beside it."));
    return false;
  }
  const fs::path self = PhFilePath::fromUtf8(assetPath);
  const std::string name = PhFilePath::toUtf8(self.stem());
  const std::string folder = PhFilePath::toUtf8(self.parent_path());

  PhKimodoRequest request;
  request.segments = phKimodoSegments(_impl->prompt, _impl->seconds);
  request.seed = static_cast<uint64_t>(_impl->seed);
  request.diffusionSteps = _impl->diffusionSteps;
  if (request.segments.empty()) {
    say(PhDiagnostic::info("Say what the motion is: one line per part."));
    return false;
  }
  if (!_impl->waypoints.empty()) {
    if (request.segments.size() > 1) {
      say(PhDiagnostic::warning(
          "Waypoints hold a motion of one part (one line) only, for now."));
      return false;
    }
    const double total = request.segments.front().seconds;
    const auto count = static_cast<double>(_impl->waypoints.size());
    for (size_t i = 0; i < _impl->waypoints.size(); ++i) {
      PhKimodoConstraint waypoint;
      waypoint.kind = PhKimodoConstraintKind::Root2d;
      waypoint.seconds = total * static_cast<double>(i + 1) / count;
      waypoint.root =
          PhVector3f(_impl->waypoints[i].x(), 0.0f, _impl->waypoints[i].y());
      request.constraints.push_back(waypoint);
    }
  }
  const PhKimodoConfig config = phKimodoConfig();
  // Written whole elsewhere, then put in place on the engine's thread.
  const fs::path staging = PhFilePath::cacheRoot() / "kimodo" / "out" / getId();
  const fs::path staged = staging / "motion.bvh";

  if (_impl->worker.joinable())
    _impl->worker.join();
  _impl->generating = true;
  notifyPropertyChanged("generating");
  say(PhDiagnostic::info(std::format("Generating {} part{}...",
                                     request.segments.size(),
                                     request.segments.size() == 1 ? "" : "s")));

  _impl->worker = std::jthread([job, config, request, staging, staged, name,
                                folder, current = _impl->motion] {
    const auto started = std::chrono::steady_clock::now();
    const PhKimodoResult result =
        PhKimodoRuntime::instance()->generate(config, request);
    std::string error = result.error;
    if (error.empty()) {
      std::error_code ignored;
      fs::create_directories(staged.parent_path(), ignored);
      std::ofstream out(staged, std::ios::binary | std::ios::trunc);
      out << phEncodeBvh(result.take);
      if (!out)
        error = "Could not write " + PhFilePath::toUtf8(staged) + ".";
    }
    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - started)
                               .count();
    const size_t frames = result.take.frameCount();

    // The rest where assets are edited.
    PhEngine::getInstance().post([job, error, staging, staged, name, folder,
                                  current, seconds, frames] {
      std::string status = error;
      std::string motion = current;
      if (status.empty()) {
        auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
        const PhAsset *existing =
            assets && !current.empty()
                ? assets->getByPath(PhFilePath::resolveString(current))
                : nullptr;
        if (existing) {
          // Again: the same asset, its file rewritten and reread.
          std::error_code failed;
          fs::copy_file(staged, PhFilePath::resolve(existing->source),
                        fs::copy_options::overwrite_existing, failed);
          if (failed) {
            status = "Could not rewrite the motion: " + failed.message();
          } else if (auto *resources = PhEngine::getInstance()
                                           .findSubsystem<PhResourceServer>()) {
            if (auto resource = resources->getById(existing->id))
              resources->queueReload(*resource);
          }
        } else if (assets) {
          // A name of its own: the file importer names the .asset after the
          // file, and "<name>.asset" is this motion's.
          const std::string base =
              assets->uniqueAssetBaseName(folder, name + " Motion");
          const fs::path named = staging / PhFilePath::fromUtf8(base + ".bvh");
          std::error_code failed;
          fs::copy_file(staged, named, fs::copy_options::overwrite_existing,
                        failed);
          const PhImportResult imported =
              failed ? PhImportResult::failure()
                     : assets->importAsset(PhFilePath::toUtf8(named), folder,
                                           PhAssetMode::Copy);
          if (imported.succeeded && !imported.assets.empty())
            motion = PhFilePath::shorten(imported.assets.front().assetPath);
          else
            status = "Could not import the motion into the project.";
        }
      }
      const bool failed = !status.empty();
      if (!failed)
        status = std::format("{} frames in {:.0f} s.", frames, seconds);
      const PhDiagnostic said =
          failed ? PhDiagnostic::error(status) : PhDiagnostic::ok(status);

      // The owner goes only on this thread, so it outlives the lock; told
      // without it, as whoever listens reads the status back.
      PhKimodoMotionResource *owner = nullptr;
      {
        const std::lock_guard lock(job->mutex);
        job->status = said;
        owner = job->owner;
      }
      if (owner) {
        owner->setMotion(motion);
        owner->_impl->generating = false;
        owner->notifyPropertyChanged("generating");
        owner->notifyPropertyChanged("status");
      }
    });
  });
  return true;
}

PH_REGISTRATION {
  PhType<PhKimodoMotionResource>("KimodoMotionResource")
      .module("Kimodo")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Animation")
      .type_meta(PhMeta::AssetIcon, "walk")
      .type_meta("label", std::string("Kimodo Motion"))
      .type_meta(PhMeta::Description,
                 "A motion described in words. Generate writes it beside "
                 "this asset as a BVH of the same name, to drop into a scene "
                 "and retarget onto a humanoid.")
      .property("prompt", &PhKimodoMotionResource::getPrompt,
                &PhKimodoMotionResource::setPrompt)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "What happens, in English: one line per part, each continuing "
            "from the one before (\"a person walks forward\", then \"the "
            "person stops and waves\").")
      .property("seconds", &PhKimodoMotionResource::getSeconds,
                &PhKimodoMotionResource::setSeconds)
      .meta(PhMeta::Min, 0.5)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description, "How long each part lasts (at most 10 s).")
      .property("seed", &PhKimodoMotionResource::getSeed,
                &PhKimodoMotionResource::setSeed)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The same seed and words make the same motion; Generate "
            "Variation picks another.")
      .property("diffusionSteps", &PhKimodoMotionResource::getDiffusionSteps,
                &PhKimodoMotionResource::setDiffusionSteps)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "Denoising steps: more is finer and slower, in proportion. 0: the "
            "Kimodo settings'.")
      .property("waypoints", &PhKimodoMotionResource::getWaypoints,
                &PhKimodoMotionResource::setWaypoints)
      .meta(PhMeta::Description,
            "Where the figure passes on the ground (x, z each, metres): it "
            "starts at the origin facing -Z and reaches them evenly in time, "
            "the last at the end. A motion of one line only.")
      .property("motion", &PhKimodoMotionResource::getMotion,
                &PhKimodoMotionResource::setMotion)
      .meta(PhMeta::Description,
            "The BVH asset Generate writes (and rewrites).")
      .readonly_property("status", &PhKimodoMotionResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("generating", &PhKimodoMotionResource::isGenerating)
      .meta(PhMeta::Transient, true)
      .method("generate", &PhKimodoMotionResource::generate)
      .meta(PhMeta::AssetAction, "Generate")
      .meta(PhMeta::Description,
            "Generates the motion in the background; status says how it "
            "went.")
      .method("generateVariation", &PhKimodoMotionResource::generateVariation)
      .meta(PhMeta::AssetAction, "Generate Variation")
      .meta(PhMeta::Description, "Generate, with a new seed.")
      .method("downloadModels", &PhKimodoMotionResource::downloadModels)
      .meta(PhMeta::AssetAction, "Download Models")
      .meta(PhMeta::Description,
            "Downloads Kimodo's weights from Hugging Face (6-9 GB, checked "
            "against their published SHA-256) and sets the Kimodo settings "
            "to them. The motion model is NVIDIA's (Open Model License); the "
            "text encoder is built with Meta Llama 3 and its licence "
            "applies.");
}
