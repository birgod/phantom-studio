#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensor.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "PhRosAxes.hpp"
#include "PhRosEncode.hpp"
#include "PhRosPublisherResource.hpp"

#include <cmath>
#include <cstring>
#include <numbers>

#include <gtest/gtest.h>

// The messages a ROS Publisher sends, read back field by field as the message
// definitions lay them out -- without ROS, so a wrong offset or a wrong turn
// of the axes shows here and not only in RViz.

namespace {

struct Pose {
  PhVector3f position;
  PhQuaternionf rotation;
};

Pose readPose(PhCdrReader &cdr) {
  double v[7];
  for (double &d : v)
    d = cdr.read<double>();
  return {PhVector3f(static_cast<float>(v[0]), static_cast<float>(v[1]),
                     static_cast<float>(v[2])),
          PhQuaternionf(static_cast<float>(v[6]), static_cast<float>(v[3]),
                        static_cast<float>(v[4]), static_cast<float>(v[5]))};
}

PhMatrix3f rotationOf(const PhQuaternionf &q) {
  return q.normalized().toRotationMatrix();
}

PhMatrix3f sceneFromRos3() {
  PhMatrix3f m = PhMatrix3f::Zero();
  const PhMatrix4f axes = PhRosAxes::sceneFromRos();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      m(r, c) = axes(r, c);
  return m;
}

} // namespace

TEST(RosEncode, AxesAreTheInverseOfTheImporters) {
  const PhVector3f ros(1.0f, 2.0f, 3.0f);
  const PhVector3f back = PhRosEncode::pointFromScene(PhRosAxes::point(ros));
  EXPECT_FLOAT_EQ(back.x(), 1.0f);
  EXPECT_FLOAT_EQ(back.y(), 2.0f);
  EXPECT_FLOAT_EQ(back.z(), 3.0f);

  // A turn in the scene is the conjugate turn in ROS: R_ros = M^T R M.
  const PhQuaternionf scene =
      PhQuaternionf(0.8f, 0.2f, -0.5f, 0.3f).normalized();
  const PhMatrix3f m = sceneFromRos3();
  const PhMatrix3f expected = m.transpose() * rotationOf(scene) * m;
  const PhMatrix3f got = rotationOf(PhRosEncode::rotationFromScene(scene));
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      EXPECT_NEAR(got(r, c), expected(r, c), 1e-5f) << r << "," << c;
}

TEST(RosEncode, OccupancyGridCellsLandUnderTheirScenePlaces) {
  PhOccupancyGridFrame grid;
  grid.width = 3;  // along the scene's x
  grid.height = 2; // along its z
  grid.cellSize = 0.5f;
  grid.originX = -1.0f;
  grid.originZ = 2.0f;
  grid.floorY = -0.25f;
  grid.cells = {0,   100, -1, //
                100, 0,   0};
  const auto bytes =
      PhRosEncode::occupancyGrid(grid, PhRosHeader{1'500'000'000, "map"});

  PhCdrReader cdr(bytes);
  const PhRosHeader header = phReadRosHeader(cdr);
  EXPECT_EQ(header.timeNs, 1'500'000'000);
  EXPECT_EQ(header.frameId, "map");
  cdr.read<int32_t>(); // map_load_time
  cdr.read<uint32_t>();
  EXPECT_FLOAT_EQ(cdr.read<float>(), 0.5f);
  const uint32_t width = cdr.read<uint32_t>();
  const uint32_t height = cdr.read<uint32_t>();
  EXPECT_EQ(width, 2u);
  EXPECT_EQ(height, 3u);
  const Pose origin = readPose(cdr);
  EXPECT_FLOAT_EQ(origin.position.z(), -0.25f);
  EXPECT_FLOAT_EQ(origin.rotation.w(), 1.0f);
  const auto cells = cdr.readSequence<int8_t>();
  ASSERT_TRUE(cdr.ok());
  ASSERT_EQ(cells.size(), 6u);

  // Every scene cell's middle, turned to ROS, falls in the cell that holds
  // its value.
  for (int j = 0; j < grid.height; ++j)
    for (int i = 0; i < grid.width; ++i) {
      const PhVector3f at = PhRosEncode::pointFromScene(
          {grid.originX + (i + 0.5f) * grid.cellSize, grid.floorY,
           grid.originZ + (j + 0.5f) * grid.cellSize});
      const int u = static_cast<int>(
          std::floor((at.x() - origin.position.x()) / grid.cellSize));
      const int v = static_cast<int>(
          std::floor((at.y() - origin.position.y()) / grid.cellSize));
      ASSERT_GE(u, 0);
      ASSERT_GE(v, 0);
      ASSERT_LT(u, static_cast<int>(width));
      ASSERT_LT(v, static_cast<int>(height));
      EXPECT_EQ(cells[v * width + u], grid.at(i, j)) << i << "," << j;
    }
}

TEST(RosEncode, PoseAndTransformAreInRosAxes) {
  PhPoseFrame pose;
  pose.position = PhVector3f(1.0f, 2.0f, 3.0f); // right, up, forward
  // A quarter turn to the left about the scene's up.
  const float half = -std::numbers::pi_v<float> / 4.0f;
  pose.rotation = PhQuaternionf(std::cos(half), 0.0f, std::sin(half), 0.0f);
  const PhRosHeader header{42, "map"};

  // The reader holds a view: the bytes stay in a variable.
  const auto bytes = PhRosEncode::poseStamped(pose, header, true);
  PhCdrReader stamped(bytes);
  EXPECT_EQ(phReadRosHeader(stamped).frameId, "map");
  const Pose placed = readPose(stamped);
  ASSERT_TRUE(stamped.ok());
  EXPECT_FLOAT_EQ(placed.position.x(), 3.0f);  // forward
  EXPECT_FLOAT_EQ(placed.position.y(), -1.0f); // left
  EXPECT_FLOAT_EQ(placed.position.z(), 2.0f);  // up
  // The frame's forward (ROS x) now points left (ROS +y).
  const auto forward = rotationOf(placed.rotation) * PhVector3f(1, 0, 0);
  EXPECT_NEAR(forward(0), 0.0f, 1e-5f);
  EXPECT_NEAR(forward(1), 1.0f, 1e-5f);
  EXPECT_NEAR(forward(2), 0.0f, 1e-5f);

  const auto tf = PhRosEncode::transform(pose, header, "camera_link", true);
  PhCdrReader message(tf);
  EXPECT_EQ(message.read<uint32_t>(), 1u);
  EXPECT_EQ(phReadRosHeader(message).frameId, "map");
  EXPECT_EQ(message.readString(), "camera_link");
  const Pose moved = readPose(message);
  ASSERT_TRUE(message.ok());
  EXPECT_FLOAT_EQ(moved.position.x(), placed.position.x());
  EXPECT_FLOAT_EQ(moved.rotation.z(), placed.rotation.z());
}

TEST(RosEncode, PointCloudPositionsTurnWithTheAxes) {
  PhPointCloud cloud;
  cloud.setPoints(
      {{PhVector3f(1.0f, 2.0f, 3.0f), PhColor(1.0f, 0.0f, 0.0f), 0.0f}});
  for (const bool sceneAxes : {true, false}) {
    const auto bytes =
        PhRosEncode::pointCloud(cloud, PhRosHeader{7, "map"}, sceneAxes);
    PhCdrReader cdr(bytes);
    phReadRosHeader(cdr);
    EXPECT_EQ(cdr.read<uint32_t>(), 1u); // height
    EXPECT_EQ(cdr.read<uint32_t>(), 1u); // width
    const uint32_t fields = cdr.read<uint32_t>();
    for (uint32_t f = 0; f < fields; ++f) {
      cdr.readString();
      cdr.read<uint32_t>();
      cdr.read<uint8_t>();
      cdr.read<uint32_t>();
    }
    EXPECT_GE(fields, 4u); // x y z rgb
    cdr.read<bool>();
    cdr.read<uint32_t>();
    cdr.read<uint32_t>();
    const auto data = cdr.readSequence<uint8_t>();
    ASSERT_TRUE(cdr.ok());
    ASSERT_GE(data.size(), 12u);
    float xyz[3];
    std::memcpy(xyz, data.data(), sizeof(xyz));
    const PhVector3f expected = sceneAxes ? PhVector3f(3.0f, -1.0f, 2.0f)
                                          : PhVector3f(1.0f, 2.0f, 3.0f);
    EXPECT_FLOAT_EQ(xyz[0], expected.x()) << sceneAxes;
    EXPECT_FLOAT_EQ(xyz[1], expected.y()) << sceneAxes;
    EXPECT_FLOAT_EQ(xyz[2], expected.z()) << sceneAxes;
  }
}

namespace {

// A box 0.4 m across x, 0.6 m along z and 0.5 m high, standing 1 m right and
// 2 m ahead, its own z turned a quarter towards the scene's x.
PhObjectFrame oneBox() {
  PhObjectFrame frame;
  PhTrackedObject box;
  box.id = 7;
  box.label = "added";
  box.score = 0.9f;
  box.position = PhVector3f(1.0f, 0.0f, 2.0f);
  box.width = 0.4f;
  box.depth = 0.6f;
  box.height = 0.5f;
  box.yaw = std::numbers::pi_v<float> / 2.0f;
  frame.objects = {box};
  return frame;
}

} // namespace

TEST(RosEncode, ObjectsAreDetectionsInRosAxes) {
  const auto bytes = PhRosEncode::detections(oneBox(), {42, "map"});
  PhCdrReader cdr(bytes);
  EXPECT_EQ(phReadRosHeader(cdr).frameId, "map");
  ASSERT_EQ(cdr.read<uint32_t>(), 1u); // detections
  EXPECT_EQ(phReadRosHeader(cdr).frameId, "map");
  ASSERT_EQ(cdr.read<uint32_t>(), 1u); // results
  EXPECT_EQ(cdr.readString(), "added");
  EXPECT_NEAR(cdr.read<double>(), 0.9, 1e-6);
  const Pose hypothesis = readPose(cdr);
  for (int i = 0; i < 36; ++i)
    EXPECT_EQ(cdr.read<double>(), 0.0);
  const Pose centre = readPose(cdr);
  const double size[3] = {cdr.read<double>(), cdr.read<double>(),
                          cdr.read<double>()};
  EXPECT_EQ(cdr.readString(), "7");
  ASSERT_TRUE(cdr.ok());
  // Its middle: 2 m forward, 1 m to the right (ROS -y), half its height up.
  EXPECT_TRUE(centre.position.isApprox(PhVector3f(2.0f, -1.0f, 0.25f)));
  EXPECT_TRUE(hypothesis.position.isApprox(centre.position));
  // Along its own x: its depth; y: its width; z: its height.
  EXPECT_NEAR(size[0], 0.6, 1e-6);
  EXPECT_NEAR(size[1], 0.4, 1e-6);
  EXPECT_NEAR(size[2], 0.5, 1e-6);
  // Its own x (the scene's z turned towards the scene's x) is ROS -y.
  const auto along = rotationOf(centre.rotation) * PhVector3f(1, 0, 0);
  EXPECT_TRUE(along.isApprox(PhVector3f(0.0f, -1.0f, 0.0f), 1e-5f))
      << along.transpose();
}

TEST(RosEncode, ObjectsAreMarkersAfterAClear) {
  const auto bytes = PhRosEncode::markers(oneBox(), {42, "map"});
  PhCdrReader cdr(bytes);
  ASSERT_EQ(cdr.read<uint32_t>(), 3u); // clear, box, label
  struct Read {
    std::string ns, text;
    int32_t id, type, action;
    Pose pose;
    double scale[3];
    float colour[4];
  };
  const auto marker = [&] {
    Read m;
    EXPECT_EQ(phReadRosHeader(cdr).frameId, "map");
    m.ns = cdr.readString();
    m.id = cdr.read<int32_t>();
    m.type = cdr.read<int32_t>();
    m.action = cdr.read<int32_t>();
    m.pose = readPose(cdr);
    for (double &v : m.scale)
      v = cdr.read<double>();
    for (float &v : m.colour)
      v = cdr.read<float>();
    cdr.read<int32_t>(); // lifetime
    cdr.read<uint32_t>();
    cdr.read<uint8_t>();                 // frame_locked
    EXPECT_EQ(cdr.read<uint32_t>(), 0u); // points
    EXPECT_EQ(cdr.read<uint32_t>(), 0u); // colors
    cdr.readString();                    // texture_resource
    phReadRosHeader(cdr);                // texture
    cdr.readString();
    EXPECT_EQ(cdr.read<uint32_t>(), 0u);
    EXPECT_EQ(cdr.read<uint32_t>(), 0u); // uv_coordinates
    m.text = cdr.readString();
    cdr.readString(); // mesh_resource
    cdr.readString(); // mesh_file
    EXPECT_EQ(cdr.read<uint32_t>(), 0u);
    cdr.read<uint8_t>(); // mesh_use_embedded_materials
    return m;
  };
  const Read clear = marker();
  EXPECT_EQ(clear.action, 3); // DELETEALL
  const Read box = marker();
  EXPECT_EQ(box.ns, "objects");
  EXPECT_EQ(box.id, 7);
  EXPECT_EQ(box.type, 1); // CUBE
  EXPECT_EQ(box.action, 0);
  EXPECT_TRUE(box.pose.position.isApprox(PhVector3f(2.0f, -1.0f, 0.25f)));
  EXPECT_NEAR(box.scale[0], 0.6, 1e-6);
  const PhColor colour = phObjectLabelColour("added");
  EXPECT_FLOAT_EQ(box.colour[0], colour.r);
  const Read label = marker();
  EXPECT_EQ(label.type, 9); // TEXT_VIEW_FACING
  EXPECT_EQ(label.text, "added 7");
  EXPECT_GT(label.pose.position.z(), 0.5f);
  ASSERT_TRUE(cdr.ok());
}

TEST(RosPublisher, NamesATopicPerSensor) {
  EXPECT_EQ(PhRosPublisherResource::topicFor("/phantom", "", "Occupancy"),
            "/phantom/occupancy");
  EXPECT_EQ(PhRosPublisherResource::topicFor("/robot/", "", "Depth Map"),
            "/robot/depth_map");
  const std::string topics = "# planner\nOccupancy  /map\nDepth Map /depth\n";
  EXPECT_EQ(PhRosPublisherResource::topicFor("/phantom", topics, "Occupancy"),
            "/map");
  EXPECT_EQ(PhRosPublisherResource::topicFor("/phantom", topics, "Depth Map"),
            "/depth");
  EXPECT_EQ(PhRosPublisherResource::topicFor("/phantom", topics, "Pose"),
            "/phantom/pose");
}
