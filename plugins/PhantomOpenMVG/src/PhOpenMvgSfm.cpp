#include "PhOpenMvgSfm.hpp"

#include <core/PhImage.hpp>
#include <os/PhFilePath.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <thread>

#include <openMVG/cameras/cameras.hpp>
#include <openMVG/exif/exif_IO_EasyExif.hpp>
#include <openMVG/features/sift/SIFT_Anatomy_Image_Describer.hpp>
#include <openMVG/matching_image_collection/Cascade_Hashing_Matcher_Regions.hpp>
#include <openMVG/matching_image_collection/E_ACRobust.hpp>
#include <openMVG/matching_image_collection/F_ACRobust.hpp>
#include <openMVG/matching_image_collection/GeometricFilter.hpp>
#include <openMVG/matching_image_collection/Pair_Builder.hpp>
#include <openMVG/sfm/pipelines/global/sfm_global_engine_relative_motions.hpp>
#include <openMVG/sfm/pipelines/sequential/sequential_SfM.hpp>
#include <openMVG/sfm/pipelines/sfm_features_provider.hpp>
#include <openMVG/sfm/pipelines/sfm_matches_provider.hpp>
#include <openMVG/sfm/pipelines/sfm_regions_provider.hpp>
#include <openMVG/sfm/sfm_data.hpp>
#include <openMVG/sfm/sfm_data_filters.hpp>

namespace {

using namespace openMVG;

constexpr const char *kIncremental = "OpenMVG Incremental";
constexpr const char *kGlobal = "OpenMVG Global";

// OpenMVG's world and cameras are right handed and optical (y down); the
// engine's are its scene axes: y mirrored, for both.
const Eigen::Matrix4f kMirror =
    Eigen::Vector4f(1.0f, -1.0f, 1.0f, 1.0f).asDiagonal();

// Regions handed in from memory: the provider OpenMVG's matchers read, filled
// without its files.
struct HeldRegions final : sfm::Regions_Provider {
  void setType(std::unique_ptr<features::Regions> type) {
    region_type_ = std::move(type);
  }
  void set(IndexT view, std::shared_ptr<features::Regions> regions) {
    cache_[view] = std::move(regions);
  }
};

// OpenMVG's progress, told on as the engine's, and its way to cancel.
struct Progress final : system::ProgressInterface {
  const std::function<void(const PhSfmProgress &)> &tell;
  std::stop_token stop;
  std::string stage;
  std::chrono::steady_clock::time_point last{};

  Progress(const std::function<void(const PhSfmProgress &)> &tell,
           std::stop_token stop)
      : tell(tell), stop(std::move(stop)) {}

  void begin(std::string name, uint32_t steps) {
    stage = std::move(name);
    Restart(std::max<uint32_t>(steps, 1));
    say(true);
  }
  void Restart(const std::uint32_t expected,
               const std::string &message = {}) override {
    system::ProgressInterface::Restart(expected, message);
  }
  bool hasBeenCanceled() const override { return stop.stop_requested(); }
  std::uint32_t operator+=(const std::uint32_t increment) override {
    const auto now = system::ProgressInterface::operator+=(increment);
    say(false);
    return now;
  }
  void say(bool always) {
    if (!tell)
      return;
    const auto now = std::chrono::steady_clock::now();
    if (!always && now - last < std::chrono::milliseconds(200))
      return;
    last = now;
    tell({stage, std::clamp(float(count()) /
                                float(std::max<uint32_t>(expected_count(), 1)),
                            0.0f, 1.0f)});
  }
};

image::Image<unsigned char> grayOf(const PhImage &picture) {
  const int channels = picture.format() == PhPixelFormat::RGBA8 ? 4 : 3;
  image::Image<unsigned char> gray(picture.width(), picture.height());
  const uint8_t *data = picture.data();
  for (int y = 0; y < picture.height(); ++y)
    for (int x = 0; x < picture.width(); ++x) {
      const uint8_t *p =
          data + (size_t(y) * size_t(picture.width()) + size_t(x)) * channels;
      gray(y, x) = uint8_t((77 * p[0] + 150 * p[1] + 29 * p[2] + 128) >> 8);
    }
  return gray;
}

// The focal length to start from, in pixels of a picture `width` x `height`.
double focalGuess(const PhSfmPhoto &photo, const PhSfmSettings &settings,
                  int width, int height) {
  if (settings.fieldOfView > 0.0f)
    return 0.5 * width /
           std::tan(0.5 * double(settings.fieldOfView) * 3.14159265358979 /
                    180.0);
  // Through its base: the reader's destructor is out of line, over a type its
  // header does not finish.
  const std::unique_ptr<exif::Exif_IO> exif(new exif::Exif_IO_EasyExif);
  if (!photo.path.empty() && exif->open(photo.path) &&
      exif->doesHaveExifInfo()) {
    // 35 mm film is 36 mm wide: what the equivalent focal length is of.
    const float equivalent = exif->getFocalLengthIn35mm();
    if (equivalent > 0.0f)
      return double(std::max(width, height)) * equivalent / 36.0;
  }
  // COLMAP's guess for a photo that says nothing.
  return 1.2 * std::max(width, height);
}

std::shared_ptr<cameras::IntrinsicBase>
intrinsicOf(const PhCameraIntrinsics &lens) {
  const double f = 0.5 * (double(lens.fx) + double(lens.fy));
  const auto &k = lens.coeffs;
  switch (lens.distortion) {
  case PhLensDistortion::None:
    return std::make_shared<cameras::Pinhole_Intrinsic>(lens.width, lens.height,
                                                        f, lens.cx, lens.cy);
  case PhLensDistortion::BrownConrady:
    return std::make_shared<cameras::Pinhole_Intrinsic_Brown_T2>(
        lens.width, lens.height, f, lens.cx, lens.cy, k[0], k[1], k[4], k[2],
        k[3]);
  case PhLensDistortion::KannalaBrandt4:
    return std::make_shared<cameras::Pinhole_Intrinsic_Fisheye>(
        lens.width, lens.height, f, lens.cx, lens.cy, k[0], k[1], k[2], k[3]);
  case PhLensDistortion::InverseBrownConrady:
    break;
  }
  return nullptr;
}

std::shared_ptr<cameras::IntrinsicBase>
intrinsicOf(PhSfmLensModel model, int width, int height, double focal) {
  const double cx = 0.5 * (width - 1), cy = 0.5 * (height - 1);
  switch (model) {
  case PhSfmLensModel::Pinhole:
    return std::make_shared<cameras::Pinhole_Intrinsic>(width, height, focal,
                                                        cx, cy);
  case PhSfmLensModel::Radial1:
    return std::make_shared<cameras::Pinhole_Intrinsic_Radial_K1>(
        width, height, focal, cx, cy);
  case PhSfmLensModel::Radial3:
    return std::make_shared<cameras::Pinhole_Intrinsic_Radial_K3>(
        width, height, focal, cx, cy);
  case PhSfmLensModel::Brown:
    return std::make_shared<cameras::Pinhole_Intrinsic_Brown_T2>(width, height,
                                                                 focal, cx, cy);
  case PhSfmLensModel::Fisheye:
    return std::make_shared<cameras::Pinhole_Intrinsic_Fisheye>(width, height,
                                                                focal, cx, cy);
  }
  return nullptr;
}

// OpenMVG's lens as the engine's. Its radial terms are OpenCV's k1 k2 k3, its
// tangential t1 t2 OpenCV's p1 p2, its fisheye OpenCV's (Kannala-Brandt).
PhCameraIntrinsics lensOf(const cameras::IntrinsicBase &intrinsic) {
  PhCameraIntrinsics lens;
  lens.width = int(intrinsic.w());
  lens.height = int(intrinsic.h());
  const std::vector<double> p = intrinsic.getParams();
  if (p.size() < 3)
    return lens;
  lens.fx = lens.fy = float(p[0]);
  lens.cx = float(p[1]);
  lens.cy = float(p[2]);
  auto set = [&](std::initializer_list<std::pair<int, int>> from) {
    for (const auto [coefficient, param] : from)
      if (size_t(param) < p.size())
        lens.coeffs[coefficient] = float(p[param]);
  };
  switch (intrinsic.getType()) {
  case cameras::PINHOLE_CAMERA_RADIAL1:
    lens.distortion = PhLensDistortion::BrownConrady;
    set({{0, 3}});
    break;
  case cameras::PINHOLE_CAMERA_RADIAL3:
    lens.distortion = PhLensDistortion::BrownConrady;
    set({{0, 3}, {1, 4}, {4, 5}});
    break;
  case cameras::PINHOLE_CAMERA_BROWN:
    lens.distortion = PhLensDistortion::BrownConrady;
    set({{0, 3}, {1, 4}, {4, 5}, {2, 6}, {3, 7}});
    break;
  case cameras::PINHOLE_CAMERA_FISHEYE:
    lens.distortion = PhLensDistortion::KannalaBrandt4;
    set({{0, 3}, {1, 4}, {2, 5}, {3, 6}});
    break;
  default:
    break;
  }
  return lens;
}

PhColor colourAt(const PhImage &picture, const Vec2 &at) {
  const int x = std::clamp(int(std::lround(at.x())), 0, picture.width() - 1);
  const int y = std::clamp(int(std::lround(at.y())), 0, picture.height() - 1);
  const int channels = picture.format() == PhPixelFormat::RGBA8 ? 4 : 3;
  const uint8_t *p =
      picture.data() +
      (size_t(y) * size_t(picture.width()) + size_t(x)) * size_t(channels);
  return PhColor(p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, 1.0f);
}

// A folder of its own for what OpenMVG's engines write as they go (PLYs of
// each step), removed after.
struct Scratch {
  std::filesystem::path folder;
  Scratch() {
    static std::atomic<int> next{0};
    folder = PhFilePath::resolve(std::format(
        "cache://openmvg-{}-{}",
        std::chrono::steady_clock::now().time_since_epoch().count(), next++));
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
  }
  ~Scratch() {
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
  }
};

} // namespace

std::vector<PhSfmMethod> PhOpenMvgSfmProvider::methods() const {
  return {
      {kIncremental,
       "Places the photos one at a time, from a pair seen at a wide enough "
       "angle, adjusting all of them as it goes: the surest, for any set."},
      {kGlobal,
       "Places every photo at once from how each pair moved, then adjusts: "
       "faster with hundreds of photos, needs each to overlap several."},
  };
}

bool PhOpenMvgSfmProvider::reconstruct(
    const std::vector<PhSfmPhoto> &photos, const PhSfmSettings &settings,
    const std::function<void(const PhSfmProgress &)> &progress,
    std::stop_token stop, PhSfmReconstruction &out, std::string &error) {
  const bool global = settings.method == kGlobal;
  const size_t count = photos.size();
  if (count < 2) {
    error = "Two photos at least.";
    return false;
  }
  Progress told(progress, stop);

  // 1. Features in each photo, several photos at once.
  told.begin("Finding features", uint32_t(count));
  auto regions = std::make_shared<HeldRegions>();
  regions->setType(features::SIFT_Anatomy_Image_describer().Allocate());
  // As its base: OpenMVG's geometric filter keeps a reference to the pointer
  // it is given, which a converted temporary would leave dangling.
  std::shared_ptr<sfm::Regions_Provider> provider = regions;
  std::vector<std::pair<int, int>> sizes(count, {0, 0});
  std::vector<std::string> unread;
  {
    std::mutex lock;
    std::atomic<size_t> next{0};
    const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 2,
                                        1u, unsigned(count));
    std::vector<std::jthread> workers;
    for (unsigned t = 0; t < threads; ++t)
      workers.emplace_back([&] {
        features::SIFT_Anatomy_Image_describer describer;
        describer.Set_configuration_preset(
            settings.density == PhSfmDensity::Ultra  ? features::ULTRA_PRESET
            : settings.density == PhSfmDensity::High ? features::HIGH_PRESET
                                                     : features::NORMAL_PRESET);
        for (size_t i = next++; i < count && !stop.stop_requested();
             i = next++) {
          const auto picture =
              photos[i].picture ? photos[i].picture() : nullptr;
          if (!picture || picture->width() <= 0 ||
              (picture->format() != PhPixelFormat::RGB8 &&
               picture->format() != PhPixelFormat::RGBA8)) {
            std::lock_guard held(lock);
            unread.push_back(photos[i].path);
            ++told;
            continue;
          }
          std::shared_ptr<features::Regions> found =
              describer.Describe(grayOf(*picture));
          std::lock_guard held(lock);
          sizes[i] = {picture->width(), picture->height()};
          regions->set(IndexT(i), std::move(found));
          ++told;
        }
      });
  }
  if (stop.stop_requested())
    return false;

  // The views, and a lens for each group of photos (one camera at one zoom,
  // in one size).
  sfm::SfM_Data data;
  Scratch scratch;
  std::map<std::tuple<int, int, int>, IndexT> lensIds;
  std::map<IndexT, int> lensOfIntrinsic;
  bool allKnown = true;
  for (size_t i = 0; i < count; ++i) {
    const auto [width, height] = sizes[i];
    if (width <= 0)
      continue;
    const int group = photos[i].lens < 0 ? -1 - int(i) : photos[i].lens;
    const auto key = std::make_tuple(group, width, height);
    auto found = lensIds.find(key);
    if (found == lensIds.end()) {
      const IndexT id = IndexT(lensIds.size());
      std::shared_ptr<cameras::IntrinsicBase> intrinsic;
      if (auto known = settings.knownLenses.find(photos[i].lens);
          known != settings.knownLenses.end() && known->second.isValid()) {
        intrinsic = intrinsicOf(known->second.resized(width, height));
      } else {
        allKnown = false;
        intrinsic = intrinsicOf(settings.lensModel, width, height,
                                focalGuess(photos[i], settings, width, height));
      }
      if (!intrinsic) {
        error = "A lens OpenMVG has no model for.";
        return false;
      }
      data.intrinsics[id] = intrinsic;
      found = lensIds.emplace(key, id).first;
    }
    data.views[IndexT(i)] = std::make_shared<sfm::View>(
        photos[i].path, IndexT(i), found->second, IndexT(i), width, height);
  }
  if (data.views.size() < 2) {
    error = "Fewer than two photos could be read.";
    return false;
  }

  // 2. Which features are the same thing, between pairs of photos.
  const Pair_Set pairs =
      settings.matching == PhSfmMatching::Sequential
          ? contiguousWithOverlap(count,
                                  size_t(std::max(settings.neighbours, 1)) + 1)
          : exhaustivePairs(count);
  Pair_Set readable;
  for (const auto &pair : pairs)
    if (data.views.count(pair.first) && data.views.count(pair.second))
      readable.insert(pair);
  told.begin("Matching", uint32_t(readable.size()));
  matching::PairWiseMatches putative;
  matching_image_collection::Cascade_Hashing_Matcher_Regions(0.8f).Match(
      provider, readable, putative, &told);
  if (stop.stop_requested())
    return false;

  // Kept where the two photos' geometry agrees: any two views
  // (fundamental) for Incremental, the lenses' (essential) for Global.
  told.begin("Checking matches", uint32_t(putative.size()));
  matching_image_collection::ImageCollectionGeometricFilter filter(&data,
                                                                   provider);
  if (global)
    filter.Robust_model_estimation(
        matching_image_collection::GeometricFilter_EMatrix_AC(4.0, 2048),
        putative, false, 0.6, &told);
  else
    filter.Robust_model_estimation(
        matching_image_collection::GeometricFilter_FMatrix_AC(4.0, 2048),
        putative, false, 0.6, &told);
  matching::PairWiseMatches geometric = filter.Get_geometric_matches();
  if (stop.stop_requested())
    return false;
  if (geometric.empty()) {
    error = "No two photos were found to show the same things.";
    return false;
  }

  sfm::Features_Provider features;
  for (const auto &[view, _] : data.views)
    if (auto held = regions->get(view))
      features.feats_per_view[view] = held->GetRegionsPositions();
  sfm::Matches_Provider matches;
  matches.pairWise_matches_ = std::move(geometric);
  regions.reset();
  provider.reset();

  // 3. The cameras and the points.
  told.begin(global ? "Placing every photo" : "Placing photos", 1);
  const auto refine = allKnown ? cameras::Intrinsic_Parameter_Type::NONE
                               : cameras::Intrinsic_Parameter_Type::ADJUST_ALL;
  bool placed = false;
  if (global) {
    sfm::GlobalSfMReconstructionEngine_RelativeMotions engine(
        data, scratch.folder.string());
    engine.SetFeaturesProvider(&features);
    engine.SetMatchesProvider(&matches);
    engine.Set_Intrinsics_Refinement_Type(refine);
    engine.SetRotationAveragingMethod(sfm::ROTATION_AVERAGING_L2);
    engine.SetTranslationAveragingMethod(sfm::TRANSLATION_AVERAGING_SOFTL1);
    placed = engine.Process();
    data = engine.Get_SfM_Data();
  } else {
    // OpenMVG's first sequential engine, its programs' default: it starts
    // from a pair seen at a wide enough angle. The second starts from the
    // pair with most matches, which can be a pair from one spot, and then
    // keeps none of its points.
    sfm::SequentialSfMReconstructionEngine engine(data,
                                                  scratch.folder.string());
    engine.SetFeaturesProvider(&features);
    engine.SetMatchesProvider(&matches);
    engine.Set_Intrinsics_Refinement_Type(refine);
    engine.SetUnknownCameraType(
        cameras::EINTRINSIC(settings.lensModel == PhSfmLensModel::Pinhole
                                ? cameras::PINHOLE_CAMERA
                                : cameras::PINHOLE_CAMERA_RADIAL3));
    placed = engine.Process();
    data = engine.Get_SfM_Data();
  }
  if (stop.stop_requested())
    return false;
  if (!placed || data.GetPoses().empty()) {
    error = "OpenMVG could not place the photos: they may share too little.";
    return false;
  }

  // 4. In the engine's terms.
  std::map<IndexT, int> lensIndex;
  for (const auto &[id, intrinsic] : data.intrinsics) {
    lensIndex[id] = int(out.lenses.size());
    out.lenses.push_back(lensOf(*intrinsic));
  }
  out.views.resize(count);
  for (size_t i = 0; i < count; ++i) {
    out.views[i].photo = int(i);
    out.views[i].lens = 0;
  }
  for (const auto &[id, view] : data.views) {
    PhSfmView &mine = out.views[id];
    if (lensIndex.contains(view->id_intrinsic))
      mine.lens = lensIndex[view->id_intrinsic];
    if (!data.IsPoseAndIntrinsicDefined(view.get()))
      continue;
    const geometry::Pose3 pose = data.GetPoseOrDie(view.get());
    Eigen::Matrix4f toWorld = Eigen::Matrix4f::Identity();
    toWorld.topLeftCorner<3, 3>() = pose.rotation().transpose().cast<float>();
    toWorld.topRightCorner<3, 1>() = pose.center().cast<float>();
    mine.placed = true;
    mine.pose = PhMatrix4f(Eigen::Matrix4f(kMirror * toWorld * kMirror));
  }

  // Each point's colour from the first photo that saw it, each photo read
  // once.
  told.begin("Colouring", uint32_t(count));
  std::map<IndexT, std::vector<std::pair<size_t, Vec2>>> toColour;
  out.points.reserve(data.structure.size());
  for (const auto &[id, landmark] : data.structure) {
    PhSfmPoint point;
    point.position = PhVector3f(float(landmark.X.x()), -float(landmark.X.y()),
                                float(landmark.X.z()));
    double sum = 0.0;
    for (const auto &[view, seen] : landmark.obs) {
      point.seenIn.push_back(
          {int(view), PhVector2f(float(seen.x.x()), float(seen.x.y()))});
      const sfm::View *v = data.views.at(view).get();
      const auto &intrinsic = data.intrinsics.at(v->id_intrinsic);
      sum +=
          intrinsic->residual(data.GetPoseOrDie(v)(landmark.X), seen.x).norm();
    }
    if (!landmark.obs.empty()) {
      point.error = float(sum / double(landmark.obs.size()));
      toColour[landmark.obs.begin()->first].emplace_back(
          out.points.size(), landmark.obs.begin()->second.x);
    }
    out.points.push_back(std::move(point));
  }
  for (const auto &[view, wanted] : toColour) {
    if (stop.stop_requested())
      return false;
    const auto picture =
        photos[view].picture ? photos[view].picture() : nullptr;
    if (picture && picture->width() == sizes[view].first)
      for (const auto &[index, at] : wanted)
        out.points[index].color = colourAt(*picture, at);
    ++told;
  }
  return true;
}
