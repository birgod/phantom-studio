#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include "PhUsdAssetImporter.hpp"
#include "PhUsdCodec.hpp"
#include "PhUsdTestFiles.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include <gtest/gtest.h>
#include <pxr/usd/sdf/zipFile.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>

// A stage of several files coming into a project.

namespace fs = std::filesystem;

namespace {

class PhUsdImport : public ::testing::Test {
protected:
  void SetUp() override {
    fs::create_directories(_assets);
    PhFilePath::setProjectRoot(_files.root() / "project");
    _resources.initialize();
    _server.setResourceServer(&_resources);
    _server.initialize();
    _server.registerImporter(std::make_shared<PhUsdAssetImporter>());
    _files.png("lib/wood.png", {200, 100, 50});
    _files.usda("lib/leg.usda", R"((
    defaultPrim = "Leg"
)
def Mesh "Leg"
{
    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
}
)");
    // What it is composed of is beside it, not below it.
    _source = _files.usda("work/table.usda", R"(
def Xform "Table"
{
    def "Leg" (
        prepend references = @../lib/leg.usda@
        prepend apiSchemas = ["MaterialBindingAPI"]
    )
    {
        rel material:binding = </Table/Wood>
    }
    def Material "Wood"
    {
        token outputs:surface.connect = </Table/Wood/S.outputs:surface>
        def Shader "S"
        {
            uniform token info:id = "UsdPreviewSurface"
            color3f inputs:diffuseColor.connect = </Table/Wood/T.outputs:rgb>
            token outputs:surface
        }
        def Shader "T"
        {
            uniform token info:id = "UsdUVTexture"
            asset inputs:file = @../lib/wood.png@
            float3 outputs:rgb
        }
    }
}
)");
  }
  void TearDown() override { _resources.finalize(); }

  void expectWhole(const fs::path &asset) {
    const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        _server.openAsset(asset.string()));
    ASSERT_NE(model, nullptr);
    EXPECT_NE(model->findMesh("meshes/Table/Leg"), nullptr);
    EXPECT_EQ(model->textureCount(), 1u);
  }

  PhUsdTestFiles _files;
  const fs::path _assets = _files.root() / "project" / "assets";
  std::string _source;
  PhResourceServer _resources;
  PhAssetServer _server;
};

} // namespace

TEST_F(PhUsdImport, BringsInWhatTheStageNames) {
  const auto result = _server.importAsset(_source, _assets.string());
  ASSERT_TRUE(result.succeeded);
  EXPECT_EQ(fs::path(result.path).filename(), "table.asset");
  EXPECT_TRUE(fs::exists(_assets / "table.usdz"));
  // The originals away, it still opens.
  fs::remove_all(_files.root() / "lib");
  fs::remove_all(_files.root() / "work");
  expectWhole(_assets / "table.asset");
}

TEST_F(PhUsdImport, KeepsItsIdWhenItComesInAgain) {
  ASSERT_TRUE(_server.importAsset(_source, _assets.string()).succeeded);
  const std::string id = PhAsset::load((_assets / "table.asset").string()).id;
  EXPECT_FALSE(_server.importWouldReplace(_source, _assets.string()).empty());
  ASSERT_TRUE(_server.importAsset(_source, _assets.string()).succeeded);
  EXPECT_EQ(PhAsset::load((_assets / "table.asset").string()).id, id);
  // And run again on what is in the project by now.
  EXPECT_TRUE(_server.reimport((_assets / "table.asset").string()));
  EXPECT_EQ(PhAsset::load((_assets / "table.asset").string()).id, id);
  expectWhole(_assets / "table.asset");

  const auto beside = _server.importBeside(_source, _assets.string());
  ASSERT_TRUE(beside.succeeded);
  EXPECT_TRUE(fs::exists(_assets / "table 1.usdz"));
}

TEST_F(PhUsdImport, LeavesAReferenceWhereItIs) {
  const auto result =
      _server.importAsset(_source, _assets.string(), PhAssetMode::Reference);
  ASSERT_TRUE(result.succeeded);
  EXPECT_FALSE(fs::exists(_assets / "table.usdz"));
  expectWhole(_assets / "table.asset");
}

// Put into the project by hand, with what it names around it.
TEST_F(PhUsdImport, LeavesAFileOfTheProjectAsItIs) {
  fs::copy(_files.root() / "lib", _assets / "lib");
  fs::create_directories(_assets / "work");
  fs::copy(_source, _assets / "work" / "table.usda");
  const auto result = _server.importAsset(
      (_assets / "work" / "table.usda").string(), (_assets / "work").string());
  ASSERT_TRUE(result.succeeded);
  EXPECT_FALSE(fs::exists(_assets / "work" / "table.usdz"));
  expectWhole(_assets / "work" / "table.asset");
}

TEST_F(PhUsdImport, ComesInWithoutWhatIsMissing) {
  fs::remove(_files.root() / "lib" / "wood.png");
  const auto result = _server.importAsset(_source, _assets.string());
  ASSERT_TRUE(result.succeeded);
  const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      _server.openAsset((_assets / "table.asset").string()));
  ASSERT_NE(model, nullptr);
  EXPECT_NE(model->findMesh("meshes/Table/Leg"), nullptr);
}

// A name that stands for several files is no file itself, and not missing.
TEST_F(PhUsdImport, BringsInEveryTileOfATexture) {
  _files.png("work/skin.1001.png", {1, 2, 3});
  _files.png("work/skin.1002.png", {4, 5, 6});
  std::ifstream original(_source);
  std::string text(std::istreambuf_iterator<char>(original), {});
  original.close(); // Windows does not remove what is open
  const std::string wood = "../lib/wood.png";
  text.replace(text.find(wood), wood.size(), "./skin.<UDIM>.png");
  const std::string source =
      _files.usda("work/tiled.usda", text.substr(text.find('\n') + 1));
  ASSERT_TRUE(_server.importAsset(source, _assets.string()).succeeded);
  fs::remove_all(_files.root() / "work");
  expectWhole(_assets / "tiled.asset");
  const auto package = pxr::SdfZipFile::Open((_assets / "tiled.usdz").string());
  int tiles = 0;
  for (const std::string &name : package)
    tiles += name.ends_with(".png");
  EXPECT_EQ(tiles, 2);
}

// A file for each frame of what moves by itself, named one by one or by a
// pattern.
TEST_F(PhUsdImport, BringsInEveryClip) {
  for (const int frame : {1, 2, 3}) {
    const std::string number = std::to_string(frame);
    _files.usda("work/bar.00" + number + ".usda",
                "over \"Bar\"\n{\n    point3f[] points.timeSamples = { " +
                    number + ": [(0, 0, 0), (1, 0, 0), (0, " + number +
                    ", 0)] }\n}\n");
  }
  for (const std::string name : {"named", "pattern"}) {
    const std::string source = _files.usda("work/" + name + ".usda",
                                           R"((
    endTimeCode = 3
    startTimeCode = 1
)
def Mesh "Bar" (
    clips = {
        dictionary default = {
            string primPath = "/Bar"
)" +
                                               std::string(name == "named" ? R"(
            asset[] assetPaths = [@./bar.001.usda@, @./bar.002.usda@, @./bar.003.usda@]
            double2[] active = [(1, 0), (2, 1), (3, 2)]
            double2[] times = [(1, 1), (3, 3)]
)"
                                                                           : R"(
            string templateAssetPath = "./bar.###.usda"
            double templateStartTime = 1
            double templateEndTime = 3
            double templateStride = 1
)") + R"(
        }
    }
)
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    point3f[] points
}
)");
    ASSERT_TRUE(_server.importAsset(source, _assets.string()).succeeded);
  }
  fs::remove_all(_files.root() / "work");
  for (const std::string name : {"named", "pattern"}) {
    const PhUsdCodec codec;
    const std::string file = (_assets / (name + ".usdz")).string();
    Ph3dDecodeResult result;
    ASSERT_TRUE(codec.decode(file, result));
    ASSERT_EQ(result.primitives.size(), 1u) << name;
    EXPECT_EQ(result.primitives[0].moves.size(), 3u) << name;
    Ph3dDecodeMoment last;
    std::string error;
    ASSERT_TRUE(codec.decodeMoment(file, {}, "Bar", 2, last, error)) << error;
    float highest = 0.0f;
    for (const PhVector3f &point : last.positions)
      highest = std::max(highest, point.y());
    // In centimetres, as the file does not say.
    EXPECT_NEAR(highest, 0.03f, 1e-6f) << name;
  }
}

// The file that was there is another's to read for as long as they like.
TEST_F(PhUsdImport, LeavesWhatItReplacesToWhoReadsIt) {
  const auto text = [](int points) {
    std::string all;
    for (int i = 0; i < points; ++i)
      all += (i ? ", (" : "(") + std::to_string(i) + ".5, 0, 0)";
    return "def Mesh \"Bar\"\n{\n    point3f[] points = [" + all +
           "]\n    int[] faceVertexCounts = [3]\n"
           "    int[] faceVertexIndices = [0, 1, 2]\n}\n";
  };
  const auto write = [&](int points) {
    const std::string usda = _files.usda("work/text.usda", text(points));
    const fs::path crate = _files.root() / "work" / "bar.usdc";
    EXPECT_TRUE(pxr::UsdStage::Open(usda)->Export(crate.string()));
    return crate.string();
  };
  ASSERT_TRUE(_server.importAsset(write(50000), _assets.string()).succeeded);
  const auto before =
      pxr::UsdStage::Open((_assets / "bar.usdz").generic_string());
  ASSERT_TRUE(before);
  ASSERT_TRUE(_server.importAsset(write(3), _assets.string()).succeeded);
#ifndef _WIN32
  pxr::VtVec3fArray points;
  before->GetAttributeAtPath(pxr::SdfPath("/Bar.points")).Get(&points);
  ASSERT_EQ(points.size(), 50000u);
  EXPECT_EQ(points[49999][0], 49999.5f);
#endif
  for (const auto &entry : fs::directory_iterator(_assets))
    EXPECT_FALSE(entry.path().string().ends_with(".replaced"));
  EXPECT_LT(fs::file_size(_assets / "bar.usdz"), 10000u);
}

// A package has every version, not the one the file is in, and which is taken
// is the asset's to say.
TEST_F(PhUsdImport, KeepsTheVariantsToChooseFrom) {
  const std::string source = _files.usda("work/seat.usda", R"(
def Xform "Seat" (
    variants = {
        string kind = "stool"
    }
    prepend variantSets = "kind"
)
{
    variantSet "kind" = {
        "stool" {
        }
        "chair" {
            def "Back" (
                prepend references = @../lib/leg.usda@
            )
            {
            }
        }
    }
    def "Leg" (
        prepend references = @../lib/leg.usda@
    )
    {
    }
}
)");
  ASSERT_TRUE(_server.importAsset(source, _assets.string()).succeeded);
  fs::remove_all(_files.root() / "lib");
  const std::string asset = (_assets / "seat.asset").string();
  {
    const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        _server.openAsset(asset));
    ASSERT_NE(model, nullptr);
    EXPECT_EQ(model->findMesh("meshes/Seat/Back"), nullptr);
    ASSERT_EQ(model->variantSets().size(), 1u);
    model->setVariants({{"/Seat{kind}", PhVariant(std::string("chair"))}});
    EXPECT_NE(model->findMesh("meshes/Seat/Back"), nullptr);
    EXPECT_TRUE(_server.isAssetModified(asset));
    _server.saveAssets();
  }
  PhResourceServer resources;
  resources.initialize();
  PhAssetServer again;
  again.setResourceServer(&resources);
  again.initialize();
  again.scanDirectory(_assets.string());
  const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      again.openAsset(asset));
  ASSERT_NE(model, nullptr);
  EXPECT_NE(model->findMesh("meshes/Seat/Back"), nullptr);
  EXPECT_NE(resources.findById(model->id() + "#mesh:meshes/Seat/Back"),
            nullptr);
  EXPECT_FALSE(again.isAssetModified(asset));
  resources.finalize();
}

// A scene has the places by reference, as it has the meshes.
TEST_F(PhUsdImport, SavesWhereCopiesStandByReference) {
  const std::string source = _files.usda("work/field.usda", R"(
def PointInstancer "Field"
{
    rel prototypes = </Field/Leg>
    int[] protoIndices = [0, 0]
    point3f[] positions = [(0, 0, 0), (1, 0, 0)]
    def "Leg" (
        prepend references = @../lib/leg.usda@
    )
    {
    }
}
)");
  ASSERT_TRUE(_server.importAsset(source, _assets.string()).succeeded);
  const auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
      _server.openAsset((_assets / "field.asset").string()));
  ASSERT_NE(model, nullptr);
  const std::string places = model->id() + "#places:places/Field/Leg";
  EXPECT_NE(_resources.findById(places), nullptr);
  const auto root = PhScene3dArchive::instantiateContainer(*model);
  ASSERT_NE(root, nullptr);
  const std::string saved = PhScene3dArchive::saveNode(*root).toJson();
  EXPECT_NE(saved.find(places), std::string::npos) << saved;
}
