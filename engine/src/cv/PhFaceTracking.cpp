#include "cv/PhFaceTracking.hpp"

#include "PhEngine.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "cv/PhFaceServer.hpp"
#include "math/PhAssignment.hpp"
#include "math/PhOneEuroFilter.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

// ── People ────────────────────────────────────────────────────────────────

float phFaceDistance(const std::vector<float> &a, const std::vector<float> &b,
                     PhFaceMetric metric) {
  if (a.empty() || a.size() != b.size())
    return std::numeric_limits<float>::infinity();
  if (metric == PhFaceMetric::Cosine) {
    double dot = 0.0, aa = 0.0, bb = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
      dot += static_cast<double>(a[i]) * b[i];
      aa += static_cast<double>(a[i]) * a[i];
      bb += static_cast<double>(b[i]) * b[i];
    }
    if (aa <= 0.0 || bb <= 0.0)
      return 1.0f;
    return static_cast<float>(1.0 - dot / std::sqrt(aa * bb));
  }
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    const double d = static_cast<double>(a[i]) - b[i];
    sum += d * d;
  }
  return static_cast<float>(std::sqrt(sum));
}

std::optional<PhFaceMatch>
phIdentifyFace(const std::vector<float> &descriptor, const std::string &space,
               PhFaceMetric metric, float threshold,
               const std::vector<PhFacePerson> &people) {
  std::optional<PhFaceMatch> best;
  for (const PhFacePerson &person : people) {
    if (person.space != space || person.name.empty())
      continue;
    const float distance =
        phFaceDistance(descriptor, person.descriptor, metric);
    if (distance < threshold && (!best || distance < best->distance))
      best = PhFaceMatch{person.name, distance};
  }
  return best;
}

// ── The ways, in turn ──────────────────────────────────────────────────────

namespace {

const PhImage &asRgb(const PhImage &picture,
                     std::shared_ptr<PhImage> &converted) {
  if (picture.format() == PhPixelFormat::RGB8)
    return picture;
  converted = PhImageOps::convert(picture, PhPixelFormat::RGB8);
  return converted ? *converted : picture;
}

} // namespace

struct PhFacePipeline::Impl {
  PhFaceSettings settings;
  bool tried = false;
  bool ready = false;
  std::string error;
  int64_t triedAt = 0;
  std::unique_ptr<PhFaceStep> detector, landmarker, recogniser;
  std::optional<PhFaceMethod> recogniserMethod;
  std::string detectorName;

  bool build(const PhFaceSettings &wanted) {
    settings = wanted;
    tried = true;
    triedAt = PhFrameStamp::now();
    ready = false;
    error.clear();
    detector.reset();
    landmarker.reset();
    recogniser.reset();
    recogniserMethod.reset();
    detectorName.clear();
    auto *server = PhEngine::getInstance().findSubsystem<PhFaceServer>();
    if (!server) {
      error = "No face server.";
      return false;
    }

    detectorName = settings.detector;
    std::string detectorModel = settings.detectorModel;
    if (detectorName.empty()) {
      for (const PhFaceMethod &method : server->getMethods(PhFaceStage::Detect))
        if (!method.needsModel) {
          detectorName = method.name;
          break;
        }
      if (detectorName.empty()) {
        error = "Nothing here can find faces: enable the dlib or OpenCV "
                "plugin.";
        return false;
      }
    }
    PhFaceStepOptions options;
    options.smallestFace = settings.smallestFace;
    detector = server->createStep(detectorName, detectorModel, options, error);
    if (!detector)
      return false;
    if (!settings.landmarker.empty()) {
      landmarker = server->createStep(settings.landmarker,
                                      settings.landmarkModel, options, error);
      if (!landmarker)
        return false;
    }
    if (!settings.recogniser.empty()) {
      recogniserMethod = server->findMethod(settings.recogniser);
      recogniser = server->createStep(settings.recogniser,
                                      settings.recogniserModel, options, error);
      if (!recogniser)
        return false;
    }
    ready = true;
    return true;
  }
};

PhFacePipeline::PhFacePipeline() : _impl(std::make_unique<Impl>()) {}

PhFacePipeline::~PhFacePipeline() = default;

bool PhFacePipeline::configure(const PhFaceSettings &settings,
                               std::string &error) {
  // The same settings again: what came of them, unless they could not be
  // made a second ago -- a plugin may have loaded since.
  constexpr int64_t kRetryNs = 1'000'000'000;
  const bool same = _impl->tried && settings == _impl->settings;
  if (!same ||
      (!_impl->ready && PhFrameStamp::now() - _impl->triedAt > kRetryNs))
    _impl->build(settings);
  error = _impl->error;
  return _impl->ready;
}

bool PhFacePipeline::detect(const PhImage &picture, std::vector<PhFace> &faces,
                            std::string &error) {
  faces.clear();
  if (!_impl->ready || !_impl->detector) {
    error = _impl->error.empty() ? "Not set up." : _impl->error;
    return false;
  }
  std::shared_ptr<PhImage> converted;
  const PhImage &rgb = asRgb(picture, converted);
  if (rgb.format() != PhPixelFormat::RGB8) {
    error = "The picture cannot be read.";
    return false;
  }
  if (!_impl->detector->run(rgb, faces, error))
    return false;
  std::erase_if(faces, [&](const PhFace &face) {
    return face.score < _impl->settings.minScore || face.width <= 0.0f ||
           face.height <= 0.0f;
  });
  std::ranges::stable_sort(faces, [](const PhFace &a, const PhFace &b) {
    return a.width * a.height > b.width * b.height;
  });
  if (_impl->settings.maxFaces > 0 &&
      faces.size() > static_cast<size_t>(_impl->settings.maxFaces))
    faces.resize(static_cast<size_t>(_impl->settings.maxFaces));
  if (_impl->landmarker && !faces.empty())
    return _impl->landmarker->run(rgb, faces, error);
  return true;
}

bool PhFacePipeline::describe(const PhImage &picture,
                              std::vector<PhFace> &faces, std::string &error) {
  if (!_impl->recogniser) {
    error = "No recogniser.";
    return false;
  }
  if (faces.empty())
    return true;
  std::shared_ptr<PhImage> converted;
  const PhImage &rgb = asRgb(picture, converted);
  if (!_impl->recogniser->run(rgb, faces, error))
    return false;
  for (PhFace &face : faces)
    if (!face.descriptor.empty() && face.descriptorSpace.empty())
      face.descriptorSpace = _impl->settings.recogniser;
  return true;
}

bool PhFacePipeline::canDescribe() const {
  return _impl->ready && _impl->recogniser != nullptr;
}

std::optional<PhFaceMethod> PhFacePipeline::recogniser() const {
  return _impl->recogniserMethod;
}

std::string PhFacePipeline::detectorName() const { return _impl->detectorName; }

// ── From picture to picture ────────────────────────────────────────────────

namespace {

float overlap(const PhFace &a, const PhFace &b) {
  const float left = std::max(a.x, b.x);
  const float top = std::max(a.y, b.y);
  const float right = std::min(a.x + a.width, b.x + b.width);
  const float bottom = std::min(a.y + a.height, b.y + b.height);
  const float inside =
      std::max(0.0f, right - left) * std::max(0.0f, bottom - top);
  const float both = a.width * a.height + b.width * b.height - inside;
  return both > 0.0f ? inside / both : 0.0f;
}

} // namespace

struct PhFaceTracker::Impl {
  struct Track {
    int id = 0;
    PhFace last; // as last given out
    int64_t seenAt = 0;
    bool looked = false;
    int64_t lookedAt = 0;
    std::string person;
    float distance = 0.0f;
    int disagreements = 0;
    std::vector<PhOneEuroFilter> filters;
  };

  PhFaceTrackerOptions options;
  std::vector<Track> tracks;
  // The track of each face follow() last gave out.
  std::vector<int> given;
  int nextId = 1;

  Track *find(int id) {
    for (Track &track : tracks)
      if (track.id == id)
        return &track;
    return nullptr;
  }

  // The box and points through the track's filters.
  void steady(Track &track, PhFace &face, float dt) {
    const size_t values = 4 + face.landmarks.size() * 2;
    if (track.filters.size() != values || track.last.layout != face.layout)
      track.filters.assign(values, PhOneEuroFilter{});
    const float s = std::clamp(options.smoothing, 0.0f, 1.0f);
    if (s <= 0.0f)
      return;
    // Steadier the more is asked; a quick turn of the head still follows.
    const float minCutoff = 6.0f * std::pow(0.04f, s);
    const float beta = 0.02f;
    auto filter = [&](size_t i, float &value) {
      value = track.filters[i](value, dt, minCutoff, beta);
    };
    filter(0, face.x);
    filter(1, face.y);
    filter(2, face.width);
    filter(3, face.height);
    for (size_t i = 0; i < face.landmarks.size(); ++i) {
      filter(4 + 2 * i, face.landmarks[i].x());
      filter(5 + 2 * i, face.landmarks[i].y());
    }
  }
};

PhFaceTracker::PhFaceTracker() : _impl(std::make_unique<Impl>()) {}

PhFaceTracker::~PhFaceTracker() = default;

void PhFaceTracker::setOptions(const PhFaceTrackerOptions &options) {
  _impl->options = options;
}

std::vector<PhFace> PhFaceTracker::follow(std::vector<PhFace> faces,
                                          int64_t timeNs) {
  auto &tracks = _impl->tracks;
  const int64_t lostNs =
      static_cast<int64_t>(std::max(0.0f, _impl->options.lostAfter) * 1e9f);
  std::erase_if(tracks, [&](const Impl::Track &track) {
    return timeNs - track.seenAt > lostNs;
  });

  // Faces to tracks by how much their boxes overlap, all at once; a face
  // overlapping none well enough is a new one (its own column).
  constexpr float kNone = 0.75f; // 1 - the least overlap that is the same face
  const size_t n = faces.size();
  std::vector<std::vector<float>> cost(
      n, std::vector<float>(tracks.size() + n, kNone));
  for (size_t i = 0; i < n; ++i) {
    for (size_t j = 0; j < tracks.size(); ++j)
      cost[i][j] = std::min(1.0f - overlap(faces[i], tracks[j].last), 2.0f);
    for (size_t k = 0; k < n; ++k)
      cost[i][tracks.size() + k] = k == i ? kNone : 2.0f;
  }
  const std::vector<int> assigned =
      n ? phCheapestAssignment(cost) : std::vector<int>{};

  _impl->given.assign(n, 0);
  for (size_t i = 0; i < n; ++i) {
    const int column = assigned[i];
    Impl::Track *track = nullptr;
    if (column >= 0 && static_cast<size_t>(column) < tracks.size() &&
        cost[i][static_cast<size_t>(column)] < kNone)
      track = &tracks[static_cast<size_t>(column)];
    float dt = 0.0f;
    if (track) {
      dt = static_cast<float>(timeNs - track->seenAt) / 1e9f;
    } else {
      Impl::Track fresh;
      fresh.id = _impl->nextId++;
      tracks.push_back(std::move(fresh));
      track = &tracks.back();
      // The vector may have moved: no other pointer is held here.
    }
    PhFace &face = faces[i];
    _impl->steady(*track, face, dt);
    face.id = track->id;
    face.person = track->person;
    face.distance = track->distance;
    track->seenAt = timeNs;
    track->last = face;
    _impl->given[i] = track->id;
  }
  return faces;
}

std::vector<size_t> PhFaceTracker::wantLooking(int64_t timeNs) const {
  std::vector<size_t> want;
  const int64_t recheckNs =
      static_cast<int64_t>(std::max(0.0f, _impl->options.recheckEvery) * 1e9f);
  for (size_t i = 0; i < _impl->given.size(); ++i)
    for (const Impl::Track &track : _impl->tracks)
      if (track.id == _impl->given[i] &&
          (!track.looked || timeNs - track.lookedAt >= recheckNs))
        want.push_back(i);
  return want;
}

void PhFaceTracker::looked(std::vector<PhFace> &faces,
                           const std::vector<size_t> &which,
                           const std::vector<PhFace> &described,
                           PhFaceMetric metric, float threshold,
                           const std::vector<PhFacePerson> &people,
                           int64_t timeNs) {
  for (size_t k = 0; k < which.size() && k < described.size(); ++k) {
    const size_t i = which[k];
    if (i >= _impl->given.size())
      continue;
    Impl::Track *track = _impl->find(_impl->given[i]);
    if (!track)
      continue;
    const PhFace &face = described[k];
    track->looked = true;
    track->lookedAt = timeNs;
    if (face.descriptor.empty())
      continue;
    const auto match = phIdentifyFace(face.descriptor, face.descriptorSpace,
                                      metric, threshold, people);
    const std::string who = match ? match->person : std::string();
    // Somebody known stays who they are through one look that says otherwise
    // (a turned head, a hand in front): it takes two in a row.
    if (who == track->person || track->person.empty() ||
        ++track->disagreements >= 2) {
      track->person = who;
      track->distance = match ? match->distance : 0.0f;
      track->disagreements = 0;
    }
    if (i < faces.size()) {
      faces[i].descriptor = face.descriptor;
      faces[i].descriptorSpace = face.descriptorSpace;
      faces[i].person = track->person;
      faces[i].distance = track->distance;
    }
    track->last.person = track->person;
    track->last.distance = track->distance;
  }
}

void PhFaceTracker::reset() {
  _impl->tracks.clear();
  _impl->given.clear();
}

const PhFace *phMainFace(const std::vector<PhFace> &faces) {
  const PhFace *main = nullptr;
  for (const PhFace &face : faces)
    if (!main || face.width * face.height > main->width * main->height)
      main = &face;
  return main;
}

PH_REGISTRATION {
  PhType<PhFacePerson>("FacePerson")
      .module("CV")
      .constructor<>()
      .property("name", &PhFacePerson::name)
      .property("space", &PhFacePerson::space)
      .property("descriptor", &PhFacePerson::descriptor);
}
