#include "PhCameraRigResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhCameraRig.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhPanoramaStitcher.hpp"
#include "PhQuaternion.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhSensor.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhVideoFramePool.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kLongestWaitForPictures = 5.0; // seconds
constexpr int64_t kOldestPictureNs = 1'000'000'000;
constexpr int64_t kClockCameraQuietNs = 250'000'000;
constexpr double kBetweenExposureMeasures = 0.5;
constexpr float kExposureFollow = 0.25f;
// Of what one capture adds for two cameras, and of all that is kept for them.
constexpr size_t kMostPerOverlap = 2000;
constexpr int kFloatsPerMatch = 6;

double secondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

PhCalibrationServer *calibrationServer() {
  return PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
}

} // namespace

struct PhCameraRigResource::Impl {
  PhCameraRigResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Panorama");

  mutable std::mutex mutex;
  std::vector<PhResourceClaim<PhDeviceResource>> cameras;
  std::vector<std::shared_ptr<PhLensCalibratorResource>> lenses;
  std::string sensor;
  PhSharedRef<PhCalibrationBoardResource> board;
  float tolerance = 1.0f;
  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  int outputHeight = 1024;
  PhVector3f orientation = PhVector3f(0.0f, 0.0f, 0.0f);
  float maxAngle = 0.0f;
  float seamSharpness = 4.0f;
  bool matchExposure = true;
  std::vector<float> matches;
  std::vector<int> pictureSizes;
  std::vector<float> rotations;
  std::string status = "Not solved.";
  std::string report;
  float rmsDegrees = 0.0f;
  bool active = false;

  std::jthread worker;
  std::jthread job;
  std::atomic<bool> busy{false};

  void say(const std::string &text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = text;
    }
    owner->notifyPropertyChanged("status");
  }

  std::vector<std::shared_ptr<PhCameraSensor>> findPictures() {
    std::lock_guard lock(mutex);
    std::vector<std::shared_ptr<PhCameraSensor>> found;
    found.reserve(cameras.size());
    for (const auto &camera : cameras)
      found.push_back(camera ? camera->find<PhCameraSensor>(sensor) : nullptr);
    return found;
  }

  // What each camera shows now, in RGBA8 or RGB8, once they all have shown
  // something since this was asked. Null for those that had not in time.
  std::vector<std::shared_ptr<const PhCameraFrame>>
  nextFrames(const std::stop_token &stop) {
    const auto sensors = findPictures();
    std::vector<uint64_t> seen;
    for (const auto &picture : sensors)
      seen.push_back(picture ? picture->frameCount() : 0);
    const auto start = Clock::now();
    std::vector<std::shared_ptr<const PhCameraFrame>> frames(sensors.size());
    while (!stop.stop_requested() &&
           secondsSince(start) < kLongestWaitForPictures) {
      bool all = true;
      for (size_t i = 0; i < sensors.size(); ++i) {
        if (!sensors[i]) {
          all = false;
          continue;
        }
        if (sensors[i]->frameCount() != seen[i])
          frames[i] = sensors[i]->latest();
        else if (!frames[i])
          all = false;
      }
      if (all)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return frames;
  }

  // Add pairs of pixels two cameras have for one place.
  void keepMatches(int a, int b, const std::vector<PhVector2f> &inA,
                   const std::vector<PhVector2f> &inB,
                   std::vector<float> &into) {
    const size_t count = std::min(inA.size(), inB.size());
    const size_t step = std::max<size_t>(count / kMostPerOverlap, 1);
    for (size_t i = 0; i < count; i += step) {
      into.push_back(static_cast<float>(a));
      into.push_back(static_cast<float>(b));
      into.push_back(inA[i].x());
      into.push_back(inA[i].y());
      into.push_back(inB[i].x());
      into.push_back(inB[i].y());
    }
  }

  bool runCapture(const std::stop_token &stop) {
    size_t count;
    PhCalibrationBoard asked;
    bool byBoard = false;
    {
      std::lock_guard lock(mutex);
      count = cameras.size();
      if (auto *chosen = board.get()) {
        asked = chosen->getBoard();
        byBoard = true;
      }
    }
    if (count < 2) {
      say("A rig needs at least two cameras.");
      return false;
    }
    auto *server = calibrationServer();
    if (!server || !server->hasProvider()) {
      say("Nothing here can compare pictures: this needs a calibration plugin "
          "(PhantomOpenCV).");
      return false;
    }
    say("Waiting for every camera's picture.");
    const auto frames = nextFrames(stop);
    if (stop.stop_requested())
      return false;
    std::vector<std::shared_ptr<const PhImage>> pictures;
    std::string missing;
    for (size_t i = 0; i < frames.size(); ++i) {
      std::shared_ptr<const PhImage> picture =
          frames[i] ? std::shared_ptr<const PhImage>(
                          phSensorPicture(*frames[i], PhSensorViewParams{}))
                    : nullptr;
      if (!picture)
        missing += (missing.empty() ? "" : ", ") + std::to_string(i + 1);
      pictures.push_back(std::move(picture));
    }
    if (!missing.empty()) {
      say("No picture from camera " + missing + ".");
      return false;
    }

    say("Comparing the pictures.");
    std::vector<float> added;
    size_t overlaps = 0;
    if (byBoard) {
      std::vector<PhBoardDetection> seen;
      for (const auto &picture : pictures)
        seen.push_back(server->detectBoard(*picture, asked));
      for (size_t a = 0; a < seen.size(); ++a)
        for (size_t b = a + 1; b < seen.size(); ++b) {
          std::vector<PhVector2f> inA, inB;
          for (size_t i = 0; i < seen[a].ids.size(); ++i)
            for (size_t j = 0; j < seen[b].ids.size(); ++j)
              if (seen[a].ids[i] == seen[b].ids[j]) {
                inA.push_back(seen[a].pixels[i]);
                inB.push_back(seen[b].pixels[j]);
              }
          if (!inA.empty()) {
            ++overlaps;
            keepMatches(static_cast<int>(a), static_cast<int>(b), inA, inB,
                        added);
          }
        }
    } else {
      for (const PhPictureMatches &match : server->matchPictures(pictures)) {
        ++overlaps;
        keepMatches(match.a, match.b, match.inA, match.inB, added);
      }
    }

    size_t total;
    {
      std::lock_guard lock(mutex);
      // A different set of pictures is a different rig.
      std::vector<int> sizes;
      for (const auto &picture : pictures) {
        sizes.push_back(picture->width());
        sizes.push_back(picture->height());
      }
      if (sizes != pictureSizes) {
        matches.clear();
        pictureSizes = std::move(sizes);
      }
      matches.insert(matches.end(), added.begin(), added.end());
      total = matches.size() / kFloatsPerMatch;
    }
    owner->notifyPropertyChanged("matches");
    if (added.empty())
      say(byBoard ? "No two cameras see the board at once."
                  : "The pictures have nothing in common that can be told "
                    "apart. Point the rig at something with detail.");
    else
      say(std::format("Captured {} places across {} overlaps ({} in all). "
                      "Solve when every camera is covered.",
                      added.size() / kFloatsPerMatch, overlaps, total));
    return !added.empty();
  }

  // The lens each camera has on the grid it was captured on, or the first
  // camera without one.
  int lensesFor(const std::stop_token &stop,
                std::vector<PhCameraIntrinsics> &found) {
    std::vector<std::shared_ptr<PhLensCalibratorResource>> chosen;
    std::vector<int> sizes;
    size_t count;
    {
      std::lock_guard lock(mutex);
      chosen = lenses;
      sizes = pictureSizes;
      count = cameras.size();
    }
    found.assign(count, PhCameraIntrinsics{});
    std::vector<std::shared_ptr<const PhCameraFrame>> frames;
    for (size_t i = 0; i < count; ++i) {
      if (i < chosen.size() && chosen[i])
        found[i] = chosen[i]->getIntrinsics();
      if (!found[i].isValid()) {
        if (frames.empty())
          frames = nextFrames(stop);
        if (frames[i])
          found[i] = frames[i]->intrinsics;
      }
      if (!found[i].isValid())
        return static_cast<int>(i);
      if (i * 2 + 1 < sizes.size() && (sizes[i * 2] != found[i].width ||
                                       sizes[i * 2 + 1] != found[i].height))
        found[i] = found[i].filling(sizes[i * 2], sizes[i * 2 + 1]);
    }
    return -1;
  }

  bool runSolve(const std::stop_token &stop) {
    std::vector<float> places;
    float allowed;
    {
      std::lock_guard lock(mutex);
      places = matches;
      allowed = tolerance;
    }
    if (places.empty()) {
      say("Nothing has been captured yet.");
      return false;
    }
    std::vector<PhCameraIntrinsics> lensList;
    const int without = lensesFor(stop, lensList);
    if (without >= 0) {
      say(std::format("Camera {} has no lens: choose its Lens Calibrator.",
                      without + 1));
      return false;
    }

    const int count = static_cast<int>(lensList.size());
    std::map<std::pair<int, int>, PhRigRayPairs> byOverlap;
    for (size_t at = 0; at + kFloatsPerMatch <= places.size();
         at += kFloatsPerMatch) {
      const int a = static_cast<int>(places[at]);
      const int b = static_cast<int>(places[at + 1]);
      if (a < 0 || b < 0 || a >= count || b >= count)
        continue;
      PhRigRayPairs &pairs = byOverlap[{a, b}];
      pairs.a = a;
      pairs.b = b;
      pairs.inA.push_back(
          lensList[a].rayThrough(places[at + 2], places[at + 3]));
      pairs.inB.push_back(
          lensList[b].rayThrough(places[at + 4], places[at + 5]));
    }
    std::vector<PhRigRayPairs> given;
    for (auto &[key, pairs] : byOverlap)
      given.push_back(std::move(pairs));

    PhRigOptions options;
    options.tolerance = allowed;
    const PhRigSolution solution = phSolveRigRotations(count, given, options);

    std::string lines;
    int used = 0;
    for (const PhRigOverlapReport &overlap : solution.overlaps) {
      used += overlap.used ? 1 : 0;
      if (!lines.empty())
        lines += '\n';
      lines += std::format("{} and {}: {} of {} agree", overlap.a + 1,
                           overlap.b + 1, overlap.agreed, overlap.pairs);
      lines += overlap.used
                   ? std::format(", {:.2f} degrees", overlap.rmsDegrees)
                   : ", not used";
    }
    {
      std::lock_guard lock(mutex);
      report = lines;
      if (solution.solved) {
        rotations.clear();
        for (const PhQuaternionf &rotation : solution.rotations) {
          rotations.push_back(rotation.w());
          rotations.push_back(rotation.x());
          rotations.push_back(rotation.y());
          rotations.push_back(rotation.z());
        }
        rmsDegrees = solution.rmsDegrees;
      }
    }
    owner->notifyPropertyChanged("report");
    if (!solution.solved) {
      say(solution.error);
      return false;
    }
    owner->notifyPropertyChanged("rotations");
    say(std::format("Solved {} cameras: {:.2f} degrees apart across {} places, "
                    "{} overlaps used of {}.",
                    count, solution.rmsDegrees, solution.pairsUsed, used,
                    solution.overlaps.size()));
    return true;
  }

  bool startJob(std::function<bool(const std::stop_token &)> work,
                std::function<void(bool)> done) {
    if (busy.exchange(true))
      return false;
    if (job.joinable())
      job.join();
    job = std::jthread([this, work = std::move(work),
                        done = std::move(done)](std::stop_token stop) {
      const bool worked = runHoldingCameras(work, stop);
      if (done)
        done(worked);
      busy = false;
      owner->notifyPropertyChanged("isBusy");
    });
    owner->notifyPropertyChanged("isBusy");
    return true;
  }

  // Running what it needs for as long as it takes.
  bool
  runHoldingCameras(const std::function<bool(const std::stop_token &)> &work,
                    const std::stop_token &stop) {
    std::vector<std::shared_ptr<PhDeviceResource>> held;
    {
      std::lock_guard lock(mutex);
      for (const auto &camera : cameras)
        if (camera)
          held.push_back(camera.shared());
    }
    for (const auto &camera : held)
      camera->enable();
    const bool worked = work(stop);
    for (const auto &camera : held)
      camera->disable();
    return worked;
  }

  void run(std::stop_token stop) {
    PhThread::setCurrentThreadName("CameraRig");
    PhPanoramaStitcher stitcher;
    PhVideoFramePool pool;
    std::vector<uint64_t> seen;
    int clockCamera = -1;
    uint64_t sequence = 0;
    std::vector<PhVector3f> gains;
    // A camera gone keeps its lens, so the table does not have to be built
    // again without it and again when it is back.
    std::vector<PhCameraIntrinsics> lastLenses;
    auto lastMeasure = Clock::now();
    auto lastReport = Clock::now();
    double spent = 0.0;
    double skew = 0.0;
    int stitched = 0;

    while (!stop.stop_requested()) {
      const auto sensors = findPictures();
      PhPanoramaOptions options;
      std::vector<float> solved;
      std::vector<std::shared_ptr<PhLensCalibratorResource>> chosen;
      bool matching;
      {
        std::lock_guard lock(mutex);
        options.layout = layout;
        options.height = outputHeight;
        options.orientation = PhQuaternionf::fromEulerYXZ(orientation);
        options.maxAngle = maxAngle;
        options.seamSharpness = seamSharpness;
        solved = rotations;
        chosen = lenses;
        matching = matchExposure;
      }
      seen.resize(sensors.size(), 0);
      lastLenses.resize(sensors.size());
      const bool ready =
          !sensors.empty() && solved.size() == sensors.size() * 4;
      if (!ready) {
        if (!solved.empty() && !busy)
          say("The cameras have changed since this was solved: Capture and "
              "Solve again.");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }

      // One picture out for each of one camera's: they all run freely, and a
      // picture for each would be as many panoramas as there are cameras. That
      // camera is the first that is still sending.
      const int64_t now = PhFrameStamp::now();
      bool due = false;
      clockCamera = -1;
      std::vector<std::shared_ptr<const PhCameraFrame>> frames(sensors.size());
      for (size_t i = 0; i < sensors.size(); ++i) {
        if (sensors[i])
          frames[i] = sensors[i]->latest();
        const bool fresh = frames[i] && frames[i]->image &&
                           now - frames[i]->stamp.hostTimeNs < kOldestPictureNs;
        if (!fresh)
          frames[i] = nullptr;
        if (clockCamera < 0 && frames[i] &&
            now - frames[i]->stamp.hostTimeNs < kClockCameraQuietNs)
          clockCamera = static_cast<int>(i);
      }
      if (clockCamera >= 0) {
        const uint64_t count = sensors[clockCamera]->frameCount();
        due = count != seen[clockCamera];
        seen[clockCamera] = count;
      }
      if (!due) {
        if (clockCamera < 0)
          owner->setStreaming(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }

      const auto started = Clock::now();
      std::vector<PhPanoramaCamera> cameraList(sensors.size());
      std::vector<std::shared_ptr<const PhImage>> held(sensors.size());
      std::vector<const PhImage *> pictures(sensors.size(), nullptr);
      int64_t oldest = now;
      int64_t newest = 0;
      for (size_t i = 0; i < sensors.size(); ++i) {
        cameraList[i].rotation =
            PhQuaternionf(solved[i * 4], solved[i * 4 + 1], solved[i * 4 + 2],
                          solved[i * 4 + 3]);
        if (i < chosen.size() && chosen[i])
          cameraList[i].lens = chosen[i]->getIntrinsics();
        if (!cameraList[i].lens.isValid() && frames[i])
          cameraList[i].lens = frames[i]->intrinsics;
        if (cameraList[i].lens.isValid())
          lastLenses[i] = cameraList[i].lens;
        else
          cameraList[i].lens = lastLenses[i];
        if (frames[i]) {
          held[i] = frames[i]->image;
          pictures[i] = held[i].get();
          oldest = std::min(oldest, frames[i]->stamp.hostTimeNs);
          newest = std::max(newest, frames[i]->stamp.hostTimeNs);
        }
      }

      const int height = std::max(options.height, 2);
      const auto image =
          pool.acquireImage(phPanoramaWidth(options.layout, height), height,
                            PhPixelFormat::RGBA8);
      if (!image ||
          !stitcher.stitchInto(pictures, cameraList, options, *image)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      PhCameraFrame frame;
      frame.stamp.sequence = sequence++;
      frame.stamp.hostTimeNs = oldest;
      frame.image = image;
      output->publish(std::move(frame));
      owner->setStreaming(true);

      if (matching && secondsSince(lastMeasure) >= kBetweenExposureMeasures) {
        lastMeasure = Clock::now();
        const auto wanted = phSolveRigGains(static_cast<int>(sensors.size()),
                                            stitcher.measureOverlaps(pictures));
        gains.resize(wanted.size(), PhVector3f(1.0f, 1.0f, 1.0f));
        for (size_t i = 0; i < wanted.size(); ++i)
          gains[i] = PhVector3f(gains[i].toEigen() +
                                (wanted[i].toEigen() - gains[i].toEigen()) *
                                    kExposureFollow);
        stitcher.setGains(gains);
      } else if (!matching && !gains.empty()) {
        gains.clear();
        stitcher.setGains(gains);
      }

      spent += secondsSince(started);
      skew = std::max(skew, static_cast<double>(newest - oldest) / 1e9);
      ++stitched;
      const double elapsed = secondsSince(lastReport);
      if (elapsed >= 1.0) {
        int sending = 0;
        for (const PhImage *picture : pictures)
          sending += picture ? 1 : 0;
        say(std::format("{} of {} cameras, {:.1f} fps, {:.1f} ms each, up to "
                        "{:.0f} ms between cameras.",
                        sending, sensors.size(), stitched / elapsed,
                        spent / stitched * 1000.0, skew * 1000.0));
        lastReport = Clock::now();
        spent = 0.0;
        skew = 0.0;
        stitched = 0;
      }
    }
  }
};

PhCameraRigResource::PhCameraRigResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->output});
}

PhCameraRigResource::~PhCameraRigResource() {
  if (_impl->job.joinable()) {
    _impl->job.request_stop();
    _impl->job.join();
  }
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

std::vector<std::shared_ptr<PhDeviceResource>>
PhCameraRigResource::getCameras() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::shared_ptr<PhDeviceResource>> cameras;
  cameras.reserve(_impl->cameras.size());
  for (const auto &camera : _impl->cameras)
    cameras.push_back(camera.shared());
  return cameras;
}

void PhCameraRigResource::setCameras(
    const std::vector<std::shared_ptr<PhDeviceResource>> &cameras) {
  {
    std::lock_guard lock(_impl->mutex);
    std::vector<PhResourceClaim<PhDeviceResource>> refs;
    refs.reserve(cameras.size());
    for (const auto &camera : cameras) {
      // A rig is no camera of its own.
      refs.emplace_back(camera.get() == this ? nullptr : camera);
      refs.back().setActive(_impl->active);
    }
    _impl->cameras = std::move(refs);
  }
  notifyPropertyChanged("cameras");
}

std::vector<std::shared_ptr<PhLensCalibratorResource>>
PhCameraRigResource::getLenses() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lenses;
}

void PhCameraRigResource::setLenses(
    const std::vector<std::shared_ptr<PhLensCalibratorResource>> &lenses) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lenses = lenses;
  }
  notifyPropertyChanged("lenses");
}

const std::string &PhCameraRigResource::getSensor() const {
  return _impl->sensor;
}

void PhCameraRigResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhCameraRigResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  for (const auto &camera : _impl->cameras)
    if (camera)
      return camera->getSensorListStr(PhCameraFrame::kKind);
  return {};
}

PhSharedRef<PhCalibrationBoardResource> PhCameraRigResource::getBoard() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->board;
}

void PhCameraRigResource::setBoard(
    PhSharedRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->board = std::move(board);
  }
  notifyPropertyChanged("board");
}

#define PH_RIG_VALUE(Type, Name, member)                                       \
  Type PhCameraRigResource::get##Name() const {                                \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }

PH_RIG_VALUE(float, Tolerance, tolerance)
PH_RIG_VALUE(PhEnvironmentLayout, Layout, layout)
PH_RIG_VALUE(int, OutputHeight, outputHeight)
PH_RIG_VALUE(PhVector3f, Orientation, orientation)
PH_RIG_VALUE(float, MaxAngle, maxAngle)
PH_RIG_VALUE(float, SeamSharpness, seamSharpness)
PH_RIG_VALUE(bool, MatchExposure, matchExposure)
PH_RIG_VALUE(std::vector<float>, Matches, matches)
PH_RIG_VALUE(std::vector<int>, PictureSizes, pictureSizes)
PH_RIG_VALUE(std::vector<float>, Rotations, rotations)
PH_RIG_VALUE(std::string, Status, status)
PH_RIG_VALUE(std::string, Report, report)
PH_RIG_VALUE(float, RmsDegrees, rmsDegrees)
#undef PH_RIG_VALUE

#define PH_RIG_SET(Type, Name, member, property, value)                        \
  void PhCameraRigResource::set##Name(Type given) {                            \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(property);                                           \
  }

PH_RIG_SET(float, Tolerance, tolerance, "tolerance",
           std::clamp(given, 0.01f, 20.0f))
PH_RIG_SET(PhEnvironmentLayout, Layout, layout, "layout", given)
PH_RIG_SET(int, OutputHeight, outputHeight, "outputHeight",
           std::clamp(given, 16, 8192))
PH_RIG_SET(const PhVector3f &, Orientation, orientation, "orientation", given)
PH_RIG_SET(float, MaxAngle, maxAngle, "maxAngle",
           std::clamp(given, 0.0f, 180.0f))
PH_RIG_SET(float, SeamSharpness, seamSharpness, "seamSharpness",
           std::clamp(given, 0.25f, 64.0f))
PH_RIG_SET(bool, MatchExposure, matchExposure, "matchExposure", given)
PH_RIG_SET(const std::vector<float> &, Matches, matches, "matches", given)
PH_RIG_SET(const std::vector<int> &, PictureSizes, pictureSizes, "pictureSizes",
           given)
PH_RIG_SET(const std::vector<float> &, Rotations, rotations, "rotations", given)
#undef PH_RIG_SET

bool PhCameraRigResource::capture(std::function<void(bool)> done) {
  return _impl->startJob(
      [impl = _impl.get()](const std::stop_token &stop) {
        return impl->runCapture(stop);
      },
      std::move(done));
}

bool PhCameraRigResource::solve(std::function<void(bool)> done) {
  return _impl->startJob(
      [impl = _impl.get()](const std::stop_token &stop) {
        return impl->runSolve(stop);
      },
      std::move(done));
}

bool PhCameraRigResource::captureAndWait() {
  if (_impl->busy)
    return false;
  return _impl->runHoldingCameras(
      [impl = _impl.get()](const std::stop_token &stop) {
        return impl->runCapture(stop);
      },
      std::stop_token{});
}

bool PhCameraRigResource::solveAndWait() {
  if (_impl->busy)
    return false;
  return _impl->runHoldingCameras(
      [impl = _impl.get()](const std::stop_token &stop) {
        return impl->runSolve(stop);
      },
      std::stop_token{});
}

void PhCameraRigResource::clearCaptures() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->matches.clear();
    _impl->pictureSizes.clear();
  }
  notifyPropertyChanged("matches");
  _impl->say("Cleared what was captured. What was solved stays.");
}

bool PhCameraRigResource::isBusy() const { return _impl->busy; }

bool PhCameraRigResource::isSolved() const {
  std::lock_guard lock(_impl->mutex);
  return !_impl->rotations.empty();
}

void PhCameraRigResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->active = true;
    for (auto &camera : _impl->cameras)
      camera.setActive(true);
  }
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

void PhCameraRigResource::onDisable() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  setStreaming(false);
  std::lock_guard lock(_impl->mutex);
  _impl->active = false;
  for (auto &camera : _impl->cameras)
    camera.setActive(false);
}

PH_REGISTRATION {
  PhType<PhCameraRigResource>("CameraRigResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "view-360")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Camera Rig"))
      .method("getSensorListStr", &PhCameraRigResource::getSensorListStr)
      .property("cameras", &PhCameraRigResource::getCameras,
                &PhCameraRigResource::setCameras)
      .meta(PhMeta::RefElement, "DeviceResource")
      .meta(PhMeta::Description,
            "The cameras of the rig. The first is the one the others are "
            "placed from.")
      .property("lenses", &PhCameraRigResource::getLenses,
                &PhCameraRigResource::setLenses)
      .meta(PhMeta::RefElement, "LensCalibratorResource")
      .meta(PhMeta::Description,
            "Each camera's lens, in the same order. Where there is none, what "
            "the camera says of itself.")
      .property(
          "sensor", [](const PhCameraRigResource &r) { return r.getSensor(); },
          [](PhCameraRigResource &r, const std::string &v) { r.setSensor(v); })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of each camera's pictures. Empty is its first.")
      .property("board", &PhCameraRigResource::getBoard,
                &PhCameraRigResource::setBoard)
      .meta(PhMeta::Description,
            "Compare a board's corners rather than what the pictures show, for "
            "overlaps with little in them. Move it through each one.")
      .property("tolerance", &PhCameraRigResource::getTolerance,
                &PhCameraRigResource::setTolerance)
      .meta(PhMeta::Min, 0.01f)
      .meta(PhMeta::Max, 20.0f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Degrees by which two cameras may disagree on a place and still "
            "count it. Raise it for a wide rig with things close by.")
      .property("layout", &PhCameraRigResource::getLayout,
                &PhCameraRigResource::setLayout)
      .property("outputHeight", &PhCameraRigResource::getOutputHeight,
                &PhCameraRigResource::setOutputHeight)
      .meta(PhMeta::Min, 16)
      .meta(PhMeta::Max, 8192)
      .meta(PhMeta::Description,
            "Pixels down the picture. Across follows from the layout.")
      .property("orientation", &PhCameraRigResource::getOrientation,
                &PhCameraRigResource::setOrientation)
      .meta(PhMeta::Description,
            "Turns the rig within the picture, to level its horizon or bring "
            "something to the middle.")
      .property("maxAngle", &PhCameraRigResource::getMaxAngle,
                &PhCameraRigResource::setMaxAngle)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 180.0f)
      .meta(PhMeta::Description,
            "Degrees off a camera's axis to use, for a fisheye's circle within "
            "its frame. 0 is all of the frame.")
      .property("seamSharpness", &PhCameraRigResource::getSeamSharpness,
                &PhCameraRigResource::setSeamSharpness)
      .meta(PhMeta::Min, 0.25f)
      .meta(PhMeta::Max, 64.0f)
      .meta(PhMeta::Description,
            "How quickly one camera gives way to the next. 1 fades across all "
            "of an overlap, which doubles what parallax leaves; large values "
            "cut half way across it.")
      .property("matchExposure", &PhCameraRigResource::getMatchExposure,
                &PhCameraRigResource::setMatchExposure)
      .meta(PhMeta::Description,
            "Keep bringing the cameras' colours together where they overlap.")
      .property("matches", &PhCameraRigResource::getMatches,
                &PhCameraRigResource::setMatches)
      .meta(PhMeta::EditorVisible, false)
      .property("pictureSizes", &PhCameraRigResource::getPictureSizes,
                &PhCameraRigResource::setPictureSizes)
      .meta(PhMeta::EditorVisible, false)
      .property("rotations", &PhCameraRigResource::getRotations,
                &PhCameraRigResource::setRotations)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("status", &PhCameraRigResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("report", &PhCameraRigResource::getReport)
      .meta(PhMeta::Transient, true)
      .readonly_property("rmsDegrees", &PhCameraRigResource::getRmsDegrees)
      .meta(PhMeta::Transient, true)
      .readonly_property("isBusy", &PhCameraRigResource::isBusy)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isSolved", &PhCameraRigResource::isSolved)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("startCapture", &PhCameraRigResource::startCapture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description,
            "Compare what every camera shows now. Hold the rig still.")
      .method("startSolve", &PhCameraRigResource::startSolve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::Description, "Find how the cameras are turned.")
      .method("clearCaptures", &PhCameraRigResource::clearCaptures)
      .meta(PhMeta::AssetAction, "Clear Captures")
      .method("captureAndWait", &PhCameraRigResource::captureAndWait)
      .meta(PhMeta::Description, "Capture, returning when it is done.")
      .method("solveAndWait", &PhCameraRigResource::solveAndWait)
      .meta(PhMeta::Description, "Solve, returning when it is done.");
}
