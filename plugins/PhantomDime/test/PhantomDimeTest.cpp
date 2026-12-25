#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "PhDimeCodec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// R12 group-code pairs, one per line, as dime reads them.
std::string dxf(std::initializer_list<std::pair<int, std::string>> pairs) {
  std::string text;
  for (const auto &[code, value] : pairs)
    text += std::to_string(code) + "\n" + value + "\n";
  return text;
}

// Layer WALL (red) holds a line, a circle and a reference to OUTER. OUTER
// references INNER in green; INNER is one BYBLOCK line on layer 0.
std::string drawing(const std::string &insUnits) {
  std::string header;
  if (!insUnits.empty())
    header = dxf({{0, "SECTION"},
                  {2, "HEADER"},
                  {9, "$INSUNITS"},
                  {70, insUnits},
                  {0, "ENDSEC"}});
  return header +
         dxf({{0, "SECTION"},
              {2, "TABLES"},
              {0, "TABLE"},
              {2, "LAYER"},
              {70, "2"},
              {0, "LAYER"},
              {2, "0"},
              {70, "0"},
              {62, "7"},
              {6, "CONTINUOUS"},
              {0, "LAYER"},
              {2, "WALL"},
              {70, "0"},
              {62, "1"},
              {6, "CONTINUOUS"},
              {0, "ENDTAB"},
              {0, "ENDSEC"}}) +
         dxf({{0, "SECTION"}, {2, "BLOCKS"}, {0, "BLOCK"},  {8, "0"},
              {2, "INNER"},   {70, "0"},     {10, "0"},     {20, "0"},
              {30, "0"},      {0, "LINE"},   {8, "0"},      {62, "0"},
              {10, "0"},      {20, "0"},     {30, "0"},     {11, "1"},
              {21, "0"},      {31, "0"},     {0, "ENDBLK"}, {8, "0"},
              {0, "BLOCK"},   {8, "0"},      {2, "OUTER"},  {70, "0"},
              {10, "0"},      {20, "0"},     {30, "0"},     {0, "INSERT"},
              {8, "0"},       {62, "3"},     {2, "INNER"},  {10, "10"},
              {20, "0"},      {30, "0"},     {0, "ENDBLK"}, {8, "0"},
              {0, "ENDSEC"}}) +
         dxf({{0, "SECTION"}, {2, "ENTITIES"}, {0, "LINE"},   {8, "WALL"},
              {10, "0"},      {20, "0"},       {30, "0"},     {11, "2"},
              {21, "0"},      {31, "0"},       {0, "CIRCLE"}, {8, "WALL"},
              {10, "0"},      {20, "5"},       {30, "0"},     {40, "1"},
              {0, "INSERT"},  {8, "WALL"},     {2, "OUTER"},  {10, "100"},
              {20, "0"},      {30, "0"},       {0, "ENDSEC"}, {0, "EOF"}});
}

class DxfFile {
public:
  explicit DxfFile(const std::string &contents) {
    // Not std::rand(): unseeded, the tests running beside this one get the
    // same.
    _path = fs::temp_directory_path() /
            ("phantom_dime_" + std::to_string(std::random_device{}()) + ".dxf");
    std::ofstream(_path, std::ios::binary) << contents;
  }
  ~DxfFile() {
    std::error_code error;
    fs::remove(_path, error);
  }
  std::string path() const { return _path.string(); }

private:
  fs::path _path;
};

const Ph3dDecodePrimitive *findLayer(const Ph3dDecodeResult &result,
                                     const std::string &name) {
  for (const auto &primitive : result.primitives)
    if (primitive.mesh.name == name)
      return &primitive;
  return nullptr;
}

Ph3dDecodeParams exactCoordinates() { return {{"recenter", PhVariant(false)}}; }

} // namespace

TEST(PhDimeCodecTest, TheSceneContainerOpensDxfOnceTheCodecIsLoaded) {
  EXPECT_NE(Ph3dCodecForExtension("DXF"), nullptr);
  EXPECT_EQ(PhAssetTypes::typeForExtension(".dxf"), "SceneContainer3dResource");
  const auto &extensions =
      PhAssetTypes::describe("SceneContainer3dResource").extensions;
  EXPECT_NE(std::ranges::find(extensions, "dxf"), extensions.end());
  EXPECT_NE(std::ranges::find(extensions, "gltf"), extensions.end());
}

TEST(PhDimeCodecTest, EachLayerIsOneLinePrimitive) {
  DxfFile file(drawing("6"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(file.path(), result, exactCoordinates()));

  const auto *wall = findLayer(result, "WALL");
  ASSERT_NE(wall, nullptr);
  EXPECT_EQ(wall->mesh.topology, Ph3dDecodeTopology::Lines);
  EXPECT_EQ(wall->mesh.indices.size() % 2, 0u);
  for (uint32_t index : wall->mesh.indices)
    ASSERT_LT(index, wall->mesh.vertices.size());
  // The line is one segment; the circle is many.
  EXPECT_GT(wall->mesh.indices.size() / 2, 8u);
}

TEST(PhDimeCodecTest, CirclesBecomeSegmentsWithinTheError) {
  DxfFile file(drawing("6"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(
      file.path(), result,
      {{"recenter", PhVariant(false)}, {"maxError", PhVariant(0.001)}}));
  const auto *wall = findLayer(result, "WALL");
  ASSERT_NE(wall, nullptr);

  // Circle at drawing (0, 5), radius 1: engine (0, 0, 5) -- the plan seen from
  // the Top view, +X right and drawing +Y up the screen.
  size_t onCircle = 0;
  for (const auto &vertex : wall->mesh.vertices) {
    const float dx = vertex.position.x();
    const float dz = vertex.position.z() - 5.0f;
    if (std::abs(std::hypot(dx, dz) - 1.0f) < 1e-3f)
      ++onCircle;
  }
  EXPECT_GT(onCircle, 30u);
}

TEST(PhDimeCodecTest, NestedBlocksExplodeWithTheirTransformsAndColours) {
  DxfFile file(drawing("6"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(file.path(), result, exactCoordinates()));

  // INNER's layer-0 line takes the layer of the reference it sits in, which is
  // OUTER's layer-0 INSERT.
  const auto *inner = findLayer(result, "0");
  ASSERT_NE(inner, nullptr);
  ASSERT_EQ(inner->mesh.indices.size(), 2u);
  const auto &a = inner->mesh.vertices[inner->mesh.indices[0]].position;
  const auto &b = inner->mesh.vertices[inner->mesh.indices[1]].position;
  EXPECT_NEAR(std::min(a.x(), b.x()), 110.0f, 1e-4f);
  EXPECT_NEAR(std::max(a.x(), b.x()), 111.0f, 1e-4f);

  // BYBLOCK: the green of the INSERT that placed it.
  const PhColor &color = inner->mesh.vertices[inner->mesh.indices[0]].color;
  EXPECT_NEAR(color.r, 0.0f, 1e-3f);
  EXPECT_NEAR(color.g, 1.0f, 1e-3f);
  EXPECT_NEAR(color.b, 0.0f, 1e-3f);

  // BYLAYER on WALL: red.
  const auto *wall = findLayer(result, "WALL");
  ASSERT_NE(wall, nullptr);
  const PhColor &wallColor = wall->mesh.vertices.front().color;
  EXPECT_NEAR(wallColor.r, 1.0f, 1e-3f);
  EXPECT_NEAR(wallColor.g, 0.0f, 1e-3f);
}

// The palette is of colours as they are seen: light in the model, and seen the
// same again on the line that is drawn.
TEST(PhDimeCodecTest, AColourOfThePaletteIsShownAsItIs) {
  DxfFile file(dxf({{0, "SECTION"},
                    {2, "ENTITIES"},
                    {0, "LINE"},
                    {8, "0"},
                    {62, "30"}, // orange: 1, 0.5, 0
                    {10, "0"},
                    {20, "0"},
                    {30, "0"},
                    {11, "2"},
                    {21, "0"},
                    {31, "0"},
                    {0, "ENDSEC"},
                    {0, "EOF"}}));
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(file.path(), result));
  ASSERT_EQ(result.primitives.size(), 1u);
  const PhColor &light = result.primitives[0].mesh.vertices.front().color;
  EXPECT_NEAR(light.r, 1.0f, 1e-4f);
  EXPECT_NEAR(light.g, std::pow(0.5f, 2.2f), 1e-4f);
  EXPECT_NEAR(light.b, 0.0f, 1e-4f);

  PhSceneContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(file.path()));
  ASSERT_EQ(container.primitives().size(), 1u);
  const auto mesh = container.findMesh(container.primitives()[0].meshId);
  ASSERT_NE(mesh, nullptr);
  const PhColor &shown = reinterpret_cast<const PhMesh3d::Vertex *>(
                             mesh->mesh()->vertexData().data())
                             ->color;
  EXPECT_NEAR(shown.r, 1.0f, 1e-4f);
  EXPECT_NEAR(shown.g, 0.5f, 1e-4f);
  EXPECT_NEAR(shown.b, 0.0f, 1e-4f);
}

TEST(PhDimeCodecTest, TheDrawingPlaneLiesOnTheGround) {
  DxfFile file(drawing("6"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(file.path(), result, exactCoordinates()));
  for (const auto &primitive : result.primitives)
    for (const auto &vertex : primitive.mesh.vertices)
      EXPECT_NEAR(vertex.position.y(), 0.0f, 1e-5f);
}

TEST(PhDimeCodecTest, UndeclaredUnitsAreMillimetres) {
  DxfFile metres(drawing("6"));
  DxfFile undeclared(drawing(""));
  Ph3dDecodeResult inMetres;
  Ph3dDecodeResult inMillimetres;
  ASSERT_TRUE(
      PhDimeCodec().decode(metres.path(), inMetres, exactCoordinates()));
  ASSERT_TRUE(PhDimeCodec().decode(undeclared.path(), inMillimetres,
                                   exactCoordinates()));
  const auto *m = findLayer(inMetres, "0");
  const auto *mm = findLayer(inMillimetres, "0");
  ASSERT_NE(m, nullptr);
  ASSERT_NE(mm, nullptr);
  EXPECT_NEAR(mm->mesh.vertices.front().position.x(),
              m->mesh.vertices.front().position.x() * 0.001f, 1e-6f);
}

TEST(PhDimeCodecTest, RecenteringPutsTheBoundsCentreAtTheOrigin) {
  DxfFile file(drawing("6"));
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(file.path(), result));
  float loX = 1e9f, hiX = -1e9f, loZ = 1e9f, hiZ = -1e9f;
  for (const auto &primitive : result.primitives)
    for (const auto &vertex : primitive.mesh.vertices) {
      loX = std::min(loX, vertex.position.x());
      hiX = std::max(hiX, vertex.position.x());
      loZ = std::min(loZ, vertex.position.z());
      hiZ = std::max(hiZ, vertex.position.z());
    }
  EXPECT_NEAR((loX + hiX) * 0.5f, 0.0f, 1e-4f);
  EXPECT_NEAR((loZ + hiZ) * 0.5f, 0.0f, 1e-4f);
}

TEST(PhDimeCodecTest, TheContainerDrawsLayersAsUnlitLines) {
  DxfFile file(drawing("6"));
  PhSceneContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(file.path()));
  ASSERT_FALSE(container.primitives().empty());
  for (const auto &primitive : container.primitives()) {
    const auto mesh = container.findMesh(primitive.meshId);
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->topology(), PhMesh3d::Topology::Lines);
    EXPECT_NE(std::dynamic_pointer_cast<PhUnlitMaterial3dResource>(
                  container.findMaterial(primitive.materialId)),
              nullptr);
  }
}

TEST(PhDimeCodecTest, AFileThatIsNotDxfFailsCleanly) {
  DxfFile file("this is not a drawing");
  Ph3dDecodeResult result;
  EXPECT_FALSE(PhDimeCodec().decode(file.path(), result));
  EXPECT_TRUE(result.primitives.empty());
}

// Manual probe against a real drawing:
//   PH_DXF=/path/to/file.dxf ./PhantomDimeTest --gtest_also_run_disabled_tests
TEST(PhDimeCodecTest, DISABLED_ReadsTheDrawingInPhDxf) {
  const char *path = std::getenv("PH_DXF");
  if (!path)
    GTEST_SKIP() << "set PH_DXF";
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhDimeCodec().decode(path, result));
  size_t segments = 0;
  for (const auto &primitive : result.primitives) {
    segments += primitive.mesh.indices.size() / 2;
    std::printf("layer %-12s vertices %6zu segments %6zu\n",
                primitive.mesh.name.c_str(), primitive.mesh.vertices.size(),
                primitive.mesh.indices.size() / 2);
  }
  EXPECT_GT(segments, 0u);
}
