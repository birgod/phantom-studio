#include "PhCvOpticalFlow.hpp"

#include <core/PhImage.hpp>

#include <algorithm>
#include <cstring>
#include <exception>

#include <opencv2/imgproc.hpp>
#include <opencv2/video.hpp>

namespace {

constexpr const char *kDis = "OpenCV DIS";
constexpr const char *kFarneback = "OpenCV Farneback";
constexpr const char *kLucasKanade = "OpenCV Lucas-Kanade";

cv::Mat greyOf(const PhImage &image) {
  const cv::Mat rgb(image.height(), image.width(), CV_8UC3,
                    const_cast<uint8_t *>(image.data()),
                    static_cast<size_t>(image.width()) * 3);
  cv::Mat grey;
  cv::cvtColor(rgb, grey, cv::COLOR_RGB2GRAY);
  return grey;
}

bool toFlow(const cv::Mat &mat, PhImage &flow) {
  if (mat.type() != CV_32FC2 || !mat.isContinuous())
    return false;
  flow.resize(mat.cols, mat.rows, PhPixelFormat::RG32F);
  std::memcpy(flow.data(), mat.data, flow.totalBytes());
  return true;
}

// The greys of a pair. When the sequence continues, the previous picture is
// the last pair's next, and its grey is kept rather than made again. (Not
// told apart by address: a freed picture's address is a new one's.)
class Greys {
  cv::Mat _last;

public:
  void of(const PhImage &previous, const PhImage &next, bool continues,
          cv::Mat &first, cv::Mat &second) {
    first = continues && _last.cols == previous.width() &&
                    _last.rows == previous.height()
                ? _last
                : greyOf(previous);
    second = greyOf(next);
    _last = second;
  }
  void forget() { _last.release(); }
};

class PhCvDisStep final : public PhDenseFlowStep {
  cv::Ptr<cv::DISOpticalFlow> _dis;
  int _presetScale = 0;
  Greys _greys;
  cv::Mat _flow;

public:
  explicit PhCvDisStep(PhFlowQuality quality) {
    _dis = cv::DISOpticalFlow::create(
        quality == PhFlowQuality::Fast   ? cv::DISOpticalFlow::PRESET_ULTRAFAST
        : quality == PhFlowQuality::Fine ? cv::DISOpticalFlow::PRESET_MEDIUM
                                         : cv::DISOpticalFlow::PRESET_FAST);
    _presetScale = _dis->getFinestScale();
  }

  // The quick presets stop a quarter of the way down, which on a small
  // picture is too coarse to say a pixel: 160x120 read a pixel as 1.15.
  // Finer, until its finest level is at least 80 pixels across.
  void fitTo(int width, int height) {
    int scale = _presetScale;
    while (scale > 0 && (std::min(width, height) >> scale) < 80)
      --scale;
    if (scale != _dis->getFinestScale())
      _dis->setFinestScale(scale);
  }

  bool run(const PhImage &previous, const PhImage &next, bool continues,
           PhImage &flow, std::string &error) override {
    try {
      cv::Mat a, b;
      _greys.of(previous, next, continues, a, b);
      // The last flow is where this one starts, when it is of the pair before.
      if (!continues)
        _flow.release();
      fitTo(a.cols, a.rows);
      _dis->calc(a, b, _flow);
      if (!toFlow(_flow, flow)) {
        error = "OpenCV DIS gave no flow.";
        return false;
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("OpenCV DIS: ") + e.what();
      _flow.release();
      _greys.forget();
      return false;
    }
  }
};

class PhCvFarnebackStep final : public PhDenseFlowStep {
  PhFlowQuality _quality;
  Greys _greys;
  cv::Mat _flow;

public:
  explicit PhCvFarnebackStep(PhFlowQuality quality) : _quality(quality) {}

  bool run(const PhImage &previous, const PhImage &next, bool continues,
           PhImage &flow, std::string &error) override {
    try {
      cv::Mat a, b;
      _greys.of(previous, next, continues, a, b);
      int levels = 3, window = 15, iterations = 3, polyN = 5;
      double sigma = 1.2;
      if (_quality == PhFlowQuality::Fast) {
        window = 9;
        iterations = 2;
      } else if (_quality == PhFlowQuality::Fine) {
        levels = 5;
        window = 21;
        iterations = 5;
        polyN = 7;
        sigma = 1.5;
      }
      int flags = 0;
      if (continues && _flow.size() == a.size())
        flags |= cv::OPTFLOW_USE_INITIAL_FLOW;
      else
        _flow.release();
      cv::calcOpticalFlowFarneback(a, b, _flow, 0.5, levels, window, iterations,
                                   polyN, sigma, flags);
      if (!toFlow(_flow, flow)) {
        error = "OpenCV Farneback gave no flow.";
        return false;
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("OpenCV Farneback: ") + e.what();
      _flow.release();
      _greys.forget();
      return false;
    }
  }
};

class PhCvLucasKanadeStep final : public PhPointFlowStep {
  cv::Size _window;
  int _levels;

public:
  PhCvLucasKanadeStep(int window, int levels)
      : _window(window, window), _levels(levels) {}

  bool run(const PhImage &previous, const PhImage &next,
           const std::vector<PhVector2f> &points,
           std::vector<PhVector2f> &moved, std::vector<uint8_t> &found,
           std::string &error) override {
    moved.clear();
    found.clear();
    if (points.empty())
      return true;
    try {
      const cv::Mat a = greyOf(previous);
      const cv::Mat b = greyOf(next);
      std::vector<cv::Point2f> from, to;
      from.reserve(points.size());
      for (const PhVector2f &p : points)
        from.emplace_back(p.x(), p.y());
      std::vector<uint8_t> status;
      std::vector<float> errors;
      cv::calcOpticalFlowPyrLK(
          a, b, from, to, status, errors, _window, _levels,
          cv::TermCriteria(cv::TermCriteria::COUNT | cv::TermCriteria::EPS, 30,
                           0.01));
      moved.resize(points.size());
      found.resize(points.size());
      for (size_t i = 0; i < points.size(); ++i) {
        moved[i] = i < to.size() ? PhVector2f(to[i].x, to[i].y) : points[i];
        found[i] = i < status.size() ? status[i] : 0;
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("OpenCV Lucas-Kanade: ") + e.what();
      return false;
    }
  }
};

class PhCvFlowProvider final : public PhOpticalFlowProvider {
public:
  std::string name() const override { return kPhCvFlowProvider; }

  std::vector<PhFlowMethod> methods() const override {
    std::vector<PhFlowMethod> out(3);
    out[0].name = kDis;
    out[0].kind = PhFlowKind::Dense;
    out[0].description =
        "Dense Inverse Search: quick enough for live video on a CPU.";
    out[1].name = kFarneback;
    out[1].kind = PhFlowKind::Dense;
    out[1].description = "Farneback's polynomial expansion: smoother, slower.";
    out[2].name = kLucasKanade;
    out[2].kind = PhFlowKind::Points;
    out[2].description =
        "Pyramidal Lucas-Kanade: each point by the picture around it.";
    return out;
  }

  std::unique_ptr<PhDenseFlowStep> createDense(const std::string &method,
                                               const std::string &,
                                               const PhFlowStepOptions &options,
                                               std::string &error) override {
    try {
      if (method == kDis)
        return std::make_unique<PhCvDisStep>(options.quality);
      if (method == kFarneback)
        return std::make_unique<PhCvFarnebackStep>(options.quality);
    } catch (const std::exception &e) {
      error = method + ": " + e.what();
      return nullptr;
    }
    error = "'" + method + "' finds no flow picture.";
    return nullptr;
  }

  std::unique_ptr<PhPointFlowStep>
  createPoints(const std::string &method, const std::string &,
               const PhFlowStepOptions &options, std::string &error) override {
    if (method != kLucasKanade) {
      error = "'" + method + "' does not follow points.";
      return nullptr;
    }
    const int levels = options.levels > 0
                           ? options.levels
                           : (options.quality == PhFlowQuality::Fast   ? 2
                              : options.quality == PhFlowQuality::Fine ? 4
                                                                       : 3);
    const int window = options.window > 0 ? std::max(3, options.window) : 21;
    return std::make_unique<PhCvLucasKanadeStep>(window, levels);
  }
};

} // namespace

std::shared_ptr<PhOpticalFlowProvider> phCreateCvFlowProvider() {
  return std::make_shared<PhCvFlowProvider>();
}
