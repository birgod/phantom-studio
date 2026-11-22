#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhTensor.hpp>
#include <cv/PhPointCloudRegistration.hpp>
#include <cv/PhPointCloudSurface.hpp>
#include <cv/PhStructureFromMotion.hpp>
#include <device/sensor/PhSensors.hpp>
#include <os/PhFilePath.hpp>
#include <resource/cv/PhPhotoReconstructionResource.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhRegisterPointCloudsNode.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <thread>

#include "../PhTestProviders.hpp"
#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

std::shared_ptr<PhPointCloud> cloudOf(std::vector<PhVector3f> at) {
  std::vector<PhPointCloud::Point> points;
  for (const PhVector3f &p : at)
    points.push_back({p, PhColor::White, 0.0f});
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  return cloud;
}

// One triangle through the first three points; says what it was asked.
class OneTriangle final : public PhSurfaceProvider {
public:
  PhSurfaceSettings asked;
  size_t pointsAsked = 0;
  std::atomic<bool> holdUntilStopped{false};

  std::string name() const override { return "One Triangle"; }
  std::vector<PhSurfaceMethod> methods() const override {
    return {{"Triangle", "The first three points."}};
  }
  bool build(const PhPointCloud &points, const PhSurfaceSettings &settings,
             std::stop_token stop, PhMesh3d &out, std::string &) override {
    asked = settings;
    pointsAsked = points.getPointCount();
    while (holdUntilStopped && !stop.stop_requested())
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (stop.stop_requested())
      return false;
    std::vector<PhMesh3d::Vertex> vertices(3);
    for (uint32_t i = 0; i < 3; ++i) {
      points.readPosition(i, vertices[i].position);
      vertices[i].normal = PhVector3f(0.0f, 1.0f, 0.0f);
      vertices[i].color = PhColor::White;
    }
    const uint32_t indices[3] = {0, 1, 2};
    PhByteArray vertexData(sizeof(PhMesh3d::Vertex) * 3);
    std::memcpy(vertexData.data(), vertices.data(), vertexData.size());
    PhByteArray indexData(sizeof(indices));
    std::memcpy(indexData.data(), indices, sizeof(indices));
    out.setVertexData(std::move(vertexData), 3);
    out.setIndexData(std::move(indexData), 3);
    out.addSubMesh({0, 3, 0, 0});
    return true;
  }
};

// Answers a known move.
class KnownMove final : public PhRegistrationProvider {
public:
  PhMatrix4f move = PhMatrix4f::Identity();
  PhRegistrationSettings asked;

  std::string name() const override { return "Known Move"; }
  std::vector<PhRegistrationMethod> methods() const override {
    return {{"Known", "The move it was given."}};
  }
  bool align(const PhPointCloud &, const PhPointCloud &,
             const PhRegistrationSettings &settings, std::stop_token,
             PhRegistration &out, std::string &) override {
    asked = settings;
    out.found = true;
    out.transform = move;
    out.fitness = 0.9f;
    out.rmse = 0.004f;
    return true;
  }
};

// A reconstruction of two placed photos and a few points.
class TwoPhotos final : public PhSfmProvider {
public:
  std::string name() const override { return "Two Photos"; }
  std::vector<PhSfmMethod> methods() const override {
    return {{"Two", "Two photos, four points."}};
  }
  bool reconstruct(const std::vector<PhSfmPhoto> &photos, const PhSfmSettings &,
                   const std::function<void(const PhSfmProgress &)> &,
                   std::stop_token, PhSfmReconstruction &out,
                   std::string &) override {
    PhCameraIntrinsics lens;
    lens.width = 64;
    lens.height = 48;
    lens.fx = lens.fy = 60.0f;
    lens.cx = 31.5f;
    lens.cy = 23.5f;
    out.lenses = {lens};
    Eigen::Matrix4f second = Eigen::Matrix4f::Identity();
    second(0, 3) = 0.5f;
    out.views = {{0, 0, true, PhMatrix4f::Identity()},
                 {1, 0, true, PhMatrix4f(second)}};
    for (size_t i = 2; i < photos.size(); ++i)
      out.views.push_back({int(i), 0, false, PhMatrix4f::Identity()});
    for (int i = 0; i < 4; ++i) {
      PhSfmPoint point;
      point.position = PhVector3f(0.1f * i, 0.0f, 2.0f + 0.1f * (i % 2));
      point.color = PhColor::White;
      point.seenIn = {{0, PhVector2f(10.0f + i, 20.0f)}};
      out.points.push_back(point);
    }
    return true;
  }
};

fs::path scratch(const std::string &name) {
  const fs::path folder =
      fs::temp_directory_path() /
      ("ph-surface-" +
       std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
       name);
  fs::remove_all(folder);
  fs::create_directories(folder);
  return folder;
}

} // namespace

// The engine's side of a surface: the way named is the one asked, with the
// settings given; none there says which plugin brings one.
TEST(PhPointCloudSurface, AsksTheWayNamedAndSaysWhenThereIsNone) {
  PhTestProviders providers;
  PhMesh3d mesh;
  std::string error;
  EXPECT_FALSE(phBuildSurface(*cloudOf({{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}), {},
                              {}, mesh, error));
  EXPECT_NE(error.find("Open3D"), std::string::npos) << error;

  auto triangle = std::make_shared<OneTriangle>();
  providers.add<PhSurfaceProvider>(triangle);
  PhSurfaceSettings settings;
  settings.depth = 7;
  error.clear();
  ASSERT_TRUE(phBuildSurface(*cloudOf({{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}),
                             settings, {}, mesh, error))
      << error;
  EXPECT_EQ(mesh.getIndexCount(), 3u);
  EXPECT_EQ(triangle->asked.method, "Triangle");
  EXPECT_EQ(triangle->asked.depth, 7);
  EXPECT_EQ(phSurfaceMethodNames(), std::vector<std::string>{"Triangle"});
  settings.method = "Nothing";
  EXPECT_FALSE(
      phBuildSurface(*cloudOf({{0, 0, 0}}), settings, {}, mesh, error));
}

// A long call is told to stop when its provider goes: removing it waits for
// the call, which returns at once.
TEST(PhPointCloudSurface, ACallStopsWhenItsProviderGoes) {
  PhTestProviders providers;
  auto triangle = std::make_shared<OneTriangle>();
  triangle->holdUntilStopped = true;
  providers.add<PhSurfaceProvider>(triangle);
  std::atomic<bool> returned{false};
  bool built = true;
  std::jthread call([&] {
    PhMesh3d mesh;
    std::string error;
    built = phBuildSurface(*cloudOf({{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}), {}, {},
                           mesh, error);
    returned = true;
  });
  while (triangle->pointsAsked == 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  providers.remove<PhSurfaceProvider>("One Triangle");
  call.join();
  EXPECT_TRUE(returned);
  EXPECT_FALSE(built);
}

// The node: the move the way found, as a tensor, a position and a turn, and
// the source moved by it.
TEST(PhRegisterPointCloudsNode, PublishesTheMoveFound) {
  PhTestProviders providers;
  auto known = std::make_shared<KnownMove>();
  Eigen::Matrix4f move = Eigen::Matrix4f::Identity();
  move.topLeftCorner<3, 3>() =
      Eigen::AngleAxisf(0.5f, Eigen::Vector3f::UnitY()).toRotationMatrix();
  move.topRightCorner<3, 1>() = Eigen::Vector3f(1.0f, 2.0f, 3.0f);
  known->move = PhMatrix4f(move);
  providers.add<PhRegistrationProvider>(known);

  PhRegisterPointCloudsNode node;
  node.setVoxel(0.02f);
  EXPECT_FALSE(node.prepareJob()); // nothing in yet
  node.findInput("source")->setValue(
      PhVariant(cloudOf({{0, 0, 0}, {1, 0, 0}})));
  node.findInput("target")->setValue(PhVariant(cloudOf({{5, 5, 5}})));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_FLOAT_EQ(known->asked.voxel, 0.02f);
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  EXPECT_TRUE(node.findOutput("found")->value().toBool());
  const auto tensor = node.findOutput("transform")->value().getAs<PhTensor>();
  ASSERT_TRUE(tensor);
  EXPECT_FLOAT_EQ(tensor->floatData()[3], 1.0f);  // row 0, column 3
  EXPECT_FLOAT_EQ(tensor->floatData()[11], 3.0f); // row 2, column 3
  const auto position =
      node.findOutput("position")->value().getAs<PhVector3f>();
  ASSERT_TRUE(position);
  EXPECT_TRUE(position->isApprox(PhVector3f(1.0f, 2.0f, 3.0f)));
  const auto rotation =
      node.findOutput("rotation")->value().getAs<PhVector3f>();
  ASSERT_TRUE(rotation);
  EXPECT_NEAR(rotation->y(), 0.5f / 3.14159265f * 180.0f, 1e-3f);
  const auto placed =
      node.findOutput("pointCloud")->value().getAs<PhPointCloud>();
  ASSERT_TRUE(placed);
  PhVector3f at;
  ASSERT_TRUE(placed->readPosition(1, at));
  EXPECT_TRUE(at.toEigen().isApprox(move.topLeftCorner<3, 3>() *
                                            Eigen::Vector3f(1, 0, 0) +
                                        move.topRightCorner<3, 1>(),
                                    1e-5f));
  // Nothing new in: no new run.
  EXPECT_FALSE(node.prepareJob());
}

// Kept upright: a small tilt is levelled about the source's middle, which
// stays where the move put it; a large one is not believed.
TEST(PhPointCloudRegistration, UprightKeepsOnlyTheTurnAboutY) {
  PhTestProviders providers;
  auto known = std::make_shared<KnownMove>();
  providers.add<PhRegistrationProvider>(known);
  const auto source =
      cloudOf({{1, 0, 0}, {3, 0, 0}, {2, 2, 0}}); // middle 2,2/3,0
  const auto target = cloudOf({{0, 0, 0}});
  const auto tilted = [&](float tiltDegrees) {
    Eigen::Matrix4f move = Eigen::Matrix4f::Identity();
    move.topLeftCorner<3, 3>() =
        (Eigen::AngleAxisf(0.7f, Eigen::Vector3f::UnitY()) *
         Eigen::AngleAxisf(tiltDegrees * 3.14159265f / 180.0f,
                           Eigen::Vector3f::UnitX()))
            .toRotationMatrix();
    move.topRightCorner<3, 1>() = Eigen::Vector3f(0.5f, 0.2f, -1.0f);
    return move;
  };

  PhRegistrationSettings settings;
  settings.upright = true;
  known->move = PhMatrix4f(tilted(4.0f));
  PhRegistration out;
  std::string error;
  ASSERT_TRUE(phAlignPointClouds(*source, *target, settings, {}, out, error));
  EXPECT_TRUE(out.found);
  const Eigen::Matrix4f levelled = out.transform.toEigen();
  const Eigen::Matrix3f turn = levelled.topLeftCorner<3, 3>();
  EXPECT_TRUE(turn.isApprox(
      Eigen::AngleAxisf(0.7f, Eigen::Vector3f::UnitY()).toRotationMatrix(),
      1e-5f));
  const Eigen::Vector4f middle(2.0f, 2.0f / 3.0f, 0.0f, 1.0f);
  EXPECT_TRUE((levelled * middle).isApprox(tilted(4.0f) * middle, 1e-5f));

  known->move = PhMatrix4f(tilted(25.0f));
  ASSERT_TRUE(phAlignPointClouds(*source, *target, settings, {}, out, error));
  EXPECT_FALSE(out.found);

  // Not asked: the move as it was.
  settings.upright = false;
  ASSERT_TRUE(phAlignPointClouds(*source, *target, settings, {}, out, error));
  EXPECT_TRUE(out.found);
  EXPECT_TRUE(out.transform.toEigen().isApprox(tilted(25.0f), 1e-6f));
}

// The Photo Reconstruction's surface: the points with the cameras as
// viewpoints, written as a .glb beside the model and shown as "Surface".
TEST(PhPhotoReconstruction, BuildsASurfaceBesideTheModel) {
  PhTestProviders providers;
  providers.add<PhSfmProvider>(std::make_shared<TwoPhotos>());
  auto triangle = std::make_shared<OneTriangle>();
  providers.add<PhSurfaceProvider>(triangle);

  const fs::path folder = scratch("tool");
  fs::create_directories(folder / "photos");
  for (const char *name : {"a.png", "b.png"}) {
    PhImage photo(64, 48, PhPixelFormat::RGB8);
    ASSERT_TRUE(photo.save((folder / "photos" / name).string().c_str()));
  }
  PhPhotoReconstructionResource tool;
  tool.setPhotos((folder / "photos").string());
  tool.setModel((folder / "scan" / "sparse" / "0").string());
  tool.enable();
  ASSERT_TRUE(tool.reconstructAndWait()) << tool.getStatus().message;
  tool.setSurfaceDepth(8);
  ASSERT_TRUE(tool.buildSurfaceAndWait()) << tool.getStatus().message;

  EXPECT_EQ(triangle->pointsAsked, 4u);
  EXPECT_EQ(triangle->asked.depth, 8);
  ASSERT_EQ(triangle->asked.viewpoints.size(), 2u);
  EXPECT_TRUE(triangle->asked.viewpoints[1].isApprox(PhVector3f(0.5f, 0, 0)));
  EXPECT_TRUE(fs::exists(folder / "scan" / "surface.glb"));
  EXPECT_EQ(fs::path(tool.getSurfaceFile()), folder / "scan" / "surface.glb");
  auto surface = tool.find<PhMeshSensor>("Surface");
  ASSERT_TRUE(surface && surface->latest() && surface->latest()->mesh);
  EXPECT_EQ(surface->latest()->mesh->getIndexCount(), 3u);
  EXPECT_EQ(tool.getStatus().severity, PhSeverity::Ok);
  tool.disable();
  fs::remove_all(folder);
}

// In the project, beside a model named by project://: the prefix is kept
// whole (std::filesystem would fold its "//").
TEST(PhPhotoReconstruction, ASurfaceBesideAProjectModelStaysInTheProject) {
  PhTestProviders providers;
  providers.add<PhSfmProvider>(std::make_shared<TwoPhotos>());
  providers.add<PhSurfaceProvider>(std::make_shared<OneTriangle>());
  const fs::path folder = scratch("project");
  fs::create_directories(folder / "photos");
  for (const char *name : {"a.png", "b.png"}) {
    PhImage photo(64, 48, PhPixelFormat::RGB8);
    ASSERT_TRUE(photo.save((folder / "photos" / name).string().c_str()));
  }
  const fs::path before = PhFilePath::projectRoot();
  PhFilePath::setProjectRoot(folder);
  PhPhotoReconstructionResource tool;
  tool.setPhotos("project://photos");
  tool.setModel("project://scans/Room/sparse/0");
  ASSERT_TRUE(tool.reconstructAndWait()) << tool.getStatus().message;
  ASSERT_TRUE(tool.buildSurfaceAndWait()) << tool.getStatus().message;
  EXPECT_EQ(tool.getSurfaceFile(), "project://scans/Room/surface.glb");
  EXPECT_TRUE(fs::exists(folder / "scans" / "Room" / "surface.glb"));
  PhFilePath::setProjectRoot(before);
  fs::remove_all(folder);
}
