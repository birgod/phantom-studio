#include "resource/cv/PhPhotoReconstructionResource.hpp"

#include "calibration/PhCalibrationProvider.hpp"
#include "codec/3d/PhGltfWriter.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLog.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhString.hpp"
#include "cv/PhColmapModel.hpp"
#include "cv/PhPointCloudSurface.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhSensors.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <mutex>
#include <thread>

namespace {

namespace fs = std::filesystem;

bool isPhoto(const fs::path &file) {
  const std::string ext = PhString::toLower(file.extension().string());
  return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".tif" ||
         ext == ".tiff" || ext == ".bmp" || ext == ".webp";
}

std::vector<std::string> photosIn(const std::string &folder) {
  std::vector<std::string> names;
  if (folder.empty())
    return names;
  std::error_code ec;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(folder), ec))
    if (entry.is_regular_file(ec) && isPhoto(entry.path()))
      names.push_back(entry.path().filename().string());
  std::ranges::sort(names);
  return names;
}

// A photo, RGB8 or RGBA8, no longer than `maxSize` on its long side.
std::shared_ptr<const PhImage> readPhoto(const fs::path &file, int maxSize) {
  auto image = std::make_shared<PhImage>();
  if (!image->load(file.string().c_str()) || image->width() <= 0)
    return nullptr;
  std::shared_ptr<PhImage> out = image;
  if (out->format() != PhPixelFormat::RGB8 &&
      out->format() != PhPixelFormat::RGBA8)
    out = PhImageOps::convert(*out, PhPixelFormat::RGB8);
  if (!out)
    return nullptr;
  const int longSide = std::max(out->width(), out->height());
  if (maxSize > 0 && longSide > maxSize) {
    const double scale = double(maxSize) / double(longSide);
    out = PhImageOps::resize(
        *out, std::max(1, int(std::lround(out->width() * scale))),
        std::max(1, int(std::lround(out->height() * scale))));
  }
  return out;
}

constexpr int kTileWidth = 240;
constexpr int kMostTiles = 48;
constexpr int kEdge = 4;

// The photos side by side, edged green where placed, red where not, grey
// before anything is reconstructed. The first kMostTiles only.
std::shared_ptr<PhImage> mosaicOf(const fs::path &root,
                                  const std::vector<std::string> &names,
                                  const std::vector<int> &placed,
                                  std::stop_token stop) {
  const int count = std::min(int(names.size()), kMostTiles);
  if (count == 0)
    return nullptr;
  const int columns = int(std::ceil(std::sqrt(double(count))));
  const int rows = (count + columns - 1) / columns;
  int tileHeight = kTileWidth * 3 / 4;
  std::vector<std::shared_ptr<const PhImage>> tiles;
  for (int i = 0; i < count && !stop.stop_requested(); ++i) {
    auto read = readPhoto(root / names[i], kTileWidth * 2);
    if (read && tiles.empty())
      tileHeight = std::max(1, kTileWidth * read->height() / read->width());
    tiles.push_back(read ? PhImageOps::resize(*read, kTileWidth, tileHeight)
                         : nullptr);
  }
  if (stop.stop_requested())
    return nullptr;
  auto out = std::make_shared<PhImage>(columns * kTileWidth, rows * tileHeight,
                                       PhPixelFormat::RGB8);
  std::fill_n(out->data(), size_t(out->width()) * out->height() * 3,
              uint8_t(20));
  for (int i = 0; i < count; ++i) {
    const int left = (i % columns) * kTileWidth;
    const int top = (i / columns) * tileHeight;
    const auto &tile = tiles[i];
    const int channels = tile && tile->format() == PhPixelFormat::RGBA8 ? 4 : 3;
    const uint8_t edge[3] = {uint8_t(placed[i] < 0 ? 90
                                     : placed[i]   ? 40
                                                   : 220),
                             uint8_t(placed[i] < 0 ? 90
                                     : placed[i]   ? 210
                                                   : 40),
                             uint8_t(placed[i] < 0 ? 90 : 40)};
    for (int y = 0; y < tileHeight; ++y)
      for (int x = 0; x < kTileWidth; ++x) {
        uint8_t *to =
            out->data() + (size_t(top + y) * out->width() + left + x) * 3;
        const bool onEdge = x < kEdge || y < kEdge || x >= kTileWidth - kEdge ||
                            y >= tileHeight - kEdge;
        if (onEdge)
          std::copy_n(edge, 3, to);
        else if (tile)
          std::copy_n(tile->data() +
                          (size_t(y) * tile->width() + x) * size_t(channels),
                      3, to);
      }
  }
  return out;
}

std::string joined(const std::vector<std::string> &names) {
  std::string out;
  for (const auto &name : names)
    out += (out.empty() ? "" : "\n") + name;
  return out;
}

} // namespace

struct PhPhotoReconstructionResource::Impl {
  PhPhotoReconstructionResource *owner = nullptr;
  std::shared_ptr<PhPointCloudSensor> points =
      std::make_shared<PhPointCloudSensor>("Points");
  std::shared_ptr<PhPointCloudSensor> cameras =
      std::make_shared<PhPointCloudSensor>("Cameras");
  std::shared_ptr<PhCameraSensor> picture =
      std::make_shared<PhCameraSensor>("Picture");
  std::shared_ptr<PhMeshSensor> surface =
      std::make_shared<PhMeshSensor>("Surface");

  mutable std::mutex mutex;
  std::string photos;
  std::vector<std::string> photoNames;
  PhSfmSettings settings;
  bool oneLens = true;
  int maxSize = 2000;
  std::string model;
  std::string exportFolder;
  PhSurfaceSettings surfaceSettings;
  std::string surfaceFile;
  bool surfaceMade = false;
  PhRef<PhCalibrationBoardResource> scaleBoard;
  // What the model has been scaled by since it was reconstructed (or read):
  // 0 while it has not been.
  float scaledBy = 0.0f;
  // What was reconstructed, and the photo each of its indices is.
  std::shared_ptr<const PhSfmReconstruction> result;
  std::vector<std::string> resultNames;
  bool modelRead = false;

  std::jthread job;
  std::mutex drawingMutex;
  std::jthread drawing;
  std::atomic<bool> busy{false};

  void stopDrawing() {
    drawing.request_stop();
    if (drawing.joinable())
      drawing.join();
  }

  // The photos as a picture, on a thread of its own: reading them takes a
  // while.
  void drawPicture() {
    std::lock_guard drawingLock(drawingMutex);
    stopDrawing();
    std::string folder;
    std::vector<std::string> names;
    std::vector<int> placed;
    {
      std::lock_guard lock(mutex);
      folder = photos;
      names = photoNames;
      placed.assign(names.size(), result ? 0 : -1);
      if (result)
        for (const PhSfmView &view : result->views)
          if (view.placed && size_t(view.photo) < resultNames.size())
            if (auto at = std::ranges::find(names, resultNames[view.photo]);
                at != names.end())
              placed[size_t(at - names.begin())] = 1;
    }
    drawing = std::jthread([this, folder, names, placed](std::stop_token stop) {
      PhThread::setCurrentThreadName("Photo mosaic");
      auto image = mosaicOf(PhFilePath::resolve(folder), names, placed, stop);
      if (!image)
        return;
      PhCameraFrame frame;
      frame.image = std::move(image);
      picture->publish(std::move(frame));
    });
  }

  void say(PhDiagnostic diagnostic) {
    owner->status().report(std::move(diagnostic));
  }

  void publish() {
    std::shared_ptr<const PhSfmReconstruction> made;
    {
      std::lock_guard lock(mutex);
      made = result;
    }
    auto cloud = std::make_shared<PhPointCloud>();
    auto centres = std::make_shared<PhPointCloud>();
    if (made) {
      std::vector<PhPointCloud::Point> list;
      list.reserve(made->points.size());
      for (const PhSfmPoint &point : made->points)
        list.push_back({point.position, point.color, 0.0f});
      cloud->setPoints(list);
      std::vector<PhPointCloud::Point> at;
      for (const PhSfmView &view : made->views)
        if (view.placed)
          at.push_back({PhVector3f(view.pose.toEigen().topRightCorner<3, 1>()),
                        PhColor(1.0f, 0.6f, 0.1f), 0.0f});
      centres->setPoints(at);
    }
    PhPointCloudFrame frame;
    frame.points = cloud;
    points->publish(std::move(frame));
    PhPointCloudFrame where;
    where.points = centres;
    cameras->publish(std::move(where));
  }

  void sayResult() {
    std::shared_ptr<const PhSfmReconstruction> made;
    size_t photoCount;
    {
      std::lock_guard lock(mutex);
      made = result;
      photoCount = photoNames.size();
    }
    if (!made) {
      say(PhDiagnostic::info("Not reconstructed."));
      return;
    }
    say(PhDiagnostic::ok(std::format(
        "{} of {} photos placed, {} points, {:.2f} px off on average.",
        made->placedCount(), std::max(photoCount, made->views.size()),
        made->points.size(), made->meanError())));
  }

  // The model kept in the project, read once the asset is in use.
  void readModel() {
    std::string folder;
    {
      std::lock_guard lock(mutex);
      if (modelRead || result || model.empty())
        return;
      modelRead = true;
      folder = model;
    }
    auto read = std::make_shared<PhSfmReconstruction>();
    std::vector<std::string> names;
    std::string error;
    if (!phReadColmapModel(PhFilePath::resolve(folder).string(), *read, names,
                           error)) {
      say(PhDiagnostic::warning("The reconstruction could not be read: " +
                                error));
      return;
    }
    {
      std::lock_guard lock(mutex);
      result = std::move(read);
      resultNames = std::move(names);
    }
    publish();
    drawPicture();
    sayResult();
    owner->notifyPropertyChanged("model");
  }

  bool makeSurface(std::stop_token stop) {
    std::shared_ptr<const PhSfmReconstruction> made;
    PhSurfaceSettings asked;
    std::string file, kept;
    {
      std::lock_guard lock(mutex);
      made = result;
      asked = surfaceSettings;
      file = surfaceFile;
      kept = model;
    }
    if (!made || made->points.empty()) {
      say(PhDiagnostic::info("Reconstruct first."));
      return false;
    }
    std::vector<PhPointCloud::Point> list;
    list.reserve(made->points.size());
    for (const PhSfmPoint &point : made->points)
      list.push_back({point.position, point.color, 0.0f});
    PhPointCloud cloud;
    cloud.setPoints(list);
    for (const PhSfmView &view : made->views)
      if (view.placed)
        asked.viewpoints.push_back(
            PhVector3f(view.pose.toEigen().topRightCorner<3, 1>()));

    say(PhDiagnostic::info("Building the surface."));
    PhMesh3d mesh;
    std::string error;
    if (!phBuildSurface(cloud, asked, stop, mesh, error)) {
      if (error.empty())
        say(PhDiagnostic::info("Cancelled."));
      else
        say(PhDiagnostic::error(error));
      return false;
    }
    if (file.empty()) {
      // Beside the model: scans/<name>/surface.glb for scans/<name>/sparse/0.
      // By the string: std::filesystem folds the "//" of "project://".
      std::string folder =
          kept.empty() ? "project://scans/Photos/sparse/0" : kept;
      while (!folder.empty() && (folder.back() == '/' || folder.back() == '\\'))
        folder.pop_back();
      for (int up = 0; up < 2; ++up)
        if (const auto cut = folder.find_last_of("/\\");
            cut != std::string::npos && cut > 0 && folder[cut - 1] != '/')
          folder.resize(cut);
      file = folder + "/surface.glb";
    }
    std::error_code ec;
    fs::create_directories(PhFilePath::resolve(file).parent_path(), ec);
    if (!phWriteGlb(mesh, file, error)) {
      say(PhDiagnostic::error("Could not write the surface: " + error));
      return false;
    }
    PhMeshFrame frame;
    frame.mesh = std::make_shared<const PhMesh3d>(std::move(mesh));
    const size_t triangles = frame.mesh->getIndexCount() / 3;
    surface->publish(std::move(frame));
    {
      std::lock_guard lock(mutex);
      surfaceFile = file;
      surfaceMade = true;
    }
    owner->notifyPropertyChanged("surfaceFile");
    say(PhDiagnostic::ok(std::format("Surface of {} triangles, written to {}.",
                                     triangles, file)));
    return true;
  }

  // The model `factor` times as big, kept in the project as it is.
  bool rescale(float factor) {
    std::shared_ptr<const PhSfmReconstruction> made;
    std::vector<std::string> names;
    std::string kept;
    {
      std::lock_guard lock(mutex);
      made = result;
      names = resultNames;
      kept = model;
    }
    if (!made) {
      say(PhDiagnostic::info("Reconstruct first."));
      return false;
    }
    if (!(factor > 0.0f) || !std::isfinite(factor)) {
      say(PhDiagnostic::warning("A scale must be more than 0."));
      return false;
    }
    auto scaled = std::make_shared<PhSfmReconstruction>(*made);
    phScaleReconstruction(*scaled, factor);
    std::string error;
    if (!kept.empty() && !phWriteColmapModel(PhFilePath::resolve(kept).string(),
                                             *scaled, names, error)) {
      say(PhDiagnostic::error("Could not keep the scaled model: " + error));
      return false;
    }
    {
      std::lock_guard lock(mutex);
      result = std::move(scaled);
      scaledBy = (scaledBy > 0.0f ? scaledBy : 1.0f) * factor;
      // A surface made before is the old size.
      surfaceMade = false;
    }
    publish();
    return true;
  }

  // Scaled to metres by the board found in the placed photos.
  bool scaleToBoard(std::stop_token stop) {
    std::shared_ptr<const PhSfmReconstruction> made;
    std::vector<std::string> names;
    std::string folder;
    int largest;
    std::shared_ptr<PhCalibrationBoardResource> asset;
    {
      std::lock_guard lock(mutex);
      made = result;
      names = resultNames;
      folder = photos;
      largest = maxSize;
      asset = scaleBoard.shared();
    }
    if (!made) {
      say(PhDiagnostic::info("Reconstruct first."));
      return false;
    }
    if (!asset) {
      say(PhDiagnostic::info(
          "Choose the calibration board that is in the photos."));
      return false;
    }
    if (!phCalibrationAvailable()) {
      say(PhDiagnostic::error("Nothing can find a board in a picture: enable "
                              "the plugin that can (OpenCV)."));
      return false;
    }
    const PhCalibrationBoard board = asset->getBoard();
    const fs::path root = PhFilePath::resolve(folder);
    std::vector<PhBoardDetection> found(names.size());
    int looked = 0;
    for (const PhSfmView &view : made->views) {
      if (stop.stop_requested()) {
        say(PhDiagnostic::info("Cancelled."));
        return false;
      }
      if (!view.placed || size_t(view.photo) >= names.size())
        continue;
      say(PhDiagnostic::info(
          std::format("Looking for the board: {} of {} photos.", ++looked,
                      made->placedCount())));
      if (auto picture = readPhoto(root / names[size_t(view.photo)], largest))
        found[size_t(view.photo)] = phDetectBoard(*picture, board);
    }
    const PhSfmScale scale = phSfmScaleFromBoard(*made, found, board);
    if (!scale.found) {
      say(PhDiagnostic::warning(
          scale.points < 4
              ? std::format("The board was found in {} photos, {} of its "
                            "points in two or more: too few to measure by.",
                            scale.photos, scale.points)
              : std::format("The board's points disagree on the size by "
                            "{:.0f}%: not believed.",
                            scale.spread * 100.0f)));
      return false;
    }
    if (!rescale(scale.scale))
      return false;
    say(PhDiagnostic::ok(std::format(
        "Scaled by {:.4g} to metres: {} board points in {} photos, agreeing "
        "within {:.1f}%.",
        scale.scale, scale.points, scale.photos, scale.spread * 100.0f)));
    return true;
  }

  bool run(std::stop_token stop) {
    std::string folder;
    std::vector<std::string> names;
    PhSfmSettings asked;
    bool sameLens;
    int largest;
    {
      std::lock_guard lock(mutex);
      folder = photos;
      names = photoNames = photosIn(photos);
      asked = settings;
      sameLens = oneLens;
      largest = maxSize;
    }
    if (names.size() < 2) {
      say(PhDiagnostic::info("Choose a folder with two photos at least."));
      return false;
    }
    const fs::path root = PhFilePath::resolve(folder);
    std::vector<PhSfmPhoto> list;
    for (size_t i = 0; i < names.size(); ++i) {
      PhSfmPhoto photo;
      photo.path = (root / names[i]).string();
      photo.lens = sameLens ? 0 : int(i);
      photo.picture = [file = root / names[i], largest] {
        return readPhoto(file, largest);
      };
      list.push_back(std::move(photo));
    }

    say(PhDiagnostic::info("Starting."));
    PhSfmReconstruction made;
    std::string error;
    const bool worked = phReconstruct(
        list, asked,
        [this](const PhSfmProgress &progress) {
          say(PhDiagnostic::info(std::format("{} {:.0f}%", progress.stage,
                                             progress.fraction * 100.0f)));
        },
        stop, made, error);
    if (!worked) {
      if (error.empty())
        say(PhDiagnostic::info("Cancelled."));
      else
        say(PhDiagnostic::error(error));
      return false;
    }

    std::string kept;
    {
      std::lock_guard lock(mutex);
      kept = model;
    }
    if (kept.empty())
      kept = std::format("project://scans/{}/sparse/0",
                         owner->getName().empty() ? std::string("Photos")
                                                  : owner->getName());
    if (!phWriteColmapModel(PhFilePath::resolve(kept).string(), made, names,
                            error))
      PH_LOG_ERROR("{}: {}", owner->getName(), error);
    {
      std::lock_guard lock(mutex);
      result = std::make_shared<PhSfmReconstruction>(std::move(made));
      resultNames = names;
      model = kept;
      modelRead = true;
      scaledBy = 0.0f;
    }
    publish();
    drawPicture();
    sayResult();
    owner->notifyPropertyChanged("model");
    return true;
  }
};

PhPhotoReconstructionResource::PhPhotoReconstructionResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->picture, _impl->points, _impl->cameras, _impl->surface});
  status().info("Not reconstructed.");
}

PhPhotoReconstructionResource::~PhPhotoReconstructionResource() {
  _impl->job.request_stop();
  if (_impl->job.joinable())
    _impl->job.join();
  std::lock_guard drawingLock(_impl->drawingMutex);
  _impl->stopDrawing();
}

const std::string &PhPhotoReconstructionResource::getPhotos() const {
  return _impl->photos;
}

void PhPhotoReconstructionResource::setPhotos(const std::string &folder) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->photos = folder;
    _impl->photoNames = photosIn(folder);
  }
  notifyPropertyChanged("photos");
  if (isEnabled())
    _impl->drawPicture();
}

std::vector<std::string> PhPhotoReconstructionResource::getPhotoNames() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->photoNames;
}

int PhPhotoReconstructionResource::getPhotoCount() const {
  std::lock_guard lock(_impl->mutex);
  return int(_impl->photoNames.size());
}

#define PH_SFM_SETTING(Type, Get, Set, field, name, fix)                       \
  Type PhPhotoReconstructionResource::Get() const {                            \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->field;                                                       \
  }                                                                            \
  void PhPhotoReconstructionResource::Set(Type value) {                        \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      _impl->field = fix;                                                      \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }
PH_SFM_SETTING(PhSfmLensModel, getLensModel, setLensModel, settings.lensModel,
               "lensModel", value)
PH_SFM_SETTING(bool, getOneLens, setOneLens, oneLens, "oneLens", value)
PH_SFM_SETTING(float, getFieldOfView, setFieldOfView, settings.fieldOfView,
               "fieldOfView", std::clamp(value, 0.0f, 179.0f))
PH_SFM_SETTING(PhSfmDensity, getDensity, setDensity, settings.density,
               "density", value)
PH_SFM_SETTING(PhSfmMatching, getMatching, setMatching, settings.matching,
               "matching", value)
PH_SFM_SETTING(int, getNeighbours, setNeighbours, settings.neighbours,
               "neighbours", std::max(value, 1))
PH_SFM_SETTING(int, getMaxSize, setMaxSize, maxSize, "maxSize",
               std::max(value, 0))
#undef PH_SFM_SETTING

const std::string &PhPhotoReconstructionResource::getMethod() const {
  return _impl->settings.method;
}

void PhPhotoReconstructionResource::setMethod(const std::string &method) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settings.method = method;
  }
  notifyPropertyChanged("method");
}

std::string PhPhotoReconstructionResource::getMethodListStr() const {
  return joined(phSfmMethodNames());
}

std::map<std::string, std::string>
PhPhotoReconstructionResource::getOptions() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->settings.options;
}

void PhPhotoReconstructionResource::setOptions(
    const std::map<std::string, std::string> &options) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settings.options = options;
  }
  notifyPropertyChanged("options");
}

const std::string &PhPhotoReconstructionResource::getModel() const {
  return _impl->model;
}

void PhPhotoReconstructionResource::setModel(const std::string &folder) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->model == folder)
      return;
    _impl->model = folder;
    _impl->result.reset();
    _impl->resultNames.clear();
    _impl->modelRead = false;
    _impl->scaledBy = 0.0f;
  }
  notifyPropertyChanged("model");
  if (isEnabled())
    _impl->readModel();
}

bool PhPhotoReconstructionResource::reconstruct() {
  if (_impl->busy.exchange(true))
    return false;
  if (_impl->job.joinable())
    _impl->job.join();
  _impl->job = std::jthread([impl = _impl.get()](std::stop_token stop) {
    PhThread::setCurrentThreadName("Reconstructing");
    impl->run(stop);
    impl->busy = false;
    impl->owner->notifyPropertyChanged("busy");
  });
  notifyPropertyChanged("busy");
  return true;
}

void PhPhotoReconstructionResource::cancel() { _impl->job.request_stop(); }

bool PhPhotoReconstructionResource::reconstructAndWait() {
  if (!reconstruct())
    return false;
  _impl->job.join();
  return hasResult();
}

bool PhPhotoReconstructionResource::isBusy() const { return _impl->busy; }

bool PhPhotoReconstructionResource::hasResult() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->result != nullptr;
}

PhSfmReconstruction PhPhotoReconstructionResource::getResult() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->result ? *_impl->result : PhSfmReconstruction{};
}

std::vector<std::string> PhPhotoReconstructionResource::getResultNames() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->resultNames;
}

int PhPhotoReconstructionResource::getPlacedCount() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->result ? _impl->result->placedCount() : 0;
}

int PhPhotoReconstructionResource::getPointCount() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->result ? int(_impl->result->points.size()) : 0;
}

float PhPhotoReconstructionResource::getMeanError() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->result ? _impl->result->meanError() : 0.0f;
}

std::vector<std::string> PhPhotoReconstructionResource::getPlacedNames() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> names;
  if (_impl->result)
    for (const PhSfmView &view : _impl->result->views)
      if (view.placed && size_t(view.photo) < _impl->resultNames.size())
        names.push_back(_impl->resultNames[view.photo]);
  return names;
}

PhMatrix4f
PhPhotoReconstructionResource::getPose(const std::string &photo) const {
  std::lock_guard lock(_impl->mutex);
  if (_impl->result)
    for (const PhSfmView &view : _impl->result->views)
      if (view.placed && size_t(view.photo) < _impl->resultNames.size() &&
          _impl->resultNames[view.photo] == photo)
        return view.pose;
  return PhMatrix4f::Identity();
}

const std::string &PhPhotoReconstructionResource::getSurfaceMethod() const {
  return _impl->surfaceSettings.method;
}

void PhPhotoReconstructionResource::setSurfaceMethod(
    const std::string &method) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->surfaceSettings.method = method;
  }
  notifyPropertyChanged("surfaceMethod");
}

std::string PhPhotoReconstructionResource::getSurfaceMethodListStr() const {
  return joined(phSurfaceMethodNames());
}

int PhPhotoReconstructionResource::getSurfaceDepth() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->surfaceSettings.depth;
}

void PhPhotoReconstructionResource::setSurfaceDepth(int depth) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->surfaceSettings.depth = std::clamp(depth, 4, 13);
  }
  notifyPropertyChanged("surfaceDepth");
}

float PhPhotoReconstructionResource::getSurfaceTrim() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->surfaceSettings.trim;
}

void PhPhotoReconstructionResource::setSurfaceTrim(float fraction) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->surfaceSettings.trim = std::clamp(fraction, 0.0f, 0.9f);
  }
  notifyPropertyChanged("surfaceTrim");
}

const std::string &PhPhotoReconstructionResource::getSurfaceFile() const {
  return _impl->surfaceFile;
}

void PhPhotoReconstructionResource::setSurfaceFile(const std::string &path) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->surfaceFile = path;
  }
  notifyPropertyChanged("surfaceFile");
}

bool PhPhotoReconstructionResource::buildSurface() {
  if (_impl->busy.exchange(true))
    return false;
  if (_impl->job.joinable())
    _impl->job.join();
  _impl->job = std::jthread([impl = _impl.get()](std::stop_token stop) {
    PhThread::setCurrentThreadName("Building surface");
    impl->makeSurface(stop);
    impl->busy = false;
    impl->owner->notifyPropertyChanged("busy");
  });
  notifyPropertyChanged("busy");
  return true;
}

bool PhPhotoReconstructionResource::scaleToBoard() {
  if (_impl->busy.exchange(true))
    return false;
  if (_impl->job.joinable())
    _impl->job.join();
  _impl->job = std::jthread([impl = _impl.get()](std::stop_token stop) {
    PhThread::setCurrentThreadName("Scaling");
    impl->scaleToBoard(stop);
    impl->busy = false;
    impl->owner->notifyPropertyChanged("busy");
  });
  notifyPropertyChanged("busy");
  return true;
}

bool PhPhotoReconstructionResource::scaleToBoardAndWait() {
  if (!scaleToBoard())
    return false;
  _impl->job.join();
  return isScaled();
}

bool PhPhotoReconstructionResource::scaleModel(float factor) {
  if (_impl->busy.exchange(true))
    return false;
  if (_impl->job.joinable())
    _impl->job.join();
  const bool done = _impl->rescale(factor);
  if (done)
    _impl->say(PhDiagnostic::ok(std::format("Scaled by {:.4g}.", factor)));
  _impl->busy = false;
  return done;
}

bool PhPhotoReconstructionResource::isScaled() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scaledBy > 0.0f;
}

float PhPhotoReconstructionResource::getScaledBy() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scaledBy > 0.0f ? _impl->scaledBy : 1.0f;
}

PhRef<PhCalibrationBoardResource>
PhPhotoReconstructionResource::getScaleBoard() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scaleBoard.shared();
}

void PhPhotoReconstructionResource::setScaleBoard(
    PhRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->scaleBoard = board.shared();
  }
  notifyPropertyChanged("scaleBoard");
}

bool PhPhotoReconstructionResource::buildSurfaceAndWait() {
  if (!buildSurface())
    return false;
  _impl->job.join();
  return hasSurface();
}

bool PhPhotoReconstructionResource::hasSurface() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->surfaceMade;
}

const std::string &PhPhotoReconstructionResource::getExportFolder() const {
  return _impl->exportFolder;
}

void PhPhotoReconstructionResource::setExportFolder(const std::string &folder) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->exportFolder = folder;
  }
  notifyPropertyChanged("exportFolder");
}

bool PhPhotoReconstructionResource::exportForSplats() {
  std::shared_ptr<const PhSfmReconstruction> made;
  std::vector<std::string> names;
  std::string photos, folder;
  int largest;
  {
    std::lock_guard lock(_impl->mutex);
    made = _impl->result;
    names = _impl->resultNames;
    photos = _impl->photos;
    folder = _impl->exportFolder;
    largest = _impl->maxSize;
  }
  if (!made) {
    _impl->say(PhDiagnostic::info("Reconstruct first."));
    return false;
  }
  if (folder.empty()) {
    _impl->say(PhDiagnostic::info("Choose where to export."));
    return false;
  }
  const fs::path root = PhFilePath::resolve(photos);
  // The photos in the size the lenses are in: the one they were read in.
  auto picture = [&](int photo) -> std::shared_ptr<const PhImage> {
    if (size_t(photo) >= names.size())
      return nullptr;
    auto read = readPhoto(root / names[photo], largest);
    const PhSfmView *view = nullptr;
    for (const PhSfmView &each : made->views)
      if (each.photo == photo)
        view = &each;
    if (read && view) {
      const PhCameraIntrinsics &lens = made->lenses[view->lens];
      if (read->width() != lens.width || read->height() != lens.height)
        read = PhImageOps::resize(*read, lens.width, lens.height);
    }
    return read;
  };
  std::string error;
  if (!phWriteColmapForSplats(PhFilePath::resolve(folder).string(), *made,
                              names, picture, error)) {
    _impl->say(PhDiagnostic::error("Could not export: " + error));
    return false;
  }
  PH_LOG_INFO("{}: exported for splats to {}", getName(), folder);
  _impl->sayResult();
  return true;
}

std::vector<PhProcedureStep> PhPhotoReconstructionResource::getSteps() const {
  const int photos = getPhotoCount();
  const bool made = hasResult();
  return {
      {"photos",
       "Photos",
       "A folder of photos of one place or thing, from all around it, each "
       "sharing much of what it shows with the next. Sharp, evenly lit, and "
       "nothing in it moving.",
       phProcedureState(true, photos >= 2),
       {},
       {}},
      {"reconstruct",
       "Reconstruct",
       "Where each photo was taken from, with what lens, and the points they "
       "share. It takes minutes for a hundred photos.",
       phProcedureState(photos >= 2, made),
       {},
       {}},
      {"scale",
       "Scale",
       "Photos alone cannot tell how big a place is. With a calibration "
       "board (printed, of known size) in some of the photos, the "
       "reconstruction is scaled to metres by it; or scale it by a known "
       "factor (scaleModel).",
       phProcedureState(made, isScaled()),
       {},
       {}},
      {"scene",
       "Cameras in a Scene",
       "Under the node chosen: the points, and a camera for each placed "
       "photo where it was taken, with its lens. Looking through one, the "
       "points lie on what the photo shows.",
       phProcedureState(made, false),
       "Node3d",
       {"PlacePhotoCamerasCommand"}},
      {"surface",
       "Surface",
       "A surface through the points, turned out towards the photos, as a "
       ".glb beside the model. Poisson closes it over what no photo saw; "
       "Trim cuts the least certain of that away.",
       phProcedureState(made, hasSurface()),
       {},
       {}},
      {"export",
       "Export for Splats",
       "The photos straightened and the model beside them, as a Gaussian "
       "splatting trainer (3DGS, gsplat, nerfstudio) reads them. Its .ply "
       "comes back as a Gaussian Splat asset.",
       phProcedureState(made, false),
       {},
       {}},
  };
}

void PhPhotoReconstructionResource::onEnable() {
  PhProcedureResource::onEnable();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->photoNames = photosIn(_impl->photos);
  }
  _impl->readModel();
  _impl->publish();
  _impl->drawPicture();
}

void PhPhotoReconstructionResource::onDisable() {
  // ⚠️ Left reading, the drawing outlives whoever let go of the photos: a test
  // that deletes them, or the process exiting under it.
  {
    std::lock_guard drawingLock(_impl->drawingMutex);
    _impl->stopDrawing();
  }
  PhProcedureResource::onDisable();
}

PH_REGISTRATION {
  PhEnum<PhSfmLensModel>("SfmLensModel")
      .module("Resource")
      .value("Pinhole", PhSfmLensModel::Pinhole)
      .value("Radial1", PhSfmLensModel::Radial1)
      .value("Radial3", PhSfmLensModel::Radial3)
      .value("Brown", PhSfmLensModel::Brown)
      .value("Fisheye", PhSfmLensModel::Fisheye);
  PhEnum<PhSfmDensity>("SfmDensity")
      .module("Resource")
      .value("Normal", PhSfmDensity::Normal)
      .value("High", PhSfmDensity::High)
      .value("Ultra", PhSfmDensity::Ultra);
  PhEnum<PhSfmMatching>("SfmMatching")
      .module("Resource")
      .value("Exhaustive", PhSfmMatching::Exhaustive)
      .value("Sequential", PhSfmMatching::Sequential);

  using R = PhPhotoReconstructionResource;
  PhType<R>("PhotoReconstructionResource")
      .type_meta(PhMeta::UsesProviders, "sfm surface calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcedureResource>()
      .type_meta(PhMeta::Category, "Processing")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Photo Reconstruction"))
      .property(
          "photos", [](const R &r) { return r.getPhotos(); },
          [](R &r, const std::string &v) { r.setPhotos(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "A folder of photos (project:// works): every JPEG, PNG, TIFF, "
            "BMP or WebP in it, in name order.")
      .meta(PhMeta::ProcedureStep, "photos")
      .readonly_property("photoCount", &R::getPhotoCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How many photos the folder has.")
      .meta(PhMeta::ProcedureStep, "photos")
      .property(
          "method", [](const R &r) { return r.getMethod(); },
          [](R &r, const std::string &v) { r.setMethod(v); })
      .meta(PhMeta::ProviderKind, "sfm")
      .meta("options_method", "getMethodListStr")
      .meta(PhMeta::Description,
            "The way of working it out. Empty is the first there is.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .method("getMethodListStr", &R::getMethodListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("lensModel", &R::getLensModel, &R::setLensModel)
      .meta(PhMeta::Description,
            "How much of the lens's bending is solved: Radial3 suits most "
            "cameras, Pinhole one already straightened, Fisheye a fisheye.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("oneLens", &R::getOneLens, &R::setOneLens)
      .meta(PhMeta::Description,
            "Every photo taken with one camera at one zoom: one lens is "
            "solved for them all, which holds it better.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("fieldOfView", &R::getFieldOfView, &R::setFieldOfView)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 179.0f)
      .meta(PhMeta::Description,
            "A guess at the horizontal field of view in degrees, for photos "
            "whose EXIF does not tell the focal length. 0 guesses for you.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("density", &R::getDensity, &R::setDensity)
      .meta(PhMeta::Description,
            "How many features are looked for in each photo: more finds more "
            "in plain surfaces and takes longer.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("matching", &R::getMatching, &R::setMatching)
      .meta(PhMeta::Description,
            "Which photos are compared: every pair, or each with its "
            "neighbours in name order (frames of a video, a walk around).")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("neighbours", &R::getNeighbours, &R::setNeighbours)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "With Sequential matching, how many photos on each side.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("maxSize", &R::getMaxSize, &R::setMaxSize)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The photos are read this many pixels on their long side at most "
            "(0: as they are). Smaller is faster; trainers rarely want more "
            "than 2000.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property("options", &R::getOptions, &R::setOptions)
      .meta(PhMeta::Description, "The way's own settings, by its names.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .property(
          "model", [](const R &r) { return r.getModel(); },
          [](R &r, const std::string &v) { r.setModel(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "Where the reconstruction is kept, as a COLMAP model (a folder "
            "with cameras.txt, images.txt and points3D.txt). Reconstruct "
            "writes it; another COLMAP model can be read from here too.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .readonly_property("busy", &R::isBusy)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("placedCount", &R::getPlacedCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How many photos were placed.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .readonly_property("pointCount", &R::getPointCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How many points were found.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .readonly_property("meanError", &R::getMeanError)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "How far off its observations a point lands, on average, in "
            "pixels: under 1 is good.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .method("startReconstruct", &R::startReconstruct)
      .meta(PhMeta::AssetAction, "Reconstruct")
      .meta(PhMeta::Description,
            "Works out where each photo was taken and what they show, on a "
            "thread of its own.")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .method("cancel", &R::cancel)
      .meta(PhMeta::AssetAction, "Cancel")
      .meta(PhMeta::ProcedureStep, "reconstruct")
      .method("reconstructAndWait", &R::reconstructAndWait)
      .meta(PhMeta::Description,
            "Reconstructs and waits for it; false when it did not finish.")
      .method("getPlacedNames", &R::getPlacedNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "The photos that were placed, by name.")
      .method("getPose", &R::getPose)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "A placed photo's camera (scene axes) -> the reconstruction.")
      .property(
          "surfaceMethod", [](const R &r) { return r.getSurfaceMethod(); },
          [](R &r, const std::string &v) { r.setSurfaceMethod(v); })
      .meta(PhMeta::ProviderKind, "surface")
      .meta("options_method", "getSurfaceMethodListStr")
      .meta(PhMeta::Description,
            "The way of making the surface. Empty is the first there is.")
      .meta(PhMeta::ProcedureStep, "surface")
      .method("getSurfaceMethodListStr", &R::getSurfaceMethodListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("surfaceDepth", &R::getSurfaceDepth, &R::setSurfaceDepth)
      .meta(PhMeta::Min, 4)
      .meta(PhMeta::Max, 13)
      .meta(PhMeta::Description,
            "How finely: 2^depth cells across the points. 8 is coarse and "
            "quick, 10 fine; each step more is about four times the work.")
      .meta(PhMeta::ProcedureStep, "surface")
      .property("surfaceTrim", &R::getSurfaceTrim, &R::setSurfaceTrim)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 0.9f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "The share of the surface, made from the fewest points, that is "
            "cut away: what was closed over and never seen.")
      .meta(PhMeta::ProcedureStep, "surface")
      .property(
          "surfaceFile", [](const R &r) { return r.getSurfaceFile(); },
          [](R &r, const std::string &v) { r.setSurfaceFile(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "save")
      .meta(PhMeta::Description,
            "Where Build Surface writes (.glb, replaced). Empty names "
            "surface.glb beside the model.")
      .meta(PhMeta::ProcedureStep, "surface")
      .property("scaleBoard", &R::getScaleBoard, &R::setScaleBoard)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The calibration board in the photos, as printed: its size is "
            "what the reconstruction is scaled to. A ChArUco board can be "
            "seen in part.")
      .meta(PhMeta::ProcedureStep, "scale")
      .method("startScaleToBoard", &R::startScaleToBoard)
      .meta(PhMeta::AssetAction, "Scale to Board")
      .meta(PhMeta::Description,
            "Finds the board in the placed photos, measures it in the "
            "reconstruction and scales the reconstruction to metres.")
      .meta(PhMeta::ProcedureStep, "scale")
      .method("scaleToBoardAndWait", &R::scaleToBoardAndWait)
      .meta(PhMeta::Description,
            "Scales to the board and waits; false when it did not.")
      .method("scaleModel", &R::scaleModel)
      .params({"factor"})
      .meta(PhMeta::Description,
            "Makes the reconstruction this many times as big, and keeps it "
            "so: for a size known some other way.")
      .readonly_property("scaledBy", &R::getScaledBy)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What the reconstruction has been scaled by since it was made or "
            "read: 1 when it has not been.")
      .meta(PhMeta::ProcedureStep, "scale")
      .method("startBuildSurface", &R::startBuildSurface)
      .meta(PhMeta::AssetAction, "Build Surface")
      .meta(PhMeta::Description,
            "Makes a surface through the points and writes it as a .glb.")
      .meta(PhMeta::ProcedureStep, "surface")
      .method("buildSurfaceAndWait", &R::buildSurfaceAndWait)
      .meta(PhMeta::Description,
            "Builds the surface and waits for it; false when it did not.")
      .property(
          "exportFolder", [](const R &r) { return r.getExportFolder(); },
          [](R &r, const std::string &v) { r.setExportFolder(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "Where Export for Splats writes: an images folder and sparse/0, "
            "what the trainer is pointed at.")
      .meta(PhMeta::ProcedureStep, "export")
      .method("exportForSplats", &R::exportForSplats)
      .meta(PhMeta::AssetAction, "Export for Splats")
      .meta(PhMeta::Description,
            "Writes the placed photos straightened, and the model with "
            "straight lenses beside them.")
      .meta(PhMeta::ProcedureStep, "export");
}
