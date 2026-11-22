#include <core/PhImage.hpp>
#include <cv/PhColmapModel.hpp>
#include <cv/PhStructureFromMotion.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensors.hpp>
#include <resource/cv/PhPhotoReconstructionResource.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "../PhTestProviders.hpp"
#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

constexpr float kDegrees = 3.14159265358979f / 180.0f;

PhMatrix4f poseAt(float x, float y, float z, float yawDegrees) {
  Eigen::Matrix4f pose = Eigen::Matrix4f::Identity();
  pose.topLeftCorner<3, 3>() =
      Eigen::AngleAxisf(yawDegrees * kDegrees, Eigen::Vector3f::UnitY())
          .toRotationMatrix();
  pose.topRightCorner<3, 1>() = Eigen::Vector3f(x, y, z);
  return PhMatrix4f(pose);
}

PhCameraIntrinsics lens(PhLensDistortion distortion) {
  PhCameraIntrinsics out;
  out.width = 640;
  out.height = 480;
  out.fx = 510.0f;
  out.fy = 512.0f;
  out.cx = 321.25f;
  out.cy = 238.5f;
  out.distortion = distortion;
  if (distortion == PhLensDistortion::BrownConrady)
    out.coeffs = {-0.12f, 0.03f, 0.001f, -0.002f, 0.0f, 0.0f, 0.0f, 0.0f};
  if (distortion == PhLensDistortion::KannalaBrandt4)
    out.coeffs = {0.05f, -0.01f, 0.002f, -0.0005f, 0.0f, 0.0f, 0.0f, 0.0f};
  return out;
}

// Three photos with two lenses (the third not placed) and points each seen
// by the placed two where their lenses put them.
PhSfmReconstruction someReconstruction() {
  PhSfmReconstruction made;
  made.lenses = {lens(PhLensDistortion::BrownConrady),
                 lens(PhLensDistortion::KannalaBrandt4)};
  made.views = {{0, 0, true, poseAt(0.0f, 1.5f, 0.0f, 0.0f)},
                {1, 1, true, poseAt(0.4f, 1.6f, 0.1f, 12.0f)},
                {2, 0, false, PhMatrix4f::Identity()}};
  for (int i = 0; i < 40; ++i) {
    PhSfmPoint point;
    point.position = PhVector3f(-1.0f + 0.05f * i, 1.0f + 0.03f * (i % 7),
                                3.0f + 0.02f * (i % 5));
    point.color = PhColor((i * 6) / 255.0f, (255 - i * 5) / 255.0f,
                          (i * 3 % 256) / 255.0f, 1.0f);
    point.error = 0.1f + 0.01f * i;
    for (int v = 0; v < 2; ++v) {
      const Eigen::Matrix4f toCamera = made.views[v].pose.toEigen().inverse();
      const Eigen::Vector3f local =
          toCamera.topLeftCorner<3, 3>() * point.position.toEigen() +
          toCamera.topRightCorner<3, 1>();
      point.seenIn.push_back(
          {v, made.lenses[made.views[v].lens].project(
                  PhVector3f(local.x(), -local.y(), local.z()))});
    }
    made.points.push_back(point);
  }
  return made;
}

fs::path scratch(const std::string &name) {
  const fs::path folder =
      fs::temp_directory_path() /
      ("ph-sfm-" +
       std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
       name);
  fs::remove_all(folder);
  fs::create_directories(folder);
  return folder;
}

std::string lineOf(const fs::path &file, int index) {
  std::ifstream in(file);
  int at = 0;
  for (std::string line; std::getline(in, line);) {
    if (line.empty() || line[0] == '#')
      continue;
    if (at++ == index)
      return line;
  }
  return {};
}

// A provider that answers with the reconstruction it was given, and says
// what it was asked.
class KnownSfm final : public PhSfmProvider {
public:
  PhSfmReconstruction answer;
  std::vector<std::string> askedPaths;
  std::atomic<bool> holdUntilStopped{false};

  std::string name() const override { return "Known"; }
  std::vector<PhSfmMethod> methods() const override {
    return {{"Known SfM", "Answers what it was given."}};
  }
  bool reconstruct(const std::vector<PhSfmPhoto> &photos, const PhSfmSettings &,
                   const std::function<void(const PhSfmProgress &)> &progress,
                   std::stop_token stop, PhSfmReconstruction &out,
                   std::string &) override {
    askedPaths.clear();
    for (const PhSfmPhoto &photo : photos) {
      askedPaths.push_back(photo.path);
      if (!photo.picture || !photo.picture())
        return false;
    }
    if (progress)
      progress({"Thinking", 0.5f});
    while (holdUntilStopped && !stop.stop_requested())
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (stop.stop_requested())
      return false;
    out = answer;
    return true;
  }
};

template <typename F> bool waitFor(F done, int ms = 5000) {
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (!done()) {
    if (std::chrono::steady_clock::now() > until)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

} // namespace

// Written and read again, a model is what it was: the placed views where they
// were, the lenses with their bending, the points with their colours, errors
// and where each photo saw them.
TEST(PhColmapModel, AModelReadsBackAsItWasWritten) {
  const PhSfmReconstruction made = someReconstruction();
  const fs::path folder = scratch("round");
  std::string error;
  ASSERT_TRUE(phWriteColmapModel(folder.string(), made,
                                 {"a.jpg", "b with space.jpg", "c.jpg"}, error))
      << error;
  PhSfmReconstruction read;
  std::vector<std::string> names;
  ASSERT_TRUE(phReadColmapModel(folder.string(), read, names, error)) << error;
  fs::remove_all(folder);

  ASSERT_EQ(names, (std::vector<std::string>{"a.jpg", "b with space.jpg"}));
  ASSERT_EQ(read.lenses.size(), 2u);
  for (size_t i = 0; i < 2; ++i) {
    EXPECT_EQ(read.lenses[i].distortion, made.lenses[i].distortion);
    EXPECT_NEAR(read.lenses[i].fx, made.lenses[i].fx, 1e-4f);
    EXPECT_NEAR(read.lenses[i].cx, made.lenses[i].cx, 1e-4f);
    EXPECT_NEAR(read.lenses[i].cy, made.lenses[i].cy, 1e-4f);
    for (int k = 0; k < 8; ++k)
      EXPECT_NEAR(read.lenses[i].coeffs[k], made.lenses[i].coeffs[k], 1e-6f);
  }
  ASSERT_EQ(read.views.size(), 2u);
  for (size_t v = 0; v < 2; ++v) {
    EXPECT_TRUE(read.views[v].placed);
    EXPECT_EQ(read.views[v].lens, made.views[v].lens);
    EXPECT_TRUE(read.views[v].pose.toEigen().isApprox(
        made.views[v].pose.toEigen(), 1e-5f))
        << v;
  }
  ASSERT_EQ(read.points.size(), made.points.size());
  for (size_t p = 0; p < made.points.size(); ++p) {
    EXPECT_TRUE(
        read.points[p].position.isApprox(made.points[p].position, 1e-6f));
    EXPECT_NEAR(read.points[p].color.g, made.points[p].color.g, 0.5f / 255.0f);
    EXPECT_NEAR(read.points[p].error, made.points[p].error, 1e-6f);
    ASSERT_EQ(read.points[p].seenIn.size(), 2u);
    for (size_t o = 0; o < 2; ++o) {
      EXPECT_EQ(read.points[p].seenIn[o].photo, made.points[p].seenIn[o].photo);
      EXPECT_TRUE(read.points[p].seenIn[o].pixel.isApprox(
          made.points[p].seenIn[o].pixel, 1e-4f));
    }
  }
}

// COLMAP's conventions, as its files say them: a camera one metre up in the
// scene is one metre down in COLMAP's world (y mirrored), so its translation
// (-R C) says +1; pixel centres are half a pixel further on.
TEST(PhColmapModel, TheFilesSpeakColmapsAxesAndPixels) {
  PhSfmReconstruction made;
  PhCameraIntrinsics pinhole = lens(PhLensDistortion::None);
  made.lenses = {pinhole};
  made.views = {{0, 0, true, poseAt(0.0f, 1.0f, 0.0f, 0.0f)}};
  PhSfmPoint point;
  point.position = PhVector3f(0.5f, 2.0f, 3.0f);
  point.seenIn = {{0, PhVector2f(10.0f, 20.0f)}};
  made.points = {point};
  const fs::path folder = scratch("axes");
  std::string error;
  ASSERT_TRUE(phWriteColmapModel(folder.string(), made, {"a.png"}, error));
  EXPECT_EQ(lineOf(folder / "cameras.txt", 0),
            "1 PINHOLE 640 480 510 512 321.75 239");
  EXPECT_EQ(lineOf(folder / "images.txt", 0), "1 1 0 0 0 0 1 0 1 a.png");
  EXPECT_EQ(lineOf(folder / "images.txt", 1), "10.5 20.5 1");
  EXPECT_EQ(lineOf(folder / "points3D.txt", 0).substr(0, 9), "1 0.5 -2 ");
  fs::remove_all(folder);
}

// The first photo placed ends at the origin looking along +z, the others
// where they were from it, and the points with them.
TEST(PhStructureFromMotion, NormalizingStartsFromTheFirstPhotoPlaced) {
  PhSfmReconstruction made = someReconstruction();
  made.views[0].placed = false;
  const Eigen::Matrix4f first = made.views[1].pose.toEigen();
  const PhVector3f before = made.points[3].position;
  phNormalizeReconstruction(made);
  EXPECT_TRUE(made.views[1].pose.toEigen().isIdentity(1e-5f));
  const Eigen::Vector3f expected =
      first.inverse().topLeftCorner<3, 3>() * before.toEigen() +
      first.inverse().topRightCorner<3, 1>();
  EXPECT_TRUE(made.points[3].position.toEigen().isApprox(expected, 1e-5f));
}

// The tool: photos from a folder, reconstructed by the way named, kept as a
// COLMAP model in the project that a fresh asset reads again, shown as points
// and cameras, and exported for a splat trainer with straightened photos.
TEST(PhPhotoReconstruction, ReconstructsKeepsAndExports) {
  PhTestProviders providers;
  auto known = std::make_shared<KnownSfm>();
  known->answer = someReconstruction();
  providers.add<PhSfmProvider>(known);

  const fs::path folder = scratch("tool");
  fs::create_directories(folder / "photos");
  for (const char *name : {"b.png", "a.png", "c.png"}) {
    PhImage photo(640, 480, PhPixelFormat::RGB8);
    std::fill_n(photo.data(), size_t(640) * 480 * 3, uint8_t(120));
    ASSERT_TRUE(photo.save((folder / "photos" / name).string().c_str()));
  }
  std::ofstream((folder / "photos" / "notes.txt")) << "not a photo";

  PhPhotoReconstructionResource tool;
  tool.setName("Room");
  tool.setPhotos((folder / "photos").string());
  tool.setModel((folder / "model").string());
  EXPECT_EQ(tool.getPhotoCount(), 3);
  tool.enable();
  ASSERT_TRUE(tool.reconstructAndWait()) << tool.getStatus().message;
  EXPECT_EQ(fs::path(known->askedPaths[0]).filename(), "a.png");
  EXPECT_EQ(tool.getPlacedCount(), 2);
  EXPECT_EQ(tool.getPointCount(), 40);
  EXPECT_EQ(tool.getPlacedNames(),
            (std::vector<std::string>{"a.png", "b.png"}));
  EXPECT_EQ(tool.getStatus().severity, PhSeverity::Ok);
  auto points = tool.find<PhPointCloudSensor>("Points");
  auto cameras = tool.find<PhPointCloudSensor>("Cameras");
  ASSERT_TRUE(points && cameras);
  ASSERT_TRUE(points->latest() && points->latest()->points);
  EXPECT_EQ(points->latest()->points->getPointCount(), 40u);
  EXPECT_EQ(cameras->latest()->points->getPointCount(), 2u);
  ASSERT_TRUE(fs::exists(folder / "model" / "points3D.txt"));
  // The photos side by side, edged green where placed and red where not.
  auto picture = tool.find<PhCameraSensor>("Picture");
  ASSERT_TRUE(picture);
  ASSERT_TRUE(waitFor([&] {
    const auto latest = picture->latest();
    return latest && latest->image &&
           latest->image->data()[1] == 210; // a, placed: green
  }));
  {
    const auto image = picture->latest()->image;
    const size_t c = size_t(image->height() / 2) * image->width() * 3;
    EXPECT_EQ(image->data()[c], 220); // c, not placed: red
    EXPECT_EQ(image->data()[c + 1], 40);
  }

  // Read again from the project.
  PhPhotoReconstructionResource again;
  again.setPhotos((folder / "photos").string());
  again.setModel((folder / "model").string());
  again.enable();
  ASSERT_TRUE(waitFor([&] { return again.hasResult(); }));
  EXPECT_EQ(again.getPointCount(), 40);
  EXPECT_TRUE(again.getPose("b.png").toEigen().isApprox(
      tool.getPose("b.png").toEigen(), 1e-5f));

  // For a trainer: straight photos, PINHOLE lenses.
  again.setExportFolder((folder / "splats").string());
  ASSERT_TRUE(again.exportForSplats()) << again.getStatus().message;
  EXPECT_TRUE(fs::exists(folder / "splats" / "images" / "a.png"));
  EXPECT_TRUE(fs::exists(folder / "splats" / "images" / "b.png"));
  EXPECT_FALSE(fs::exists(folder / "splats" / "images" / "c.png"));
  EXPECT_EQ(lineOf(folder / "splats" / "sparse" / "0" / "cameras.txt", 0)
                .substr(0, 10),
            "1 PINHOLE ");
  PhSfmReconstruction exported;
  std::vector<std::string> names;
  std::string error;
  ASSERT_TRUE(phReadColmapModel((folder / "splats" / "sparse" / "0").string(),
                                exported, names, error));
  for (const PhCameraIntrinsics &straight : exported.lenses)
    EXPECT_FALSE(straight.hasDistortion());
  EXPECT_GT(exported.points[0].seenIn.size(), 0u);
  again.disable();
  tool.disable();
  fs::remove_all(folder);
}

// Cancel stops a reconstruction under way; the status says so and nothing
// is kept.
TEST(PhPhotoReconstruction, CancelStops) {
  PhTestProviders providers;
  auto known = std::make_shared<KnownSfm>();
  known->answer = someReconstruction();
  known->holdUntilStopped = true;
  providers.add<PhSfmProvider>(known);
  const fs::path folder = scratch("cancel");
  for (const char *name : {"a.png", "b.png"}) {
    PhImage photo(64, 48, PhPixelFormat::RGB8);
    ASSERT_TRUE(photo.save((folder / name).string().c_str()));
  }
  PhPhotoReconstructionResource tool;
  tool.setPhotos(folder.string());
  ASSERT_TRUE(tool.reconstruct());
  ASSERT_TRUE(waitFor(
      [&] { return tool.getStatus().message.starts_with("Thinking"); }));
  tool.cancel();
  ASSERT_TRUE(waitFor([&] { return !tool.isBusy(); }));
  EXPECT_FALSE(tool.hasResult());
  EXPECT_EQ(tool.getStatus().message, "Cancelled.");
  fs::remove_all(folder);
}

// With no way of doing it, the tool says which plugin brings one.
TEST(PhPhotoReconstruction, WithoutAWaySaysWhichPluginHasOne) {
  const fs::path folder = scratch("none");
  for (const char *name : {"a.png", "b.png"}) {
    PhImage photo(64, 48, PhPixelFormat::RGB8);
    ASSERT_TRUE(photo.save((folder / name).string().c_str()));
  }
  PhTestProviders providers;
  PhPhotoReconstructionResource tool;
  tool.setPhotos(folder.string());
  EXPECT_FALSE(tool.reconstructAndWait());
  EXPECT_EQ(tool.getStatus().severity, PhSeverity::Error);
  EXPECT_NE(tool.getStatus().message.find("OpenMVG"), std::string::npos);
  fs::remove_all(folder);
}
