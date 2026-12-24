#include <animation/PhAnimationPlayer.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhAnimationComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>
#include "PhUsdTestFiles.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <pxr/base/gf/camera.h>
#include <pxr/base/gf/frustum.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/camera.h>

// What moves, bends, sees and shines in a USD file, on the model the engine
// makes of it.

namespace {

// A file's model as a scene has it.
class Model {
public:
  explicit Model(const std::string &path)
      : _container(PhSceneContainer3dResource::createFor(path)) {
    if (_container->loadSource(path))
      _root = PhScene3dArchive::instantiateContainer(*_container);
  }

  const PhSceneContainer3dResource &container() const { return *_container; }
  PhNode3d *at(const std::string &path) const {
    return _root ? _root->findByPath(path) : nullptr;
  }
  template <typename Component> Component *on(const std::string &path) const {
    PhNode3d *node = at(path);
    return node ? node->getComponent<Component>() : nullptr;
  }

  // As its clip has it so many seconds in.
  void play(double seconds) const {
    ASSERT_EQ(_container->animations().size(), 1u);
    PhAnimationPlayer player;
    PhAnimationClip clip = _container->animations()[0].clip->clip();
    clip.setLoop(false);
    player.setClip(clip);
    player.setTime(seconds);
    player.evaluate(
        nullptr, _root->getComponent<PhAnimationComponent3d>()->nodeFinder());
  }

  // Where the vertices of a node's mesh are drawn, in the scene.
  std::vector<PhVector3f> drawn(const std::string &path) const {
    std::vector<PhVector3f> points;
    PhNode3d *node = at(path);
    auto *mesh = node ? node->getComponent<PhMeshComponent3d>() : nullptr;
    if (!mesh)
      return points;
    const PhMesh3dResource *shown = mesh->mesh().get();
    if (auto *morphs = node->getComponent<PhMorphTargetsComponent3d>()) {
      morphs->morph();
      if (morphs->morphedMesh())
        shown = morphs->morphedMesh();
    }
    if (auto *skin = node->getComponent<PhSkinComponent3d>()) {
      skin->setGpu(false);
      skin->deform();
      EXPECT_NE(skin->skinnedMesh(), nullptr) << skin->status().message;
      if (skin->skinnedMesh())
        shown = skin->skinnedMesh();
    }
    const Eigen::Affine3f world(node->worldMatrix().toEigen());
    for (const PhMesh3d::Vertex &vertex : shown->mesh()->vertices())
      points.emplace_back(Eigen::Vector3f(world * vertex.position.toEigen()));
    return points;
  }

private:
  std::shared_ptr<PhSceneContainer3dResource> _container;
  std::unique_ptr<PhNode3d> _root;
};

void expectNear(const PhVector3f &a, const PhVector3f &b, float by = 1e-4f) {
  EXPECT_LT((a - b).norm(), by)
      << a.x() << " " << a.y() << " " << a.z() << " for " << b.x() << " "
      << b.y() << " " << b.z();
}

// One of the points is there.
void expectAmong(const std::vector<PhVector3f> &points, const PhVector3f &at) {
  float nearest = 1e9f;
  for (const PhVector3f &point : points)
    nearest = std::min(nearest, (point - at).norm());
  EXPECT_LT(nearest, 1e-4f) << at.x() << " " << at.y() << " " << at.z();
}

PhVector3f positionOf(PhNode3d &node) {
  const PhMatrix4f world = node.worldMatrix();
  return {world(0, 3), world(1, 3), world(2, 3)};
}

PhVector3f forwardOf(PhNode3d &node) {
  const PhMatrix4f world = node.worldMatrix();
  return PhVector3f(world(0, 2), world(1, 2), world(2, 2)).normalized();
}

std::string stage(const std::string &up, const std::string &unit,
                  const std::string &more = {}) {
  return "(\n    metersPerUnit = " + unit + "\n    upAxis = \"" + up +
         "\"\n    " + more + "\n)\n";
}
const std::string kMetres = stage("Y", "1");
const std::string kTenFrames =
    stage("Y", "1",
          "startTimeCode = 1\n    endTimeCode = 11\n    "
          "timeCodesPerSecond = 10");

// An upright strip three points high, the topmost following the upper of two
// joints.
std::string arm(const std::string &skeleton, const std::string &mesh,
                const std::string &more = {}) {
  return R"(
def SkelRoot "Arm"
{
    def Skeleton "Bones" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token[] joints = ["Lower", "Lower/Upper"]
        uniform matrix4d[] bindTransforms = [
            ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)),
            ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))
        ]
        uniform matrix4d[] restTransforms = [
            ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)),
            ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 1, 0, 1))
        ]
)" + skeleton +
         R"(
    }
    def Mesh "Strip" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token subdivisionScheme = "none"
        point3f[] points = [(0, 0, 0), (0.1, 1, 0), (0, 2, 0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        rel skel:skeleton = </Arm/Bones>
)" + mesh +
         R"(
    }
)" + more +
         "}\n";
}
const std::string kFollows = R"(
        int[] primvars:skel:jointIndices = [0, 1, 1] (
            elementSize = 1
            interpolation = "vertex"
        )
        float[] primvars:skel:jointWeights = [1, 1, 1] (
            elementSize = 1
            interpolation = "vertex"
        )
)";
// The upper joint turned a quarter to the left over a second.
const std::string kWave = R"(
        rel skel:animationSource = </Arm/Bones/Wave>
        def SkelAnimation "Wave"
        {
            uniform token[] joints = ["Lower/Upper"]
            float3[] translations = [(0, 1, 0)]
            quatf[] rotations.timeSamples = {
                1: [(1, 0, 0, 0)],
                11: [(0.70710678, 0, 0, 0.70710678)],
            }
            half3[] scales = [(1, 1, 1)]
        }
)";

} // namespace

TEST(PhUsdMotion, BendsAMeshWithItsSkeleton) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kTenFrames + arm(kWave, kFollows)));
  // The joints are nodes under the skeleton.
  ASSERT_NE(model.at("Arm/Bones/Lower/Upper"), nullptr);
  expectNear(positionOf(*model.at("Arm/Bones/Lower/Upper")),
             PhVector3f(0, 1, 0));
  EXPECT_NE(model.container().findSkin("skins/Arm/Strip"), nullptr);
  auto points = model.drawn("Arm/Strip");
  ASSERT_EQ(points.size(), 3u);
  expectAmong(points, PhVector3f(0, 2, 0));

  // The stage's first frame is where the clip begins.
  for (const auto &track :
       model.container().animations()[0].clip->clip().tracks())
    EXPECT_NEAR(track.endTime(), 1.0, 1e-6) << track.path();
  model.play(1.0);
  points = model.drawn("Arm/Strip");
  expectAmong(points, PhVector3f(0, 0, 0));
  expectAmong(points, PhVector3f(0, 1.1f, 0));
  expectAmong(points, PhVector3f(-1, 1, 0));
  model.play(0.5);
  const float half = std::sqrt(0.5f);
  expectAmong(model.drawn("Arm/Strip"), PhVector3f(-half, 1 + half, 0));
}

// Joints in an order of the mesh's own, the mesh moved to be bound, more joints
// than a vertex has room for, and a skeleton that is not to be seen.
TEST(PhUsdMotion, FollowsTheMeshsOwnListOfJoints) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kTenFrames + arm(kWave + R"(
        token visibility = "invisible"
)",
                                                          R"(
        uniform token[] skel:joints = ["Lower/Upper", "Lower"]
        matrix4d primvars:skel:geomBindTransform = (
            (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 3, 1)
        )
        int[] primvars:skel:jointIndices = [
            1, 1, 1, 1, 1, 1,
            0, 0, 0, 0, 0, 0,
            1, 0, 0, 0, 0, 0
        ] (
            elementSize = 6
            interpolation = "vertex"
        )
        float[] primvars:skel:jointWeights = [
            1, 0, 0, 0, 0, 0,
            2, 0, 0, 0, 0, 0,
            0, 0, 0.5, 0, 0, 0.5
        ] (
            elementSize = 6
            interpolation = "vertex"
        )
)")));
  const auto &influences =
      model.container().meshes()[0].mesh->mesh()->influences();
  ASSERT_EQ(influences.size(), 3u);
  model.play(1.0);
  const auto points = model.drawn("Arm/Strip");
  // Three towards the viewer in the file is three away from it here.
  expectAmong(points, PhVector3f(0, 0, -3));
  expectAmong(points, PhVector3f(0, 1.1f, -3));
  expectAmong(points, PhVector3f(-1, 1, -3));
}

TEST(PhUsdMotion, CarriesAMeshThatFollowsOneJointWhole) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kTenFrames + arm(kWave, R"(
        int[] primvars:skel:jointIndices = [1] (
            elementSize = 1
            interpolation = "constant"
        )
        float[] primvars:skel:jointWeights = [1] (
            elementSize = 1
            interpolation = "constant"
        )
)")));
  model.play(1.0);
  const auto points = model.drawn("Arm/Strip");
  ASSERT_EQ(points.size(), 3u);
  expectAmong(points, PhVector3f(1, 1, 0));
  expectAmong(points, PhVector3f(-1, 1, 0));
}

// Z up and in centimetres, as a stage out of a film pipeline is.
TEST(PhUsdMotion, BendsInTheEnginesFrame) {
  PhUsdTestFiles files;
  const Model model(files.usda(
      "a.usda", stage("Z", "0.01", "startTimeCode = 0\n    endTimeCode = 24") +
                    R"(
def SkelRoot "Arm"
{
    double3 xformOp:translate = (0, 0, 50)
    uniform token[] xformOpOrder = ["xformOp:translate"]
    def Skeleton "Bones" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token[] joints = ["Lower", "Lower/Upper"]
        uniform matrix4d[] bindTransforms = [
            ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1)),
            ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 100, 1))
        ]
        rel skel:animationSource = </Arm/Bones/Wave>
        def SkelAnimation "Wave"
        {
            uniform token[] joints = ["Lower", "Lower/Upper"]
            float3[] translations = [(0, 0, 0), (0, 0, 100)]
            quatf[] rotations.timeSamples = {
                0: [(1, 0, 0, 0), (1, 0, 0, 0)],
                24: [(1, 0, 0, 0), (0.70710678, 0.70710678, 0, 0)],
            }
            half3[] scales = [(1, 1, 1), (1, 1, 1)]
        }
    }
    def Mesh "Strip" (
        prepend apiSchemas = ["SkelBindingAPI"]
    )
    {
        uniform token subdivisionScheme = "none"
        point3f[] points = [(0, 0, 0), (10, 0, 100), (0, 0, 200)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        rel skel:skeleton = </Arm/Bones>
)" + kFollows + R"(
    }
}
)"));
  expectAmong(model.drawn("Arm/Strip"), PhVector3f(0, 2.5f, 0));
  model.play(1.0);
  // A quarter about X takes the file's Z to -Y: towards who looks at its front,
  // and at the engine's.
  const auto points = model.drawn("Arm/Strip");
  expectAmong(points, PhVector3f(0, 1.5f, -1));
  expectAmong(points, PhVector3f(0.1f, 1.5f, 0));
}

// Faces that name points the mesh does not have, and influences for fewer
// points than it has.
TEST(PhUsdMotion, SurvivesABentMeshThatDoesNotAddUp) {
  PhUsdTestFiles files;
  const Model broken(files.usda("a.usda", kTenFrames + arm(kWave, kFollows + R"(
        int[] faceVertexIndices.timeSamples = {
            1: [0, 1, 9],
        }
)")));
  ASSERT_NE(broken.at("Arm/Strip"), nullptr);
  EXPECT_TRUE(broken.container().meshes().empty());

  const Model few(files.usda("b.usda", kTenFrames + arm(kWave, R"(
        int[] primvars:skel:jointIndices = [0, 1] (
            elementSize = 1
            interpolation = "vertex"
        )
        float[] primvars:skel:jointWeights = [1, 1] (
            elementSize = 1
            interpolation = "vertex"
        )
)")));
  EXPECT_EQ(few.on<PhSkinComponent3d>("Arm/Strip"), nullptr);
  EXPECT_EQ(few.drawn("Arm/Strip").size(), 3u);
}

TEST(PhUsdMotion, SharesABentMeshAmongInstances) {
  PhUsdTestFiles files;
  files.usda("arm.usda",
             stage("Y", "1", "defaultPrim = \"Arm\"") + arm(kWave, kFollows));
  const Model model(files.usda("a.usda", kTenFrames + R"(
def "Left" (
    instanceable = true
    prepend references = @arm.usda@
)
{
}
def "Right" (
    instanceable = true
    prepend references = @arm.usda@
)
{
    double3 xformOp:translate = (5, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)"));
  EXPECT_EQ(model.container().meshes().size(), 1u);
  EXPECT_EQ(model.container().skins().size(), 2u);
  model.play(1.0);
  expectAmong(model.drawn("Left/Strip"), PhVector3f(-1, 1, 0));
  expectAmong(model.drawn("Right/Strip"), PhVector3f(4, 1, 0));
}

TEST(PhUsdMotion, MovesBlendShapesByTheirWeights) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kTenFrames + arm(R"(
        rel skel:animationSource = </Arm/Bones/Face>
        def SkelAnimation "Face"
        {
            uniform token[] blendShapes = ["other", "up", "out"]
            float[] blendShapeWeights.timeSamples = {
                1: [1, 0, 0.5],
                11: [1, 1, 0.5],
            }
        }
)",
                                                          kFollows + R"(
        uniform token[] skel:blendShapes = ["out", "up"]
        rel skel:blendShapeTargets = [</Arm/Strip/Out>, </Arm/Strip/Up>]
        def BlendShape "Out"
        {
            uniform vector3f[] offsets = [(0, 0, 0), (2, 0, 0), (0, 0, 0)]
        }
        def BlendShape "Up"
        {
            uniform vector3f[] offsets = [(0, 0, 1)]
            uniform int[] pointIndices = [2]
        }
)")));
  auto *morphs = model.on<PhMorphTargetsComponent3d>("Arm/Strip");
  ASSERT_NE(morphs, nullptr);
  EXPECT_NEAR(morphs->getWeight("out"), 0.5, 1e-6);
  EXPECT_NEAR(morphs->getWeight("up"), 0.0, 1e-6);
  expectAmong(model.drawn("Arm/Strip"), PhVector3f(1.1f, 1, 0));
  model.play(0.5);
  EXPECT_NEAR(morphs->getWeight("up"), 0.5, 1e-5);
  EXPECT_NEAR(morphs->getWeight("out"), 0.5, 1e-6);
  model.play(1.0);
  expectAmong(model.drawn("Arm/Strip"), PhVector3f(0, 2, -1));
}

// Points where two shapes part must not have become one vertex.
TEST(PhUsdMotion, KeepsPointsApartThatMoveApart) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kMetres + R"(
def Mesh "Lips" (
    prepend apiSchemas = ["SkelBindingAPI"]
)
{
    uniform token subdivisionScheme = "none"
    point3f[] points = [
        (0, 0, 0), (1, 0, 0), (0, 1, 0), (0, 0, 0), (0, -1, 0), (1, 0, 0)
    ]
    int[] faceVertexCounts = [3, 3]
    int[] faceVertexIndices = [0, 1, 2, 3, 4, 5]
    uniform token[] skel:blendShapes = ["open"]
    rel skel:blendShapeTargets = </Lips/Open>
    def BlendShape "Open"
    {
        uniform vector3f[] offsets = [(0, 3, 0), (0, 3, 0)]
        uniform int[] pointIndices = [0, 1]
    }
}
)"));
  auto *morphs = model.on<PhMorphTargetsComponent3d>("Lips");
  ASSERT_NE(morphs, nullptr);
  const auto &mesh = *model.container().meshes()[0].mesh->mesh();
  ASSERT_EQ(mesh.vertices().size(), 6u);
  morphs->setWeights({{"open", 1.0}});
  const auto points = model.drawn("Lips");
  expectAmong(points, PhVector3f(0, 3, 0));
  expectAmong(points, PhVector3f(0, 0, 0));
}

TEST(PhUsdMotion, MovesNodesAsTheirTransformsDo) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kTenFrames + R"(
def Xform "Spin"
{
    double3 xformOp:translate.timeSamples = {
        1: (0, 0, 0),
        11: (0, 0, 10),
    }
    float xformOp:rotateY.timeSamples = {
        1: 0,
        11: 720,
    }
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateY"]
    def Cube "Box"
    {
        double3 xformOp:translate = (1, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
}
)"));
  // Twice round, and not the short way from start to end, which is nowhere.
  const auto expectAt = [&](double seconds) {
    model.play(seconds);
    const auto turned = static_cast<float>(seconds * 4.0 * std::numbers::pi);
    // Turned the other way about Y, seen in a mirror.
    expectNear(
        positionOf(*model.at("Spin/Box")),
        PhVector3f(std::cos(turned), 0,
                   std::sin(turned) - static_cast<float>(seconds) * 10.0f),
        2e-3f);
  };
  for (const double seconds : {0.0, 0.1, 0.25, 0.5, 0.8, 1.0})
    expectAt(seconds);
  // A line needs no more than its ends.
  for (const auto &track :
       model.container().animations()[0].clip->clip().tracks())
    if (track.path().ends_with(":position"))
      EXPECT_LE(track.channels().at(2).keys().size(), 3u);
}

TEST(PhUsdMotion, HasNoClipOfWhatStandsStill) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", kTenFrames + R"(
def Cube "Box"
{
    double3 xformOp:translate.timeSamples = {
        1: (1, 0, 0),
        11: (1, 0, 0),
    }
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)"));
  EXPECT_TRUE(model.container().animations().empty());
  ASSERT_NE(model.at("Box"), nullptr);
  expectNear(positionOf(*model.at("Box")), PhVector3f(1, 0, 0));
}

// A camera frames in the engine what it frames in USD, whichever way is up.
TEST(PhUsdMotion, SeesThroughACameraWhatUsdDoes) {
  for (const std::string up : {"Y", "Z"}) {
    PhUsdTestFiles files;
    const std::string path = files.usda("a.usda", stage(up, "0.01") + R"(
def Xform "Crane"
{
    double3 xformOp:translate = (100, 200, 300)
    float3 xformOp:rotateXYZ = (20, 30, 40)
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    def Camera "Shot"
    {
        float focalLength = 35
        float horizontalAperture = 36
        float verticalAperture = 24
        float horizontalApertureOffset = 3
        float verticalApertureOffset = -2
        float2 clippingRange = (10, 5000)
        double3 xformOp:translate = (1, 2, 3)
        uniform token[] xformOpOrder = ["xformOp:translate"]
        def Xform "Light"
        {
            double3 xformOp:translate = (0, 10, -50)
            uniform token[] xformOpOrder = ["xformOp:translate"]
        }
    }
}
)");
    const Model model(path);
    auto *camera = model.on<PhCameraComponent3d>("Crane/Shot");
    ASSERT_NE(camera, nullptr);
    EXPECT_NEAR(camera->nearPlane(), 0.1f, 1e-6f);
    EXPECT_NEAR(camera->farPlane(), 50.0f, 1e-3f);
    EXPECT_NEAR(camera->aspectRatio(), 1.5f, 1e-3f);

    const pxr::UsdStageRefPtr stage = pxr::UsdStage::Open(path);
    const pxr::GfFrustum frustum =
        pxr::UsdGeomCamera(stage->GetPrimAtPath(pxr::SdfPath("/Crane/Shot")))
            .GetCamera(pxr::UsdTimeCode::Default())
            .GetFrustum();
    const pxr::GfMatrix4d toPicture =
        frustum.ComputeViewMatrix() * frustum.ComputeProjectionMatrix();
    const PhMatrix4f engine = camera->viewProjectionMatrix();
    // From places in the picture back into the stage and through the engine.
    for (const pxr::GfVec3d seen :
         {pxr::GfVec3d(0, 0, 0.9), pxr::GfVec3d(0.5, 0.25, 0.95),
          pxr::GfVec3d(-0.75, 0.5, 0.5)}) {
      const pxr::GfVec3d at = toPicture.GetInverse().Transform(seen);
      const pxr::GfVec3d turned = up == "Z"
                                      ? pxr::GfVec3d(at[0], at[2], at[1])
                                      : pxr::GfVec3d(at[0], at[1], -at[2]);
      const PhVector4f clip(
          engine * PhVector4f(static_cast<float>(turned[0] * 0.01),
                              static_cast<float>(turned[1] * 0.01),
                              static_cast<float>(turned[2] * 0.01), 1.0f));
      EXPECT_NEAR(clip(0) / clip(3), seen[0], 2e-3) << up;
      EXPECT_NEAR(clip(1) / clip(3), seen[1], 2e-3) << up;
      EXPECT_GT(clip(3), 0.0f);
    }

    // What the camera carries is where it was, though the camera is turned.
    const pxr::GfVec3d carried =
        pxr::UsdGeomXformable(
            stage->GetPrimAtPath(pxr::SdfPath("/Crane/Shot/Light")))
            .ComputeLocalToWorldTransform(pxr::UsdTimeCode::Default())
            .ExtractTranslation() *
        0.01;
    expectNear(positionOf(*model.at("Crane/Shot/Light")),
               up == "Z" ? PhVector3f(static_cast<float>(carried[0]),
                                      static_cast<float>(carried[2]),
                                      static_cast<float>(carried[1]))
                         : PhVector3f(static_cast<float>(carried[0]),
                                      static_cast<float>(carried[1]),
                                      static_cast<float>(-carried[2])));
  }
}

TEST(PhUsdMotion, ShinesAsBrightAsTheFilesLights) {
  PhUsdTestFiles files;
  const Model model(files.usda("a.usda", stage("Z", "0.01") + R"(
def DistantLight "Sun"
{
    float inputs:intensity = 2
    float inputs:exposure = 1
    bool inputs:normalize = true
    color3f inputs:color = (1, 0.5, 0.25)
}
def SphereLight "Bulb" (
    prepend apiSchemas = ["ShadowAPI"]
)
{
    float inputs:radius = 10
    float inputs:intensity = 1000
    bool inputs:shadow:enable = false
}
def SphereLight "Spot" (
    prepend apiSchemas = ["ShapingAPI"]
)
{
    float inputs:radius = 10
    float inputs:intensity = 1000
    bool inputs:normalize = true
    float inputs:shaping:cone:angle = 40
    float inputs:shaping:cone:softness = 0.25
}
def RectLight "Panel"
{
    float inputs:width = 50
    float inputs:height = 200
    float inputs:intensity = 10
    color3f inputs:color = (4, 2, 1)
    double3 xformOp:scale = (2, 1, 1)
    uniform token[] xformOpOrder = ["xformOp:scale"]
}
def DiskLight "Dish" (
    prepend apiSchemas = ["ShapingAPI"]
)
{
    float inputs:radius = 50
    float inputs:intensity = 10
}
def DiskLight "Beam" (
    prepend apiSchemas = ["ShapingAPI"]
)
{
    float inputs:shaping:cone:angle = 20
}
def DomeLight "Sky"
{
}
)"));
  using Type = PhLightComponent3d::LightType;
  auto *sun = model.on<PhLightComponent3d>("Sun");
  ASSERT_NE(sun, nullptr);
  EXPECT_EQ(sun->lightType(), Type::Directional);
  EXPECT_NEAR(sun->intensity(), 4.0f, 1e-4f);
  EXPECT_NEAR(sun->color().g, 0.5f, 1e-6f);
  EXPECT_TRUE(sun->castShadows());
  // Along -Z, which in this file is down.
  expectNear(forwardOf(*model.at("Sun")), PhVector3f(0, -1, 0));

  auto *bulb = model.on<PhLightComponent3d>("Bulb");
  ASSERT_NE(bulb, nullptr);
  EXPECT_EQ(bulb->lightType(), Type::Point);
  // Its luminance over the disc it looks like, a tenth of a metre in radius.
  EXPECT_NEAR(bulb->intensity(), 1000.0f * std::numbers::pi_v<float> * 0.01f,
              1e-3f);
  EXPECT_FALSE(bulb->castShadows());

  auto *spot = model.on<PhLightComponent3d>("Spot");
  ASSERT_NE(spot, nullptr);
  EXPECT_EQ(spot->lightType(), Type::Spot);
  EXPECT_NEAR(spot->spotAngle(), 40.0f, 1e-4f);
  EXPECT_NEAR(spot->innerSpotAngle(), 30.0f, 1e-4f);
  // Over its surface in the stage's own unit: a quarter of it at one unit.
  EXPECT_NEAR(spot->intensity(), 0.025f, 1e-6f);

  auto *panel = model.on<PhLightComponent3d>("Panel");
  ASSERT_NE(panel, nullptr);
  EXPECT_EQ(panel->lightType(), Type::Rectangle);
  // The node has the scale.
  EXPECT_NEAR(panel->areaWidth(), 0.5f, 1e-6f);
  EXPECT_NEAR(panel->areaHeight(), 2.0f, 1e-6f);
  EXPECT_TRUE(panel->castShadows());
  EXPECT_NEAR(panel->intensity(), 10.0f * 4.0f * 2.0f, 1e-3f);
  EXPECT_NEAR(panel->color().r, 1.0f, 1e-6f);
  EXPECT_NEAR(panel->color().b, 0.25f, 1e-6f);

  auto *dish = model.on<PhLightComponent3d>("Dish");
  ASSERT_NE(dish, nullptr);
  EXPECT_EQ(dish->lightType(), Type::Disk);
  EXPECT_NEAR(dish->areaWidth(), 1.0f, 1e-6f);
  EXPECT_NEAR(dish->intensity(), 2.5f * std::numbers::pi_v<float>, 1e-3f);
  auto *beam = model.on<PhLightComponent3d>("Beam");
  ASSERT_NE(beam, nullptr);
  EXPECT_EQ(beam->lightType(), Type::Spot);
  EXPECT_NEAR(beam->spotAngle(), 20.0f, 1e-4f);

  // Nothing like it: named in the log, and only a place here.
  ASSERT_NE(model.at("Sky"), nullptr);
  EXPECT_EQ(model.on<PhLightComponent3d>("Sky"), nullptr);
}
