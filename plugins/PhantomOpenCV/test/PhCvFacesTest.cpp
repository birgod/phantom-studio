#include "PhCvFaces.hpp"

#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <cv/PhFaceAnalysis.hpp>
#include <cv/PhFaceTracking.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>

#include <gtest/gtest.h>

// With real models and pictures when they are given:
//   PHANTOM_OPENCV_FACE_MODELS  a folder with face_detection_yunet_2023mar.onnx
//                               and face_recognition_sface_2021dec.onnx
//                               (opencv_zoo)
//   PHANTOM_FACE_IMAGES         dlib's examples/faces (bald_guys.jpg)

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

std::unique_ptr<PhFaceStep> step(const char *method, const char *model = "") {
  std::string error;
  const std::string file =
      *model ? fromEnv("PHANTOM_OPENCV_FACE_MODELS", model) : "";
  auto made = phCreateCvFaceProvider(PH_OPENCV_HAAR_DIR)
                  ->createStep(method, file, {}, error);
  EXPECT_TRUE(made) << error;
  return made;
}

// How many people, when faces nearer than `threshold` are one person.
int peopleAmong(const std::vector<PhFace> &faces, PhFaceMetric metric,
                float threshold, std::vector<int> &person) {
  person.assign(faces.size(), -1);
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
            phFaceDistance(faces[a].descriptor, faces[b].descriptor, metric) <
                threshold) {
          person[b] = people;
          open.push_back(b);
        }
    }
    ++people;
  }
  return people;
}

#define REQUIRE(value, why)                                                    \
  if (!(value))                                                                \
  GTEST_SKIP() << why

} // namespace

TEST(PhCvFaces, NamesItsWays) {
  const auto methods = phCreateCvFaceProvider("")->methods();
  ASSERT_EQ(methods.size(), 3u);
  EXPECT_EQ(methods[0].name, "OpenCV Haar");
  EXPECT_EQ(methods[2].metric, PhFaceMetric::Cosine);
  // Without the cascade beside it, Haar says where it should have been.
  std::string error;
  EXPECT_FALSE(
      phCreateCvFaceProvider("")->createStep("OpenCV Haar", "", {}, error));
  EXPECT_NE(error.find("resources"), std::string::npos) << error;
  EXPECT_FALSE(phCreateCvFaceProvider("")->createStep(
      "OpenCV YuNet", "/nowhere.onnx", {}, error));
}

TEST(PhCvFaces, HaarFindsFacesTurnedToTheCamera) {
  const auto collage = picture("bald_guys.jpg");
  REQUIRE(collage, "PHANTOM_FACE_IMAGES not set");
  auto haar = step("OpenCV Haar");
  ASSERT_TRUE(haar);
  std::string error;
  std::vector<PhFace> faces;
  ASSERT_TRUE(haar->run(*collage, faces, error)) << error;
  EXPECT_GE(faces.size(), 18u);
  EXPECT_LE(faces.size(), 30u);
}

TEST(PhCvFaces, YuNetAndSFaceTellPeopleApart) {
  const auto collage = picture("bald_guys.jpg");
  REQUIRE(collage, "PHANTOM_FACE_IMAGES not set");
  REQUIRE(!fromEnv("PHANTOM_OPENCV_FACE_MODELS").empty(),
          "PHANTOM_OPENCV_FACE_MODELS not set");
  auto yunet = step("OpenCV YuNet", "face_detection_yunet_2023mar.onnx");
  auto sface = step("OpenCV SFace", "face_recognition_sface_2021dec.onnx");
  ASSERT_TRUE(yunet && sface);
  std::string error;
  std::vector<PhFace> faces;
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(yunet->run(*collage, faces, error)) << error;
  std::printf("YuNet: %zu faces in %.0f ms (%dx%d)\n", faces.size(),
              std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - start)
                  .count(),
              collage->width(), collage->height());
  ASSERT_EQ(faces.size(), 24u);
  for (const PhFace &face : faces) {
    ASSERT_EQ(face.layout, PhFaceLandmarks::Points5);
    // The face's right eye is on the picture's left, its mouth below.
    const auto five = phFacePoints5(face);
    EXPECT_LT((*five)[0].x(), (*five)[1].x());
    EXPECT_LT((*five)[3].x(), (*five)[4].x());
    EXPECT_GT((*five)[3].y(), (*five)[0].y());
    EXPECT_TRUE(phSolveHeadPose(
        face, phAssumedFaceLens(collage->width(), collage->height())));
  }

  ASSERT_TRUE(sface->run(*collage, faces, error)) << error;
  for (const PhFace &face : faces)
    ASSERT_EQ(face.descriptor.size(), 128u);
  // OpenCV's 0.363 says whether two faces are one person; in a chain it
  // joins these four, who look alike (strangers here come to 0.40). At 0.45
  // they are four.
  std::vector<int> person;
  EXPECT_EQ(peopleAmong(faces, PhFaceMetric::Cosine, 1.0f - 0.45f, person), 4);
  // And the nearest face to each is always the same man.
  for (size_t a = 0; a < faces.size(); ++a) {
    size_t nearest = a;
    float least = 2.0f;
    for (size_t b = 0; b < faces.size(); ++b) {
      const float d = phFaceDistance(faces[a].descriptor, faces[b].descriptor,
                                     PhFaceMetric::Cosine);
      if (b != a && d < least) {
        least = d;
        nearest = b;
      }
    }
    EXPECT_EQ(person[nearest], person[a]);
  }

  // The same men in a mirror are still themselves.
  const auto flipped = mirrored(*collage);
  std::vector<PhFace> again;
  ASSERT_TRUE(yunet->run(*flipped, again, error));
  ASSERT_TRUE(sface->run(*flipped, again, error));
  std::vector<PhFacePerson> known;
  for (size_t i = 0; i < faces.size(); ++i)
    known.push_back(
        {std::to_string(person[i]), "OpenCV SFace", faces[i].descriptor});
  int right = 0;
  for (const PhFace &face : again) {
    const auto match =
        phIdentifyFace(face.descriptor, "OpenCV SFace", PhFaceMetric::Cosine,
                       1.0f - 0.363f, known);
    for (size_t i = 0; i < faces.size(); ++i)
      if (std::abs(face.x + face.width / 2.0f -
                   (collage->width() - faces[i].x - faces[i].width / 2.0f)) <
              faces[i].width / 4.0f &&
          std::abs(face.y - faces[i].y) < faces[i].height / 4.0f)
        right += match && match->person == std::to_string(person[i]);
  }
  EXPECT_EQ(right, static_cast<int>(faces.size()));
}
