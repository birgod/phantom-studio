#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <cv/PhFaceAnalysis.hpp>
#include <cv/PhFaceTracking.hpp>
#include "PhDlibFaces.hpp"
#include "PhDlibModelResource.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>

#include <gtest/gtest.h>

// With real models and pictures when they are given:
//   PHANTOM_DLIB_MODELS   a folder with dlib's .dat files
//                         (shape_predictor_68_face_landmarks.dat,
//                         shape_predictor_5_face_landmarks.dat,
//                         mmod_human_face_detector.dat,
//                         dlib_face_recognition_resnet_model_v1.dat)
//   PHANTOM_FACE_IMAGES   a folder of pictures with faces: dlib's
//                         examples/faces (2008_007676.jpg, bald_guys.jpg)

namespace {

std::string fromEnv(const char *name, const char *file = nullptr) {
  const char *value = std::getenv(name);
  if (!value || !*value)
    return {};
  const std::filesystem::path path =
      file ? std::filesystem::path(value) / file : std::filesystem::path(value);
  return std::filesystem::exists(path) ? path.string() : std::string();
}

std::shared_ptr<PhImage> picture(const std::string &name) {
  const std::string path = fromEnv("PHANTOM_FACE_IMAGES", name.c_str());
  if (path.empty())
    return nullptr;
  PhImage loaded;
  PhReadImage(path, loaded);
  return loaded.isValid() ? PhImageOps::convert(loaded, PhPixelFormat::RGB8)
                          : nullptr;
}

std::shared_ptr<PhImage> mirrored(const PhImage &image) {
  auto out =
      std::make_shared<PhImage>(image.width(), image.height(), image.format());
  const int w = image.width();
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < w; ++x)
      for (int c = 0; c < 3; ++c)
        out->data()[(y * w + x) * 3 + c] =
            image.data()[(y * w + (w - 1 - x)) * 3 + c];
  return out;
}

// The example pictures are 500 pixels across, their faces 40 or so: half
// what dlib's detectors see.
std::unique_ptr<PhFaceStep> step(const char *method, const char *model = "",
                                 int smallestFace = 40) {
  std::string error;
  const std::string file = *model ? fromEnv("PHANTOM_DLIB_MODELS", model) : "";
  PhFaceStepOptions options;
  options.smallestFace = smallestFace;
  auto made =
      phCreateDlibFaceProvider()->createStep(method, file, options, error);
  EXPECT_TRUE(made) << error;
  return made;
}

#define REQUIRE(value, why)                                                    \
  if (!(value))                                                                \
  GTEST_SKIP() << why

} // namespace

TEST(PhantomDlib, NamesItsWays) {
  const auto methods = phCreateDlibFaceProvider()->methods();
  ASSERT_EQ(methods.size(), 4u);
  EXPECT_EQ(methods[0].name, "dlib HOG");
  EXPECT_FALSE(methods[0].needsModel);
  EXPECT_EQ(methods[3].stage, PhFaceStage::Describe);
  EXPECT_EQ(methods[3].threshold, 0.6f);
  std::string error;
  EXPECT_FALSE(phCreateDlibFaceProvider()->createStep(
      "dlib Landmarks", "/nowhere.dat", {}, error));
  EXPECT_NE(error.find("not a shape predictor"), std::string::npos) << error;
}

TEST(PhantomDlib, TellsItsModelsApart) {
  const std::string folder = fromEnv("PHANTOM_DLIB_MODELS");
  REQUIRE(!folder.empty(), "PHANTOM_DLIB_MODELS not set");
  const auto kind = [&](const char *file) {
    return phDlibModelKind((std::filesystem::path(folder) / file).string());
  };
  EXPECT_EQ(kind("mmod_human_face_detector.dat"),
            PhDlibModelKind::FaceDetector);
  EXPECT_EQ(kind("dlib_face_recognition_resnet_model_v1.dat"),
            PhDlibModelKind::FaceDescriptor);
  EXPECT_EQ(kind("shape_predictor_68_face_landmarks.dat"),
            PhDlibModelKind::ShapePredictor);
  EXPECT_EQ(kind("missing.dat"), PhDlibModelKind::Missing);
}

TEST(PhantomDlib, FindsSmallFacesAndTheirPoints) {
  const auto group = picture("2008_007676.jpg");
  REQUIRE(group, "PHANTOM_FACE_IMAGES not set");
  REQUIRE(!fromEnv("PHANTOM_DLIB_MODELS").empty(),
          "PHANTOM_DLIB_MODELS not set");
  // Unasked, faces this small are not seen.
  auto wide = step("dlib HOG", "", 0);
  std::string error;
  std::vector<PhFace> faces;
  ASSERT_TRUE(wide->run(*group, faces, error)) << error;
  EXPECT_TRUE(faces.empty());

  auto hog = step("dlib HOG");
  auto landmarks =
      step("dlib Landmarks", "shape_predictor_68_face_landmarks.dat");
  ASSERT_TRUE(hog && landmarks);
  ASSERT_TRUE(hog->run(*group, faces, error)) << error;
  ASSERT_GE(faces.size(), 3u);
  ASSERT_TRUE(landmarks->run(*group, faces, error)) << error;
  const PhCameraIntrinsics lens =
      phAssumedFaceLens(group->width(), group->height());
  for (const PhFace &face : faces) {
    ASSERT_EQ(face.layout, PhFaceLandmarks::Ibug68);
    // The points are on the face, and its right eye is on the picture's left.
    const auto eyes = phFaceEyes(face);
    ASSERT_TRUE(eyes);
    EXPECT_LT((*eyes)[0].x(), (*eyes)[1].x());
    EXPECT_GT((*eyes)[0].x(), face.x);
    EXPECT_LT((*eyes)[1].x(), face.x + face.width);
    // An average face fits the points to within a few percent of the face:
    // the rest is how this face differs from it.
    const auto pose = phSolveHeadPose(face, lens);
    ASSERT_TRUE(pose);
    EXPECT_GT(pose->position.z(), 0.2f);
    EXPECT_LT(pose->error, 0.08f * face.width);
  }
}

// dlib's own example of telling people apart: two dozen photos of four bald
// men, and the ResNet puts them in four.
TEST(PhantomDlib, TellsPeopleApart) {
  const auto collage = picture("bald_guys.jpg");
  REQUIRE(collage, "PHANTOM_FACE_IMAGES not set");
  REQUIRE(!fromEnv("PHANTOM_DLIB_MODELS").empty(),
          "PHANTOM_DLIB_MODELS not set");
  auto hog = step("dlib HOG", "", 0);
  auto landmarks =
      step("dlib Landmarks", "shape_predictor_68_face_landmarks.dat");
  auto resnet =
      step("dlib ResNet", "dlib_face_recognition_resnet_model_v1.dat");
  std::string error;
  std::vector<PhFace> faces;
  ASSERT_TRUE(hog->run(*collage, faces, error)) << error;
  ASSERT_TRUE(landmarks->run(*collage, faces, error)) << error;
  ASSERT_TRUE(resnet->run(*collage, faces, error)) << error;
  ASSERT_EQ(faces.size(), 24u);

  // Faces nearer than 0.6 are one person, and so is whoever they lead to.
  std::vector<int> person(faces.size(), -1);
  int people = 0;
  for (size_t i = 0; i < faces.size(); ++i) {
    if (person[i] >= 0)
      continue;
    std::vector<size_t> open{i};
    person[i] = people;
    while (!open.empty()) {
      const size_t a = open.back();
      open.pop_back();
      for (size_t b = 0; b < faces.size(); ++b)
        if (person[b] < 0 &&
            phFaceDistance(faces[a].descriptor, faces[b].descriptor,
                           PhFaceMetric::Euclidean) < 0.6f) {
          person[b] = people;
          open.push_back(b);
        }
    }
    ++people;
  }
  EXPECT_EQ(people, 4);

  // The same men in a mirror are still themselves.
  const auto flipped = mirrored(*collage);
  std::vector<PhFace> again;
  ASSERT_TRUE(hog->run(*flipped, again, error));
  ASSERT_TRUE(landmarks->run(*flipped, again, error));
  ASSERT_TRUE(resnet->run(*flipped, again, error));
  std::vector<PhFacePerson> known;
  for (size_t i = 0; i < faces.size(); ++i)
    known.push_back(
        {std::to_string(person[i]), "dlib ResNet", faces[i].descriptor});
  int right = 0;
  for (const PhFace &face : again) {
    const auto match = phIdentifyFace(face.descriptor, "dlib ResNet",
                                      PhFaceMetric::Euclidean, 0.6f, known);
    // Who was where the face is, mirrored.
    for (size_t i = 0; i < faces.size(); ++i)
      if (std::abs(face.x + face.width / 2.0f -
                   (collage->width() - faces[i].x - faces[i].width / 2.0f)) <
              faces[i].width / 4.0f &&
          std::abs(face.y - faces[i].y) < faces[i].height / 4.0f)
        right += match && match->person == std::to_string(person[i]);
  }
  EXPECT_EQ(right, static_cast<int>(faces.size()));

  // Faces at rest in photographs: eyes open, almost all.
  int open = 0;
  for (const PhFace &face : faces) {
    const auto expressions = phFaceExpressions(*phFaceMeasures(face));
    open += expressions.at("eyeBlinkLeft") < 0.5f &&
            expressions.at("eyeBlinkRight") < 0.5f;
  }
  EXPECT_GE(open, 20);
}

TEST(PhantomDlib, FivePointsAlignTheFaceToo) {
  const auto group = picture("2008_007676.jpg");
  REQUIRE(group, "PHANTOM_FACE_IMAGES not set");
  REQUIRE(!fromEnv("PHANTOM_DLIB_MODELS").empty(),
          "PHANTOM_DLIB_MODELS not set");
  auto hog = step("dlib HOG");
  auto five = step("dlib Landmarks", "shape_predictor_5_face_landmarks.dat");
  auto sixtyEight =
      step("dlib Landmarks", "shape_predictor_68_face_landmarks.dat");
  auto resnet =
      step("dlib ResNet", "dlib_face_recognition_resnet_model_v1.dat");
  std::string error;
  std::vector<PhFace> byFive, bySixtyEight;
  ASSERT_TRUE(hog->run(*group, byFive, error));
  bySixtyEight = byFive;
  ASSERT_TRUE(five->run(*group, byFive, error));
  ASSERT_TRUE(sixtyEight->run(*group, bySixtyEight, error));
  ASSERT_TRUE(resnet->run(*group, byFive, error)) << error;
  ASSERT_TRUE(resnet->run(*group, bySixtyEight, error)) << error;
  for (size_t i = 0; i < byFive.size(); ++i) {
    ASSERT_EQ(byFive[i].layout, PhFaceLandmarks::EyeCorners5);
    // The eyes where the 68 put them: the five are in the engine's order.
    const auto eyes5 = phFaceEyes(byFive[i]);
    const auto eyes68 = phFaceEyes(bySixtyEight[i]);
    EXPECT_LT(((*eyes5)[0] - (*eyes68)[0]).norm(), 0.08f * byFive[i].width);
    EXPECT_LT(((*eyes5)[1] - (*eyes68)[1]).norm(), 0.08f * byFive[i].width);
    // The same person whichever landmarks aligned them.
    EXPECT_LT(phFaceDistance(byFive[i].descriptor, bySixtyEight[i].descriptor,
                             PhFaceMetric::Euclidean),
              0.4f);
  }
}

TEST(PhantomDlib, TheCnnFindsTheSameFaces) {
  const auto group = picture("2008_007676.jpg");
  REQUIRE(group, "PHANTOM_FACE_IMAGES not set");
  REQUIRE(!fromEnv("PHANTOM_DLIB_MODELS").empty(),
          "PHANTOM_DLIB_MODELS not set");
  auto hog = step("dlib HOG");
  auto cnn = step("dlib CNN", "mmod_human_face_detector.dat");
  std::string error;
  std::vector<PhFace> byHog, byCnn;
  ASSERT_TRUE(hog->run(*group, byHog, error));
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(cnn->run(*group, byCnn, error)) << error;
  std::printf("dlib CNN: %zu faces in %.0f ms (%dx%d)\n", byCnn.size(),
              std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - start)
                  .count(),
              group->width(), group->height());
  // Every face the HOG found, the CNN found too.
  for (const PhFace &face : byHog) {
    bool found = false;
    for (const PhFace &other : byCnn)
      found |=
          std::abs((face.x + face.width / 2) - (other.x + other.width / 2)) <
              face.width / 3 &&
          std::abs((face.y + face.height / 2) - (other.y + other.height / 2)) <
              face.height / 3;
    EXPECT_TRUE(found) << face.x << "," << face.y;
  }
}
