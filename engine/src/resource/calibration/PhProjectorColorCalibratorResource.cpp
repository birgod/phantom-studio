#include "resource/calibration/PhProjectorColorCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhImage.hpp"
#include "device/sensor/PhCameraCapture.hpp"
#include "device/sensor/PhSensor.hpp"
#include "device/sensor/PhSensors.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceClaim.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/calibration/PhTestPatternResource.hpp"
#include "resource/color/PhColorLutResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <mutex>
#include <thread>

namespace {

constexpr int kFewestPixels = 32;
constexpr int kEdge = 2;              // camera pixels kept off the lit edge
constexpr float kMostClipped = 0.02f; // of white's pixels at the top

const char *const kChannels[3] = {"red", "green", "blue"};

// Where the projector lights, less a margin off its edge: what changes between
// black and white by more than `contrast` levels.
std::vector<uint8_t> litArea(const PhImage &black, const PhImage &white,
                             float contrast) {
  const int width = black.width();
  const int height = black.height();
  std::vector<uint8_t> lit(static_cast<size_t>(width) * height, 0);
  for (size_t i = 0; i < lit.size(); ++i) {
    const uint8_t *dark = black.data() + i * 3;
    const uint8_t *light = white.data() + i * 3;
    const float rise =
        ((light[0] - dark[0]) + (light[1] - dark[1]) + (light[2] - dark[2])) /
        3.0f;
    lit[i] = rise >= contrast ? 1 : 0;
  }
  // Eroded: a pixel counts when all of a small square round it is lit, so a
  // pixel half on the edge of the projection is not averaged in.
  std::vector<uint8_t> across(lit.size(), 0);
  for (int y = 0; y < height; ++y)
    for (int x = kEdge; x < width - kEdge; ++x) {
      bool all = true;
      for (int dx = -kEdge; dx <= kEdge && all; ++dx)
        all = lit[static_cast<size_t>(y) * width + x + dx] != 0;
      across[static_cast<size_t>(y) * width + x] = all ? 1 : 0;
    }
  std::vector<uint8_t> kept(lit.size(), 0);
  for (int y = kEdge; y < height - kEdge; ++y)
    for (int x = 0; x < width; ++x) {
      bool all = true;
      for (int dy = -kEdge; dy <= kEdge && all; ++dy)
        all = across[static_cast<size_t>(y + dy) * width + x] != 0;
      kept[static_cast<size_t>(y) * width + x] = all ? 1 : 0;
    }
  return kept;
}

struct Mean {
  PhColor color;
  float clipped = 0.0f; // share of the pixels at the top in any channel
};

Mean meanOver(const PhImage &picture, const std::vector<uint8_t> &area) {
  double sum[3] = {0.0, 0.0, 0.0};
  size_t count = 0;
  size_t top = 0;
  for (size_t i = 0; i < area.size(); ++i) {
    if (!area[i])
      continue;
    const uint8_t *p = picture.data() + i * 3;
    for (int c = 0; c < 3; ++c)
      sum[c] += p[c];
    if (p[0] >= 254 || p[1] >= 254 || p[2] >= 254)
      ++top;
    ++count;
  }
  Mean mean;
  if (!count)
    return mean;
  const double scale = 1.0 / (255.0 * static_cast<double>(count));
  mean.color = PhColor(static_cast<float>(sum[0] * scale),
                       static_cast<float>(sum[1] * scale),
                       static_cast<float>(sum[2] * scale));
  mean.clipped = static_cast<float>(top) / static_cast<float>(count);
  return mean;
}

// The camera's picture with what is measured lit up green, for the preview.
std::shared_ptr<PhImage> tinted(const PhImage &rgba,
                                const std::vector<uint8_t> &area, int width,
                                int height) {
  auto out =
      std::make_shared<PhImage>(rgba.width(), rgba.height(), rgba.format());
  std::copy_n(rgba.data(), rgba.totalBytes(), out->data());
  if (rgba.width() != width || rgba.height() != height ||
      rgba.format() != PhPixelFormat::RGBA8)
    return out;
  for (size_t i = 0; i < area.size(); ++i)
    if (area[i]) {
      uint8_t *p = out->data() + i * 4;
      p[0] = static_cast<uint8_t>(p[0] * 0.6f);
      p[1] = static_cast<uint8_t>(p[1] * 0.6f + 0.4f * 255.0f);
      p[2] = static_cast<uint8_t>(p[2] * 0.6f);
    }
  return out;
}

std::string describe(const PhProjectorColorModel &model, size_t colours,
                     int pixels) {
  std::string out = std::format(
      "{} colours over {} camera pixels. Curves: red {:.2f}, green {:.2f}, "
      "blue {:.2f}.",
      colours, pixels, model.channelGamma(0), model.channelGamma(1),
      model.channelGamma(2));
  const float surplus = model.whiteSurplus();
  if (surplus > 0.03f)
    out += std::format(" White is {:.0f}% more than its channels together "
                       "(a white segment): bright colours lose some to "
                       "keep grey even.",
                       100.0f * surplus);
  else if (surplus < -0.03f)
    out += std::format(" White is {:.0f}% less than its channels together.",
                       -100.0f * surplus);
  return out;
}

} // namespace

struct PhProjectorColorCalibratorResource::Impl {
  PhProjectorColorCalibratorResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Picture");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> camera;
  std::string sensor;
  PhRef<PhTestPatternResource> pattern;
  float settle = 0.0f;
  float measuredSettle = 0.0f;
  int framesPerStep = 4;
  float minContrast = 15.0f;
  int rampLevels = 9;
  int gridLevels = 3;
  float cameraGamma = 2.2f;
  float targetGamma = 2.2f;
  std::vector<std::shared_ptr<PhProjectorColorCalibratorResource>> matchWith;
  bool matchBlack = false;
  int lutSize = 33;
  std::string lutPath;
  std::vector<PhColorPatch> patches;
  int measuredPixels = 0;
  std::string result;
  std::vector<uint8_t> area;
  int areaWidth = 0;
  int areaHeight = 0;

  std::jthread preview;
  std::jthread measurer;
  std::atomic<bool> measuring{false};
  std::atomic<float> progress{0.0f};
  std::atomic<uint64_t> measured{0};

  void say(PhDiagnostic diagnostic) {
    owner->status().report(std::move(diagnostic));
  }

  std::shared_ptr<PhCameraSensor> findPicture() {
    std::lock_guard lock(mutex);
    auto *device = camera.get();
    return device ? device->find<PhCameraSensor>(sensor) : nullptr;
  }

  bool runMeasure(const std::stop_token &stop) {
    PhResourceClaim<PhSensorSourceResource> holding;
    PhRef<PhTestPatternResource> patternRef;
    int frames;
    float wait;
    float contrast;
    std::vector<PhColor> plan;
    int latticeLevels;
    float gamma;
    {
      std::lock_guard lock(mutex);
      holding.set(camera.shared());
      patternRef = pattern;
      frames = framesPerStep;
      wait = settle;
      contrast = minContrast;
      plan = phProjectorColorRamps(rampLevels);
      latticeLevels = gridLevels;
      gamma = cameraGamma;
    }
    auto *shown = patternRef.get();
    if (!holding.get()) {
      say(PhDiagnostic::info("Choose a camera."));
      return false;
    }
    if (!shown) {
      say(PhDiagnostic::info("Choose a Test Pattern, and show it through the "
                             "projector's output."));
      return false;
    }
    holding.setActive(true);
    const auto picture = findPicture();
    if (!picture) {
      holding.setActive(false);
      say(PhDiagnostic::error("This camera has no such picture."));
      return false;
    }
    const PhTestPatternKind wasKind = shown->getPattern();
    const PhColor wasColor = shown->getColor();
    const auto putBack = [&] {
      shown->setColor(wasColor);
      shown->setPattern(wasKind);
      holding.setActive(false);
    };
    shown->setPattern(PhTestPatternKind::Color);

    if (wait <= 0.0f) {
      say(PhDiagnostic::info(
          "Measuring how long the projector and camera take."));
      wait = phMeasureCameraSettle(stop, *picture, [&](bool light) {
        const float level = light ? 1.0f : 0.0f;
        shown->setColor(PhColor(level, level, level));
      });
      if (stop.stop_requested()) {
        putBack();
        say(PhDiagnostic::info("Stopped."));
        return false;
      }
      if (wait < 0.0f) {
        putBack();
        say(PhDiagnostic::error(
            "Showing white changed nothing in the camera's picture. Is the "
            "Test Pattern on the projector's output, and the camera looking "
            "at where it falls?"));
        return false;
      }
      {
        std::lock_guard lock(mutex);
        measuredSettle = wait;
      }
      owner->notifyPropertyChanged("measuredSettle");
    }

    std::vector<PhColorPatch> found;
    std::vector<uint8_t> lit;
    std::shared_ptr<const PhImage> black;
    int width = 0;
    int height = 0;
    int pixels = 0;
    const size_t ramps = plan.size();
    // The lattice is placed by what the ramps found, so its colours are known
    // only once they are measured; how many there will be is known now.
    const size_t total =
        ramps +
        static_cast<size_t>(latticeLevels * latticeLevels * latticeLevels) - 5;
    for (size_t i = 0; i < plan.size() || i == ramps; ++i) {
      if (i == ramps) {
        std::string why;
        const auto first = PhProjectorColorModel::fit(found, gamma, &why);
        if (!first.isValid()) {
          putBack();
          say(PhDiagnostic::error(
              std::format("Could not make sense of the ramps: {}.", why)));
          return false;
        }
        const auto lattice = phProjectorColorLattice(first, latticeLevels);
        plan.insert(plan.end(), lattice.begin(), lattice.end());
      }
      say(PhDiagnostic::info(
          std::format("Measuring: {} of {}.", i + 1, total)));
      shown->setColor(plan[i]);
      std::this_thread::sleep_for(std::chrono::duration<float>(wait));
      const auto taken =
          phAverageCameraFrames(stop, *picture, frames, PhPixelFormat::RGB8);
      if (!taken) {
        putBack();
        say(stop.stop_requested()
                ? PhDiagnostic::info("Stopped.")
                : PhDiagnostic::error("The camera stopped sending pictures."));
        return false;
      }
      if (i == 0) {
        black = taken;
        width = taken->width();
        height = taken->height();
        continue;
      }
      if (taken->width() != width || taken->height() != height) {
        putBack();
        say(PhDiagnostic::warning(
            "The camera's picture changed size while measuring."));
        return false;
      }
      if (i == 1) {
        lit = litArea(*black, *taken, contrast);
        pixels = static_cast<int>(std::ranges::count(lit, uint8_t(1)));
        if (pixels < kFewestPixels) {
          putBack();
          say(PhDiagnostic::error(
              "The projector lights too little of the camera's picture to "
              "measure: point the camera at where it lands, or lower Min "
              "Contrast."));
          return false;
        }
        found.push_back({plan[0], meanOver(*black, lit).color});
      }
      const Mean mean = meanOver(*taken, lit);
      if (i == 1 && mean.clipped > kMostClipped) {
        putBack();
        say(PhDiagnostic::error(
            std::format("White is at the top of the camera's range in {:.0f}% "
                        "of what it sees: lower its exposure and measure "
                        "again.",
                        100.0f * mean.clipped)));
        return false;
      }
      found.push_back({plan[i], mean.color});
      progress = static_cast<float>(i + 1) / static_cast<float>(total);
      owner->notifyPropertyChanged("progress");
    }
    putBack();

    std::string error;
    const PhProjectorColorModel fitted =
        PhProjectorColorModel::fit(found, gamma, &error);
    if (!fitted.isValid()) {
      say(PhDiagnostic::error(
          std::format("Could not make sense of it: {}.", error)));
      return false;
    }
    const std::string said = describe(fitted, found.size(), pixels);
    {
      std::lock_guard lock(mutex);
      patches = std::move(found);
      measuredPixels = pixels;
      result = said;
      area = std::move(lit);
      areaWidth = width;
      areaHeight = height;
    }
    ++measured;
    say(PhDiagnostic::ok("Measured. Bake LUT writes the table."));
    owner->notifyPropertyChanged("measurements");
    owner->notifyPropertyChanged("result");
    return true;
  }

  void runPreview(std::stop_token stop) {
    PhThread::setCurrentThreadName("Projector Color");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    uint64_t seen = 0;
    while (!stop.stop_requested()) {
      const auto picture = findPicture();
      if (!picture) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      const uint64_t count = picture->frameCount();
      if (count == seen) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      seen = count;
      const auto frame = picture->latest();
      if (!frame || !frame->image)
        continue;
      const auto rgba = phSensorPicture(*frame, {});
      if (!rgba)
        continue;
      PhCameraFrame out;
      out.stamp = frame->stamp;
      out.intrinsics = frame->intrinsics;
      {
        std::lock_guard lock(mutex);
        out.image = !area.empty() && !measuring
                        ? tinted(*rgba, area, areaWidth, areaHeight)
                        : std::const_pointer_cast<PhImage>(rgba);
      }
      output->publish(std::move(out));
      owner->setStreaming(true);
    }
    owner->setStreaming(false);
  }
};

PhProjectorColorCalibratorResource::PhProjectorColorCalibratorResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->output});
  status().info("Not measured.");
}

PhProjectorColorCalibratorResource::~PhProjectorColorCalibratorResource() {
  cancelMeasure();
  if (_impl->measurer.joinable())
    _impl->measurer.join();
  if (_impl->preview.joinable()) {
    _impl->preview.request_stop();
    _impl->preview.join();
  }
}

PhRef<PhSensorSourceResource>
PhProjectorColorCalibratorResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->camera.shared();
}

void PhProjectorColorCalibratorResource::setCamera(
    PhRef<PhSensorSourceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera = camera.shared();
  }
  notifyPropertyChanged("camera");
}

const std::string &PhProjectorColorCalibratorResource::getSensor() const {
  return _impl->sensor;
}

void PhProjectorColorCalibratorResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhProjectorColorCalibratorResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->camera.get();
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

PhRef<PhTestPatternResource>
PhProjectorColorCalibratorResource::getPattern() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pattern;
}

void PhProjectorColorCalibratorResource::setPattern(
    PhRef<PhTestPatternResource> pattern) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->pattern = std::move(pattern);
  }
  notifyPropertyChanged("pattern");
}

#define PH_COLOR_FIELD(Type, Getter, Setter, member, name, limit)              \
  Type PhProjectorColorCalibratorResource::Getter() const {                    \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhProjectorColorCalibratorResource::Setter(Type value) {                \
    value = limit;                                                             \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_COLOR_FIELD(float, getSettle, setSettle, settle, "settle",
               std::max(value, 0.0f))
PH_COLOR_FIELD(int, getFramesPerStep, setFramesPerStep, framesPerStep,
               "framesPerStep", std::clamp(value, 1, 32))
PH_COLOR_FIELD(float, getMinContrast, setMinContrast, minContrast,
               "minContrast", std::max(value, 1.0f))
PH_COLOR_FIELD(int, getRampLevels, setRampLevels, rampLevels, "rampLevels",
               std::clamp(value, 2, 64))
PH_COLOR_FIELD(int, getGridLevels, setGridLevels, gridLevels, "gridLevels",
               std::clamp(value, 2, 9))
PH_COLOR_FIELD(float, getCameraGamma, setCameraGamma, cameraGamma,
               "cameraGamma", std::clamp(value, 0.2f, 5.0f))
PH_COLOR_FIELD(float, getTargetGamma, setTargetGamma, targetGamma,
               "targetGamma", std::clamp(value, 0.2f, 5.0f))
PH_COLOR_FIELD(bool, getMatchBlack, setMatchBlack, matchBlack, "matchBlack",
               value)
PH_COLOR_FIELD(int, getLutSize, setLutSize, lutSize, "lutSize",
               std::clamp(value, 2, 65))
PH_COLOR_FIELD(int, getMeasuredPixels, setMeasuredPixels, measuredPixels,
               "measuredPixels", std::max(value, 0))

#undef PH_COLOR_FIELD

float PhProjectorColorCalibratorResource::getMeasuredSettle() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->measuredSettle;
}

std::vector<std::shared_ptr<PhProjectorColorCalibratorResource>>
PhProjectorColorCalibratorResource::getMatchWith() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->matchWith;
}

void PhProjectorColorCalibratorResource::setMatchWith(
    const std::vector<std::shared_ptr<PhProjectorColorCalibratorResource>>
        &others) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->matchWith = others;
  }
  notifyPropertyChanged("matchWith");
}

const std::string &PhProjectorColorCalibratorResource::getLutPath() const {
  return _impl->lutPath;
}

void PhProjectorColorCalibratorResource::setLutPath(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lutPath = path;
  }
  notifyPropertyChanged("lutPath");
}

std::vector<PhColorPatch>
PhProjectorColorCalibratorResource::getPatches() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->patches;
}

void PhProjectorColorCalibratorResource::setPatches(
    const std::vector<PhColorPatch> &patches) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->patches = patches;
    _impl->area.clear();
  }
  std::string error;
  const auto fitted = model(&error);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->result =
        patches.empty() ? std::string()
        : fitted.isValid()
            ? describe(fitted, patches.size(), _impl->measuredPixels)
            : "What was measured does not make sense: " + error + ".";
  }
  notifyPropertyChanged("measurements");
  notifyPropertyChanged("result");
}

std::vector<float> PhProjectorColorCalibratorResource::getMeasurements() const {
  std::vector<float> out;
  for (const PhColorPatch &patch : getPatches())
    out.insert(out.end(), {patch.shown.r, patch.shown.g, patch.shown.b,
                           patch.seen.r, patch.seen.g, patch.seen.b});
  return out;
}

void PhProjectorColorCalibratorResource::setMeasurements(
    const std::vector<float> &values) {
  std::vector<PhColorPatch> patches;
  for (size_t i = 0; i + 5 < values.size(); i += 6)
    patches.push_back({PhColor(values[i], values[i + 1], values[i + 2]),
                       PhColor(values[i + 3], values[i + 4], values[i + 5])});
  setPatches(patches);
}

PhProjectorColorModel
PhProjectorColorCalibratorResource::model(std::string *error) const {
  std::vector<PhColorPatch> patches;
  float gamma;
  {
    std::lock_guard lock(_impl->mutex);
    patches = _impl->patches;
    gamma = _impl->cameraGamma;
  }
  if (patches.empty()) {
    if (error)
      *error = "not measured";
    return {};
  }
  return PhProjectorColorModel::fit(patches, gamma, error);
}

namespace {

// This one and those it matches with, in that order, without repeats.
std::vector<PhProjectorColorCalibratorResource *>
groupOf(const PhProjectorColorCalibratorResource &self) {
  std::vector<PhProjectorColorCalibratorResource *> group = {
      const_cast<PhProjectorColorCalibratorResource *>(&self)};
  for (const auto &other : self.getMatchWith())
    if (other && std::ranges::find(group, other.get()) == group.end())
      group.push_back(other.get());
  return group;
}

// The targets of a group, one each. False, with the reason, when they cannot
// be made to agree.
bool targetsOf(const std::vector<PhProjectorColorCalibratorResource *> &group,
               std::vector<PhProjectorColorModel> &models,
               std::vector<PhProjectorColorTarget> &targets,
               std::string *error) {
  const auto &self = *group.front();
  models.clear();
  for (const auto *member : group) {
    std::string why;
    models.push_back(member->model(&why));
    if (!models.back().isValid()) {
      if (error)
        *error = member == &self ? "Measure first (" + why + ")."
                                 : std::format("{} has not been measured ({}).",
                                               member->getName(), why);
      return false;
    }
  }
  if (group.size() == 1) {
    targets = {phOwnColorTarget(models.front(), self.getTargetGamma())};
    return true;
  }
  const auto camera = self.getCamera().get();
  for (const auto *member : group)
    if (member->getCamera().get() != camera) {
      if (error)
        *error = std::format(
            "{} was measured by another camera: projectors are matched "
            "through one camera, its exposure unchanged.",
            member->getName());
      return false;
    }
  std::vector<const PhProjectorColorModel *> pointers;
  for (const auto &model : models)
    pointers.push_back(&model);
  std::string why;
  targets = phMatchColorTargets(pointers, self.getMatchBlack(),
                                self.getTargetGamma(), &why);
  if (targets.empty()) {
    if (error)
      *error = "They cannot be matched: " + why + ".";
    return false;
  }
  return true;
}

} // namespace

bool PhProjectorColorCalibratorResource::target(PhProjectorColorTarget &out,
                                                std::string *error) const {
  std::vector<PhProjectorColorModel> models;
  std::vector<PhProjectorColorTarget> targets;
  if (!targetsOf(groupOf(*this), models, targets, error))
    return false;
  out = targets.front();
  return true;
}

PhColorLut
PhProjectorColorCalibratorResource::makeLut(std::string *error) const {
  std::vector<PhProjectorColorModel> models;
  std::vector<PhProjectorColorTarget> targets;
  if (!targetsOf(groupOf(*this), models, targets, error))
    return {};
  return phProjectorColorLut(models.front(), targets.front(), getLutSize());
}

bool PhProjectorColorCalibratorResource::measure(
    std::function<void(bool)> done) {
  if (_impl->measuring.exchange(true))
    return false;
  if (_impl->measurer.joinable())
    _impl->measurer.join();
  _impl->progress = 0.0f;
  _impl->measurer = std::jthread(
      [impl = _impl.get(), done = std::move(done)](std::stop_token stop) {
        PhThread::setCurrentThreadName("Measuring");
        const bool worked = impl->runMeasure(stop);
        if (done)
          done(worked);
        impl->measuring = false;
      });
  return true;
}

bool PhProjectorColorCalibratorResource::measureAndWait() {
  const uint64_t before = _impl->measured;
  if (!measure())
    return false;
  _impl->measurer.join();
  return _impl->measured != before;
}

void PhProjectorColorCalibratorResource::cancelMeasure() {
  _impl->measurer.request_stop();
}

bool PhProjectorColorCalibratorResource::isMeasuring() const {
  return _impl->measuring;
}

float PhProjectorColorCalibratorResource::getProgress() const {
  return _impl->progress;
}

std::string
PhProjectorColorCalibratorResource::writeLut(const PhColorLut &lut) {
  namespace fs = std::filesystem;
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  fs::path file;
  const std::string chosen = getLutPath();
  if (!chosen.empty()) {
    file = PhFilePath::resolve(chosen);
  } else {
    const std::string own = assets ? assets->pathForId(getId()) : "";
    if (own.empty()) {
      _impl->say(PhDiagnostic::error(
          "This asset is not in the project: set LUT Path."));
      return {};
    }
    const fs::path asset = PhFilePath::fromUtf8(own);
    file = asset.parent_path() /
           PhFilePath::fromUtf8(PhFilePath::toUtf8(asset.stem()) + " LUT.cube");
  }
  const std::string path = PhFilePath::toUtf8(file);
  PhFile::makePath(PhFilePath::toUtf8(file.parent_path()));
  PhFile out(path);
  if (!out.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text) ||
      !out.write(lut.toCube())) {
    _impl->say(PhDiagnostic::error(std::format("Could not write {}.", path)));
    return {};
  }
  out.close();

  // Brought in as an asset where it lies -- the same one each time, so a
  // Color Adjust that uses it keeps it -- and put straight into the one open.
  if (assets && assets->isWritable(path)) {
    std::error_code ec;
    const fs::path root =
        fs::weakly_canonical(PhFilePath::assetsRoot(), ec).lexically_normal();
    const fs::path where = fs::weakly_canonical(file, ec).lexically_normal();
    const auto [rootEnd, _] =
        std::mismatch(root.begin(), root.end(), where.begin(), where.end());
    if (!PhFilePath::assetsRoot().empty() && rootEnd == root.end()) {
      const PhImportResult imported = assets->importAsset(
          path, PhFilePath::toUtf8(file.parent_path()), PhAssetMode::Copy);
      auto *resources =
          PhEngine::getInstance().findSubsystem<PhResourceServer>();
      if (imported.succeeded && resources && !imported.mainAssetId.empty())
        if (const auto live = std::dynamic_pointer_cast<PhColorLutResource>(
                resources->getById(imported.mainAssetId)))
          live->setLut(lut);
    }
  }
  return path;
}

bool PhProjectorColorCalibratorResource::bakeLut() {
  const auto group = groupOf(*this);
  std::vector<PhProjectorColorModel> models;
  std::vector<PhProjectorColorTarget> targets;
  std::string error;
  if (!targetsOf(group, models, targets, &error)) {
    _impl->say(PhDiagnostic::error(error));
    return false;
  }
  std::vector<std::string> written;
  for (size_t i = 0; i < group.size(); ++i) {
    const PhColorLut lut =
        phProjectorColorLut(models[i], targets[i], getLutSize());
    const std::string path = group[i]->writeLut(lut);
    if (path.empty()) {
      if (group[i] != this)
        _impl->say(PhDiagnostic::error(
            std::format("Could not write {}'s table: {}", group[i]->getName(),
                        group[i]->getStatus().message)));
      return false;
    }
    written.push_back(PhFilePath::toUtf8(
        std::filesystem::path(PhFilePath::fromUtf8(path)).filename()));
  }
  std::string names;
  for (const std::string &name : written)
    names += (names.empty() ? "" : ", ") + name;
  if (group.size() == 1) {
    _impl->say(PhDiagnostic::ok(std::format(
        "Wrote {}. Put it in the Color Adjust before the projector.", names)));
  } else {
    const auto own = models.front().white();
    double ownSize = 0.0;
    double matchedSize = 0.0;
    for (int r = 0; r < 3; ++r) {
      ownSize += own[r];
      matchedSize += targets.front().white[r] - targets.front().black[r];
    }
    _impl->say(PhDiagnostic::ok(std::format(
        "Wrote {}: {} projectors to one white, {:.0f}% of this one's own.",
        names, group.size(),
        ownSize > 0.0 ? 100.0 * matchedSize / ownSize : 0.0)));
  }
  return true;
}

void PhProjectorColorCalibratorResource::clearMeasurements() {
  setPatches({});
  _impl->say(PhDiagnostic::info("Cleared."));
}

std::string PhProjectorColorCalibratorResource::getResult() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->result;
}

void PhProjectorColorCalibratorResource::onEnable() {
  _impl->preview = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->runPreview(stop); });
}

void PhProjectorColorCalibratorResource::onDisable() {
  if (_impl->preview.joinable()) {
    _impl->preview.request_stop();
    _impl->preview.join();
  }
}

std::vector<PhProcedureStep>
PhProjectorColorCalibratorResource::getSteps() const {
  const bool setUp = getCamera().get() && getPattern().get();
  const bool measured = !getMeasurements().empty();
  return {
      {"setup",
       "Camera and Pattern",
       "The camera, its exposure and white balance fixed, and the Test "
       "Pattern the projector shows.",
       phProcedureState(true, setUp),
       {},
       {}},
      {"measure",
       "Measure",
       "Shows colours and reads what the camera sees of them.",
       phProcedureState(setUp, measured),
       {},
       {}},
      {"bake",
       "Bake LUT",
       "Writes the LUT that corrects this projector (and those matched with "
       "it), for a Color Adjust in front of it.",
       phProcedureState(measured, !getResult().empty()),
       {},
       {}},
  };
}

PH_REGISTRATION {
  using R = PhProjectorColorCalibratorResource;
  PhType<R>("ProjectorColorCalibratorResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcedureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "palette")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Projector Color Calibrator"))
      .method("getSensorListStr", &R::getSensorListStr)
      .property("camera", &R::getCamera, &R::setCamera)
      .meta(PhMeta::Description,
            "The camera that sees where the projector lands. Fix its exposure "
            "and white balance first: what it sees is all that is measured.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property(
          "sensor", [](const R &r) { return r.getSensor(); },
          [](R &r, const std::string &v) { r.setSensor(v); })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The camera's picture. Empty is its first.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("pattern", &R::getPattern, &R::setPattern)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The Test Pattern shown through the projector's output, which "
            "this goes through the colours of by itself.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("settle", &R::getSettle, &R::setSettle)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds to wait after each colour, for it to have left the "
            "projector and reached the camera. 0 measures it.")
      .meta(PhMeta::ProcedureStep, "measure")
      .readonly_property("measuredSettle", &R::getMeasuredSettle)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "measure")
      .property("framesPerStep", &R::getFramesPerStep, &R::setFramesPerStep)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 32)
      .meta(PhMeta::Description,
            "Pictures averaged for each colour, against the camera's grain.")
      .meta(PhMeta::ProcedureStep, "measure")
      .property("minContrast", &R::getMinContrast, &R::setMinContrast)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Description,
            "How many levels white has to be above black for a camera pixel "
            "to be measured.")
      .meta(PhMeta::ProcedureStep, "measure")
      .property("rampLevels", &R::getRampLevels, &R::setRampLevels)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 64)
      .meta(PhMeta::Description,
            "Steps of each channel shown alone: what its curve is found from.")
      .meta(PhMeta::ProcedureStep, "measure")
      .property("gridLevels", &R::getGridLevels, &R::setGridLevels)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 9)
      .meta(PhMeta::Description,
            "Steps a side of the lattice of mixed colours: what is found of "
            "how the channels mix (a white segment, light leaking between "
            "them). 2 is the corners; each more is many more colours.")
      .meta(PhMeta::ProcedureStep, "measure")
      .property("cameraGamma", &R::getCameraGamma, &R::setCameraGamma)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Min, 0.2f)
      .meta(PhMeta::Max, 5.0f)
      .meta(PhMeta::Description,
            "The camera's own curve, undone before anything is measured: 1 "
            "for one that reads light linearly (raw, a machine vision camera "
            "set so), about 2.2 for one that sends video.")
      .meta(PhMeta::ProcedureStep, "measure")
      .property("targetGamma", &R::getTargetGamma, &R::setTargetGamma)
      .meta(PhMeta::Step, 0.05f)
      .meta(PhMeta::Min, 0.2f)
      .meta(PhMeta::Max, 5.0f)
      .meta(PhMeta::Description,
            "The curve the pictures are made for: 2.2 for what is made for a "
            "display.")
      .meta(PhMeta::ProcedureStep, "bake")
      .property("matchWith", &R::getMatchWith, &R::setMatchWith)
      .meta(PhMeta::RefElement, "ProjectorColorCalibratorResource")
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Other projectors' calibrators, measured by the same camera: Bake "
            "LUT then writes all of their tables, to one white.")
      .meta(PhMeta::ProcedureStep, "bake")
      .property("matchBlack", &R::getMatchBlack, &R::setMatchBlack)
      .meta(PhMeta::Description,
            "Also one black for all of them, the highest any has: what "
            "overlapping projectors need for their blacks not to show "
            "seams, at the cost of the darkest's black.")
      .meta(PhMeta::ProcedureStep, "bake")
      .property("lutSize", &R::getLutSize, &R::setLutSize)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 65)
      .meta(PhMeta::Description, "Entries a side of the table written.")
      .meta(PhMeta::ProcedureStep, "bake")
      .property(
          "lutPath", [](const R &r) { return r.getLutPath(); },
          [](R &r, const std::string &v) { r.setLutPath(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "Where the table is written (project:// works). Empty is beside "
            "this asset, named after it.")
      .property("measurements", &R::getMeasurements, &R::setMeasurements)
      .meta(PhMeta::EditorVisible, false)
      .property("measuredPixels", &R::getMeasuredPixels, &R::setMeasuredPixels)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isMeasuring", &R::isMeasuring)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("progress", &R::getProgress)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("result", &R::getResult)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "bake")
      .method("startMeasure", &R::startMeasure)
      .meta(PhMeta::AssetAction, "Measure")
      .meta(PhMeta::Description,
            "Shows each colour and reads what the camera sees. Nothing may "
            "move, and no other light change, until it is done.")
      .meta(PhMeta::ProcedureStep, "measure")
      .method("measureAndWait", &R::measureAndWait)
      .method("cancelMeasure", &R::cancelMeasure)
      .meta(PhMeta::AssetAction, "Stop")
      .meta(PhMeta::ProcedureStep, "measure")
      .method("bakeLut", &R::bakeLut)
      .meta(PhMeta::AssetAction, "Bake LUT")
      .meta(PhMeta::Description,
            "Writes the table (and those of Match With) and brings it into "
            "the project, for a Color Adjust before the projector.")
      .meta(PhMeta::ProcedureStep, "bake")
      .method("clearMeasurements", &R::clearMeasurements)
      .meta(PhMeta::AssetAction, "Clear")
      .meta(PhMeta::ProcedureStep, "measure");
}
