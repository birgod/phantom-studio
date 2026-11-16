#include "PhDlibFaces.hpp"

#include "PhDlibSteps.hpp"

#include <exception>

#include <dlib/image_processing.h>
#include <dlib/image_processing/frontal_face_detector.h>
#include <dlib/serialize.h>

namespace {

// The engine's EyeCorners5 runs the face's right eye then its left; dlib's
// five run its left eye (outer, inner), its right eye, then the nose. The
// same swap both ways.
constexpr int kDlibFive[5] = {2, 3, 0, 1, 4};

class PhDlibHogDetector final : public PhFaceStep {
  dlib::frontal_face_detector _detector = dlib::get_frontal_face_detector();
  int _doublings = 0;

public:
  explicit PhDlibHogDetector(int doublings) : _doublings(doublings) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      auto picture = phDlibImage(image);
      phDlibDouble(picture, _doublings);
      std::vector<dlib::rect_detection> found;
      _detector(picture, found, 0.0);
      faces.clear();
      for (const auto &detection : found) {
        PhFace face;
        phSetFaceBox(face, phDlibUndouble(detection.rect, _doublings));
        face.score = static_cast<float>(detection.detection_confidence);
        faces.push_back(std::move(face));
      }
      return true;
    } catch (const std::exception &e) {
      error = std::string("dlib HOG: ") + e.what();
      return false;
    }
  }
};

class PhDlibLandmarker final : public PhFaceStep {
  dlib::shape_predictor _predictor;

public:
  explicit PhDlibLandmarker(dlib::shape_predictor predictor)
      : _predictor(std::move(predictor)) {}

  bool run(const PhImage &image, std::vector<PhFace> &faces,
           std::string &error) override {
    try {
      const auto picture = phDlibImage(image);
      for (PhFace &face : faces)
        phSetFaceShape(face, _predictor(picture, phDlibBox(face)));
      return true;
    } catch (const std::exception &e) {
      error = std::string("dlib Landmarks: ") + e.what();
      return false;
    }
  }
};

class PhDlibFaceProvider final : public PhFaceProvider {
public:
  std::string name() const override { return kPhDlibProvider; }

  std::vector<PhFaceMethod> methods() const override {
    std::vector<PhFaceMethod> out;
    PhFaceMethod hog;
    hog.name = "dlib HOG";
    hog.stage = PhFaceStage::Detect;
    hog.description = "Faces turned to the camera, 80 pixels or more; quick "
                      "on a CPU.";
    out.push_back(hog);

    PhFaceMethod cnn;
    cnn.name = "dlib CNN";
    cnn.stage = PhFaceStage::Detect;
    cnn.modelType = "DlibModelResource";
    cnn.needsModel = true;
    cnn.description = "Faces at any angle (mmod_human_face_detector.dat); "
                      "slow on a CPU.";
    out.push_back(cnn);

    PhFaceMethod landmarks;
    landmarks.name = "dlib Landmarks";
    landmarks.stage = PhFaceStage::Landmarks;
    landmarks.modelType = "DlibModelResource";
    landmarks.needsModel = true;
    landmarks.description =
        "68 points (shape_predictor_68_face_landmarks.dat, iBUG 300-W: not "
        "for commercial use) or 5 (shape_predictor_5_face_landmarks.dat).";
    out.push_back(landmarks);

    PhFaceMethod resnet;
    resnet.name = "dlib ResNet";
    resnet.stage = PhFaceStage::Describe;
    resnet.modelType = "DlibModelResource";
    resnet.needsModel = true;
    resnet.metric = PhFaceMetric::Euclidean;
    resnet.threshold = 0.6f;
    resnet.description =
        "128 numbers (dlib_face_recognition_resnet_model_v1.dat); needs dlib "
        "Landmarks.";
    out.push_back(resnet);
    return out;
  }

  std::unique_ptr<PhFaceStep> createStep(const std::string &method,
                                         const std::string &modelFile,
                                         const PhFaceStepOptions &options,
                                         std::string &error) override {
    if (method == "dlib HOG")
      return std::make_unique<PhDlibHogDetector>(phDlibDoublings(options));
    if (method == "dlib CNN")
      return phCreateDlibCnnDetector(modelFile, options, error);
    if (method == "dlib ResNet")
      return phCreateDlibRecogniser(modelFile, error);
    if (method == "dlib Landmarks") {
      try {
        dlib::shape_predictor predictor;
        dlib::deserialize(modelFile) >> predictor;
        if (predictor.num_parts() != 68 && predictor.num_parts() != 5) {
          error = "dlib Landmarks: the model has " +
                  std::to_string(predictor.num_parts()) +
                  " points; 68 or 5 are understood.";
          return nullptr;
        }
        return std::make_unique<PhDlibLandmarker>(std::move(predictor));
      } catch (const std::exception &) {
        error = "dlib Landmarks: '" + modelFile +
                "' is not a shape predictor (shape_predictor_68_face_"
                "landmarks.dat).";
        return nullptr;
      }
    }
    return nullptr;
  }
};

} // namespace

dlib::matrix<dlib::rgb_pixel> phDlibImage(const PhImage &picture) {
  dlib::matrix<dlib::rgb_pixel> out(picture.height(), picture.width());
  const uint8_t *p = picture.data();
  for (int y = 0; y < picture.height(); ++y)
    for (int x = 0; x < picture.width(); ++x, p += 3)
      out(y, x) = dlib::rgb_pixel(p[0], p[1], p[2]);
  return out;
}

int phDlibDoublings(const PhFaceStepOptions &options) {
  int doublings = 0;
  for (int least = 80; options.smallestFace > 0 &&
                       options.smallestFace < least && doublings < 2;
       least /= 2)
    ++doublings;
  return doublings;
}

void phDlibDouble(dlib::matrix<dlib::rgb_pixel> &picture, int times) {
  for (int i = 0; i < times; ++i)
    dlib::pyramid_up(picture);
}

dlib::rectangle phDlibUndouble(const dlib::rectangle &box, int times) {
  if (times <= 0)
    return box;
  const double scale = 1.0 / static_cast<double>(1 << times);
  return dlib::rectangle(std::lround(box.left() * scale),
                         std::lround(box.top() * scale),
                         std::lround((box.right() + 1) * scale) - 1,
                         std::lround((box.bottom() + 1) * scale) - 1);
}

dlib::rectangle phDlibBox(const PhFace &face) {
  return dlib::rectangle(
      static_cast<long>(std::lround(face.x)),
      static_cast<long>(std::lround(face.y)),
      static_cast<long>(std::lround(face.x + face.width)) - 1,
      static_cast<long>(std::lround(face.y + face.height)) - 1);
}

void phSetFaceBox(PhFace &face, const dlib::rectangle &box) {
  face.x = static_cast<float>(box.left());
  face.y = static_cast<float>(box.top());
  face.width = static_cast<float>(box.width());
  face.height = static_cast<float>(box.height());
}

std::unique_ptr<dlib::full_object_detection> phDlibShape(const PhFace &face) {
  std::vector<dlib::point> parts;
  if (face.layout == PhFaceLandmarks::Ibug68 && face.landmarks.size() == 68) {
    for (const PhVector2f &p : face.landmarks)
      parts.emplace_back(std::lround(p.x()), std::lround(p.y()));
  } else if (face.layout == PhFaceLandmarks::EyeCorners5 &&
             face.landmarks.size() == 5) {
    for (const int i : kDlibFive)
      parts.emplace_back(std::lround(face.landmarks[i].x()),
                         std::lround(face.landmarks[i].y()));
  } else {
    return nullptr;
  }
  return std::make_unique<dlib::full_object_detection>(phDlibBox(face), parts);
}

void phSetFaceShape(PhFace &face, const dlib::full_object_detection &shape) {
  face.landmarks.clear();
  if (shape.num_parts() == 68) {
    face.layout = PhFaceLandmarks::Ibug68;
    for (unsigned long i = 0; i < 68; ++i)
      face.landmarks.emplace_back(static_cast<float>(shape.part(i).x()),
                                  static_cast<float>(shape.part(i).y()));
  } else if (shape.num_parts() == 5) {
    face.layout = PhFaceLandmarks::EyeCorners5;
    for (const int i : kDlibFive)
      face.landmarks.emplace_back(
          static_cast<float>(shape.part(static_cast<unsigned long>(i)).x()),
          static_cast<float>(shape.part(static_cast<unsigned long>(i)).y()));
  }
}

std::shared_ptr<PhFaceProvider> phCreateDlibFaceProvider() {
  return std::make_shared<PhDlibFaceProvider>();
}
