#include "cv/PhColmapModel.hpp"

#include "codec/PhCodecs.hpp"
#include "cv/PhUndistort.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;

// The scene's axes <-> COLMAP's (right handed): y mirrored, for the world and
// for a camera's frame alike.
const Eigen::Matrix4f kMirror =
    Eigen::Vector4f(1.0f, -1.0f, 1.0f, 1.0f).asDiagonal();

// COLMAP's pixel centres are at +0.5, the engine's whole.
constexpr float kHalf = 0.5f;

std::vector<std::string_view> words(std::string_view line) {
  std::vector<std::string_view> out;
  size_t at = 0;
  while (at < line.size()) {
    while (at < line.size() &&
           (line[at] == ' ' || line[at] == '\t' || line[at] == '\r'))
      ++at;
    size_t end = at;
    while (end < line.size() && line[end] != ' ' && line[end] != '\t' &&
           line[end] != '\r')
      ++end;
    if (end > at)
      out.push_back(line.substr(at, end - at));
    at = end;
  }
  return out;
}

template <typename T> bool number(std::string_view text, T &value) {
  const auto [end, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  return ec == std::errc() && end == text.data() + text.size();
}

// Lines that are not comments, nor blank unless `keepBlank` (images.txt,
// where an image that sees no point has an empty second line).
std::vector<std::string> contentLines(const fs::path &file,
                                      bool keepBlank = false) {
  std::vector<std::string> out;
  std::ifstream in(file);
  for (std::string line; std::getline(in, line);) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos ? !keepBlank : line[first] == '#')
      continue;
    out.push_back(std::move(line));
  }
  // The file's last newline is not a blank line.
  while (keepBlank && !out.empty() &&
         out.back().find_first_not_of(" \t\r") == std::string::npos &&
         out.size() % 2 == 1)
    out.pop_back();
  return out;
}

std::string f(double value) { return std::format("{:.9g}", value); }

// COLMAP's model name and parameters for a lens; false for one it has none
// for.
bool cameraLine(const PhCameraIntrinsics &lens, std::string &model,
                std::vector<double> &params) {
  const double cx = lens.cx + kHalf, cy = lens.cy + kHalf;
  const auto &k = lens.coeffs;
  switch (lens.distortion) {
  case PhLensDistortion::None:
    model = "PINHOLE";
    params = {lens.fx, lens.fy, cx, cy};
    return true;
  case PhLensDistortion::BrownConrady:
    if (k[4] == 0.0f && k[5] == 0.0f && k[6] == 0.0f && k[7] == 0.0f) {
      model = "OPENCV";
      params = {lens.fx, lens.fy, cx, cy, k[0], k[1], k[2], k[3]};
    } else {
      model = "FULL_OPENCV";
      params = {lens.fx, lens.fy, cx,   cy,   k[0], k[1],
                k[2],    k[3],    k[4], k[5], k[6], k[7]};
    }
    return true;
  case PhLensDistortion::KannalaBrandt4:
    model = "OPENCV_FISHEYE";
    params = {lens.fx, lens.fy, cx, cy, k[0], k[1], k[2], k[3]};
    return true;
  case PhLensDistortion::InverseBrownConrady:
    break;
  }
  return false;
}

bool readCamera(const std::string &model, const std::vector<double> &p,
                PhCameraIntrinsics &lens) {
  auto need = [&](size_t count) { return p.size() == count; };
  lens.distortion = PhLensDistortion::None;
  lens.coeffs = {};
  if (model == "SIMPLE_PINHOLE" && need(3)) {
    lens.fx = lens.fy = float(p[0]);
    lens.cx = float(p[1]);
    lens.cy = float(p[2]);
  } else if (model == "PINHOLE" && need(4)) {
    lens.fx = float(p[0]);
    lens.fy = float(p[1]);
    lens.cx = float(p[2]);
    lens.cy = float(p[3]);
  } else if ((model == "SIMPLE_RADIAL" && need(4)) ||
             (model == "RADIAL" && need(5)) ||
             (model == "SIMPLE_RADIAL_FISHEYE" && need(4)) ||
             (model == "RADIAL_FISHEYE" && need(5))) {
    lens.fx = lens.fy = float(p[0]);
    lens.cx = float(p[1]);
    lens.cy = float(p[2]);
    lens.distortion = model.ends_with("FISHEYE")
                          ? PhLensDistortion::KannalaBrandt4
                          : PhLensDistortion::BrownConrady;
    lens.coeffs[0] = float(p[3]);
    if (p.size() == 5)
      lens.coeffs[1] = float(p[4]);
  } else if ((model == "OPENCV" || model == "OPENCV_FISHEYE") && need(8)) {
    lens.fx = float(p[0]);
    lens.fy = float(p[1]);
    lens.cx = float(p[2]);
    lens.cy = float(p[3]);
    lens.distortion = model == "OPENCV" ? PhLensDistortion::BrownConrady
                                        : PhLensDistortion::KannalaBrandt4;
    for (int i = 0; i < 4; ++i)
      lens.coeffs[i] = float(p[4 + i]);
  } else if (model == "FULL_OPENCV" && need(12)) {
    lens.fx = float(p[0]);
    lens.fy = float(p[1]);
    lens.cx = float(p[2]);
    lens.cy = float(p[3]);
    lens.distortion = PhLensDistortion::BrownConrady;
    for (int i = 0; i < 8; ++i)
      lens.coeffs[i] = float(p[4 + i]);
  } else {
    return false;
  }
  lens.cx -= kHalf;
  lens.cy -= kHalf;
  return true;
}

bool writeModel(const fs::path &folder, const PhSfmReconstruction &model,
                const std::vector<std::string> &names, std::string &error) {
  std::error_code ec;
  fs::create_directories(folder, ec);
  if (ec) {
    error = "Cannot make " + folder.string() + ": " + ec.message() + ".";
    return false;
  }

  std::ofstream cameras(folder / "cameras.txt");
  cameras << "# Camera list with one line of data per camera:\n"
             "#   CAMERA_ID, MODEL, WIDTH, HEIGHT, PARAMS[]\n"
          << "# Number of cameras: " << model.lenses.size() << "\n";
  for (size_t i = 0; i < model.lenses.size(); ++i) {
    const PhCameraIntrinsics &lens = model.lenses[i];
    std::string name;
    std::vector<double> params;
    if (!cameraLine(lens, name, params)) {
      error = "COLMAP has no model for lens " + std::to_string(i + 1) + ".";
      return false;
    }
    cameras << (i + 1) << ' ' << name << ' ' << lens.width << ' '
            << lens.height;
    for (double value : params)
      cameras << ' ' << f(value);
    cameras << '\n';
  }

  // Each point's observations, as each image lists them: an image's 2D points
  // in the order its views' observations come, and a point's track as
  // (image, index).
  std::map<int, std::vector<std::pair<PhVector2f, int64_t>>> seen;
  std::vector<std::vector<std::pair<int, size_t>>> tracks(model.points.size());
  std::map<int, int> imageIds;
  for (const PhSfmView &view : model.views)
    if (view.placed)
      imageIds.emplace(view.photo, int(imageIds.size()) + 1);
  for (size_t p = 0; p < model.points.size(); ++p)
    for (const PhSfmObservation &o : model.points[p].seenIn) {
      if (!imageIds.contains(o.photo))
        continue;
      auto &list = seen[o.photo];
      tracks[p].emplace_back(imageIds[o.photo], list.size());
      list.emplace_back(o.pixel, int64_t(p) + 1);
    }

  std::ofstream images(folder / "images.txt");
  images << "# Image list with two lines of data per image:\n"
            "#   IMAGE_ID, QW, QX, QY, QZ, TX, TY, TZ, CAMERA_ID, NAME\n"
            "#   POINTS2D[] as (X, Y, POINT3D_ID)\n"
         << "# Number of images: " << imageIds.size() << "\n";
  for (const PhSfmView &view : model.views) {
    if (!view.placed)
      continue;
    if (view.photo < 0 || size_t(view.photo) >= names.size()) {
      error = "No name for photo " + std::to_string(view.photo) + ".";
      return false;
    }
    const Eigen::Matrix4f toWorld = kMirror * view.pose.toEigen() * kMirror;
    const Eigen::Matrix3f turn = toWorld.topLeftCorner<3, 3>().transpose();
    const Eigen::Vector3f shift = -turn * toWorld.topRightCorner<3, 1>();
    const Eigen::Quaternionf q(turn);
    images << imageIds[view.photo] << ' ' << f(q.w()) << ' ' << f(q.x()) << ' '
           << f(q.y()) << ' ' << f(q.z()) << ' ' << f(shift.x()) << ' '
           << f(shift.y()) << ' ' << f(shift.z()) << ' ' << (view.lens + 1)
           << ' ' << names[view.photo] << '\n';
    bool firstPoint = true;
    for (const auto &[pixel, id] : seen[view.photo]) {
      images << (firstPoint ? "" : " ") << f(pixel.x() + kHalf) << ' '
             << f(pixel.y() + kHalf) << ' ' << id;
      firstPoint = false;
    }
    images << '\n';
  }

  std::ofstream points(folder / "points3D.txt");
  points << "# 3D point list with one line of data per point:\n"
            "#   POINT3D_ID, X, Y, Z, R, G, B, ERROR, TRACK[] as "
            "(IMAGE_ID, POINT2D_IDX)\n"
         << "# Number of points: " << model.points.size() << "\n";
  for (size_t p = 0; p < model.points.size(); ++p) {
    const PhSfmPoint &point = model.points[p];
    auto byte = [](float c) {
      return int(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f));
    };
    points << (p + 1) << ' ' << f(point.position.x()) << ' '
           << f(-point.position.y()) << ' ' << f(point.position.z()) << ' '
           << byte(point.color.r) << ' ' << byte(point.color.g) << ' '
           << byte(point.color.b) << ' ' << f(point.error);
    for (const auto &[image, index] : tracks[p])
      points << ' ' << image << ' ' << index;
    points << '\n';
  }
  if (!cameras || !images || !points) {
    error = "Could not write the model in " + folder.string() + ".";
    return false;
  }
  return true;
}

} // namespace

bool phWriteColmapModel(const std::string &folder,
                        const PhSfmReconstruction &reconstruction,
                        const std::vector<std::string> &names,
                        std::string &error) {
  return writeModel(fs::path(folder), reconstruction, names, error);
}

bool phReadColmapModel(const std::string &folder,
                       PhSfmReconstruction &reconstruction,
                       std::vector<std::string> &names, std::string &error) {
  const fs::path dir(folder);
  for (const char *file : {"cameras.txt", "images.txt", "points3D.txt"})
    if (!fs::exists(dir / file)) {
      error = "No " + std::string(file) + " in " + folder + ".";
      return false;
    }
  reconstruction = {};
  names.clear();

  std::map<int64_t, int> lensOf;
  for (const std::string &line : contentLines(dir / "cameras.txt")) {
    const auto w = words(line);
    int64_t id = 0;
    PhCameraIntrinsics lens;
    std::vector<double> params(w.size() > 4 ? w.size() - 4 : 0);
    bool ok = w.size() >= 4 && number(w[0], id) && number(w[2], lens.width) &&
              number(w[3], lens.height);
    for (size_t i = 0; ok && i < params.size(); ++i)
      ok = number(w[4 + i], params[i]);
    if (!ok || !readCamera(std::string(w[1]), params, lens)) {
      error = "A camera that cannot be read: " + line;
      return false;
    }
    lensOf[id] = int(reconstruction.lenses.size());
    reconstruction.lenses.push_back(lens);
  }

  // Each image's 2D points, by image id; the view of each image id.
  struct Image {
    int64_t id = 0;
    PhSfmView view;
    std::string name;
    std::vector<PhVector2f> pixels;
  };
  std::vector<Image> imageList;
  const auto imageLines = contentLines(dir / "images.txt", true);
  for (size_t i = 0; i < imageLines.size(); i += 2) {
    const auto w = words(imageLines[i]);
    Image image;
    double v[7] = {};
    int64_t camera = 0;
    bool ok = w.size() >= 10 && number(w[0], image.id) &&
              number(w[8], camera) && lensOf.contains(camera);
    for (int k = 0; ok && k < 7; ++k)
      ok = number(w[1 + k], v[k]);
    if (!ok) {
      error = "An image that cannot be read: " + imageLines[i];
      return false;
    }
    // A name may hold spaces: everything after the camera id.
    image.name =
        imageLines[i].substr(size_t(w[9].data() - imageLines[i].data()));
    while (!image.name.empty() &&
           (image.name.back() == '\r' || image.name.back() == ' '))
      image.name.pop_back();
    const Eigen::Matrix3f turn =
        Eigen::Quaternionf(float(v[0]), float(v[1]), float(v[2]), float(v[3]))
            .normalized()
            .toRotationMatrix();
    Eigen::Matrix4f toWorld = Eigen::Matrix4f::Identity();
    toWorld.topLeftCorner<3, 3>() = turn.transpose();
    toWorld.topRightCorner<3, 1>() =
        -turn.transpose() *
        Eigen::Vector3f(float(v[4]), float(v[5]), float(v[6]));
    image.view.lens = lensOf[camera];
    image.view.placed = true;
    image.view.pose = PhMatrix4f(Eigen::Matrix4f(kMirror * toWorld * kMirror));
    if (i + 1 < imageLines.size()) {
      const auto p = words(imageLines[i + 1]);
      for (size_t k = 0; k + 2 < p.size(); k += 3) {
        float x = 0, y = 0;
        if (!number(p[k], x) || !number(p[k + 1], y)) {
          error = "A 2D point that cannot be read in image " + image.name + ".";
          return false;
        }
        image.pixels.emplace_back(x - kHalf, y - kHalf);
      }
    }
    imageList.push_back(std::move(image));
  }
  std::ranges::sort(imageList, {}, &Image::id);
  std::map<int64_t, int> photoOf;
  for (Image &image : imageList) {
    image.view.photo = int(names.size());
    photoOf[image.id] = image.view.photo;
    names.push_back(image.name);
    reconstruction.views.push_back(image.view);
  }

  for (const std::string &line : contentLines(dir / "points3D.txt")) {
    const auto w = words(line);
    double v[7] = {};
    bool ok = w.size() >= 8;
    for (int k = 0; ok && k < 7; ++k)
      ok = number(w[1 + k], v[k]);
    if (!ok) {
      error = "A point that cannot be read: " + line;
      return false;
    }
    PhSfmPoint point;
    point.position = PhVector3f(float(v[0]), -float(v[1]), float(v[2]));
    point.color = PhColor(float(v[3] / 255.0), float(v[4] / 255.0),
                          float(v[5] / 255.0), 1.0f);
    point.error = float(v[6]);
    for (size_t k = 8; k + 1 < w.size(); k += 2) {
      int64_t image = 0;
      size_t index = 0;
      if (!number(w[k], image) || !number(w[k + 1], index) ||
          !photoOf.contains(image))
        continue;
      const int photo = photoOf[image];
      const auto &pixels =
          imageList[size_t(std::ranges::find(imageList, image, &Image::id) -
                           imageList.begin())]
              .pixels;
      if (index < pixels.size())
        point.seenIn.push_back({photo, pixels[index]});
    }
    reconstruction.points.push_back(std::move(point));
  }
  return true;
}

bool phWriteColmapForSplats(
    const std::string &folder, const PhSfmReconstruction &reconstruction,
    const std::vector<std::string> &names,
    const std::function<std::shared_ptr<const PhImage>(int photo)> &picture,
    std::string &error) {
  const fs::path root(folder);
  std::error_code ec;
  fs::create_directories(root / "images", ec);
  if (ec) {
    error =
        "Cannot make " + (root / "images").string() + ": " + ec.message() + ".";
    return false;
  }

  // Straight lenses, cropped so no picture has an empty edge (a trainer
  // would learn the black).
  PhSfmReconstruction straight = reconstruction;
  for (PhCameraIntrinsics &lens : straight.lenses)
    lens = phStraightLens(lens, PhUndistortFit::Inside);

  std::vector<std::string> written(names.size());
  std::map<int, PhUndistorter> undistorters;
  for (const PhSfmView &view : reconstruction.views) {
    if (!view.placed)
      continue;
    std::shared_ptr<const PhImage> out =
        size_t(view.photo) < names.size() ? picture(view.photo) : nullptr;
    if (!out) {
      error = "No picture for photo " + std::to_string(view.photo) + ".";
      return false;
    }
    const PhCameraIntrinsics &lens = reconstruction.lenses[view.lens];
    if (lens.hasDistortion())
      out = undistorters[view.lens].apply(*out, lens, PhUndistortFit::Inside);
    if (!out) {
      error = "Could not straighten " + names[view.photo] + ".";
      return false;
    }
    written[view.photo] =
        fs::path(names[view.photo]).replace_extension(".png").string();
    if (!PhWriteImage((root / "images" / written[view.photo]).string(), *out)) {
      error = "Could not write " + written[view.photo] + ".";
      return false;
    }
  }

  // The observations, where they are in the straight pictures; those that
  // fall off them are left out.
  for (PhSfmPoint &point : straight.points) {
    std::vector<PhSfmObservation> kept;
    for (PhSfmObservation o : point.seenIn) {
      const PhSfmView *view = nullptr;
      for (const PhSfmView &each : straight.views)
        if (each.photo == o.photo)
          view = &each;
      if (!view)
        continue;
      const PhCameraIntrinsics &from = reconstruction.lenses[view->lens];
      const PhCameraIntrinsics &to = straight.lenses[view->lens];
      const PhVector2f ideal =
          from.undistort(PhVector2f((o.pixel.x() - from.cx) / from.fx,
                                    (o.pixel.y() - from.cy) / from.fy));
      o.pixel =
          PhVector2f(to.fx * ideal.x() + to.cx, to.fy * ideal.y() + to.cy);
      if (o.pixel.x() > -0.5f && o.pixel.y() > -0.5f &&
          o.pixel.x() < float(to.width) - 0.5f &&
          o.pixel.y() < float(to.height) - 0.5f)
        kept.push_back(o);
    }
    point.seenIn = std::move(kept);
  }
  return writeModel(root / "sparse" / "0", straight, written, error);
}
