#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include "PhUsdCodec.hpp"
#include "PhUsdTestFiles.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <Eigen/Geometry>
#include <gtest/gtest.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/pointInstancer.h>

// What a stage puts about with point instancers, and the variants it offers.

using namespace pxr;

namespace {

Ph3dDecodeResult read(const std::string &path,
                      const std::map<std::string, std::string> &variants = {}) {
  Ph3dDecodeParams params;
  auto picks = std::make_shared<std::map<std::string, PhVariant>>();
  for (const auto &[set, pick] : variants)
    picks->emplace(set, PhVariant(pick));
  if (!picks->empty())
    params.emplace("variants", PhVariant(picks));
  Ph3dDecodeResult result;
  EXPECT_TRUE(PhUsdCodec().decode(path, result, params)) << path;
  return result;
}

const Ph3dDecodeNode *nodeOf(const Ph3dDecodeResult &result,
                             const std::string &name) {
  const auto it = std::ranges::find(result.nodes, name, &Ph3dDecodeNode::name);
  return it == result.nodes.end() ? nullptr : &*it;
}

const Ph3dDecodeCopies *copiesOf(const Ph3dDecodeResult &result,
                                 const std::string &name) {
  const Ph3dDecodeNode *node = nodeOf(result, name);
  return node && node->copies >= 0 ? &result.copies.at(node->copies) : nullptr;
}

void expectNear(const PhVector3f &a, const PhVector3f &b, float by = 1e-5f) {
  EXPECT_NEAR(a.x(), b.x(), by);
  EXPECT_NEAR(a.y(), b.y(), by);
  EXPECT_NEAR(a.z(), b.z(), by);
}

const std::string kMetres = R"((
    metersPerUnit = 1
    upAxis = "Y"
)
)";

// One triangle, whose first corner is off its middle every way.
const std::string kTriangle = R"(
        uniform token subdivisionScheme = "none"
        point3f[] points = [(1, 2, 3), (2, 2, 3), (1, 3, 3)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
)";

} // namespace

TEST(PhUsdScatter, PutsEachPrototypeWhereItsInstancesAre) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def PointInstancer "Field"
{
    rel prototypes = [</Field/Protos/Tree>, </Field/Protos/Stone>]
    int[] protoIndices = [0, 1, 0, 0]
    point3f[] positions = [(1, 0, 0), (2, 0, 0), (3, 0, 5), (4, 0, 0)]
    float3[] scales = [(1, 1, 1), (1, 1, 1), (2, 3, 4), (1, 1, 1)]
    int64[] ids = [10, 11, 12, 13]
    int64[] invisibleIds = [13]
    def Scope "Protos"
    {
        def Xform "Tree"
        {
            double3 xformOp:translate = (0, 1, 0)
            uniform token[] xformOpOrder = ["xformOp:translate"]
            def Mesh "Trunk"
            {)" + kTriangle + R"(
            }
            def Mesh "Crown"
            {)" + kTriangle + R"(
                double3 xformOp:translate = (0, 10, 0)
                uniform token[] xformOpOrder = ["xformOp:translate"]
            }
        }
        def Mesh "Stone"
        {)" + kTriangle + R"(
        }
    }
}
)"));
  EXPECT_EQ(nodeOf(result, "Protos"), nullptr) << "not there themselves";
  ASSERT_EQ(result.primitives.size(), 3u);
  const auto *trunk = copiesOf(result, "Trunk");
  const auto *crown = copiesOf(result, "Crown");
  const auto *stone = copiesOf(result, "Stone");
  ASSERT_TRUE(trunk && crown && stone);
  EXPECT_EQ(trunk->key, "Field/Protos/Tree/Trunk");
  ASSERT_EQ(trunk->positions.size(), 2u) << "one is not to be seen";
  expectNear(trunk->positions[0], {1.0f, 1.0f, 0.0f});
  expectNear(trunk->positions[1], {3.0f, 3.0f, -5.0f});
  expectNear(trunk->scales[1], {2.0f, 3.0f, 4.0f});
  expectNear(crown->positions[1], {3.0f, 33.0f, -5.0f});
  ASSERT_EQ(stone->positions.size(), 1u);
  expectNear(stone->positions[0], {2.0f, 0.0f, 0.0f});
  EXPECT_TRUE(stone->colors.empty());
}

// The transforms are USD's own, in the engine's frame: turned, in centimetres
// and with Z up.
TEST(PhUsdScatter, StandsAsUsdSays) {
  PhUsdTestFiles files;
  const std::string path = files.usda("a.usda", R"((
    metersPerUnit = 0.01
    upAxis = "Z"
)
def PointInstancer "Field"
{
    rel prototypes = [</Field/Stone>]
    int[] protoIndices = [0, 0, 0]
    point3f[] positions = [(100, 200, 300), (0, 50, 0), (1, 2, 3)]
    quath[] orientations = [(1, 0, 0, 0), (0.5, 0.5, 0.5, 0.5), (0.7071, 0, 0.7071, 0)]
    float3[] scales = [(1, 1, 1), (1, 2, 3), (-1, 1, 2)]
    def Mesh "Stone"
    {)" + kTriangle + R"(
        float3 xformOp:rotateXYZ = (10, 20, 30)
        double3 xformOp:translate = (5, 6, 7)
        uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ"]
    }
}
)");
  Ph3dDecodeResult result = read(path);
  EXPECT_NE(nodeOf(result, "Stone mirrored"), nullptr);
  ph3dFlatten(result);
  ASSERT_EQ(result.primitives.size(), 3u);

  const auto stage = UsdStage::Open(path);
  const UsdGeomPointInstancer field(stage->GetPrimAtPath(SdfPath("/Field")));
  VtMatrix4dArray places;
  ASSERT_TRUE(field.ComputeInstanceTransformsAtTime(
      &places, UsdTimeCode::Default(), UsdTimeCode::Default()));
  const GfVec3f corners[] = {{1, 2, 3}, {2, 2, 3}, {1, 3, 3}};
  for (size_t copy = 0; copy < 3; ++copy) {
    const Ph3dDecodeMesh &mesh = result.primitives[copy].mesh;
    // The engine's clockwise: the winding turned over by its mirrored frame,
    // and twice by a copy that is mirrored itself.
    ASSERT_EQ(mesh.vertices.size(), 3u);
    Eigen::Vector3f sum = Eigen::Vector3f::Zero();
    Eigen::Vector3f wanted = Eigen::Vector3f::Zero();
    for (const GfVec3f &corner : corners) {
      const GfVec3f at = GfVec3f(places[copy].Transform(corner)) * 0.01f;
      wanted += Eigen::Vector3f(at[0], at[2], at[1]);
      const bool there = std::ranges::any_of(
          mesh.vertices, [&](const Ph3dDecodeVertex &vertex) {
            return (vertex.position.toEigen() -
                    Eigen::Vector3f(at[0], at[2], at[1]))
                       .norm() < 1e-4f;
          });
      EXPECT_TRUE(there) << copy << ": " << at;
    }
    for (const auto &vertex : mesh.vertices)
      sum += vertex.position.toEigen();
    EXPECT_LT((sum - wanted).norm(), 1e-3f);
    // Faces the way its normals do.
    const auto corner = [&](size_t i) {
      return mesh.vertices[mesh.indices[i]].position.toEigen();
    };
    const Eigen::Vector3f faces =
        (corner(1) - corner(0)).cross(corner(2) - corner(0));
    EXPECT_GT(faces.dot(mesh.vertices[0].normal.toEigen()), 0.0f) << copy;
  }
}

TEST(PhUsdScatter, MultipliesOneInstancerByAnother) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def PointInstancer "Outer"
{
    rel prototypes = </Outer/Inner>
    int[] protoIndices = [0, 0]
    point3f[] positions = [(0, 0, 0), (100, 0, 0)]
    def PointInstancer "Inner"
    {
        rel prototypes = </Outer/Inner/Leaf>
        int[] protoIndices = [0, 0, 0]
        point3f[] positions = [(1, 0, 0), (2, 0, 0), (3, 0, 0)]
        double3 xformOp:translate = (0, 10, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
        def Mesh "Leaf"
        {)" + kTriangle + R"(
        }
    }
}
)"));
  const auto *leaf = copiesOf(result, "Leaf");
  ASSERT_NE(leaf, nullptr);
  ASSERT_EQ(leaf->positions.size(), 6u);
  expectNear(leaf->positions[0], {1.0f, 10.0f, 0.0f});
  expectNear(leaf->positions[5], {103.0f, 10.0f, 0.0f});
}

// A file can say that an instancer is one of its own prototypes.
TEST(PhUsdScatter, EndsWhereAnInstancerIsInsideItself) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Xform "World"
{
    def PointInstancer "Field"
    {
        rel prototypes = </World>
        int[] protoIndices = [0]
        point3f[] positions = [(1, 0, 0)]
    }
    def Mesh "Stone"
    {)" + kTriangle + R"(
    }
}
)"));
  EXPECT_NE(nodeOf(result, "Stone"), nullptr);
}

// A colour for each instance is that of what has none of its own.
TEST(PhUsdScatter, ColoursEachInstance) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def PointInstancer "Field"
{
    rel prototypes = </Field/Tree>
    int[] protoIndices = [0, 0]
    point3f[] positions = [(0, 0, 0), (1, 0, 0)]
    color3f[] primvars:displayColor = [(1, 0, 0), (0, 0.5, 0)] (
        interpolation = "vertex"
    )
    def Xform "Tree"
    {
        def Mesh "Plain"
        {)" + kTriangle + R"(
        }
        def Mesh "Own"
        {)" + kTriangle + R"(
            color3f[] primvars:displayColor = [(0, 0, 1)]
        }
    }
}
)"));
  const auto *plain = copiesOf(result, "Plain");
  const auto *own = copiesOf(result, "Own");
  ASSERT_TRUE(plain && own);
  ASSERT_EQ(plain->colors.size(), 2u);
  EXPECT_NEAR(plain->colors[1].g, std::pow(0.5f, 1.0f / 2.2f), 1e-5f);
  EXPECT_FLOAT_EQ(plain->colors[1].r, 0.0f);
  EXPECT_TRUE(own->colors.empty());
}

TEST(PhUsdScatter, IsMeshCopiesInAScene) {
  PhUsdTestFiles files;
  const std::string path = files.usda("a.usda", kMetres + R"(
def PointInstancer "Field"
{
    rel prototypes = </Field/Stone>
    int[] protoIndices = [0, 0, 0]
    point3f[] positions = [(0, 0, 0), (1, 0, 0), (2, 0, 7)]
    def Mesh "Stone"
    {)" + kTriangle + R"(
    }
}
)");
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadFromFile(path));
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);
  const auto *stone = root->findByPath("Field/Stone");
  ASSERT_NE(stone, nullptr);
  const auto *copies = stone->getComponent<PhMeshCopiesComponent3d>();
  ASSERT_NE(copies, nullptr);
  ASSERT_EQ(copies->places().copies.size(), 3u);
  EXPECT_FLOAT_EQ(copies->places().copies[2].rows[11], -7.0f);
}

namespace {

// A car with a colour, and with a roof in one of its two shapes, which itself
// comes with or without a rack.
const std::string kCar = kMetres + R"(
def Xform "Car" (
    variants = {
        string look = "blue"
        string shape = "open"
    }
    prepend variantSets = ["look", "shape", "only"]
)
{
    variantSet "look" = {
        "blue" {
            color3f[] primvars:displayColor = [(0, 0, 1)]
        }
        "red" {
            color3f[] primvars:displayColor = [(1, 0, 0)]
        }
    }
    variantSet "shape" = {
        "open" {
        }
        "closed" (
            prepend variantSets = "rack"
        ) {
            def Mesh "Roof"
            {)" + kTriangle +
                         R"(
            }
            variantSet "rack" = {
                "with" {
                    def Mesh "Rack"
                    {)" + kTriangle +
                         R"(
                    }
                }
                "without" {
                }
            }
        }
    }
    variantSet "only" = {
        "one" {
        }
    }
    def Mesh "Body"
    {)" + kTriangle + R"(
    }
}
)";

const Ph3dDecodeVariantSet *setOf(const Ph3dDecodeResult &result,
                                  const std::string &key) {
  const auto it =
      std::ranges::find(result.variantSets, key, &Ph3dDecodeVariantSet::key);
  return it == result.variantSets.end() ? nullptr : &*it;
}

} // namespace

TEST(PhUsdVariants, AreTheFilesUntilOthersAreTaken) {
  PhUsdTestFiles files;
  const std::string path = files.usda("car.usda", kCar);
  const auto before = read(path);
  EXPECT_EQ(nodeOf(before, "Roof"), nullptr);
  const auto *look = setOf(before, "/Car{look}");
  ASSERT_NE(look, nullptr);
  EXPECT_EQ(look->name, "look");
  EXPECT_EQ(look->owner, "Car");
  EXPECT_EQ(look->options, (std::vector<std::string>{"blue", "red"}));
  EXPECT_EQ(look->selected, "blue");
  EXPECT_EQ(setOf(before, "/Car{rack}"), nullptr);
  ASSERT_NE(setOf(before, "/Car{only}"), nullptr) << "it is not taken yet";
  EXPECT_FLOAT_EQ(before.primitives.at(0).mesh.vertices[0].color.b, 1.0f);

  // One of them is there because of another.
  const auto after = read(path, {{"/Car{look}", "red"},
                                 {"/Car{rack}", "with"},
                                 {"/Car{shape}", "closed"},
                                 {"/Bus{look}", "red"}});
  EXPECT_NE(nodeOf(after, "Roof"), nullptr);
  EXPECT_NE(nodeOf(after, "Rack"), nullptr);
  look = setOf(after, "/Car{look}");
  ASSERT_NE(look, nullptr);
  EXPECT_EQ(look->selected, "red");
  EXPECT_EQ(look->authored, "blue");
  const auto *rack = setOf(after, "/Car{rack}");
  ASSERT_NE(rack, nullptr);
  EXPECT_EQ(rack->selected, "with");
  EXPECT_EQ(rack->authored, "");
  for (const auto &primitive : after.primitives)
    EXPECT_FLOAT_EQ(primitive.mesh.vertices[0].color.r, 1.0f);
  const auto same = std::ranges::find(after.primitives, "Car/Body",
                                      &Ph3dDecodePrimitive::key);
  EXPECT_NE(same, after.primitives.end());

  // Neither the file nor what opens it next knows.
  EXPECT_EQ(setOf(read(path), "/Car{look}")->selected, "blue");
  EXPECT_EQ(
      setOf(read(path, {{"/Car{look}", "green"}}), "/Car{look}")->selected,
      "blue");
}

TEST(PhUsdVariants, OfAnInstanceAreChosenOnIt) {
  PhUsdTestFiles files;
  files.usda("car.usda", kCar);
  const std::string path = files.usda("park.usda", kMetres + R"(
def "A" (
    instanceable = true
    prepend references = @car.usda@</Car>
)
{
}
def "B" (
    instanceable = true
    prepend references = @car.usda@</Car>
)
{
}
)");
  const auto result = read(path, {{"/B{shape}", "closed"}});
  EXPECT_EQ(setOf(result, "/A{shape}")->selected, "open");
  EXPECT_EQ(setOf(result, "/B{shape}")->selected, "closed");
  EXPECT_EQ(std::ranges::count(result.nodes, "Roof", &Ph3dDecodeNode::name), 1);
  EXPECT_EQ(std::ranges::count(result.nodes, "Body", &Ph3dDecodeNode::name), 2);
}
