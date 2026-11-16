#include "PhCvCalibration.hpp"

#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include "PhCvImage.hpp"
#include "PhCvSensor.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>

#include <opencv2/calib.hpp>
#include <opencv2/features.hpp>
#include <opencv2/geometry.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/objdetect/charuco_detector.hpp>

namespace {

cv::aruco::CharucoBoard charucoOf(const PhCalibrationBoard &board) {
  // PhArucoDictionary is in OpenCV's order.
  return cv::aruco::CharucoBoard(
      cv::Size(board.columns, board.rows), board.spacing, board.markerLength,
      cv::aruco::getPredefinedDictionary(static_cast<int>(board.dictionary)));
}

constexpr double kCornerRefineReach = 1.5; // pixels
constexpr size_t kMostBlobsPerPoint = 2;
constexpr int kFewestLevels = 16; // between a picture's dark and light

// Hands findCirclesGrid the blobs already found, so they are not found again.
class KnownBlobs final : public cv::Feature2D {
public:
  std::vector<cv::KeyPoint> found;

  void detect(cv::InputArray, std::vector<cv::KeyPoint> &keypoints,
              cv::InputArray) override {
    keypoints = found;
  }
};

// A picture of a board without markers, white around what is on it.
std::shared_ptr<PhImage> drawGrid(const PhCalibrationBoard &board,
                                  int pixelsPerCell) {
  const int width = board.cellsAcross() * pixelsPerCell;
  const int height = board.cellsDown() * pixelsPerCell;
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  uint8_t *out = image->data();
  const auto put = [&](int x, int y, uint8_t value) {
    uint8_t *p = out + (static_cast<size_t>(y) * width + x) * 4;
    p[0] = p[1] = p[2] = value;
    p[3] = 255;
  };
  const bool light =
      board.lightOnDark && board.pattern != PhBoardPattern::Chessboard;
  const uint8_t ground = light ? 0 : 255;
  image->fill(ground, ground, ground, 255);
  if (board.pattern == PhBoardPattern::Chessboard) {
    for (int row = 0; row < board.rows; ++row)
      for (int column = 0; column < board.columns; ++column)
        if ((row + column) % 2 == 0)
          for (int y = 0; y < pixelsPerCell; ++y)
            for (int x = 0; x < pixelsPerCell; ++x)
              put((column + 1) * pixelsPerCell + x,
                  (row + 1) * pixelsPerCell + y, 0);
    return image;
  }
  // Each circle's edge is covered by what share of a pixel it crosses, so its
  // middle stays where it is meant to be at any size.
  const float radius = 0.5f * board.circleDiameter / board.spacing *
                       static_cast<float>(pixelsPerCell);
  const int reach = static_cast<int>(std::ceil(radius)) + 1;
  for (int id = 0; id < board.pointCount(); ++id) {
    const PhVector2f cell = board.pointCell(id);
    const float cx = cell.x() * static_cast<float>(pixelsPerCell) - 0.5f;
    const float cy = cell.y() * static_cast<float>(pixelsPerCell) - 0.5f;
    for (int y = std::max(0, static_cast<int>(cy) - reach);
         y <= std::min(height - 1, static_cast<int>(cy) + reach); ++y)
      for (int x = std::max(0, static_cast<int>(cx) - reach);
           x <= std::min(width - 1, static_cast<int>(cx) + reach); ++x) {
        const float edge = radius - std::hypot(static_cast<float>(x) - cx,
                                               static_cast<float>(y) - cy);
        const float inside = std::clamp(edge + 0.5f, 0.0f, 1.0f);
        put(x, y,
            static_cast<uint8_t>(
                std::lround(255.0f * (light ? inside : 1.0f - inside))));
      }
  }
  return image;
}

// OpenCV gives the points of a grid row by row but does not say which corner it
// started from: a picture of a board is the same board turned half way round
// often enough. This puts them in the board's own order, or empties them if
// they are not the board.
std::vector<cv::Point2f> inBoardOrder(const PhCalibrationBoard &board,
                                      const std::vector<cv::Point2f> &found,
                                      const cv::Mat &gray) {
  const int across = board.pointColumns();
  const int down = board.pointRows();
  if (static_cast<int>(found.size()) != across * down)
    return {};
  const auto taken = [&](bool flipColumns, bool flipRows) {
    std::vector<cv::Point2f> points(found.size());
    for (int row = 0; row < down; ++row)
      for (int column = 0; column < across; ++column)
        points[row * across + column] =
            found[(flipRows ? down - 1 - row : row) * across +
                  (flipColumns ? across - 1 - column : column)];
    return points;
  };

  // x runs into y clockwise on a picture, y being down, seen from the front.
  // That leaves two: one and the same turned half way round.
  const cv::Point2f alongRow = found[across - 1] - found[0];
  const cv::Point2f alongColumn = found[(down - 1) * across] - found[0];
  const bool flip = alongRow.cross(alongColumn) < 0.0f;
  std::vector<cv::Point2f> points = taken(flip, false);
  std::vector<cv::Point2f> turned = taken(!flip, true);

  // How well each fits what the board says.
  bool keep = points[0].x + points[0].y <= turned[0].x + turned[0].y;
  if (board.pattern == PhBoardPattern::Chessboard && board.hasWayUp()) {
    // The squares between the corners, dark and light by their place.
    double score = 0.0;
    for (int row = 0; row + 1 < down; ++row)
      for (int column = 0; column + 1 < across; ++column) {
        const int id = row * across + column;
        const cv::Point2f middle =
            0.25f * (points[id] + points[id + 1] + points[id + across] +
                     points[id + across + 1]);
        const int x = std::clamp(cvRound(middle.x), 0, gray.cols - 1);
        const int y = std::clamp(cvRound(middle.y), 0, gray.rows - 1);
        // The corner square is black, and the first between corners is the
        // second along and the second down: black too.
        const double value = gray.at<uint8_t>(y, x);
        score += (row + column) % 2 == 0 ? 255.0 - value : value;
      }
    const double most = 255.0 * (across - 1) * (down - 1);
    keep = score >= 0.5 * most;
  } else if (board.pattern == PhBoardPattern::AsymmetricCircles) {
    std::vector<cv::Point2f> cells;
    cells.reserve(found.size());
    for (int id = 0; id < board.pointCount(); ++id) {
      const PhVector2f cell = board.pointCell(id);
      cells.emplace_back(cell.x(), cell.y());
    }
    const auto misfit = [&](const std::vector<cv::Point2f> &candidate) {
      const cv::Mat H = cv::findHomography(cells, candidate);
      if (H.empty())
        return std::numeric_limits<double>::infinity();
      std::vector<cv::Point2f> mapped;
      cv::perspectiveTransform(cells, mapped, H);
      double sum = 0.0;
      for (size_t i = 0; i < mapped.size(); ++i) {
        const cv::Point2f d = mapped[i] - candidate[i];
        sum += d.dot(d);
      }
      return std::sqrt(sum / static_cast<double>(mapped.size()));
    };
    const double one = misfit(points);
    const double other = misfit(turned);
    // On even rows the two fit alike.
    if (one < 0.5 * other)
      keep = true;
    else if (other < 0.5 * one)
      keep = false;
    // Neither: a row of the picture is at most this far from where it belongs.
    const double step = cv::norm(found[1] - found[0]) / 2.0;
    if (std::min(one, other) > 0.25 * step)
      return {};
  }
  return keep ? points : turned;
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
                                     int pixelsPerCell) override {
    if (board.pattern != PhBoardPattern::ChArUco)
      return drawGrid(board, pixelsPerCell);
    try {
      cv::Mat gray, rgba;
      charucoOf(board).generateImage(
          cv::Size(board.columns * pixelsPerCell, board.rows * pixelsPerCell),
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

    if (board.pattern != PhBoardPattern::ChArUco) {
      try {
        std::vector<cv::Point2f> points =
            inBoardOrder(board, findGrid(gray, board), gray);
        detection.ids.reserve(points.size());
        detection.pixels.reserve(points.size());
        for (size_t i = 0; i < points.size(); ++i) {
          detection.ids.push_back(static_cast<int>(i));
          detection.pixels.emplace_back(points[i].x, points[i].y);
        }
      } catch (const cv::Exception &) {
        detection.ids.clear();
        detection.pixels.clear();
      }
      return detection;
    }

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

  std::vector<PhPictureMatches> matchPictures(
      const std::vector<std::shared_ptr<const PhImage>> &pictures) override {
    // Enough to place a camera: beyond this it is only slower.
    constexpr int kLongestSide = 1600;
    constexpr int kMostFeatures = 4000;
    constexpr float kRatio = 0.75f;

    struct Features {
      std::vector<cv::KeyPoint> points;
      cv::Mat descriptors;
      float scale = 1.0f;
    };
    std::vector<Features> features(pictures.size());
    std::vector<PhPictureMatches> answers;
    try {
      const cv::Ptr<cv::SIFT> sift = cv::SIFT::create(kMostFeatures);
      for (size_t i = 0; i < pictures.size(); ++i) {
        if (!pictures[i] || !pictures[i]->isValid())
          continue;
        const cv::Mat mat = PhCv::toMat(*pictures[i]);
        if (mat.empty())
          continue;
        cv::Mat gray = mat;
        if (mat.channels() == 4)
          cv::cvtColor(mat, gray, cv::COLOR_RGBA2GRAY);
        else if (mat.channels() == 3)
          cv::cvtColor(mat, gray, cv::COLOR_RGB2GRAY);
        const int longest = std::max(gray.cols, gray.rows);
        if (longest > kLongestSide) {
          features[i].scale = static_cast<float>(longest) / kLongestSide;
          cv::Mat smaller;
          cv::resize(gray, smaller, cv::Size(), 1.0 / features[i].scale,
                     1.0 / features[i].scale, cv::INTER_AREA);
          gray = smaller;
        }
        sift->detectAndCompute(gray, cv::noArray(), features[i].points,
                               features[i].descriptors);
      }

      const cv::BFMatcher matcher(cv::NORM_L2);
      // What of `from` has a clear best in `to`: index in `to`, or -1.
      const auto clearBest = [&](const cv::Mat &from, const cv::Mat &to) {
        std::vector<int> best(from.rows, -1);
        std::vector<std::vector<cv::DMatch>> nearest;
        matcher.knnMatch(from, to, nearest, 2);
        for (const auto &two : nearest)
          if (two.size() == 2 && two[0].distance < kRatio * two[1].distance)
            best[two[0].queryIdx] = two[0].trainIdx;
        return best;
      };
      for (size_t a = 0; a < features.size(); ++a)
        for (size_t b = a + 1; b < features.size(); ++b) {
          if (features[a].descriptors.rows < 2 ||
              features[b].descriptors.rows < 2)
            continue;
          const std::vector<int> ab =
              clearBest(features[a].descriptors, features[b].descriptors);
          const std::vector<int> ba =
              clearBest(features[b].descriptors, features[a].descriptors);
          PhPictureMatches match;
          match.a = static_cast<int>(a);
          match.b = static_cast<int>(b);
          for (size_t i = 0; i < ab.size(); ++i) {
            if (ab[i] < 0 || ba[ab[i]] != static_cast<int>(i))
              continue;
            const cv::Point2f pa = features[a].points[i].pt * features[a].scale;
            const cv::Point2f pb =
                features[b].points[ab[i]].pt * features[b].scale;
            match.inA.emplace_back(pa.x, pa.y);
            match.inB.emplace_back(pb.x, pb.y);
          }
          if (!match.inA.empty())
            answers.push_back(std::move(match));
        }
    } catch (const cv::Exception &e) {
      PH_LOG_WARN("Could not compare pictures: {}", e.err);
      return {};
    }
    return answers;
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
  static std::vector<cv::Point2f> findGrid(const cv::Mat &gray,
                                           const PhCalibrationBoard &board) {
    return board.pattern == PhBoardPattern::Chessboard
               ? findCorners(gray, board)
               : findCircles(gray, board);
  }

  // Sector based: it goes on finding a board through blur and noise where the
  // older finder loses it or takes seconds, in a steady 50 ms at 720p. Its
  // corners are a little off on a tilted board, so they are refined after, and
  // any the refining walks away from (it can, through noise) stay as they were.
  static std::vector<cv::Point2f> findCorners(const cv::Mat &gray,
                                              const PhCalibrationBoard &board) {
    std::vector<cv::Point2f> points;
    if (!cv::findChessboardCornersSB(
            gray, cv::Size(board.pointColumns(), board.pointRows()), points))
      return {};
    float nearest = std::numeric_limits<float>::max();
    for (size_t i = 0; i + 1 < points.size(); ++i)
      nearest = std::min(
          nearest, static_cast<float>(cv::norm(points[i + 1] - points[i])));
    const int half = std::clamp(cvRound(nearest / 4.0f), 2, 11);
    std::vector<cv::Point2f> refined = points;
    cv::cornerSubPix(
        gray, refined, cv::Size(half, half), cv::Size(-1, -1),
        cv::TermCriteria(cv::TermCriteria::EPS + cv::TermCriteria::MAX_ITER, 30,
                         0.001));
    for (size_t i = 0; i < points.size(); ++i)
      if (cv::norm(refined[i] - points[i]) < kCornerRefineReach)
        points[i] = refined[i];
    return points;
  }

  static std::vector<cv::Point2f> findCircles(const cv::Mat &gray,
                                              const PhCalibrationBoard &board) {
    // The default blob detector stops at 5000 pixels, about 80 across: a board
    // near a camera of any size is past that.
    cv::SimpleBlobDetector::Params params;
    // Looks between the picture's own dark and light: fixed levels reach up
    // into the grain of a dim picture's white, and each speck becomes a blob.
    int histogram[256] = {};
    for (int y = 0; y < gray.rows; ++y) {
      const uint8_t *row = gray.ptr<uint8_t>(y);
      for (int x = 0; x < gray.cols; ++x)
        ++histogram[row[x]];
    }
    const size_t tail = gray.total() / 100;
    int dark = 0;
    int light = 255;
    for (size_t seen = 0; dark < 255 && seen + histogram[dark] <= tail; ++dark)
      seen += histogram[dark];
    for (size_t seen = 0; light > 0 && seen + histogram[light] <= tail; --light)
      seen += histogram[light];
    if (light - dark < kFewestLevels)
      return {};
    params.minThreshold = static_cast<float>(dark) + 0.25f * (light - dark);
    params.maxThreshold = static_cast<float>(dark) + 0.75f * (light - dark);
    params.thresholdStep = (params.maxThreshold - params.minThreshold) / 5.0f;
    params.blobColor = board.lightOnDark ? 255 : 0;
    params.minArea = 9.0f;
    params.maxArea = static_cast<float>(gray.total()) /
                     static_cast<float>(std::max(board.pointCount(), 1));
    params.filterByCircularity = true;
    params.minCircularity = 0.5f;
    params.minConvexity = 0.8f;
    params.minInertiaRatio = 0.05f;
    const auto blobs = cv::makePtr<KnownBlobs>();
    cv::SimpleBlobDetector::create(params)->detect(gray, blobs->found);

    // Searching for a grid among many blobs takes seconds, and a live view
    // would stand still for them. This many is not a board with a little around
    // it, and most of what a camera sees between boards is exactly that.
    const size_t wanted = static_cast<size_t>(board.pointCount());
    if (blobs->found.size() < wanted ||
        blobs->found.size() > kMostBlobsPerPoint * wanted)
      return {};

    const cv::Size size(board.pointColumns(), board.pointRows());
    const int shape = board.pattern == PhBoardPattern::Circles
                          ? cv::CALIB_CB_SYMMETRIC_GRID
                          : cv::CALIB_CB_ASYMMETRIC_GRID;
    std::vector<cv::Point2f> points;
    if (cv::findCirclesGrid(gray, size, points, shape, blobs))
      return points;
    // More at home on a steeply tilted board, and slower.
    if (cv::findCirclesGrid(gray, size, points, shape | cv::CALIB_CB_CLUSTERING,
                            blobs))
      return points;
    return {};
  }

  std::shared_ptr<cv::aruco::CharucoDetector>
  detectorFor(const PhCalibrationBoard &board) {
    const auto key =
        std::make_tuple(board.columns, board.rows, board.spacing,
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
