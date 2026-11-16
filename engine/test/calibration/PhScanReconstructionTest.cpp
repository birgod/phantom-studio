#include <calibration/PhCalibration.hpp>
#include <calibration/PhGrayCode.hpp>
#include <calibration/PhScanReconstruction.hpp>
#include <calibration/PhTwoView.hpp>
#include <command/calibration/PhPlaceFromCalibratorCommands.hpp>
#include <core/PhMesh3d.hpp>
#include <resource/calibration/PhCameraPairCalibratorResource.hpp>
#include <resource/calibration/PhLensCalibratorResource.hpp>
#include <resource/calibration/PhProjectorCalibratorResource.hpp>
#include <resource/calibration/PhScanSurfaceResource.hpp>
#include <resource/calibration/PhStructuredLightResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include <Eigen/Dense>
#include <gtest/gtest.h>

// A camera and a projector looking into a room the test knows: the corner of
// two walls and a floor with a box on it, as in a real set. Where each camera
// pixel's light came from is worked out by tracing rays, before anything is
// reconstructed, and the room has to come back.
namespace {

using Vec3 = Eigen::Vector3d;

// A rectangle: its middle, two unit directions along it and half its size
// along each. In the camera's optical frame (x right, y down, z forward).
struct Face {
  Vec3 middle;
  Vec3 across;
  Vec3 down;
  double halfAcross;
  double halfDown;
};

struct Room {
  std::vector<Face> faces;

  // Distance along the ray to the first face it meets, or infinity.
  double hit(const Vec3 &origin, const Vec3 &direction) const {
    double nearest = std::numeric_limits<double>::infinity();
    for (const Face &face : faces) {
      const Vec3 normal = face.across.cross(face.down);
      const double facing = normal.dot(direction);
      if (std::abs(facing) < 1e-12)
        continue;
      const double t = normal.dot(face.middle - origin) / facing;
      if (t <= 1e-9 || t >= nearest)
        continue;
      const Vec3 offset = origin + t * direction - face.middle;
      if (std::abs(offset.dot(face.across)) <= face.halfAcross &&
          std::abs(offset.dot(face.down)) <= face.halfDown)
        nearest = t;
    }
    return nearest;
  }

  // How far the point is from the nearest face.
  double offFaces(const Vec3 &p) const {
    double nearest = std::numeric_limits<double>::infinity();
    for (const Face &face : faces) {
      const Vec3 offset = p - face.middle;
      const Vec3 normal = face.across.cross(face.down);
      const double a = std::clamp(offset.dot(face.across), -face.halfAcross,
                                  face.halfAcross);
      const double d =
          std::clamp(offset.dot(face.down), -face.halfDown, face.halfDown);
      const double out = offset.dot(normal);
      const Vec3 inPlane = offset - out * normal;
      nearest = std::min(
          nearest,
          std::hypot((inPlane - a * face.across - d * face.down).norm(), out));
    }
    return nearest;
  }
};

// Two walls meeting in a corner, a floor, and a box standing on the floor in
// front of the back wall.
Room corner() {
  const Vec3 x(1, 0, 0), y(0, 1, 0), z(0, 0, 1);
  Room room;
  room.faces.push_back({Vec3(0.3, 0.0, 3.2), x, y, 1.7, 1.2});  // back
  room.faces.push_back({Vec3(-1.4, 0.0, 2.1), z, y, 1.1, 1.2}); // left
  room.faces.push_back({Vec3(0.3, 1.0, 2.1), x, z, 1.7, 1.1});  // floor
  room.faces.push_back({Vec3(0.2, 0.6, 2.2), x, y, 0.35, 0.4}); // box front
  room.faces.push_back({Vec3(0.2, 0.2, 2.5), x, z, 0.35, 0.3}); // box top
  room.faces.push_back({Vec3(0.55, 0.6, 2.5), z, y, 0.3, 0.4}); // box side
  return room;
}

PhCameraIntrinsics cameraLens() {
  PhCameraIntrinsics k;
  k.width = 1280;
  k.height = 720;
  k.fx = 1000.0f;
  k.fy = 1000.0f;
  k.cx = 641.0f;
  k.cy = 357.0f;
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.09f, 0.03f, 0.0004f, -0.0003f, 0.0f, 0.0f, 0.0f, 0.0f};
  return k;
}

// A projector with its lens shifted: the throw is below its axis.
PhCameraIntrinsics projectorLens() {
  PhCameraIntrinsics k;
  k.width = 1920;
  k.height = 1080;
  k.fx = 1700.0f;
  k.fy = 1700.0f;
  k.cx = 959.5f;
  k.cy = 200.0f;
  return k;
}

// Something placed in the camera's optical frame and turned, about y then x:
// the frame that takes the camera's into its own.
PhMatrix4f placedAt(const Vec3 &where, double turnY, double turnX) {
  const Eigen::Matrix3d turn =
      (Eigen::AngleAxisd(turnY, Eigen::Vector3d::UnitY()) *
       Eigen::AngleAxisd(turnX, Eigen::Vector3d::UnitX()))
          .toRotationMatrix();
  Eigen::Matrix4d cameraFromProjector = Eigen::Matrix4d::Identity();
  cameraFromProjector.topLeftCorner<3, 3>() = turn;
  cameraFromProjector.topRightCorner<3, 1>() = where;
  const Eigen::Matrix4d inverse = cameraFromProjector.inverse();
  PhMatrix4f out = PhMatrix4f::Identity();
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      out(r, c) = static_cast<float>(inverse(r, c));
  return out;
}

// Beside the camera and above it, turned in towards the room and down.
PhMatrix4f projectorFromCamera() {
  return placedAt(Vec3(0.7, -0.35, -0.1), -0.22, -0.12);
}

Vec3 toVec(const PhVector3f &p) { return Vec3(p.x(), p.y(), p.z()); }

// What a scan of the room reads, node by node: the projector pixel that lit
// each place the camera saw, where the projector reaches it.
// The room is in the frame of the first camera; `cameraFromRoom` is where this
// camera is from there.
PhProjectionSamples
scanOf(const Room &room, const PhCameraIntrinsics &camera,
       const PhCameraIntrinsics &projector, const PhMatrix4f &pose,
       const PhMatrix4f &cameraFromRoom = PhMatrix4f::Identity(),
       int spacing = 8) {
  PhProjectionSamples samples;
  samples.width = camera.width;
  samples.height = camera.height;
  samples.projectorWidth = samples.pictureWidth = projector.width;
  samples.projectorHeight = samples.pictureHeight = projector.height;
  samples.spacing = spacing;
  samples.values.assign(
      static_cast<size_t>(samples.columns()) * samples.rows() * 2, -1.0f);
  const Eigen::Matrix4d P = pose.toEigen().cast<double>();
  const Eigen::Matrix3d R = P.topLeftCorner<3, 3>();
  const Vec3 t = P.topRightCorner<3, 1>();
  // From here on, everything in the room's frame.
  const Eigen::Matrix4d roomFromCamera =
      cameraFromRoom.toEigen().cast<double>().inverse();
  const Eigen::Matrix3d turn = roomFromCamera.topLeftCorner<3, 3>();
  const Vec3 eye = roomFromCamera.topRightCorner<3, 1>();
  const Eigen::Matrix3d Rroom = R * turn.transpose();
  const Vec3 troom = t - Rroom * eye;
  const Vec3 projectorCentre = -Rroom.transpose() * troom;
  for (int row = 0; row < samples.rows(); ++row)
    for (int column = 0; column < samples.columns(); ++column) {
      const Vec3 ray =
          turn *
          toVec(camera.deproject(static_cast<float>(column * spacing),
                                 static_cast<float>(row * spacing), 1.0f));
      const double along = room.hit(eye, ray);
      if (!std::isfinite(along))
        continue;
      const Vec3 place = eye + along * ray;
      // In the projector's shadow, the camera sees no light of its own.
      const Vec3 toPlace = place - projectorCentre;
      const double lit = room.hit(projectorCentre, toPlace.normalized());
      if (std::abs(lit - toPlace.norm()) > 1e-6)
        continue;
      const Vec3 inProjector = Rroom * place + troom;
      const PhVector2f pixel =
          projector.project(PhVector3f(static_cast<float>(inProjector.x()),
                                       static_cast<float>(inProjector.y()),
                                       static_cast<float>(inProjector.z())));
      if (pixel.x() < 0.0f || pixel.y() < 0.0f ||
          pixel.x() > projector.width - 1.0f ||
          pixel.y() > projector.height - 1.0f)
        continue;
      float *value =
          samples.values.data() +
          (static_cast<size_t>(row) * samples.columns() + column) * 2;
      value[0] = pixel.x();
      value[1] = pixel.y();
    }
  return samples;
}

size_t knownOf(const PhProjectionSamples &samples) {
  size_t known = 0;
  for (size_t i = 0; i < samples.values.size(); i += 2)
    known += samples.values[i] >= 0.0f ? 1 : 0;
  return known;
}

const PhMesh3d::Vertex *verticesOf(const PhMesh3d &mesh) {
  return reinterpret_cast<const PhMesh3d::Vertex *>(
      mesh.getVertexData().data());
}
const uint32_t *indicesOf(const PhMesh3d &mesh) {
  return reinterpret_cast<const uint32_t *>(mesh.getIndexData().data());
}

// A mesh vertex back in the camera's optical frame.
Vec3 opticalOf(const PhMesh3d::Vertex &vertex) {
  return Vec3(vertex.position.x(), -vertex.position.y(), vertex.position.z());
}

struct MeshCheck {
  double worstVertex = 0.0;   // metres off the room
  double worstCentroid = 0.0; // of a triangle, metres off the room
  size_t facingAway = 0;      // vertices whose normal is turned from the camera
  size_t windingAgainst = 0;  // triangles wound against their normals
};

MeshCheck check(const PhMesh3d &mesh, const Room &room) {
  MeshCheck result;
  const auto *vertices = verticesOf(mesh);
  const auto *indices = indicesOf(mesh);
  for (uint32_t i = 0; i < mesh.getVertexCount(); ++i) {
    const Vec3 p = opticalOf(vertices[i]);
    result.worstVertex = std::max(result.worstVertex, room.offFaces(p));
    const Vec3 toCamera = -toVec(vertices[i].position);
    if (toVec(vertices[i].normal).dot(toCamera) <= 0.0)
      ++result.facingAway;
  }
  for (uint32_t i = 0; i + 2 < mesh.getIndexCount(); i += 3) {
    const auto &a = vertices[indices[i]];
    const auto &b = vertices[indices[i + 1]];
    const auto &c = vertices[indices[i + 2]];
    const Vec3 centroid = (opticalOf(a) + opticalOf(b) + opticalOf(c)) / 3.0;
    result.worstCentroid =
        std::max(result.worstCentroid, room.offFaces(centroid));
    const Vec3 face = (toVec(b.position) - toVec(a.position))
                          .cross(toVec(c.position) - toVec(a.position));
    if (face.dot(toVec(a.normal) + toVec(b.normal) + toVec(c.normal)) <= 0.0)
      ++result.windingAgainst;
  }
  return result;
}

// The pairs a scan reads: camera pixel and the projector pixel it saw, with
// some grain on the projector's side.
void pairsOf(const PhProjectionSamples &samples, std::vector<PhVector2f> &seen,
             std::vector<PhVector2f> &thrown, float grain = 0.0f) {
  std::mt19937 random(17);
  std::normal_distribution<float> noise(0.0f, std::max(grain, 1e-9f));
  for (int row = 0; row < samples.rows(); ++row)
    for (int column = 0; column < samples.columns(); ++column) {
      const float *value =
          samples.values.data() +
          (static_cast<size_t>(row) * samples.columns() + column) * 2;
      if (value[0] < 0.0f)
        continue;
      seen.emplace_back(static_cast<float>(column * samples.spacing),
                        static_cast<float>(row * samples.spacing));
      thrown.emplace_back(value[0] + (grain > 0.0f ? noise(random) : 0.0f),
                          value[1] + (grain > 0.0f ? noise(random) : 0.0f));
    }
}

double turnBetween(const PhMatrix4f &a, const PhMatrix4f &b) {
  const Eigen::Matrix3d Ra = a.toEigen().cast<double>().topLeftCorner<3, 3>();
  const Eigen::Matrix3d Rb = b.toEigen().cast<double>().topLeftCorner<3, 3>();
  return Eigen::AngleAxisd(Ra.transpose() * Rb).angle();
}

double distanceBetween(const PhMatrix4f &a, const PhMatrix4f &b) {
  // Where each says the projector is, in the camera's frame.
  const Eigen::Matrix4d A = a.toEigen().cast<double>().inverse();
  const Eigen::Matrix4d B = b.toEigen().cast<double>().inverse();
  return (A.topRightCorner<3, 1>() - B.topRightCorner<3, 1>()).norm();
}

// A second camera on the other side of the first, turned in, with a lens of
// its own.
PhCameraIntrinsics otherLens() {
  PhCameraIntrinsics k;
  k.width = 1920;
  k.height = 1080;
  k.fx = 1400.0f;
  k.fy = 1400.0f;
  k.cx = 955.0f;
  k.cy = 546.0f;
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.05f, 0.01f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  return k;
}

PhMatrix4f otherFromCamera() {
  return placedAt(Vec3(-0.6, 0.08, 0.05), 0.18, 0.03);
}

PhMatrix4f times(const PhMatrix4f &a, const PhMatrix4f &b) {
  return PhMatrix4f(a.toEigen() * b.toEigen());
}

PhMatrix4f inverseOf(const PhMatrix4f &m) {
  return PhMatrix4f(m.toEigen().inverse());
}

// What the other camera reads of the same scan.
PhProjectionSamples otherScanOf(const Room &room) {
  return scanOf(room, otherLens(), projectorLens(),
                times(projectorFromCamera(), inverseOf(otherFromCamera())),
                otherFromCamera());
}

double baselineOf(const PhMatrix4f &pose) {
  return pose.toEigen().cast<double>().topRightCorner<3, 1>().norm();
}

} // namespace

TEST(PhTriangulate, FindsThePlaceBothRaysCameFrom) {
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f pose = projectorFromCamera();
  const Eigen::Matrix4d P = pose.toEigen().cast<double>();
  std::mt19937 random(3);
  std::uniform_real_distribution<double> across(-1.0, 1.0);
  std::uniform_real_distribution<double> deep(1.5, 4.0);
  int tried = 0;
  for (int i = 0; i < 200; ++i) {
    const Vec3 place(across(random), 0.6 * across(random), deep(random));
    const Vec3 inProjector =
        P.topLeftCorner<3, 3>() * place + P.topRightCorner<3, 1>();
    const auto ph = [](const Vec3 &v) {
      return PhVector3f(static_cast<float>(v.x()), static_cast<float>(v.y()),
                        static_cast<float>(v.z()));
    };
    const PhVector2f seen = camera.project(ph(place));
    const PhVector2f thrown = projector.project(ph(inProjector));
    PhVector3f found;
    float error = 0.0f;
    ASSERT_TRUE(
        phTriangulate(camera, projector, pose, seen, thrown, found, error));
    EXPECT_LT((toVec(found) - place).norm(), 2e-4) << i;
    EXPECT_LT(error, 0.02f);
    ++tried;
  }
  EXPECT_EQ(tried, 200);

  // Rays that pass each other say how far apart they pass, in pixels.
  const Vec3 place(0.1, 0.2, 2.5);
  const Vec3 inProjector =
      P.topLeftCorner<3, 3>() * place + P.topRightCorner<3, 1>();
  PhVector2f thrown = projector.project(PhVector3f(
      static_cast<float>(inProjector.x()), static_cast<float>(inProjector.y()),
      static_cast<float>(inProjector.z())));
  thrown = PhVector2f(thrown.x(), thrown.y() + 30.0f);
  PhVector3f found;
  float error = 0.0f;
  ASSERT_TRUE(phTriangulate(camera, projector, pose,
                            camera.project(PhVector3f(0.1f, 0.2f, 2.5f)),
                            thrown, found, error));
  EXPECT_GT(error, 5.0f);
}

TEST(PhScanReconstruction, TheRoomComesBackAsItWas) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f pose = projectorFromCamera();
  const PhProjectionSamples samples = scanOf(room, camera, projector, pose);
  ASSERT_GT(knownOf(samples), 8000u);

  const PhScanSurface surface =
      phReconstructScan(samples, camera, projector, pose);
  ASSERT_TRUE(surface.error.empty()) << surface.error;
  EXPECT_EQ(surface.triangulated, knownOf(samples));
  EXPECT_EQ(surface.refused, 0u);
  EXPECT_LT(surface.rms, 0.01);
  for (int row = 0; row < surface.rows; ++row)
    for (int column = 0; column < surface.columns; ++column)
      if (surface.isKnown(column, row))
        ASSERT_LT(room.offFaces(toVec(surface.at(column, row))), 3e-4)
            << column << ", " << row;

  const auto mesh = phScanSurfaceMesh(surface);
  ASSERT_TRUE(mesh);
  const MeshCheck result = check(*mesh, room);
  EXPECT_LT(result.worstVertex, 3e-4);
  // Across the corners a triangle cuts off a sliver; across the box's edge it
  // would stand in the air between box and wall, a metre deep.
  EXPECT_LT(result.worstCentroid, 0.02);
  EXPECT_EQ(result.facingAway, 0u);
  EXPECT_EQ(result.windingAgainst, 0u);
  // Nearly every node is joined to something.
  EXPECT_GT(mesh->getVertexCount(), surface.triangulated * 95 / 100);

  // The texture is the camera's picture.
  const auto *vertices = verticesOf(*mesh);
  for (uint32_t i = 0; i < mesh->getVertexCount(); i += 97) {
    const PhVector2f seen = camera.project(
        PhVector3f(vertices[i].position.x(), -vertices[i].position.y(),
                   vertices[i].position.z()));
    EXPECT_NEAR(vertices[i].texCoord.x() * camera.width - 0.5f, seen.x(),
                0.05f);
    EXPECT_NEAR(vertices[i].texCoord.y() * camera.height - 0.5f, seen.y(),
                0.05f);
  }
}

TEST(PhScanReconstruction, WhatIsReadWrongIsLeftOutAndGrainIsSmall) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f pose = projectorFromCamera();
  PhProjectionSamples samples = scanOf(room, camera, projector, pose);
  std::mt19937 random(11);
  std::normal_distribution<float> grain(0.0f, 0.15f);
  std::uniform_real_distribution<float> anywhere(0.0f, 1.0f);
  size_t wrong = 0;
  for (size_t i = 0; i < samples.values.size(); i += 2) {
    if (samples.values[i] < 0.0f)
      continue;
    if (anywhere(random) < 0.03f) {
      samples.values[i] = anywhere(random) * 1919.0f;
      samples.values[i + 1] = anywhere(random) * 1079.0f;
      ++wrong;
    } else {
      samples.values[i] += grain(random);
      samples.values[i + 1] += grain(random);
    }
  }

  const PhScanSurface surface =
      phReconstructScan(samples, camera, projector, pose);
  ASSERT_TRUE(surface.error.empty()) << surface.error;
  EXPECT_GT(surface.refused, wrong * 95 / 100);
  EXPECT_LT(surface.rms, 0.25);

  const auto mesh = phScanSurfaceMesh(surface);
  ASSERT_TRUE(mesh);
  const auto *vertices = verticesOf(*mesh);
  std::vector<double> off;
  for (uint32_t i = 0; i < mesh->getVertexCount(); ++i)
    off.push_back(room.offFaces(opticalOf(vertices[i])));
  std::sort(off.begin(), off.end());
  // A tenth of a pixel of grain is a fraction of a millimetre, three metres
  // off. A wrong reading that happens to agree could be joined if it is near
  // the surface: never one far off it.
  EXPECT_LT(off[off.size() / 2], 1e-3);
  EXPECT_LT(off[off.size() * 999 / 1000], 5e-3);
  EXPECT_LT(check(*mesh, room).worstCentroid, 0.05);
}

TEST(PhScanReconstruction, SaysWhenTheCalibrationIsNotOfThisScan) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhProjectionSamples samples =
      scanOf(room, camera, projector, projectorFromCamera());
  PhMatrix4f moved = projectorFromCamera();
  moved(1, 3) += 0.2f; // the projector was somewhere else
  const PhScanSurface surface =
      phReconstructScan(samples, camera, projector, moved);
  EXPECT_FALSE(surface.error.empty());
  EXPECT_EQ(surface.triangulated, 0u);

  EXPECT_FALSE(phReconstructScan({}, camera, projector, projectorFromCamera())
                   .error.empty());
  EXPECT_FALSE(phReconstructScan(samples, {}, projector, projectorFromCamera())
                   .error.empty());
}

TEST(PhScanSurfaceResource, KeepsWhatItWasBuiltFromAndBuildsAgainWhenOpened) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f pose = projectorFromCamera();

  PhScanSurfaceResource built;
  EXPECT_FALSE(built.build()); // nothing to build from
  EXPECT_FALSE(built.getStatus().message.empty());
  built.setSamples(scanOf(room, camera, projector, pose));
  built.setCameraLens(camera);
  built.setProjectorLens(projector);
  std::vector<float> values(16);
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      values[static_cast<size_t>(r * 4 + c)] = pose(r, c);
  built.setProjectorFromCamera(values);
  built.load();
  const uint32_t triangles = built.getMesh()->getIndexCount() / 3;
  ASSERT_GT(triangles, 10000u) << built.getStatus().message;

  PhScanSurfaceResource opened;
  PhReflectionArchive::load(
      &opened, opened.getTypeInfo(),
      PhReflectionArchive::save(&built, built.getTypeInfo()));
  opened.load();
  EXPECT_EQ(opened.getMesh()->getIndexCount() / 3, triangles);
  EXPECT_EQ(opened.getProjectorFromCamera(), values);
  EXPECT_EQ(opened.getCameraLens(), camera);

  // Joining only what is no further apart than on a face square to the camera
  // loses the floor, which the camera sees at a slant; it builds again at once.
  opened.setEdgeLimit(1.0f);
  EXPECT_LT(opened.getMesh()->getIndexCount() / 3, triangles * 9 / 10);
  opened.setEdgeLimit(8.0f);
  EXPECT_EQ(opened.getMesh()->getIndexCount() / 3, triangles);
}

TEST(PhTwoView, AKnownLensIsPlacedByTheScanAlone) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f truth = projectorFromCamera();
  std::vector<PhVector2f> seen, thrown;
  pairsOf(scanOf(room, camera, projector, truth), seen, thrown, 0.1f);

  PhTwoViewOptions options;
  options.first = camera;
  options.second = projector;
  options.baseline = static_cast<float>(baselineOf(truth));
  const PhTwoViewSolution solution = phSolveTwoViews(seen, thrown, options);
  ASSERT_TRUE(solution.solved) << solution.error;
  EXPECT_LT(turnBetween(solution.secondFromFirst, truth),
            0.02 * std::numbers::pi / 180.0);
  EXPECT_LT(distanceBetween(solution.secondFromFirst, truth), 0.002);
  EXPECT_LT(solution.rms, 0.2);
  EXPECT_GT(solution.inliers, seen.size() * 99 / 100);
}

TEST(PhTwoView, AProjectorsFocalLengthAndShiftComeFromWhereItStands) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f truth = projectorFromCamera();
  std::vector<PhVector2f> seen, thrown;
  pairsOf(scanOf(room, camera, projector, truth), seen, thrown, 0.1f);

  PhTwoViewOptions options;
  options.first = camera;
  options.second.width = projector.width;
  options.second.height = projector.height;
  options.second.cx = projector.cx; // no shift across: the usual projector
  options.solveFocal = true;
  options.solveCentreY = true;
  options.baseline = static_cast<float>(baselineOf(truth));
  const PhTwoViewSolution solution = phSolveTwoViews(seen, thrown, options);
  ASSERT_TRUE(solution.solved) << solution.error;
  std::cout << "focal " << solution.second.fx << " ± "
            << 100.0 * solution.focalUncertainty << "%, centre "
            << solution.second.cy << " ± " << solution.centreUncertainty
            << " px\n";
  EXPECT_NEAR(solution.second.fx, projector.fx, 0.005 * projector.fx);
  EXPECT_NEAR(solution.second.cy, projector.cy, 8.0f);
  EXPECT_LT(turnBetween(solution.secondFromFirst, truth),
            0.2 * std::numbers::pi / 180.0);
  EXPECT_LT(distanceBetween(solution.secondFromFirst, truth), 0.01);
}

// Side by side at one height, the usual way to set them up: their axes lie in
// one plane, which leaves two lenses that are both unknown undetermined -- but
// the camera's is known, and that is enough.
TEST(PhTwoView, SideBySideTellsTheProjectorsLens) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f truth = placedAt(Vec3(0.6, 0.0, 0.0), -0.2, 0.0);
  std::vector<PhVector2f> seen, thrown;
  pairsOf(scanOf(room, camera, projector, truth), seen, thrown, 0.1f);
  ASSERT_GT(seen.size(), 5000u);

  PhTwoViewOptions options;
  options.first = camera;
  options.second.width = projector.width;
  options.second.height = projector.height;
  options.second.cx = projector.cx;
  options.solveFocal = true;
  options.solveCentreY = true;
  options.baseline = static_cast<float>(baselineOf(truth));
  const PhTwoViewSolution solution = phSolveTwoViews(seen, thrown, options);
  ASSERT_TRUE(solution.solved) << solution.error;
  EXPECT_NEAR(solution.second.fx, projector.fx, 0.005 * projector.fx);
  EXPECT_NEAR(solution.second.cy, projector.cy, 8.0f);
  EXPECT_LT(distanceBetween(solution.secondFromFirst, truth), 0.005);
}

// One straight above the other: the shift moves along the very lines the
// geometry is made of. It says so rather than guess, and is placed as well as
// ever once given the lens.
TEST(PhTwoView, SaysWhenWhereTheyStandCannotTellTheLens) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  for (const double tilt : {0.0, 0.12}) {
    const PhMatrix4f truth = placedAt(Vec3(0.0, -0.4, 0.0), 0.0, tilt);
    std::vector<PhVector2f> seen, thrown;
    pairsOf(scanOf(room, camera, projector, truth), seen, thrown, 0.1f);
    ASSERT_GT(seen.size(), 5000u);

    PhTwoViewOptions options;
    options.first = camera;
    options.second.width = projector.width;
    options.second.height = projector.height;
    options.second.cx = projector.cx;
    options.solveFocal = true;
    options.solveCentreY = true;
    options.baseline = static_cast<float>(baselineOf(truth));
    const PhTwoViewSolution solution = phSolveTwoViews(seen, thrown, options);
    EXPECT_FALSE(solution.solved) << tilt;
    EXPECT_TRUE(solution.error.find("cannot be told") != std::string::npos ||
                solution.error.find("two lenses fit") != std::string::npos)
        << solution.error;

    options.second = projector;
    options.solveFocal = false;
    options.solveCentreY = false;
    const PhTwoViewSolution placed = phSolveTwoViews(seen, thrown, options);
    ASSERT_TRUE(placed.solved) << placed.error;
    EXPECT_LT(distanceBetween(placed.secondFromFirst, truth), 0.002) << tilt;
  }
}

TEST(PhTwoView, AFlatWallSaysNothingOfWhereTheyAre) {
  Room wall;
  wall.faces.push_back(
      {Vec3(0.3, 0.0, 3.0), Vec3(1, 0, 0), Vec3(0, 1, 0), 3.0, 2.0});
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f truth = projectorFromCamera();
  std::vector<PhVector2f> seen, thrown;
  pairsOf(scanOf(wall, camera, projector, truth), seen, thrown, 0.1f);
  ASSERT_GT(seen.size(), 5000u);
  PhTwoViewOptions options;
  options.first = camera;
  options.second = projector;
  options.baseline = 1.0f;
  const PhTwoViewSolution solution = phSolveTwoViews(seen, thrown, options);
  EXPECT_FALSE(solution.solved);
  EXPECT_NE(solution.error.find("flat"), std::string::npos) << solution.error;
}

// The whole way with assets and no board: a camera whose lens is known, one
// scan of the room, the tape-measured distance to the projector -- and the
// room comes back, in metres, where the camera saw it.
TEST(PhScanSurfaceResource, ARoomComesBackFromOneScanAndATapeMeasure) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics projector = projectorLens();
  const PhMatrix4f truth = projectorFromCamera();

  auto lens = std::make_shared<PhLensCalibratorResource>();
  lens->setIntrinsics(camera);
  auto scanner = std::make_shared<PhStructuredLightResource>();
  scanner->setSamples(scanOf(room, camera, projector, truth));
  auto calibrator = std::make_shared<PhProjectorCalibratorResource>();
  calibrator->setLensCalibrator(PhRef<PhLensCalibratorResource>(lens));
  calibrator->setStructuredLight(PhRef<PhStructuredLightResource>(scanner));

  // Without the distance it says what is missing.
  EXPECT_FALSE(calibrator->solveFromScan());
  EXPECT_NE(calibrator->getStatus().message.find("Baseline"), std::string::npos)
      << calibrator->getStatus().message;
  calibrator->setBaseline(static_cast<float>(baselineOf(truth)));
  calibrator->setLensShift(PhVector2f(0.0f, 0.0f)); // across: none
  ASSERT_TRUE(calibrator->solveFromScan()) << calibrator->getStatus().message;
  ASSERT_TRUE(calibrator->hasSolution());
  EXPECT_NEAR(calibrator->getIntrinsics().fx, projector.fx,
              0.005f * projector.fx);
  EXPECT_NEAR(calibrator->getIntrinsics().cy, projector.cy, 8.0f);
  EXPECT_LT(distanceBetween(calibrator->getOpticalFromCamera(), truth), 0.005);

  PhScanSurfaceResource surface;
  surface.setStructuredLight(PhRef<PhStructuredLightResource>(scanner));
  surface.setProjectorCalibrator(
      PhRef<PhProjectorCalibratorResource>(calibrator));
  ASSERT_TRUE(surface.build()) << surface.getStatus().message;
  const MeshCheck result = check(*surface.getMesh(), room);
  EXPECT_LT(result.worstVertex, 0.004);
  EXPECT_LT(result.worstCentroid, 0.02);
  EXPECT_EQ(result.facingAway, 0u);
  EXPECT_GT(surface.getMesh()->getIndexCount() / 3, 10000u);
}

TEST(PhCrossScans, FindsWhereTheOtherCameraSawEachPlace) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics other = otherLens();
  const PhProjectionSamples first =
      scanOf(room, camera, projectorLens(), projectorFromCamera());
  const PhProjectionSamples second = otherScanOf(room);
  const PhProjectionSamples crossed = phCrossScans(first, second);
  ASSERT_TRUE(crossed.isValid());
  EXPECT_EQ(crossed.projectorWidth, other.width);
  EXPECT_EQ(crossed.columns(), first.columns());

  const Eigen::Matrix4d B = otherFromCamera().toEigen().cast<double>();
  std::vector<double> off;
  for (int row = 0; row < crossed.rows(); ++row)
    for (int column = 0; column < crossed.columns(); ++column) {
      const float *value =
          crossed.values.data() +
          (static_cast<size_t>(row) * crossed.columns() + column) * 2;
      if (value[0] < 0.0f)
        continue;
      const Vec3 ray = toVec(
          camera.deproject(static_cast<float>(column * crossed.spacing),
                           static_cast<float>(row * crossed.spacing), 1.0f));
      const Vec3 place = room.hit(Vec3::Zero(), ray) * ray;
      const Vec3 inOther =
          B.topLeftCorner<3, 3>() * place + B.topRightCorner<3, 1>();
      const PhVector2f truth = other.project(PhVector3f(
          static_cast<float>(inOther.x()), static_cast<float>(inOther.y()),
          static_cast<float>(inOther.z())));
      off.push_back(std::hypot(value[0] - truth.x(), value[1] - truth.y()));
    }
  ASSERT_GT(off.size(), 4000u);
  std::sort(off.begin(), off.end());
  EXPECT_LT(off[off.size() / 2], 0.02);
  // Not even along the folds of the room -- walls meeting, the edge of the box
  // -- where it is not trusted to say anything.
  EXPECT_LT(off.back(), 0.3);

  // Scans of different patterns have nothing in common.
  PhProjectionSamples elsewhere = second;
  elsewhere.projectorWidth = 1280;
  EXPECT_FALSE(phCrossScans(first, elsewhere).isValid());
}

// Two cameras watching one scan, a tape measure between them, and an
// uncalibrated projector: the cameras are related, the room comes back between
// them, and the second camera is put in its place in the scene.
TEST(PhCameraPairCalibrator, RelatesTwoCamerasThatWatchedOneScan) {
  const Room room = corner();
  const PhCameraIntrinsics camera = cameraLens();
  const PhCameraIntrinsics other = otherLens();
  const PhMatrix4f truth = otherFromCamera();

  auto firstLens = std::make_shared<PhLensCalibratorResource>();
  firstLens->setIntrinsics(camera);
  auto secondLens = std::make_shared<PhLensCalibratorResource>();
  secondLens->setIntrinsics(other);
  auto scanner = std::make_shared<PhStructuredLightResource>();
  scanner->setSamples(
      scanOf(room, camera, projectorLens(), projectorFromCamera()));
  auto pair = std::make_shared<PhCameraPairCalibratorResource>();
  pair->setStructuredLight(PhRef<PhStructuredLightResource>(scanner));
  pair->setFirstLens(PhRef<PhLensCalibratorResource>(firstLens));
  pair->setSecondLens(PhRef<PhLensCalibratorResource>(secondLens));
  pair->setBaseline(static_cast<float>(baselineOf(truth)));

  // The scan has nothing from a second camera yet.
  EXPECT_FALSE(pair->solve());
  EXPECT_NE(pair->getStatus().message.find("Other Cameras"), std::string::npos)
      << pair->getStatus().message;
  scanner->setOtherSamples({otherScanOf(room)});
  ASSERT_TRUE(pair->solve()) << pair->getStatus().message;
  EXPECT_LT(turnBetween(pair->getSecondFromFirst(), truth),
            0.02 * std::numbers::pi / 180.0);
  EXPECT_LT(distanceBetween(pair->getSecondFromFirst(), truth), 0.002);

  PhScanSurfaceResource surface;
  surface.setCameraPair(PhRef<PhCameraPairCalibratorResource>(pair));
  ASSERT_TRUE(surface.build()) << surface.getStatus().message;
  const MeshCheck result = check(*surface.getMesh(), room);
  EXPECT_LT(result.worstVertex, 0.002);
  EXPECT_LT(result.worstCentroid, 0.02);
  EXPECT_EQ(result.facingAway, 0u);
  EXPECT_GT(surface.getMesh()->getIndexCount() / 3, 5000u);

  // In a scene: the first camera somewhere, turned; the second goes where it
  // stands from it.
  PhScene3d scene;
  PhNode3d *firstNode = scene.getRootNode()->createChild("First");
  firstNode->transform().setPosition(PhVector3f(1.0f, 1.5f, -2.0f));
  firstNode->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(0.4f, Eigen::Vector3f::UnitY()))));
  auto firstCamera = std::make_shared<PhCameraComponent3d>();
  firstNode->addComponent(firstCamera);
  firstLens->setAppliedTo(firstCamera->getId());
  PhNode3d *secondNode = scene.getRootNode()->createChild("Second");
  auto secondCamera = std::make_shared<PhCameraComponent3d>();
  secondNode->addComponent(secondCamera);
  secondLens->setAppliedTo(secondCamera->getId());

  PhPlaceCameraFromPairCommand placing(pair.get(), secondCamera.get());
  placing.execute();
  const PhMatrix4f wanted =
      phCameraWorldFromPose(truth, firstCamera->getEyeMatrix());
  const Eigen::Matrix4f placed = secondCamera->getEyeMatrix().toEigen();
  EXPECT_LT(
      (placed.topRightCorner<3, 1>() - wanted.toEigen().topRightCorner<3, 1>())
          .norm(),
      0.003f);
  EXPECT_LT(
      (placed.topLeftCorner<3, 3>() - wanted.toEigen().topLeftCorner<3, 3>())
          .cwiseAbs()
          .maxCoeff(),
      0.001f);
  placing.undo();
  EXPECT_EQ(secondNode->transform().position(), PhVector3f::Zero());

  // The first camera is what the second is placed from.
  PhPlaceCameraFromPairCommand wrong(pair.get(), firstCamera.get());
  wrong.execute();
  EXPECT_EQ(firstNode->transform().position(), PhVector3f(1.0f, 1.5f, -2.0f));
}
