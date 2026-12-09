#include <calibration/PhCalibrationProvider.hpp>
#include <command/cv/PhPlacePhotoCamerasCommand.hpp>
#include <core/PhImage.hpp>
#include <cv/PhColmapModel.hpp>
#include <cv/PhStructureFromMotion.hpp>
#include <device/range/PhRange.hpp>
#include <device/sensor/PhSensors.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/calibration/PhCalibrationBoardResource.hpp>
#include <resource/cv/PhPhotoReconstructionResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhSensorComponent3d.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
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

// This process's own: gtest's random seed is the time, which two processes
// started in the same millisecond share.
fs::path scratch(const std::string &name) {
  static const unsigned run = std::random_device{}();
  const fs::path folder = fs::temp_directory_path() /
                          ("ph-sfm-" + std::to_string(run) + "-" + name);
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

// ── Its size, from a board ───────────────────────────────────────────────

namespace {

// A ChArUco board standing 2 m ahead, turned a little, and three cameras
// looking at it from a step apart.
PhCalibrationBoard aBoard() {
  PhCalibrationBoard board;
  board.columns = 8;
  board.rows = 6;
  board.spacing = 0.05f;
  return board;
}

Eigen::Vector3f boardPoint(const PhCalibrationBoard &board, int id) {
  // The board's frame is optical (y down): into the scene's axes, then
  // where it stands.
  const Eigen::Vector3f p = board.pointPosition(id).toEigen();
  return Eigen::AngleAxisf(20.0f * kDegrees, Eigen::Vector3f::UnitY()) *
             Eigen::Vector3f(p.x(), -p.y(), p.z()) +
         Eigen::Vector3f(0.1f, 1.2f, 2.0f);
}

// The reconstruction a provider would make: the photos where they were,
// but `units` of its own to a metre. And what each photo sees of the board.
PhSfmReconstruction boardScene(float units,
                               std::vector<PhBoardDetection> &detections) {
  const PhCalibrationBoard board = aBoard();
  PhSfmReconstruction made;
  made.lenses = {lens(PhLensDistortion::BrownConrady)};
  detections.clear();
  for (int v = 0; v < 3; ++v) {
    const PhMatrix4f pose =
        poseAt(-0.6f + 0.6f * v, 1.3f, 0.0f, 8.0f - 8.0f * v);
    PhBoardDetection seen;
    seen.width = 640;
    seen.height = 480;
    const Eigen::Matrix4f toCamera = pose.toEigen().inverse();
    for (int id = 0; id < board.pointCount(); ++id) {
      const Eigen::Vector3f local =
          toCamera.topLeftCorner<3, 3>() * boardPoint(board, id) +
          toCamera.topRightCorner<3, 1>();
      seen.ids.push_back(id);
      seen.pixels.push_back(
          made.lenses[0].project(PhVector3f(local.x(), -local.y(), local.z())));
    }
    detections.push_back(seen);
    Eigen::Matrix4f inUnits = pose.toEigen();
    inUnits.topRightCorner<3, 1>() *= units;
    made.views.push_back({v, 0, true, PhMatrix4f(inUnits)});
  }
  for (int id = 0; id < board.pointCount(); ++id) {
    PhSfmPoint point;
    point.position = PhVector3f(Eigen::Vector3f(boardPoint(board, id) * units));
    made.points.push_back(point);
  }
  return made;
}

} // namespace

// Three photos of a board 5 cm a square, reconstructed 2.5 times too small:
// the board's points put back where the photos' rays meet say so, through
// the lens's bending; one point found badly in one photo does not.
TEST(PhStructureFromMotion, ABoardInThePhotosSaysHowBigItIs) {
  std::vector<PhBoardDetection> found;
  PhSfmReconstruction made = boardScene(0.4f, found);
  found[1].pixels[5] =
      PhVector2f(found[1].pixels[5].toEigen() + Eigen::Vector2f(40.0f, -25.0f));
  const PhSfmScale scale = phSfmScaleFromBoard(made, found, aBoard());
  ASSERT_TRUE(scale.found);
  EXPECT_NEAR(scale.scale, 2.5f, 2.5f * 0.005f);
  EXPECT_EQ(scale.points, aBoard().pointCount());
  EXPECT_EQ(scale.photos, 3);
  EXPECT_LT(scale.spread, 0.02f);

  // Scaled, it is in metres: the cameras a step of 0.6 m apart.
  phScaleReconstruction(made, scale.scale);
  const Eigen::Vector3f step =
      made.views[1].pose.toEigen().topRightCorner<3, 1>() -
      made.views[0].pose.toEigen().topRightCorner<3, 1>();
  EXPECT_NEAR(step.norm(), 0.6f, 0.005f);
  EXPECT_NEAR(made.points[0].position.toEigen().norm(),
              boardPoint(aBoard(), 0).norm(), 0.01f);

  // In one photo only: nothing to put the points back by.
  for (size_t i = 1; i < found.size(); ++i)
    found[i] = {};
  EXPECT_FALSE(phSfmScaleFromBoard(made, found, aBoard()).found);
}

namespace {

// Finds the board where boardScene() says each photo sees it: which photo it
// is is the red of its first pixel, from 1.
class BoardFinder final : public PhCalibrationProvider {
public:
  std::vector<PhBoardDetection> found;
  std::string name() const override { return "Board Finder"; }
  std::shared_ptr<PhImage> drawBoard(const PhCalibrationBoard &, int) override {
    return nullptr;
  }
  PhBoardDetection detectBoard(const PhImage &image,
                               const PhCalibrationBoard &) override {
    const size_t which = image.data()[0];
    return which >= 1 && which <= found.size() ? found[which - 1]
                                               : PhBoardDetection{};
  }
  PhIntrinsicsSolution solveIntrinsics(const std::vector<PhCalibrationView> &,
                                       int, int,
                                       const PhIntrinsicsOptions &) override {
    return {};
  }
  PhPoseSolution solvePose(const PhCameraIntrinsics &,
                           const PhCalibrationView &) override {
    return {};
  }
};

} // namespace

// The tool: Scale to Board finds the board in each placed photo, scales the
// reconstruction to metres and keeps it so in the project.
TEST(PhPhotoReconstruction, ScalesToTheBoardInThePhotos) {
  PhTestProviders providers;
  auto known = std::make_shared<KnownSfm>();
  auto finder = std::make_shared<BoardFinder>();
  known->answer = boardScene(0.4f, finder->found);
  providers.add<PhSfmProvider>(known);
  providers.add<PhCalibrationProvider>(finder);

  const fs::path folder = scratch("scale");
  fs::create_directories(folder / "photos");
  for (int i = 0; i < 3; ++i) {
    PhImage photo(640, 480, PhPixelFormat::RGB8);
    std::fill_n(photo.data(), size_t(640) * 480 * 3, uint8_t(120));
    photo.data()[0] = uint8_t(i + 1);
    ASSERT_TRUE(photo.save(
        (folder / "photos" / (std::string(1, char('a' + i)) + ".png"))
            .string()
            .c_str()));
  }
  auto board = std::make_shared<PhCalibrationBoardResource>();
  board->setBoard(aBoard());

  PhPhotoReconstructionResource tool;
  tool.setPhotos((folder / "photos").string());
  tool.setModel((folder / "model").string());
  tool.enable();
  ASSERT_TRUE(tool.reconstructAndWait()) << tool.getStatus().message;
  EXPECT_FALSE(tool.scaleToBoardAndWait()); // no board chosen
  tool.setScaleBoard(PhRef<PhCalibrationBoardResource>(board));
  ASSERT_TRUE(tool.scaleToBoardAndWait()) << tool.getStatus().message;
  EXPECT_NEAR(tool.getScaledBy(), 2.5f, 0.02f);
  // Normalized to the first photo: the steps between them are in metres.
  const auto apart = [&](const char *a, const char *b) {
    return (tool.getPose(a).toEigen().topRightCorner<3, 1>() -
            tool.getPose(b).toEigen().topRightCorner<3, 1>())
        .norm();
  };
  EXPECT_NEAR(apart("a.png", "b.png"), 0.6f, 0.005f);
  EXPECT_NEAR(apart("a.png", "c.png"), 1.2f, 0.01f);

  // And by hand: twice as big again, kept.
  ASSERT_TRUE(tool.scaleModel(2.0f));
  EXPECT_NEAR(tool.getScaledBy(), 5.0f, 0.04f);
  PhSfmReconstruction kept;
  std::vector<std::string> names;
  std::string error;
  ASSERT_TRUE(
      phReadColmapModel((folder / "model").string(), kept, names, error));
  EXPECT_NEAR((kept.views[2].pose.toEigen().topRightCorner<3, 1>() -
               kept.views[0].pose.toEigen().topRightCorner<3, 1>())
                  .norm(),
              2.4f, 0.02f);
  tool.disable();
  fs::remove_all(folder);
}

// In a scene: under the node chosen, the points and a camera for each placed
// photo; looking through one, each point lands where that photo saw it.
TEST(PhPhotoReconstruction, PlacesItsCamerasInAScene) {
  PhTestProviders providers;
  auto known = std::make_shared<KnownSfm>();
  known->answer = someReconstruction();
  providers.add<PhSfmProvider>(known);
  const fs::path folder = scratch("place");
  fs::create_directories(folder / "photos");
  for (const char *name : {"a.png", "b.png", "c.png"}) {
    PhImage photo(640, 480, PhPixelFormat::RGB8);
    std::fill_n(photo.data(), size_t(640) * 480 * 3, uint8_t(120));
    ASSERT_TRUE(photo.save((folder / "photos" / name).string().c_str()));
  }
  // An asset as a project has one: from the resource server.
  auto &engine = PhEngine::getInstance();
  if (!engine.findSubsystem<PhResourceServer>()) {
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
    engine.getSubsystem<PhResourceServer>().initialize();
  }
  auto tool = engine.getSubsystem<PhResourceServer>()
                  .create<PhPhotoReconstructionResource>("photos-placed");
  tool->setName("Room");
  tool->setPhotos((folder / "photos").string());
  tool->setModel((folder / "model").string());
  tool->enable();
  ASSERT_TRUE(tool->reconstructAndWait()) << tool->getStatus().message;
  const PhSfmReconstruction made = tool->getResult();

  PhNode3d root("Root");
  root.transform().setPosition(PhVector3f(5.0f, 0.0f, -2.0f));
  PhPlacePhotoCamerasCommand place(tool.get(), &root);
  place.execute();
  PhNode3d *placed = root.findChild("Room");
  ASSERT_TRUE(placed);
  auto *points = placed->getComponent<PhSensorComponent3d>();
  ASSERT_TRUE(points);
  EXPECT_EQ(points->getDevice().get(), tool.get());
  EXPECT_EQ(points->getSensor(), "Points");
  ASSERT_EQ(placed->getChildren().size(), 2u); // c was not placed
  for (int v = 0; v < 2; ++v) {
    PhNode3d *node = placed->findChild(v == 0 ? "a" : "b");
    ASSERT_TRUE(node);
    auto *camera = node->getComponent<PhCameraComponent3d>();
    ASSERT_TRUE(camera);
    const PhCameraIntrinsics lens = camera->getIntrinsics();
    EXPECT_NEAR(lens.fx, made.lenses[made.views[v].lens].fx, 1e-2f);
    // The points are under the same node, as the Sensor shows them.
    const Eigen::Matrix4f toCamera =
        node->getWorldMatrix().toEigen().inverse() *
        placed->getWorldMatrix().toEigen();
    for (const PhSfmPoint &point : made.points) {
      const Eigen::Vector4f local =
          toCamera * Eigen::Vector4f(point.position.x(), point.position.y(),
                                     point.position.z(), 1.0f);
      const PhVector2f pixel =
          lens.project(PhVector3f(local.x(), -local.y(), local.z()));
      EXPECT_NEAR(pixel.x(), point.seenIn[v].pixel.x(), 0.05f);
      EXPECT_NEAR(pixel.y(), point.seenIn[v].pixel.y(), 0.05f);
    }
  }
  // One step back, and forward again.
  place.undo();
  EXPECT_FALSE(root.findChild("Room"));
  place.execute();
  EXPECT_EQ(root.findChild("Room"), placed);
  tool->disable();
  fs::remove_all(folder);
}
