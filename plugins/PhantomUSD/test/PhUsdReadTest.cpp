#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include "PhUsdCodec.hpp"
#include "PhUsdTestFiles.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usdUtils/usdzPackage.h>

// What a USD file says of a model, and what of it arrives.

namespace {

Ph3dDecodeResult read(const std::string &path) {
  Ph3dDecodeResult result;
  EXPECT_TRUE(PhUsdCodec().decode(path, result)) << path;
  return result;
}

const Ph3dDecodeNode *nodeOf(const Ph3dDecodeResult &result,
                             const std::string &name) {
  const auto it = std::ranges::find(result.nodes, name, &Ph3dDecodeNode::name);
  return it == result.nodes.end() ? nullptr : &*it;
}

template <typename Part>
std::vector<std::string> keysOf(const std::vector<Part> &parts) {
  std::vector<std::string> keys;
  for (const Part &part : parts)
    keys.push_back(part.key);
  return keys;
}

// The triangles' area and where they face, added up: twice the area, along the
// normal the engine's clockwise winding gives.
PhVector3f facing(const Ph3dDecodeMesh &mesh) {
  Eigen::Vector3f sum = Eigen::Vector3f::Zero();
  for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
    const Eigen::Vector3f a = mesh.vertices[mesh.indices[i]].position.toEigen();
    const Eigen::Vector3f b =
        mesh.vertices[mesh.indices[i + 1]].position.toEigen();
    const Eigen::Vector3f c =
        mesh.vertices[mesh.indices[i + 2]].position.toEigen();
    sum += (b - a).cross(c - a);
  }
  return PhVector3f(sum);
}

void expectNear(const PhVector3f &a, const PhVector3f &b) {
  EXPECT_NEAR(a.x(), b.x(), 1e-5f);
  EXPECT_NEAR(a.y(), b.y(), 1e-5f);
  EXPECT_NEAR(a.z(), b.z(), 1e-5f);
}

// A unit square facing +Z, that is not subdivided.
const std::string kSquare = R"(
        uniform token subdivisionScheme = "none"
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
        texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (
            interpolation = "vertex"
        )
)";
const std::string kMetres = R"((
    metersPerUnit = 1
    upAxis = "Y"
)
)";

// A square bound to a material whose UsdPreviewSurface has these inputs, beside
// these other shaders.
std::string withMaterial(const std::string &inputs,
                         const std::string &shaders = {}) {
  return kMetres + R"(
def Xform "World"
{
    def Mesh "Square" (
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {)" + kSquare +
         R"(
        rel material:binding = </World/Looks/Paint>
    }
    def Scope "Looks"
    {
        def Material "Paint"
        {
            token outputs:surface.connect = </World/Looks/Paint/Surface.outputs:surface>
            def Shader "Surface"
            {
                uniform token info:id = "UsdPreviewSurface"
                token outputs:surface
)" + inputs +
         R"(
            }
            def Shader "St"
            {
                uniform token info:id = "UsdPrimvarReader_float2"
                string inputs:varname = "st"
                float2 outputs:result
            }
)" + shaders +
         R"(
        }
    }
}
)";
}

std::string textureNode(const std::string &name, const std::string &file,
                        const std::string &more = {}) {
  return R"(
            def Shader ")" +
         name + R"("
            {
                uniform token info:id = "UsdUVTexture"
                asset inputs:file = @)" +
         file + R"(@
                float2 inputs:st.connect = </World/Looks/Paint/St.outputs:result>
                float outputs:r
                float outputs:g
                float outputs:b
                float outputs:a
                float3 outputs:rgb
)" + more +
         R"(
            }
)";
}

std::string from(const std::string &type, const std::string &input,
                 const std::string &node, const std::string &output) {
  return "                " + type + " inputs:" + input +
         ".connect = </World/Looks/Paint/" + node + ".outputs:" + output +
         ">\n";
}

const std::string kRaw = R"(
                token inputs:sourceColorSpace = "raw"
)";

} // namespace

TEST(PhUsdRead, BringsUpAxisAndUnitIntoTheEnginesFrame) {
  PhUsdTestFiles files;
  // Z up, centimetres. The square stands a metre ahead (Y) and two up, turned
  // a quarter about the up axis.
  const auto result = read(files.usda("a.usda", R"((
    metersPerUnit = 0.01
    upAxis = "Z"
)
def Xform "Place"
{
    double3 xformOp:translate = (0, 100, 200)
    float xformOp:rotateZ = 90
    float3 xformOp:scale = (1, 2, 3)
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateZ", "xformOp:scale"]
    def Mesh "Square"
    {
        uniform token subdivisionScheme = "none"
        point3f[] points = [(0, 0, 0), (100, 0, 0), (100, 100, 0), (0, 100, 0)]
        int[] faceVertexCounts = [4]
        int[] faceVertexIndices = [0, 1, 2, 3]
    }
}
)"));
  ASSERT_EQ(result.nodes.size(), 2u);
  const auto &place = result.nodes[0];
  EXPECT_EQ(place.name, "Place");
  // Up is Y, and what was along +Y is along -Z before the mirror, +Z after.
  expectNear(place.position, PhVector3f(0.0f, 2.0f, 1.0f));
  expectNear(place.scale, PhVector3f(1.0f, 3.0f, 2.0f));

  ASSERT_EQ(result.primitives.size(), 1u);
  auto flat = result;
  ph3dFlatten(flat);
  ASSERT_EQ(flat.primitives.size(), 1u);
  const auto &mesh = flat.primitives[0].mesh;
  // It lay facing up, and still does, wound for the engine.
  const PhVector3f up = facing(mesh);
  expectNear(up, PhVector3f(0.0f, 4.0f, 0.0f));
  for (const auto &vertex : mesh.vertices)
    expectNear(vertex.normal, PhVector3f(0.0f, 1.0f, 0.0f));
  // (100, 100, 0) scaled to (100, 200), turned to (-200, 100), moved to
  // (-200, 200, 200) cm in USD.
  EXPECT_TRUE(std::ranges::any_of(mesh.vertices, [](const auto &v) {
    return (v.position.toEigen() - Eigen::Vector3f(-2.0f, 2.0f, 2.0f)).norm() <
           1e-4f;
  }));
}

TEST(PhUsdRead, CountsVFromTheTop) {
  PhUsdTestFiles files;
  const auto result = read(files.usda(
      "a.usda", withMaterial(from("color3f", "diffuseColor", "Tex", "rgb"),
                             textureNode("Tex", "a.png"))));
  EXPECT_TRUE(result.textures.empty()); // for there is no picture
  files.png("a.png", {10, 20, 30});
  const auto textured = read((files.root() / "a.usda").generic_string());
  ASSERT_EQ(textured.primitives.size(), 1u);
  bool found = false;
  for (const auto &vertex : textured.primitives[0].mesh.vertices)
    if (vertex.position.x() == 1.0f && vertex.position.y() == 0.0f) {
      found = true;
      EXPECT_FLOAT_EQ(vertex.texCoord.x(), 1.0f);
      EXPECT_FLOAT_EQ(vertex.texCoord.y(), 1.0f);
    }
  EXPECT_TRUE(found);
}

TEST(PhUsdRead, KeepsCoordinatesNoPictureIsLaidOutBy) {
  const auto expectLaidOut = [](const Ph3dDecodeResult &result, float u,
                                float v) {
    ASSERT_EQ(result.primitives.size(), 1u);
    ASSERT_EQ(result.primitives[0].mesh.vertices.size(), 4u);
    for (const auto &vertex : result.primitives[0].mesh.vertices) {
      EXPECT_FLOAT_EQ(vertex.texCoord.x(), u * vertex.position.x());
      EXPECT_FLOAT_EQ(vertex.texCoord.y(), 1.0f - v * vertex.position.y());
    }
  };
  PhUsdTestFiles files;
  expectLaidOut(read(files.usda(
                    "plain.usda",
                    withMaterial("color3f inputs:diffuseColor = (1, 0.5, 0)"))),
                1.0f, 1.0f);

  // Without a material, and from a set of another name: neither the pair of
  // numbers nor the one value for all of it is what lays it out.
  std::string square = kSquare;
  square.replace(square.find("primvars:st"), 11, "primvars:UVMap");
  square.replace(square.find("(1, 0), (1, 1), (0, 1)]"), 23,
                 "(2, 0), (2, 3), (0, 3)]");
  expectLaidOut(read(files.usda("bare.usda", kMetres + R"(
def Mesh "Square"
{)" + square + R"(
    float2[] primvars:Mask = [(7, 7), (7, 7), (7, 7), (7, 7)] (
        interpolation = "vertex"
    )
    texCoord2f[] primvars:Origin = [(9, 9)] (
        interpolation = "constant"
    )
}
)")),
                2.0f, 3.0f);
}

TEST(PhUsdRead, DrawsInstancesWithOneSetOfPrimitives) {
  PhUsdTestFiles files;
  files.usda("chair.usda", R"((
    defaultPrim = "Chair"
)
def Xform "Chair"
{
    def Mesh "Seat" (
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {)" + kSquare + R"(
        rel material:binding = </Chair/Paint>
    }
    def Material "Paint"
    {
        token outputs:surface.connect = </Chair/Paint/Surface.outputs:surface>
        def Shader "Surface"
        {
            uniform token info:id = "UsdPreviewSurface"
            color3f inputs:diffuseColor = (1, 0.5, 0)
            token outputs:surface
        }
    }
}
)");
  const auto result = read(files.usda("room.usda", kMetres + R"(
def Xform "Room"
{
    def "A" (
        instanceable = true
        prepend references = @chair.usda@
    )
    {
    }
    def "B" (
        instanceable = true
        prepend references = @chair.usda@
    )
    {
        double3 xformOp:translate = (3, 0, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
}
)"));
  ASSERT_EQ(result.primitives.size(), 1u);
  EXPECT_EQ(result.primitives[0].key, "Room/A/Seat");
  EXPECT_EQ(keysOf(result.materials), std::vector<std::string>{"Room/A/Paint"});
  EXPECT_FLOAT_EQ(result.materials[0].baseColor.g, 0.5f);
  EXPECT_EQ(std::ranges::count_if(result.nodes,
                                  [](const auto &node) {
                                    return node.primitives ==
                                           std::vector<int>{0};
                                  }),
            2);
  ASSERT_NE(nodeOf(result, "B"), nullptr);
  expectNear(nodeOf(result, "B")->position, PhVector3f(3.0f, 0.0f, 0.0f));
}

// One prototype, coloured from outside: by a primvar on the instance itself.
TEST(PhUsdRead, KeepsTheColourAnInstanceIsGiven) {
  PhUsdTestFiles files;
  files.usda("part.usda", R"((
    defaultPrim = "Part"
)
def Xform "Part"
{
    def Mesh "Square"
    {)" + kSquare + R"(
    }
}
)");
  std::string scene = kMetres;
  for (const auto &[name, color] :
       {std::pair{"A", "(1, 0, 0)"}, std::pair{"B", "(0, 0, 1)"}})
    scene += std::string("def \"") + name + R"(" (
    instanceable = true
    prepend references = @part.usda@
)
{
    color3f[] primvars:displayColor = [)" +
             color + R"(] (
        interpolation = "constant"
    )
}
)";
  const auto result = read(files.usda("scene.usda", scene));
  ASSERT_EQ(result.primitives.size(), 2u);
  EXPECT_FLOAT_EQ(result.primitives[0].mesh.vertices[0].color.r, 1.0f);
  EXPECT_FLOAT_EQ(result.primitives[1].mesh.vertices[0].color.r, 0.0f);
  EXPECT_FLOAT_EQ(result.primitives[1].mesh.vertices[0].color.b, 1.0f);
}

TEST(PhUsdRead, SplitsAMeshByTheMaterialsOfItsFaces) {
  PhUsdTestFiles files;
  const auto material = [](const std::string &name) {
    return "    def Material \"" + name + R"("
    {
        token outputs:surface.connect = </World/)" +
           name + R"(/S.outputs:surface>
        def Shader "S"
        {
            uniform token info:id = "UsdPreviewSurface"
            token outputs:surface
        }
    }
)";
  };
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Xform "World"
{
    def Mesh "Strip" (
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {
        uniform bool doubleSided = 1
        uniform token subdivisionScheme = "none"
        point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (2, 0, 0), (2, 1, 0), (3, 0, 0), (3, 1, 0)]
        int[] faceVertexCounts = [4, 4, 4]
        int[] faceVertexIndices = [0, 1, 2, 3, 1, 4, 5, 2, 4, 6, 7, 5]
        rel material:binding = </World/Red>
        def GeomSubset "Middle" (
            prepend apiSchemas = ["MaterialBindingAPI"]
        )
        {
            uniform token elementType = "face"
            uniform token familyName = "materialBind"
            int[] indices = [1]
            rel material:binding = </World/Blue>
        }
    }
)" + material("Red") + material("Blue") + "}\n"));
  EXPECT_EQ(keysOf(result.primitives),
            (std::vector<std::string>{"World/Strip/Middle", "World/Strip"}));
  ASSERT_EQ(result.primitives.size(), 2u);
  EXPECT_EQ(result.primitives[0].mesh.indices.size(), 6u);
  EXPECT_EQ(result.primitives[1].mesh.indices.size(), 12u);
  EXPECT_EQ(result.materials[result.primitives[0].material].name, "Blue");
  EXPECT_EQ(result.materials[result.primitives[1].material].name, "Red");
  EXPECT_TRUE(result.materials[0].doubleSided);
  EXPECT_EQ(nodeOf(result, "Strip")->primitives, (std::vector<int>{0, 1}));
  // Materials are no part of the hierarchy.
  EXPECT_EQ(result.nodes.size(), 2u);
}

TEST(PhUsdRead, LeavesOutWhatIsNotToBeSeen) {
  PhUsdTestFiles files;
  const std::string body = "{" + kSquare;
  const auto result = read(files.usda(
      "a.usda", kMetres + "def Mesh \"Shown\"\n" + body +
                    "}\ndef Mesh \"Hidden\"\n" + body +
                    "token visibility = \"invisible\"\n}\ndef Mesh "
                    "\"Guide\"\n" +
                    body +
                    "uniform token purpose = \"guide\"\n}\ndef Mesh "
                    "\"Proxy\"\n" +
                    body +
                    "uniform token purpose = \"proxy\"\n}\ndef Mesh "
                    "\"Render\"\n" +
                    body +
                    "uniform token purpose = \"render\"\n}\nclass Mesh "
                    "\"Class\"\n" +
                    body + "}\n"));
  EXPECT_EQ(keysOf(result.primitives),
            (std::vector<std::string>{"Shown", "Render"}));
}

TEST(PhUsdRead, TurnsLeftHandedFacesOver) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Mesh "Square"
{
    uniform token orientation = "leftHanded"
    uniform token subdivisionScheme = "none"
    point3f[] points = [(0, 0, 0), (0, 1, 0), (1, 1, 0), (1, 0, 0)]
    int[] faceVertexCounts = [4]
    int[] faceVertexIndices = [0, 1, 2, 3]
}
)"));
  ASSERT_EQ(result.primitives.size(), 1u);
  // USD's +Z is the engine's -Z.
  expectNear(facing(result.primitives[0].mesh), PhVector3f(0.0f, 0.0f, -2.0f));
  expectNear(result.primitives[0].mesh.vertices[0].normal,
             PhVector3f(0.0f, 0.0f, -1.0f));
}

TEST(PhUsdRead, CutsAConcaveFaceInsideItsOutline) {
  PhUsdTestFiles files;
  // An L of area 3, whose fan from the first corner would leave it.
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Mesh "L"
{
    uniform token subdivisionScheme = "none"
    point3f[] points = [(2, 0, 0), (2, 1, 0), (1, 1, 0), (1, 2, 0), (0, 2, 0), (0, 0, 0)]
    int[] faceVertexCounts = [6]
    int[] faceVertexIndices = [0, 1, 2, 3, 4, 5]
}
)"));
  ASSERT_EQ(result.primitives.size(), 1u);
  const auto &mesh = result.primitives[0].mesh;
  ASSERT_EQ(mesh.indices.size(), 12u);
  float area = 0.0f;
  for (size_t i = 0; i < mesh.indices.size(); i += 3) {
    Ph3dDecodeMesh one;
    one.vertices = mesh.vertices;
    one.indices.assign(mesh.indices.begin() + i, mesh.indices.begin() + i + 3);
    const float twice = facing(one).z();
    EXPECT_LT(twice, 0.0f);
    area -= twice / 2.0f;
  }
  EXPECT_NEAR(area, 3.0f, 1e-5f);
}

TEST(PhUsdRead, SmoothsWhatIsSubdividedAndFacetsWhatIsNot) {
  PhUsdTestFiles files;
  const auto cube =
      [&](const std::string &scheme) {
        return read(files.usda(scheme + ".usda", kMetres + R"(
def Mesh "Cube"
{
    uniform token subdivisionScheme = ")" + scheme + R"("
    point3f[] points = [(-1, -1, 1), (1, -1, 1), (-1, 1, 1), (1, 1, 1), (-1, 1, -1), (1, 1, -1), (-1, -1, -1), (1, -1, -1)]
    int[] faceVertexCounts = [4, 4, 4, 4, 4, 4]
    int[] faceVertexIndices = [0, 1, 3, 2, 2, 3, 5, 4, 4, 5, 7, 6, 6, 7, 1, 0, 1, 7, 5, 3, 6, 0, 2, 4]
}
)"));
      };
  const auto smooth = cube("catmullClark");
  ASSERT_EQ(smooth.primitives.size(), 1u);
  EXPECT_EQ(smooth.primitives[0].mesh.vertices.size(), 8u);
  for (const auto &vertex : smooth.primitives[0].mesh.vertices)
    expectNear(vertex.normal,
               PhVector3f(vertex.position * (1.0f / std::sqrt(3.0f))));
  const auto faceted = cube("none");
  ASSERT_EQ(faceted.primitives.size(), 1u);
  EXPECT_EQ(faceted.primitives[0].mesh.vertices.size(), 24u);
}

TEST(PhUsdRead, DrawsTheShapesItKnowsByTheirMeasures) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Cube "Cube"
{
    double size = 3
    color3f[] primvars:displayColor = [(0, 1, 0)]
}
def Cylinder "Cylinder"
{
    uniform token axis = "X"
    double height = 6
    double radius = 0.5
}
def Cone "Cone"
{
    uniform token axis = "Z"
    double height = 4
    double radius = 1
}
)"));
  ASSERT_EQ(result.primitives.size(), 3u);
  const auto extent = [&](int i) {
    Eigen::AlignedBox3f box;
    for (const auto &vertex : result.primitives[i].mesh.vertices)
      box.extend(vertex.position.toEigen());
    return PhVector3f(Eigen::Vector3f(box.sizes()));
  };
  expectNear(extent(0), PhVector3f(3.0f, 3.0f, 3.0f));
  EXPECT_FLOAT_EQ(result.primitives[0].mesh.vertices[0].color.g, 1.0f);
  EXPECT_FLOAT_EQ(result.primitives[0].mesh.vertices[0].color.r, 0.0f);
  EXPECT_NEAR(extent(1).x(), 6.0f, 1e-5f);
  // The cone's point is at +Z, the engine's -Z.
  float narrow = 0.0f, wide = 0.0f;
  for (const auto &vertex : result.primitives[2].mesh.vertices) {
    const float across = std::hypot(vertex.position.x(), vertex.position.y());
    (vertex.position.z() < 0.0f ? narrow : wide) =
        std::max(vertex.position.z() < 0.0f ? narrow : wide, across);
  }
  EXPECT_LT(narrow, 1e-5f);
  EXPECT_NEAR(wide, 1.0f, 1e-5f);
  // Each faces out: its normals away from its middle, its winding with them.
  for (const auto &primitive : result.primitives)
    for (size_t i = 0; i < primitive.mesh.indices.size(); i += 3) {
      const auto &mesh = primitive.mesh;
      const auto at = [&](size_t k) {
        return mesh.vertices[mesh.indices[i + k]];
      };
      const Eigen::Vector3f normal =
          (at(1).position.toEigen() - at(0).position.toEigen())
              .cross(at(2).position.toEigen() - at(0).position.toEigen());
      if (normal.norm() < 1e-6f)
        continue;
      EXPECT_GT(normal.dot(at(0).normal.toEigen() + at(1).normal.toEigen() +
                           at(2).normal.toEigen()),
                0.0f)
          << primitive.key;
    }
}

TEST(PhUsdRead, ReadsAPreviewSurface) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", withMaterial(R"(
                color3f inputs:diffuseColor = (0.1, 0.2, 0.3)
                color3f inputs:emissiveColor = (2, 1, 0)
                float inputs:metallic = 0.25
                float inputs:roughness = 0.75
                float inputs:opacity = 0.5
                float inputs:ior = 1.3
                float inputs:clearcoat = 0.4
                float inputs:clearcoatRoughness = 0.2
)")));
  ASSERT_EQ(result.materials.size(), 1u);
  const auto &material = result.materials[0];
  EXPECT_EQ(material.name, "Paint");
  EXPECT_EQ(material.key, "World/Looks/Paint");
  EXPECT_FLOAT_EQ(material.baseColor.b, 0.3f);
  EXPECT_FLOAT_EQ(material.baseColor.a, 0.5f);
  EXPECT_TRUE(material.transparent);
  EXPECT_FLOAT_EQ(material.emissionColor.r, 2.0f);
  EXPECT_FLOAT_EQ(material.emissionLuminance, 1.0f);
  EXPECT_FLOAT_EQ(material.baseMetalness, 0.25f);
  EXPECT_FLOAT_EQ(material.specularRoughness, 0.75f);
  EXPECT_FLOAT_EQ(material.specularIor, 1.3f);
  EXPECT_FLOAT_EQ(material.coatWeight, 0.4f);
  EXPECT_FLOAT_EQ(material.coatRoughness, 0.2f);
  EXPECT_FALSE(material.doubleSided);

  const auto cutout = read(files.usda("b.usda", withMaterial(R"(
                float inputs:opacity = 0.5
                float inputs:opacityThreshold = 0.3
)")));
  EXPECT_FALSE(cutout.materials[0].transparent);
  EXPECT_FLOAT_EQ(cutout.materials[0].alphaCutoff, 0.3f);
}

// The one normal of a UsdPreviewSurface is its coat's too, whose own there is
// none of here where it is left out.
TEST(PhUsdRead, ACoatIsAsUnevenAsWhatIsBelowIt) {
  PhUsdTestFiles files;
  files.png("normal.png", {128, 128, 255});
  const auto of = [&](const std::string &coat) {
    return read(files.usda("a.usda",
                           withMaterial(coat + from("normal3f", "normal",
                                                    "Normal", "rgb"),
                                        textureNode("Normal", "normal.png"))))
        .materials.at(0);
  };
  const auto coated = of("float inputs:clearcoat = 1\n");
  EXPECT_GE(coated.normalMap, 0);
  EXPECT_EQ(coated.coatNormalMap, coated.normalMap);
  const auto bare = of("");
  EXPECT_GE(bare.normalMap, 0);
  EXPECT_EQ(bare.coatNormalMap, -1);
}

// Red is read for how much of a coat there is, green for how rough it is.
TEST(PhUsdRead, ACoatHasTexturesOfItsOwn) {
  PhUsdTestFiles files;
  files.png("coat.png", {11, 22, 33});
  files.png("rough.png", {40});
  const auto of = [&](const std::string &inputs) {
    return read(files.usda(
        "a.usda", withMaterial(inputs, textureNode("Coat", "coat.png", kRaw) +
                                           textureNode("Rough", "rough.png"))));
  };
  const auto packed = of(from("float", "clearcoat", "Coat", "r") +
                         from("float", "clearcoatRoughness", "Coat", "g"));
  const auto &both = packed.materials.at(0);
  ASSERT_EQ(packed.textures.size(), 1u);
  EXPECT_EQ(packed.textures[0].key, "coat.png");
  EXPECT_EQ(both.coatWeightMap, 0);
  EXPECT_EQ(both.coatRoughnessMap, 0);
  EXPECT_FLOAT_EQ(both.coatWeight, 1.0f);
  EXPECT_FLOAT_EQ(both.coatRoughness, 1.0f);

  const auto grey = of("float inputs:clearcoat = 0.5\n" +
                       from("float", "clearcoatRoughness", "Rough", "r"));
  const auto &rough = grey.materials.at(0);
  EXPECT_FLOAT_EQ(rough.coatWeight, 0.5f);
  EXPECT_EQ(rough.coatWeightMap, -1);
  ASSERT_GE(rough.coatRoughnessMap, 0);
  ASSERT_EQ(grey.textures[rough.coatRoughnessMap].channels, 3);
  EXPECT_EQ(grey.textures[rough.coatRoughnessMap].data.data()[1], 40);

  // Without a coat its textures are nobody's.
  const auto bare = of(from("float", "clearcoatRoughness", "Rough", "r"));
  EXPECT_EQ(bare.materials.at(0).coatRoughnessMap, -1);
  EXPECT_TRUE(bare.textures.empty());
}

TEST(PhUsdRead, TakesATextureAsItIsWhereTheEngineReadsItSo) {
  PhUsdTestFiles files;
  files.png("tex/color.png", {200, 100, 50});
  files.png("tex/orm.png", {11, 22, 33});
  files.png("tex/normal.png", {128, 128, 255});
  const auto result = read(files.usda(
      "a.usda",
      withMaterial(from("color3f", "diffuseColor", "Color", "rgb") +
                       from("float", "roughness", "Orm", "g") +
                       from("float", "metallic", "Orm", "b") +
                       from("float", "occlusion", "Orm", "r") +
                       from("normal3f", "normal", "Normal", "rgb"),
                   textureNode("Color", "tex/color.png", R"(
                token inputs:wrapS = "clamp"
                token inputs:wrapT = "mirror"
                float4 inputs:scale = (0.5, 1, 1, 1)
)") + textureNode("Orm", "./tex/orm.png", kRaw) +
                       textureNode("Normal", "tex/normal.png", kRaw + R"(
                float4 inputs:scale = (2, 2, 2, 1)
                float4 inputs:bias = (-1, -1, -1, 0)
)"))));
  EXPECT_EQ(keysOf(result.textures),
            (std::vector<std::string>{"color.png", "orm.png", "normal.png"}));
  const auto &material = result.materials.at(0);
  EXPECT_EQ(material.baseColorMap, 0);
  EXPECT_EQ(material.metalnessRoughnessMap, 1);
  EXPECT_EQ(material.geometryOcclusionMap, 1);
  EXPECT_EQ(material.normalMap, 2);
  EXPECT_FLOAT_EQ(material.baseColor.r, 0.5f);
  EXPECT_FLOAT_EQ(material.baseColor.g, 1.0f);
  EXPECT_FLOAT_EQ(material.baseMetalness, 1.0f);
  EXPECT_FLOAT_EQ(material.specularRoughness, 1.0f);
  const auto &color = result.textures[0];
  EXPECT_EQ(color.name, "color");
  EXPECT_EQ(color.data.data()[0], 200);
  EXPECT_EQ(color.wrapU, PhTextureWrap::ClampToEdge);
  EXPECT_EQ(color.wrapV, PhTextureWrap::MirroredRepeat);
}

TEST(PhUsdRead, PacksTexturesIntoTheOnesTheEngineReads) {
  PhUsdTestFiles files;
  files.png("color.png", {200, 100, 50});
  files.png("rough.png", {40});
  files.png("metal.png", {90});
  files.png("alpha.png", {128});
  const auto result = read(files.usda(
      "a.usda", withMaterial(from("color3f", "diffuseColor", "Color", "rgb") +
                                 from("float", "opacity", "Alpha", "r") +
                                 from("float", "roughness", "Rough", "r") +
                                 from("float", "metallic", "Metal", "r") +
                                 from("normal3f", "normal", "Normal", "rgb"),
                             textureNode("Color", "color.png") +
                                 textureNode("Alpha", "alpha.png") +
                                 textureNode("Rough", "rough.png") +
                                 textureNode("Metal", "metal.png", R"(
                float4 inputs:scale = (0.5, 1, 1, 1)
)") + textureNode("Normal", "color.png", kRaw + R"(
                float4 inputs:scale = (2, -2, 2, 1)
                float4 inputs:bias = (-1, 1, -1, 0)
)"))));
  const auto &material = result.materials.at(0);
  const auto pixel = [&](int map) {
    const auto &texture = result.textures.at(map);
    return std::vector<int>(texture.data.data(),
                            texture.data.data() + texture.channels);
  };
  EXPECT_EQ(pixel(material.baseColorMap),
            (std::vector<int>{200, 100, 50, 128}));
  EXPECT_TRUE(material.transparent);
  EXPECT_FLOAT_EQ(material.baseColor.a, 1.0f);
  // Roughness in green, metalness in blue.
  EXPECT_EQ(pixel(material.metalnessRoughnessMap),
            (std::vector<int>{255, 40, 45}));
  // A green that ran the other way.
  EXPECT_EQ(pixel(material.normalMap), (std::vector<int>{200, 155, 50}));
  EXPECT_EQ(result.textures[material.metalnessRoughnessMap].key,
            "World/Looks/Paint.metalnessRoughness");
}

TEST(PhUsdRead, DecodesAColourWhereANumberIsWanted) {
  PhUsdTestFiles files;
  files.png("rough.png", {186, 186, 186});
  const auto roughness = [&](const std::string &space) {
    const auto result = read(files.usda(
        "a.usda",
        withMaterial(from("float", "roughness", "Rough", "g"),
                     textureNode("Rough", "rough.png",
                                 "token inputs:sourceColorSpace = \"" + space +
                                     "\"\n"))));
    const int map = result.materials.at(0).metalnessRoughnessMap;
    return map < 0 ? -1 : int(result.textures.at(map).data.data()[1]);
  };
  EXPECT_EQ(roughness("raw"), 186);
  EXPECT_NEAR(roughness("sRGB"), 128, 2);
  EXPECT_NEAR(roughness("auto"), 128, 2); // three channels: a colour
}

TEST(PhUsdRead, MovesCoordinatesAsTheMaterialSays) {
  PhUsdTestFiles files;
  files.png("a.png", {1, 2, 3});
  std::string text = withMaterial(from("color3f", "diffuseColor", "Tex", "rgb"),
                                  textureNode("Tex", "a.png") + R"(
            def Shader "Move"
            {
                uniform token info:id = "UsdTransform2d"
                float2 inputs:in.connect = </World/Looks/Paint/St.outputs:result>
                float2 inputs:scale = (2, 3)
                float inputs:rotation = 90
                float2 inputs:translation = (0.25, 0.5)
                float2 outputs:result
            }
)");
  const std::string direct = "inputs:st.connect = </World/Looks/Paint/St.";
  text.replace(text.find(direct), direct.size(),
               "inputs:st.connect = </World/Looks/Paint/Move.");
  const auto result = read(files.usda("a.usda", text));
  ASSERT_EQ(result.primitives.size(), 1u);
  bool found = false;
  for (const auto &vertex : result.primitives[0].mesh.vertices)
    if (vertex.position.x() == 1.0f && vertex.position.y() == 1.0f) {
      found = true;
      // (1, 1) to (2, 3), a quarter turned to (-3, 2), and moved.
      EXPECT_NEAR(vertex.texCoord.x(), -2.75f, 1e-5f);
      EXPECT_NEAR(vertex.texCoord.y(), 1.0f - 2.5f, 1e-5f);
    }
  EXPECT_TRUE(found);
}

// One way is the mesh's first coordinates, another its second; a third there is
// no place for.
TEST(PhUsdRead, TexturesLaidOutTwoWaysLieByTwoSets) {
  PhUsdTestFiles files;
  files.png("a.png", {1, 2, 3});
  const auto by = [](std::string node, const std::string &coordinates) {
    const std::string direct = "inputs:st.connect = </World/Looks/Paint/St.";
    return node.replace(node.find(direct), direct.size(),
                        "inputs:st.connect = </World/Looks/Paint/" +
                            coordinates + ".");
  };
  std::string text = withMaterial(
      from("color3f", "diffuseColor", "Tex", "rgb") +
          from("float", "occlusion", "Dark", "r") +
          from("color3f", "emissiveColor", "Glow", "rgb") +
          from("float", "roughness", "Rough", "g"),
      textureNode("Tex", "a.png") + by(textureNode("Dark", "a.png"), "St1") +
          by(textureNode("Glow", "a.png"), "St1") +
          by(textureNode("Rough", "a.png"), "Move") + R"(
            def Shader "St1"
            {
                uniform token info:id = "UsdPrimvarReader_float2"
                string inputs:varname = "st1"
                float2 outputs:result
            }
            def Shader "Move"
            {
                uniform token info:id = "UsdTransform2d"
                float2 inputs:in.connect = </World/Looks/Paint/St.outputs:result>
                float2 inputs:scale = (2, 3)
                float2 outputs:result
            }
)");
  const auto lying = [&](const std::string &stage, size_t vertices) {
    const auto result = read(files.usda("a.usda", stage));
    ASSERT_EQ(result.primitives.size(), 1u);
    const Ph3dDecodeMesh &mesh = result.primitives[0].mesh;
    EXPECT_EQ(mesh.vertices.size(), vertices);
    ASSERT_EQ(mesh.secondTexCoords.size(), mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
      const Ph3dDecodeVertex &v = mesh.vertices[i];
      EXPECT_FLOAT_EQ(v.texCoord.x(), v.position.x());
      EXPECT_FLOAT_EQ(v.texCoord.y(), 1.0f - v.position.y());
      EXPECT_FLOAT_EQ(mesh.secondTexCoords[i].x(), 5.0f + v.position.y());
      EXPECT_FLOAT_EQ(mesh.secondTexCoords[i].y(), 1.0f - 7.0f);
    }
    const auto &material = result.materials.at(0);
    EXPECT_EQ(material.placement, PhUvPlacement());
    // Which of two ways is the second, the order of the maps says.
    PhUvPlacement second;
    second.uvSet = 1;
    ASSERT_FALSE(material.mapPlacements.empty());
    for (const PhMapPlacement &one : material.mapPlacements)
      EXPECT_EQ(one.placement, second);
    EXPECT_TRUE(std::ranges::any_of(material.mapPlacements, [](const auto &m) {
      return m.map == PhPbrMap::GeometryOcclusion;
    }));
    EXPECT_TRUE(std::ranges::any_of(material.mapPlacements, [](const auto &m) {
      return m.map == PhPbrMap::EmissionColor;
    }));
    EXPECT_EQ(material.mapPlacements.size(), 2u);
  };
  const std::string st = "texCoord2f[] primvars:st = ";
  std::string mesh = text;
  mesh.insert(mesh.find(st),
              R"(texCoord2f[] primvars:st1 = [(5, 7), (5, 7), (6, 7), (6, 7)] (
            interpolation = "vertex"
        )
        )");
  // The roughness is moved, which is one way too many here.
  mesh.replace(mesh.find("inputs:roughness"), 16, "inputs:unheard_of");
  lying(mesh, 4);

  // Two triangles that lie apart by the second only are parted where they meet.
  std::string parted = mesh;
  parted.replace(parted.find("[4]"), 3, "[3, 3]");
  parted.replace(parted.find("[0, 1, 2, 3]"), 12, "[0, 1, 2, 0, 2, 3]");
  const auto apart = [&](const std::string &values) {
    std::string stage = parted;
    const size_t from = stage.find("[(5, 7)");
    stage.replace(from, stage.find("\"vertex\"", from) + 8 - from,
                  values + " (\n interpolation = \"faceVarying\"");
    return stage;
  };
  lying(apart("[(5, 7), (5, 7), (6, 7), (5, 7), (6, 7), (6, 7)]"), 4);
  const auto result = read(files.usda(
      "b.usda", apart("[(5, 7), (5, 7), (6, 7), (0, 7), (1, 7), (1, 7)]")));
  EXPECT_EQ(result.primitives.at(0).mesh.vertices.size(), 6u);

  // Moved is a way of its own, of one set too; and a shape has no sets, but
  // what it lies by can be moved.
  for (const bool shape : {false, true}) {
    std::string stage = withMaterial(
        from("color3f", "diffuseColor", "Tex", "rgb") +
            from("float", "roughness", "Rough", "g"),
        text.substr(text.find("            def Shader \"Tex\""),
                    text.rfind("        }\n    }\n}") -
                        text.find("            def Shader \"Tex\"")));
    if (shape)
      stage.replace(stage.find("def Mesh"), 8, "def Cube");
    const auto moved = read(files.usda("c.usda", stage));
    const Ph3dDecodeMesh &on = moved.primitives.at(0).mesh;
    ASSERT_EQ(on.secondTexCoords.size(), on.vertices.size());
    for (size_t i = 0; i < on.vertices.size(); ++i) {
      EXPECT_NEAR(on.secondTexCoords[i].x(), 2.0f * on.vertices[i].texCoord.x(),
                  1e-5f);
      EXPECT_NEAR(1.0f - on.secondTexCoords[i].y(),
                  3.0f * (1.0f - on.vertices[i].texCoord.y()), 1e-5f);
    }
    ASSERT_EQ(moved.materials.at(0).mapPlacements.size(), 1u);
    EXPECT_EQ(moved.materials[0].mapPlacements[0].map,
              PhPbrMap::MetalnessRoughness);
  }

  // With all of them, the last asked for lies as the first does.
  const auto many = read(files.usda("d.usda", text));
  EXPECT_EQ(many.materials.at(0).mapPlacements.size(), 1u);

  // Laid out one way, there is no second.
  const auto one = read(files.usda(
      "e.usda", withMaterial(from("color3f", "diffuseColor", "Tex", "rgb"),
                             textureNode("Tex", "a.png"))));
  EXPECT_TRUE(one.primitives.at(0).mesh.secondTexCoords.empty());
  EXPECT_TRUE(one.materials.at(0).mapPlacements.empty());
}

TEST(PhUsdRead, ReadsAPackageWithItsTextures) {
  PhUsdTestFiles files;
  files.png("tex/color.png", {200, 100, 50});
  const std::string plain = files.usda(
      "a.usda", withMaterial(from("color3f", "diffuseColor", "Color", "rgb"),
                             textureNode("Color", "tex/color.png")));
  const std::string package = (files.root() / "a.usdz").generic_string();
  ASSERT_TRUE(
      pxr::UsdUtilsCreateNewUsdzPackage(pxr::SdfAssetPath(plain), package));
  std::filesystem::remove(files.root() / "a.usda");
  std::filesystem::remove_all(files.root() / "tex");
  const auto result = read(package);
  ASSERT_EQ(result.textures.size(), 1u);
  EXPECT_EQ(result.textures[0].key, "color.png");
  EXPECT_EQ(result.textures[0].data.data()[0], 200);
}

// The engine's own container, through the codec registry.
TEST(PhUsdRead, PublishesPartsByTheirPrims) {
  PhUsdTestFiles files;
  const std::string path =
      files.usda("a.usda", withMaterial("float inputs:roughness = 0.1\n"));
  const auto model = PhSceneContainer3dResource::createFor(path);
  ASSERT_TRUE(model->loadSource(path));
  EXPECT_NE(model->findMesh("meshes/World/Square"), nullptr);
  EXPECT_NE(model->findMaterial("materials/World/Looks/Paint"), nullptr);
  EXPECT_EQ(model->nodeCount(), 3u); // the root, World and Square
}

TEST(PhUsdRead, SaysNoToWhatIsNotAStage) {
  PhUsdTestFiles files;
  Ph3dDecodeResult result;
  EXPECT_FALSE(PhUsdCodec().decode(
      (files.root() / "missing.usda").generic_string(), result));
  EXPECT_FALSE(
      PhUsdCodec().decode(files.usda("broken.usda", "def Mesh {"), result));
}
