#include "PhCvCalibration.hpp"
#include "PhCvImage.hpp"
#include "PhCvSensor.hpp"
#include <PhImage.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/charuco_detector.hpp>

namespace {

cv::aruco::CharucoBoard charucoOf(const PhCalibrationBoard &board) {
  // PhArucoDictionary is in OpenCV's order.
  return cv::aruco::CharucoBoard(
      cv::Size(board.squaresX, board.squaresY), board.squareLength,
      board.markerLength,
      cv::aruco::getPredefinedDictionary(static_cast<int>(board.dictionary)));
}

std::vector<cv::Point3d> objectPointsOf(const PhCalibrationView &view) {
  std::vector<cv::Point3d> points;
  points.reserve(view.objectPoints.size());
  for (const PhVector3f &p : view.objectPoints)
    points.emplace_back(p.x(), p.y(), p.z());
  return points;
}

std::vector<cv::Point2d> imagePointsOf(const PhCalibrationView &view) {
  std::vector<cv::Point2d> points;
  points.reserve(view.imagePoints.size());
  for (const PhVector2f &p : view.imagePoints)
    points.emplace_back(p.x(), p.y());
  return points;
}

double rmsBetween(const std::vector<cv::Point2d> &a,
                  const std::vector<cv::Point2d> &b) {
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    const cv::Point2d d = a[i] - b[i];
    sum += d.dot(d);
  }
  return a.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(a.size()));
}

PhCameraIntrinsics intrinsicsFrom(const cv::Mat &K, const cv::Mat &D, int width,
                                  int height, PhLensDistortion model) {
  PhCameraIntrinsics k;
  k.width = width;
  k.height = height;
  k.fx = static_cast<float>(K.at<double>(0, 0));
  k.fy = static_cast<float>(K.at<double>(1, 1));
  k.cx = static_cast<float>(K.at<double>(0, 2));
  k.cy = static_cast<float>(K.at<double>(1, 2));
  k.distortion = model;
  const int count =
      std::min(static_cast<int>(D.total()), static_cast<int>(k.coeffs.size()));
  for (int i = 0; i < count; ++i)
    k.coeffs[i] = static_cast<float>(D.at<double>(i));
  return k;
}

class Provider final : public PhCalibrationProvider {
public:
  std::string name() const override { return "opencv"; }

  std::shared_ptr<PhImage> drawBoard(const PhCalibrationBoard &board,
                                     int pixelsPerSquare) override {
    try {
      cv::Mat gray, rgba;
      charucoOf(board).generateImage(cv::Size(board.squaresX * pixelsPerSquare,
                                              board.squaresY * pixelsPerSquare),
                                     gray, 0, 1);
      cv::cvtColor(gray, rgba, cv::COLOR_GRAY2RGBA);
      return PhCv::toImage(rgba);
    } catch (const cv::Exception &) {
      return nullptr;
    }
  }

  PhBoardDetection detectBoard(const PhImage &image,
                               const PhCalibrationBoard &board) override {
    PhBoardDetection detection;
    detection.width = image.width();
    detection.height = image.height();
    const cv::Mat mat = PhCv::toMat(image);
    if (mat.empty())
      return detection;
    cv::Mat gray;
    if (mat.channels() == 4)
      cv::cvtColor(mat, gray, cv::COLOR_RGBA2GRAY);
    else if (mat.channels() == 3)
      cv::cvtColor(mat, gray, cv::COLOR_RGB2GRAY);
    else
      gray = mat;

    try {
      // Built once per board: it is a table of markers. detectBoard is const,
      // so several threads may share one.
      std::shared_ptr<cv::aruco::CharucoDetector> detector = detectorFor(board);
      std::vector<cv::Point2f> corners;
      std::vector<int> ids;
      detector->detectBoard(gray, corners, ids);
      detection.ids = std::move(ids);
      detection.pixels.reserve(corners.size());
      for (const cv::Point2f &corner : corners)
        detection.pixels.emplace_back(corner.x, corner.y);
    } catch (const cv::Exception &) {
      detection.ids.clear();
      detection.pixels.clear();
    }
    return detection;
  }

  PhIntrinsicsSolution
  solveIntrinsics(const std::vector<PhCalibrationView> &views, int width,
                  int height, const PhIntrinsicsOptions &options) override {
    PhIntrinsicsSolution solution;
    std::vector<std::vector<cv::Point3d>> objects;
    std::vector<std::vector<cv::Point2d>> images;
    for (const PhCalibrationView &view : views) {
      if (view.objectPoints.size() < 6)
        continue;
      objects.push_back(objectPointsOf(view));
      images.push_back(imagePointsOf(view));
    }
    if (objects.size() < 3 || objects.size() != views.size()) {
      solution.error = "every view needs at least 6 corners, and there have to "
                       "be at least 3 views";
      return solution;
    }

    try {
      const cv::Size size(width, height);
      cv::Mat K = cv::Mat::eye(3, 3, CV_64F);
      cv::Mat D;
      std::vector<cv::Mat> rvecs, tvecs;
      PhLensDistortion model = PhLensDistortion::BrownConrady;
      if (options.model == PhLensModel::Fisheye) {
        model = PhLensDistortion::KannalaBrandt4;
        int flags = cv::fisheye::CALIB_RECOMPUTE_EXTRINSIC |
                    cv::fisheye::CALIB_FIX_SKEW;
        if (options.fixPrincipalPoint)
          flags |= cv::fisheye::CALIB_FIX_PRINCIPAL_POINT;
        D = cv::Mat::zeros(4, 1, CV_64F);
        solution.rms = cv::fisheye::calibrate(objects, images, size, K, D,
                                              rvecs, tvecs, flags);
      } else {
        int flags = 0;
        if (options.model == PhLensModel::Radial2)
          flags |= cv::CALIB_FIX_K3;
        if (options.model == PhLensModel::Rational)
          flags |= cv::CALIB_RATIONAL_MODEL;
        if (options.fixPrincipalPoint)
          flags |= cv::CALIB_FIX_PRINCIPAL_POINT;
        if (options.fixAspectRatio)
          flags |= cv::CALIB_FIX_ASPECT_RATIO;
        if (options.zeroTangent)
          flags |= cv::CALIB_ZERO_TANGENT_DIST;
        if (options.noDistortion)
          flags |= cv::CALIB_ZERO_TANGENT_DIST | cv::CALIB_FIX_K1 |
                   cv::CALIB_FIX_K2 | cv::CALIB_FIX_K3;
        // calibrateCamera wants single precision object points for a planar
        // start, and takes them as they come otherwise.
        std::vector<std::vector<cv::Point3f>> objectsF;
        std::vector<std::vector<cv::Point2f>> imagesF;
        for (size_t v = 0; v < objects.size(); ++v) {
          objectsF.emplace_back(objects[v].begin(), objects[v].end());
          imagesF.emplace_back(images[v].begin(), images[v].end());
        }
        solution.rms = cv::calibrateCamera(objectsF, imagesF, size, K, D, rvecs,
                                           tvecs, flags);
      }
      if (!std::isfinite(solution.rms)) {
        solution.error = "it did not converge";
        return solution;
      }
      D.convertTo(D, CV_64F);
      for (size_t v = 0; v < objects.size(); ++v) {
        std::vector<cv::Point2d> reprojected;
        if (options.model == PhLensModel::Fisheye)
          cv::fisheye::projectPoints(objects[v], reprojected, rvecs[v],
                                     tvecs[v], K, D);
        else
          cv::projectPoints(objects[v], rvecs[v], tvecs[v], K, D, reprojected);
        solution.viewRms.push_back(rmsBetween(reprojected, images[v]));
      }
      solution.intrinsics = intrinsicsFrom(K, D, width, height, model);
      solution.solved = solution.intrinsics.isValid();
      if (!solution.solved)
        solution.error = "it found no usable focal length";
    } catch (const cv::Exception &e) {
      solution.error = e.err;
    }
    return solution;
  }

  PhPoseSolution solvePose(const PhCameraIntrinsics &intrinsics,
                           const PhCalibrationView &view) override {
    PhPoseSolution solution;
    if (view.objectPoints.size() < 4 ||
        view.objectPoints.size() != view.imagePoints.size()) {
      solution.error = "a pose needs at least 4 points";
      return solution;
    }
    // Through the engine's own lens model, so every model it has is solved the
    // same way, and OpenCV sees an ideal camera.
    std::vector<cv::Point2d> normalized;
    normalized.reserve(view.imagePoints.size());
    for (const PhVector2f &p : view.imagePoints) {
      const PhVector3f ray = intrinsics.deproject(p.x(), p.y(), 1.0f);
      normalized.emplace_back(ray.x(), ray.y());
    }
    const std::vector<cv::Point3d> objects = objectPointsOf(view);
    const bool planar =
        std::ranges::all_of(view.objectPoints, [&](const auto &p) {
          return p.z() == view.objectPoints.front().z();
        });
    const cv::Matx33d ideal = cv::Matx33d::eye();

    try {
      cv::Vec3d rvec, tvec;
      if (!cv::solvePnP(objects, normalized, ideal, cv::noArray(), rvec, tvec,
                        false,
                        planar ? cv::SOLVEPNP_IPPE : cv::SOLVEPNP_SQPNP)) {
        solution.error = "the points did not fit a pose";
        return solution;
      }
      cv::solvePnPRefineLM(objects, normalized, ideal, cv::noArray(), rvec,
                           tvec);

      cv::Matx33d R;
      cv::Rodrigues(rvec, R);
      PhMatrix4f pose = PhMatrix4f::Identity();
      for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
          pose(r, c) = static_cast<float>(R(r, c));
        pose(r, 3) = static_cast<float>(tvec[r]);
      }
      solution.opticalFromObject = pose;

      double sum = 0.0;
      for (size_t i = 0; i < objects.size(); ++i) {
        const cv::Vec3d p =
            R * cv::Vec3d(objects[i].x, objects[i].y, objects[i].z) + tvec;
        const PhVector2f pixel = intrinsics.project(
            PhVector3f(static_cast<float>(p[0]), static_cast<float>(p[1]),
                       static_cast<float>(p[2])));
        const double dx = pixel.x() - view.imagePoints[i].x();
        const double dy = pixel.y() - view.imagePoints[i].y();
        sum += dx * dx + dy * dy;
      }
      solution.rms = std::sqrt(sum / static_cast<double>(objects.size()));
      solution.solved = true;
    } catch (const cv::Exception &e) {
      solution.error = e.err;
    }
    return solution;
  }

private:
  std::shared_ptr<cv::aruco::CharucoDetector>
  detectorFor(const PhCalibrationBoard &board) {
    const auto key =
        std::make_tuple(board.squaresX, board.squaresY, board.squareLength,
                        board.markerLength, static_cast<int>(board.dictionary));
    std::lock_guard lock(_mutex);
    auto &detector = _detectors[key];
    if (!detector)
      detector = std::make_shared<cv::aruco::CharucoDetector>(charucoOf(board));
    return detector;
  }

  std::mutex _mutex;
  std::map<std::tuple<int, int, float, float, int>,
           std::shared_ptr<cv::aruco::CharucoDetector>>
      _detectors;
};

} // namespace

std::shared_ptr<PhCalibrationProvider> phCreateCvCalibrationProvider() {
  return std::make_shared<Provider>();
}
