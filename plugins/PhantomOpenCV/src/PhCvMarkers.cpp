#include "PhCvMarkers.hpp"

#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhImagePainter.hpp>
#include <core/PhLog.hpp>
#include "PhCvImage.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

namespace {

// Pixels a second a marker's corners do not reach by the noise in them.
constexpr float kMoving = 20.0f;
constexpr float kSmoothing = 0.1f; // seconds
constexpr float kSettleTime = 0.5f;
constexpr float kStopTime = 2.0f;

float secondsBetween(int64_t fromNs, int64_t toNs) {
  return static_cast<float>(static_cast<double>(toNs - fromNs) / 1e9);
}

cv::aruco::Dictionary dictionaryOf(PhCvMarkerSet set) {
  return cv::aruco::getPredefinedDictionary(static_cast<int>(set));
}

// OpenCV has the AprilTags upside down from how their makers draw them.
bool isUpsideDown(PhCvMarkerSet set) {
  return set >= PhCvMarkerSet::AprilTag16h5 &&
         set <= PhCvMarkerSet::AprilTag36h11;
}

float cross(const PhVector2f &a, const PhVector2f &b) {
  return a.x() * b.y() - a.y() * b.x();
}

} // namespace

PhVector2f PhCvQuad::centre() const {
  const PhVector2f a = corners[2] - corners[0];
  const PhVector2f b = corners[3] - corners[1];
  const float area = cross(a, b);
  if (std::abs(area) < 1e-6f)
    return PhVector2f(0.25f *
                      (corners[0] + corners[1] + corners[2] + corners[3]));
  return PhVector2f(corners[0] +
                    a * (cross(PhVector2f(corners[1] - corners[0]), b) / area));
}

float PhCvQuad::size() const {
  float around = 0.0f;
  for (size_t i = 0; i < 4; ++i)
    around += (corners[(i + 1) % 4] - corners[i]).norm();
  return around / 4.0f;
}

float PhCvQuad::turn() const {
  // Along the top and the bottom edge together.
  const PhVector2f along =
      (corners[1] - corners[0]) + (corners[2] - corners[3]);
  return std::atan2(along.y(), along.x()) * 180.0f / std::numbers::pi_v<float>;
}

void PhCvQuad::paint(const PhImagePainter &painter) const {
  const int thickness = std::max(1, painter.width / 640);
  for (size_t i = 4; i-- > 0;) {
    const PhVector2f &a = corners[i];
    const PhVector2f &b = corners[(i + 1) % 4];
    painter.line(a.x(), a.y(), b.x(), b.y(), thickness,
                 i == 0 ? PhImagePainter::Colour{255, 80, 40}
                        : PhImagePainter::Colour{80, 220, 120});
  }
}

int phCvMarkersIn(PhCvMarkerSet set) {
  return dictionaryOf(set).bytesList.rows;
}

std::vector<PhCvMarker> phCvFindMarkers(const PhImage &picture,
                                        PhCvMarkerSet set, bool inverted) {
  std::vector<PhCvMarker> markers;
  const auto grey = PhImageOps::convert(picture, PhPixelFormat::R8);
  if (!grey)
    return markers;
  std::vector<std::vector<cv::Point2f>> quads;
  std::vector<int> ids;
  try {
    cv::aruco::DetectorParameters parameters;
    parameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
    parameters.detectInvertedMarker = inverted;
    cv::aruco::ArucoDetector(dictionaryOf(set), parameters)
        .detectMarkers(PhCv::toMat(*grey), quads, ids);
  } catch (const cv::Exception &e) {
    PH_LOG_WARN("Could not look for markers: {}", e.err);
    return markers;
  }
  const size_t first = isUpsideDown(set) ? 2 : 0;
  for (size_t i = 0; i < ids.size(); ++i) {
    PhCvMarker marker{ids[i], {}};
    for (size_t c = 0; c < 4; ++c) {
      const cv::Point2f &corner = quads[i][(c + first) % 4];
      marker.quad.corners[c] = PhVector2f(corner.x, corner.y);
    }
    markers.push_back(marker);
  }
  std::ranges::stable_sort(markers, [](const auto &a, const auto &b) {
    return a.id != b.id ? a.id < b.id : a.quad.size() > b.quad.size();
  });
  return markers;
}

std::shared_ptr<PhImage> phCvMarkerImage(PhCvMarkerSet set, int id, int pixels,
                                         int margin) {
  const cv::aruco::Dictionary dictionary = dictionaryOf(set);
  if (id < 0 || id >= dictionary.bytesList.rows || pixels < 1 || margin < 0)
    return nullptr;
  cv::Mat marker;
  dictionary.generateImageMarker(id, dictionary.markerSize + 2, marker);
  if (isUpsideDown(set))
    cv::rotate(marker, marker, cv::ROTATE_180);
  cv::copyMakeBorder(marker, marker, margin, margin, margin, margin,
                     cv::BORDER_CONSTANT, cv::Scalar(255));
  cv::resize(marker, marker, cv::Size(), pixels, pixels, cv::INTER_NEAREST);
  const auto grey = PhCv::toImage(marker);
  return grey ? PhImageOps::convert(*grey, PhPixelFormat::RGBA8) : nullptr;
}

void PhCvMarkerTracks::see(std::span<const PhCvMarker> markers,
                           int64_t timeNs) {
  std::set<int> ids;
  for (const PhCvMarker &marker : markers) {
    // The largest of an id comes first.
    if (!ids.insert(marker.id).second)
      continue;
    const PhVector2f centre = marker.quad.centre();
    const PhVector3f position(centre.x(), 0.0f, centre.y());
    const auto [at, isNew] = _tracks.try_emplace(marker.id);
    Track &track = at->second;
    PhTrackedObject &object = track.object;
    const float dt = secondsBetween(track.lastNs, timeNs);
    if (isNew) {
      object.id = marker.id;
      track.firstNs = track.movedNs = timeNs;
    } else if (dt > 0.0f) {
      const float share = 1.0f - std::exp(-dt / kSmoothing);
      object.velocity = PhVector3f(
          object.velocity +
          ((position - object.position) / dt - object.velocity) * share);
      if (object.velocity.norm() >= kMoving)
        track.movedNs = timeNs;
    }
    track.lastNs = timeNs;
    object.position = position;
    object.width = object.depth = marker.quad.size();
    // Down the picture is along z, so clockwise in it is the other way about y.
    object.yaw = -marker.quad.turn() * std::numbers::pi_v<float> / 180.0f;
    object.seen = true;
  }
  for (auto &[id, track] : _tracks)
    if (!ids.contains(id)) {
      track.object.seen = false;
      track.object.velocity = PhVector3f::Zero();
    }
  _presence.see(ids, timeNs);
}

bool PhCvMarkerTracks::expire(int64_t timeNs, int64_t graceNs) {
  const std::vector<int> gone = _presence.expire(timeNs, graceNs);
  for (const int id : gone)
    _tracks.erase(id);
  return !gone.empty();
}

std::shared_ptr<PhObjectFrame> PhCvMarkerTracks::frame(int64_t timeNs) {
  auto frame = std::make_shared<PhObjectFrame>();
  frame->stamp.sequence = ++_sequence;
  frame->stamp.hostTimeNs = timeNs;
  for (const auto &[id, track] : _tracks) {
    PhTrackedObject object = track.object;
    object.age = secondsBetween(track.firstNs, timeNs);
    const float still = secondsBetween(track.movedNs, timeNs);
    object.motion = still >= kStopTime     ? PhObjectMotion::Stopped
                    : still >= kSettleTime ? PhObjectMotion::Settling
                                           : PhObjectMotion::Moving;
    frame->objects.push_back(object);
  }
  return frame;
}

std::optional<std::pair<int, bool>> PhCvMarkerTracks::takeNews() {
  return _presence.takeNews();
}

void PhCvMarkerTracks::clear() {
  _tracks.clear();
  _presence.clear();
}
