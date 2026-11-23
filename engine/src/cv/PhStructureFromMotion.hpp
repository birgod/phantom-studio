#pragma once

#include "calibration/PhCalibration.hpp"
#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "core/PhProvider.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Structure from motion: from photos of a place, where each was taken from,
// with what lens, and the points seen in more than one. A provider (OpenMVG
// with PhantomOpenMVG) works it out; what comes back is in the engine's terms,
// so a reconstruction is the same whichever provider made it.
//
// Axes. A reconstruction is in a scene's axes: x right, y up, z forward, left
// handed. A camera is in its scene axes too (optical with y flipped), so a
// pose is a turn and a shift with no mirror in it, as SLAM's are. Its size is
// whatever the provider found: photos alone cannot tell how big a place is.
// phNormalizeReconstruction() puts the first photo placed at the origin,
// looking along +z, whoever made it.

struct PhSfmPhoto {
  // Where it was read from: its name in what is written (COLMAP's images.txt),
  // and its EXIF for a provider that reads the focal length there.
  std::string path;
  // The picture, RGB8 or RGBA8, read when it is wanted -- maybe more than
  // once: hundreds of photos do not fit in memory, so a provider keeps none
  // for long. Its size is the one the reconstruction's lenses are in.
  std::function<std::shared_ptr<const PhImage>()> picture;
  // Photos with the same lens share one: one camera at one zoom. -1 is a
  // lens of its own.
  int lens = 0;
};

enum class PhSfmLensModel : uint8_t {
  // Focal length and centre only.
  Pinhole,
  // One radial coefficient: most phone and compact cameras.
  Radial1,
  // Three radial coefficients.
  Radial3,
  // Three radial and two tangential (OpenCV's five).
  Brown,
  // A fisheye (Kannala-Brandt, four coefficients).
  Fisheye,
};

enum class PhSfmDensity : uint8_t { Normal, High, Ultra };

enum class PhSfmMatching : uint8_t {
  // Every photo against every other: any order, slow with hundreds.
  Exhaustive,
  // Each against the next few: frames of a video, a walk around.
  Sequential,
};

struct PhSfmSettings {
  // One of a provider's ways (PhSfmMethod::name); empty is the first.
  std::string method;
  PhSfmLensModel lensModel = PhSfmLensModel::Radial3;
  // A lens known beforehand, by PhSfmPhoto::lens; it is held, not solved.
  std::map<int, PhCameraIntrinsics> knownLenses;
  // A guess at the horizontal field of view, in degrees, for a lens with no
  // EXIF to tell; 0 is the provider's own guess.
  float fieldOfView = 0.0f;
  PhSfmDensity density = PhSfmDensity::Normal;
  PhSfmMatching matching = PhSfmMatching::Exhaustive;
  // How many photos on each side Sequential matches.
  int neighbours = 8;
  // The provider's own settings, by its names: what only one way has.
  std::map<std::string, std::string> options;
};

struct PhSfmView {
  // Which photo, from 0.
  int photo = 0;
  // Which of PhSfmReconstruction::lenses.
  int lens = 0;
  // Whether it was placed; when not, `pose` means nothing.
  bool placed = false;
  // The camera (scene axes) -> the reconstruction.
  PhMatrix4f pose = PhMatrix4f::Identity();
};

struct PhSfmObservation {
  int photo = 0;
  // Where in that photo, in its pixels, through its lens.
  PhVector2f pixel;
};

struct PhSfmPoint {
  PhVector3f position;
  PhColor color;
  // How far off its observations it projects, on average, in pixels.
  float error = 0.0f;
  std::vector<PhSfmObservation> seenIn;
};

struct PH_API PhSfmReconstruction {
  std::vector<PhCameraIntrinsics> lenses;
  // One a photo, in the photos' order.
  std::vector<PhSfmView> views;
  std::vector<PhSfmPoint> points;

  int placedCount() const;
  // The points' mean error, in pixels.
  float meanError() const;
};

struct PhSfmProgress {
  // What it is doing ("Matching").
  std::string stage;
  // Of that stage, 0..1.
  float fraction = 0.0f;
};

struct PhSfmMethod {
  // Unique among every provider's ("OpenMVG Incremental").
  std::string name;
  std::string description;
};

// Called from any thread, several at once.
class PhSfmProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "sfm";

  virtual std::vector<PhSfmMethod> methods() const = 0;
  std::vector<std::string> offeredNames() const override {
    std::vector<std::string> names;
    for (const auto &method : methods())
      names.push_back(method.name);
    return names;
  }
  // Works it all out, telling `progress` as it goes (from this thread), and
  // returns early -- false, `error` empty -- once `stop` asks. A provider
  // need not normalize what it returns.
  virtual bool reconstruct(
      const std::vector<PhSfmPhoto> &photos, const PhSfmSettings &settings,
      const std::function<void(const PhSfmProgress &)> &progress,
      std::stop_token stop, PhSfmReconstruction &out, std::string &error) = 0;
};

// The ways there are, from the providers registered. Safe from any thread.
PH_API std::vector<PhSfmMethod> phSfmMethods();
PH_API std::vector<std::string> phSfmMethodNames();

// Runs the way `settings` names (empty: the first there is) and normalizes
// what it returns. Stops early, as `stop` does, when the provider goes (its
// plugin unloading), which waits for it.
PH_API bool phReconstruct(
    const std::vector<PhSfmPhoto> &photos, const PhSfmSettings &settings,
    const std::function<void(const PhSfmProgress &)> &progress,
    std::stop_token stop, PhSfmReconstruction &out, std::string &error);

// Moves and turns it so the first photo placed is at the origin looking along
// +z, scene up its up. Its size is left as it is.
PH_API void phNormalizeReconstruction(PhSfmReconstruction &reconstruction);

// How big a reconstruction is, from a calibration board of known size seen in
// its photos. Each board point found in two placed photos or more is put
// where their rays meet; the distances between those points, held up to the
// board's own, give metres per unit of the reconstruction: their median, so a
// point placed badly does not count for much.
struct PhSfmScale {
  bool found = false;
  // Multiply the reconstruction by this to have it in metres.
  float scale = 1.0f;
  // Board points placed, and in how many photos the board was found.
  int points = 0;
  int photos = 0;
  // How much the distances disagree: the middle half of their ratios, as a
  // share of the median. A few percent for a board seen well.
  float spread = 0.0f;
};

// `detections`: what was found of `board` in each photo, by the photo's index
// (PhSfmView::photo); empty for none. Pixels are those of the picture the
// lens is for, or scaled to it from the detection's own size. Found with four
// points at least and a spread under a tenth.
PH_API PhSfmScale
phSfmScaleFromBoard(const PhSfmReconstruction &reconstruction,
                    const std::vector<PhBoardDetection> &detections,
                    const PhCalibrationBoard &board);

// Everything `scale` times as big, about the origin: the cameras' places and
// the points. The lenses and the pixels stay.
PH_API void phScaleReconstruction(PhSfmReconstruction &reconstruction,
                                  float scale);
