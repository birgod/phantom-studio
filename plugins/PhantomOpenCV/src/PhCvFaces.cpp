#include "PhCvFaces.hpp"

#include <core/PhImage.hpp>
#include <cv/PhFaceAnalysis.hpp>

#include <exception>
#include <filesystem>

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/objdetect/face.hpp>
#include <opencv2/xobjdetect.hpp>

namespace {

constexpr const char *kHaarCascade = "haarcascade_frontalface_default.xml";

// The engine hands pictures over as RGB; OpenCV's networks were trained on
// BGR.
cv::Mat bgrOf(const PhImage &image) {
  const cv::Mat rgb(image.height(), image.width(), CV_8UC3,
                    const_cast<uint8_t *>(image.data()),
                    static_cast<size_t>(image.width()) * 3);
  cv::Mat bgr;
  cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
  return bgr;
}

class PhCvHaarDetector final : public PhFaceStep {
  cv::CascadeClassifier _cascade;
  int _smallest = 0;

public:
  PhCvHaarDetector(cv::CascadeClassifier cascade, int smallest)
      : _cascade(std::move(cascade)), _smallest(smallest) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      const cv::Mat rgb(image.height(), image.width(), CV_8UC3,
                        const_cast<uint8_t *>(image.data()),
                        static_cast<size_t>(image.width()) * 3);
      cv::Mat gray;
      cv::cvtColor(rgb, gray, cv::COLOR_RGB2GRAY);
      cv::equalizeHist(gray, gray);
      std::vector<cv::Rect> found;
      std::vector<int> levels;
      std::vector<double> weights;
      // The cascade's own window is 24 pixels; by default a twentieth of the
      // picture, which keeps a large one quick.
      const int least =
          _smallest > 0
              ? std::max(24, _smallest)
              : std::max(24, std::min(image.width(), image.height()) / 20);
      _cascade.detectMultiScale(gray, found, levels, weights, 1.1, 4, 0,
                                cv::Size(least, least), cv::Size(), true);
      faces.clear();
      for (size_t i = 0; i < found.size(); ++i) {
        PhFace face;
        face.x = static_cast<float>(found[i].x);
        face.y = static_cast<float>(found[i].y);
        face.width = static_cast<float>(found[i].width);
        face.height = static_cast<float>(found[i].height);
        face.score = i < weights.size() ? static_cast<float>(weights[i]) : 0.0f;
        faces.push_back(std::move(face));
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("OpenCV Haar: ") + e.what();
      return false;
    }
  }
};

class PhCvYuNetDetector final : public PhFaceStep {
  cv::Ptr<cv::FaceDetectorYN> _net;

public:
  explicit PhCvYuNetDetector(cv::Ptr<cv::FaceDetectorYN> net)
      : _net(std::move(net)) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      const cv::Mat bgr = bgrOf(image);
      _net->setInputSize(bgr.size());
      cv::Mat found;
      _net->detect(bgr, found);
      faces.clear();
      for (int row = 0; row < found.rows; ++row) {
        const float *f = found.ptr<float>(row);
        PhFace face;
        face.x = f[0];
        face.y = f[1];
        face.width = f[2];
        face.height = f[3];
        // The right eye, the left, the nose, the mouth's right corner, its
        // left: the face's own, as Points5 has them.
        face.layout = PhFaceLandmarks::Points5;
        for (int i = 0; i < 5; ++i)
          face.landmarks.emplace_back(f[4 + 2 * i], f[5 + 2 * i]);
        face.score = f[14];
        faces.push_back(std::move(face));
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("OpenCV YuNet: ") + e.what();
      return false;
    }
  }
};

class PhCvSFaceRecogniser final : public PhFaceStep {
  cv::Ptr<cv::FaceRecognizerSF> _net;

public:
  explicit PhCvSFaceRecogniser(cv::Ptr<cv::FaceRecognizerSF> net)
      : _net(std::move(net)) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      cv::Mat bgr;
      bool any = false;
      for (PhFace &face : faces) {
        const auto five = phFacePoints5(face);
        if (!five)
          continue;
        if (bgr.empty())
          bgr = bgrOf(image);
        // A row as YuNet gives it: the box, the five points, the score.
        cv::Mat row(1, 15, CV_32F);
        float *r = row.ptr<float>(0);
        r[0] = face.x;
        r[1] = face.y;
        r[2] = face.width;
        r[3] = face.height;
        for (int i = 0; i < 5; ++i) {
          r[4 + 2 * i] = (*five)[static_cast<size_t>(i)].x();
          r[5 + 2 * i] = (*five)[static_cast<size_t>(i)].y();
        }
        r[14] = face.score;
        cv::Mat aligned, feature;
        _net->alignCrop(bgr, row, aligned);
        _net->feature(aligned, feature);
        face.descriptor.assign(feature.ptr<float>(0),
                               feature.ptr<float>(0) + feature.total());
        face.descriptorSpace = "OpenCV SFace";
        any = true;
      }
      if (!any && !faces.empty()) {
        error = "OpenCV SFace aligns a face by five points: use YuNet, or "
                "68 landmarks.";
        return false;
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("OpenCV SFace: ") + e.what();
      return false;
    }
  }
};

class PhCvFaceProvider final : public PhFaceProvider {
  std::string _haarFolder;

public:
  explicit PhCvFaceProvider(std::string haarFolder)
      : _haarFolder(std::move(haarFolder)) {}

  std::string name() const override { return kPhCvFaceProvider; }

  std::vector<PhFaceMethod> methods() const override {
    std::vector<PhFaceMethod> out;
    PhFaceMethod haar;
    haar.name = "OpenCV Haar";
    haar.stage = PhFaceStage::Detect;
    haar.description =
        "Viola-Jones' frontal cascade: quickest, least sure, faces turned to "
        "the camera.";
    out.push_back(haar);

    PhFaceMethod yunet;
    yunet.name = "OpenCV YuNet";
    yunet.stage = PhFaceStage::Detect;
    yunet.modelType = "ModelResource";
    yunet.needsModel = true;
    yunet.description = "Sure and quick at any size, with five points "
                        "(face_detection_yunet_2023mar.onnx).";
    out.push_back(yunet);

    PhFaceMethod sface;
    sface.name = "OpenCV SFace";
    sface.stage = PhFaceStage::Describe;
    sface.modelType = "ModelResource";
    sface.needsModel = true;
    sface.metric = PhFaceMetric::Cosine;
    // OpenCV's: the same person at a cosine similarity of 0.363 or more.
    sface.threshold = 1.0f - 0.363f;
    sface.description = "128 numbers (face_recognition_sface_2021dec.onnx); "
                        "needs five points (YuNet, or 68 landmarks).";
    out.push_back(sface);
    return out;
  }

  std::unique_ptr<PhFaceStep> createStep(const std::string &method,
                                         const std::string &modelFile,
                                         const PhFaceStepOptions &options,
                                         std::string &error) override {
    try {
      if (method == "OpenCV Haar") {
        const std::string path =
            (std::filesystem::path(_haarFolder) / kHaarCascade).string();
        cv::CascadeClassifier cascade;
        if (_haarFolder.empty() || !cascade.load(path)) {
          error = std::string("OpenCV Haar: the cascade ") + kHaarCascade +
                  " is not in the plugin's resources.";
          return nullptr;
        }
        return std::make_unique<PhCvHaarDetector>(std::move(cascade),
                                                  options.smallestFace);
      }
      if (method == "OpenCV YuNet") {
        // Less sure than 0.8 is mostly not a face (opencv_zoo's examples
        // take 0.9); a tracker's minScore asks for more.
        auto net = cv::FaceDetectorYN::create(modelFile, "", cv::Size(320, 320),
                                              0.8f, 0.3f, 5000);
        if (!net) {
          error = "OpenCV YuNet: '" + modelFile + "' does not load.";
          return nullptr;
        }
        return std::make_unique<PhCvYuNetDetector>(std::move(net));
      }
      if (method == "OpenCV SFace") {
        auto net = cv::FaceRecognizerSF::create(modelFile, "");
        if (!net) {
          error = "OpenCV SFace: '" + modelFile + "' does not load.";
          return nullptr;
        }
        return std::make_unique<PhCvSFaceRecogniser>(std::move(net));
      }
    } catch (const std::exception &e) {
      error =
          method + ": '" + modelFile + "' is not its model (" + e.what() + ").";
    }
    return nullptr;
  }
};

} // namespace

std::shared_ptr<PhFaceProvider>
phCreateCvFaceProvider(const std::string &haarFolder) {
  return std::make_shared<PhCvFaceProvider>(haarFolder);
}
