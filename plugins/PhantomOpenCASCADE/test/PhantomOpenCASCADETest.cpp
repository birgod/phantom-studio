#include <asset/PhAssetTypeDesc.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhActivity.hpp>
#include <os/PhFilePath.hpp>
#include "PhStepCache.hpp"
#include "PhStepCodec.hpp"
#include "PhStepReader.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepLib.hxx>
#include <DESTEP_Parameters.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_GraphNode.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>
#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// A closed box from the origin to (x, y, z), in millimetres.
TopoDS_Shape box(double x, double y, double z) {
  const gp_Pnt p[8] = {{0, 0, 0}, {x, 0, 0}, {x, y, 0}, {0, y, 0},
                       {0, 0, z}, {x, 0, z}, {x, y, z}, {0, y, z}};
  const int sides[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4},
                           {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
  BRepBuilderAPI_Sewing sewing;
  for (const auto &side : sides)
    sewing.Add(BRepBuilderAPI_MakeFace(
                   BRepBuilderAPI_MakePolygon(p[side[0]], p[side[1]],
                                              p[side[2]], p[side[3]], true)
                       .Wire())
                   .Face());
  sewing.Perform();
  TopoDS_Solid solid =
      BRepBuilderAPI_MakeSolid(TopoDS::Shell(sewing.SewedShape())).Solid();
  BRepLib::OrientClosedSolid(solid);
  return solid;
}

// The side of a cylinder and nothing else: a face that encloses nothing.
TopoDS_Shape tube(double radius, double height) {
  const occ::handle<Geom_CylindricalSurface> surface =
      new Geom_CylindricalSurface(gp_Ax3(), radius);
  return BRepBuilderAPI_MakeFace(surface, 0.0, 2.0 * M_PI, 0.0, height, 1e-6)
      .Face();
}

gp_Trsf moved(double x, double y, double z) {
  gp_Trsf transform;
  transform.SetTranslation(gp_Vec(x, y, z));
  return transform;
}

// A STEP file in the making.
class StepFile {
public:
  StepFile()
      : _document(new TDocStd_Document("XmlXCAF")),
        shapes(XCAFDoc_DocumentTool::ShapeTool(_document->Main())),
        colors(XCAFDoc_DocumentTool::ColorTool(_document->Main())) {}

  TDF_Label part(const TopoDS_Shape &shape, const char *name) {
    const TDF_Label label = shapes->AddShape(shape, false);
    TDataStd_Name::Set(label, TCollection_ExtendedString(name, true));
    return label;
  }
  TDF_Label assembly(const char *name) {
    const TDF_Label label = shapes->NewShape();
    TDataStd_Name::Set(label, TCollection_ExtendedString(name, true));
    return label;
  }
  TDF_Label place(const TDF_Label &assembly, const TDF_Label &part,
                  const gp_Trsf &where) {
    return shapes->AddComponent(assembly, part, TopLoc_Location(where));
  }
  void paint(const TDF_Label &label, float r, float g, float b,
             float a = 1.0f) {
    colors->SetColor(label, Quantity_ColorRGBA(r, g, b, a), XCAFDoc_ColorSurf);
  }

  std::string
  text(UnitsMethods_LengthUnit unit = UnitsMethods_LengthUnit_Millimeter) {
    Message::DefaultMessenger()->ChangePrinters().Clear();
    shapes->UpdateAssemblies();
    DESTEP_Parameters parameters;
    parameters.WriteUnit = unit;
    STEPCAFControl_Writer writer;
    writer.SetSHUOMode(true);
    std::ostringstream out;
    if (!writer.Transfer(_document, parameters) ||
        writer.WriteStream(out) != IFSelect_RetDone)
      ADD_FAILURE() << "the test's own STEP file cannot be written";
    return out.str();
  }

private:
  occ::handle<TDocStd_Document> _document;

public:
  occ::handle<XCAFDoc_ShapeTool> shapes;
  occ::handle<XCAFDoc_ColorTool> colors;
};

std::string oneBox() {
  StepFile file;
  file.part(box(10, 20, 30), "Box");
  return file.text();
}

void replaceAll(std::string &text, const std::string &from,
                const std::string &to) {
  for (size_t at = 0; (at = text.find(from, at)) != std::string::npos;
       at += to.size())
    text.replace(at, from.size(), to);
}

struct Bounds {
  Eigen::Vector3f low = Eigen::Vector3f::Constant(1e9f);
  Eigen::Vector3f high = Eigen::Vector3f::Constant(-1e9f);
};

Bounds boundsOf(const Ph3dDecodeMesh &mesh) {
  Bounds bounds;
  for (const auto &vertex : mesh.vertices) {
    bounds.low = bounds.low.cwiseMin(vertex.position.toEigen());
    bounds.high = bounds.high.cwiseMax(vertex.position.toEigen());
  }
  return bounds;
}

void expectNear(const Eigen::Vector3f &value, float x, float y, float z) {
  EXPECT_LT((value - Eigen::Vector3f(x, y, z)).norm(), 1e-5f)
      << value.transpose() << " is not " << x << " " << y << " " << z;
}

void expectColor(const PhColor &color, float r, float g, float b) {
  EXPECT_NEAR(color.r, r, 0.005f);
  EXPECT_NEAR(color.g, g, 0.005f);
  EXPECT_NEAR(color.b, b, 0.005f);
}

const Ph3dDecodeNode *nodeNamed(const Ph3dDecodeResult &result,
                                const std::string &name) {
  const auto found =
      std::ranges::find(result.nodes, name, &Ph3dDecodeNode::name);
  return found == result.nodes.end() ? nullptr : &*found;
}

// A project of its own for every test, whose .phantom/step/ is the cache.
class PhStepTest : public ::testing::Test {
protected:
  void SetUp() override {
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    _root = fs::temp_directory_path() /
            (std::string("phantom_step_") + test->name());
    fs::remove_all(_root);
    fs::create_directories(_root);
    PhFilePath::setProjectRoot(_root);
  }
  void TearDown() override {
    std::error_code error;
    fs::remove_all(_root, error);
  }

  std::string write(const std::string &name, const std::string &text) const {
    std::ofstream(_root / name, std::ios::binary) << text;
    return (_root / name).string();
  }
  std::vector<fs::path> entries() const {
    std::vector<fs::path> paths;
    std::error_code error;
    for (const auto &entry :
         fs::directory_iterator(_root / ".phantom/step", error))
      paths.push_back(entry.path());
    return paths;
  }
  // Reads a file of these contents, which has to work.
  Ph3dDecodeResult read(const std::string &text,
                        const Ph3dDecodeParams &params = {}) const {
    Ph3dDecodeResult result;
    EXPECT_TRUE(
        PhStepCodec().decode(write("model.step", text), result, params));
    return result;
  }

  fs::path _root;
};

} // namespace

TEST_F(PhStepTest, ClaimsStepForTheSceneContainer) {
  for (const char *extension : {"step", "STP"})
    EXPECT_NE(Ph3dCodecForExtension(extension), nullptr) << extension;
  EXPECT_EQ(PhAssetTypes::typeForExtension("step"), "SceneContainer3dResource");
}

// Right, forward and up in a CAD's front view are x, y and z; in the engine
// they are x, z and y. Millimetres become metres.
TEST_F(PhStepTest, StandsTheFileUpInMetres) {
  const Ph3dDecodeResult result = read(oneBox());
  ASSERT_EQ(result.primitives.size(), 1u);
  const Bounds bounds = boundsOf(result.primitives[0].mesh);
  expectNear(bounds.low, 0.0f, 0.0f, 0.0f);
  expectNear(bounds.high, 0.01f, 0.03f, 0.02f);
  EXPECT_EQ(result.primitives[0].mesh.indices.size(), 12u * 3);
}

TEST_F(PhStepTest, TakesYForUpWhenTold) {
  const Ph3dDecodeResult result =
      read(oneBox(), {{"upAxis", PhVariant(std::string("y"))}});
  ASSERT_EQ(result.primitives.size(), 1u);
  const Bounds bounds = boundsOf(result.primitives[0].mesh);
  expectNear(bounds.low, 0.0f, 0.0f, -0.03f);
  expectNear(bounds.high, 0.01f, 0.02f, 0.0f);
}

TEST_F(PhStepTest, ReadsAFileInAnotherUnitAtTheSameSize) {
  StepFile file;
  file.part(box(10, 20, 30), "Box");
  const std::string text = file.text(UnitsMethods_LengthUnit_Meter);
  ASSERT_EQ(text.find("SI_UNIT(.MILLI.,.METRE.)"), std::string::npos);
  const Ph3dDecodeResult result = read(text);
  ASSERT_EQ(result.primitives.size(), 1u);
  expectNear(boundsOf(result.primitives[0].mesh).high, 0.01f, 0.03f, 0.02f);
}

TEST_F(PhStepTest, FacesOutward) {
  const Ph3dDecodeResult result = read(oneBox());
  ASSERT_EQ(result.primitives.size(), 1u);
  const Ph3dDecodeMesh &mesh = result.primitives[0].mesh;
  const Eigen::Vector3f centre(0.005f, 0.015f, 0.01f);
  for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
    const auto corner = [&](size_t k) {
      return mesh.vertices[mesh.indices[i + k]];
    };
    const Eigen::Vector3f a = corner(0).position.toEigen();
    const Eigen::Vector3f b = corner(1).position.toEigen();
    const Eigen::Vector3f c = corner(2).position.toEigen();
    const Eigen::Vector3f normal = corner(0).normal.toEigen();
    EXPECT_NEAR(normal.norm(), 1.0f, 1e-4f);
    EXPECT_GT(((a + b + c) / 3.0f - centre).dot(normal), 0.0f) << i;
    EXPECT_GT((b - a).cross(c - a).dot(normal), 0.0f) << "wound inward " << i;
  }
}

TEST_F(PhStepTest, SharesTheMeshOfAPartUsedTwice) {
  StepFile file;
  const TDF_Label bolt = file.part(box(10, 20, 30), "Bolt");
  const TDF_Label plate = file.assembly("Plate");
  file.place(plate, bolt, moved(100, 0, 0));
  gp_Trsf turned; // a quarter turn about the file's up
  turned.SetRotation(gp_Ax1(gp_Pnt(), gp_Dir(0, 0, 1)), M_PI / 2);
  file.place(plate, bolt, moved(0, 200, 300) * turned);

  Ph3dDecodeResult result = read(file.text());
  ASSERT_EQ(result.nodes.size(), 3u);
  EXPECT_EQ(result.nodes[0].name, "Plate");
  EXPECT_EQ(result.primitives.size(), 1u);
  for (int i : {1, 2}) {
    EXPECT_EQ(result.nodes[i].name, "Bolt");
    EXPECT_EQ(result.nodes[i].parent, 0);
    EXPECT_EQ(result.nodes[i].primitives, std::vector<int>{0});
  }
  expectNear(result.nodes[1].position.toEigen(), 0.1f, 0.0f, 0.0f);
  expectNear(result.nodes[2].position.toEigen(), 0.0f, 0.3f, 0.2f);

  // The turn takes x to y and y to -x: from (0, 200, 300), 20 to the left, 10
  // forward and 30 up.
  ph3dFlatten(result);
  ASSERT_EQ(result.primitives.size(), 2u);
  const Bounds bounds = boundsOf(result.primitives[1].mesh);
  expectNear(bounds.low, -0.02f, 0.3f, 0.2f);
  expectNear(bounds.high, 0.0f, 0.33f, 0.21f);
}

TEST_F(PhStepTest, GivesEachFaceItsColour) {
  StepFile file;
  const TopoDS_Shape shape = box(10, 20, 30);
  const TDF_Label part = file.part(shape, "Box");
  file.paint(part, 0.0f, 0.0f, 1.0f);
  const TDF_Label face = file.shapes->AddSubShape(
      part, TopExp_Explorer(shape, TopAbs_FACE).Current());
  ASSERT_FALSE(face.IsNull());
  file.paint(face, 1.0f, 0.25f, 0.0f);

  const Ph3dDecodeResult result = read(file.text());
  ASSERT_EQ(result.primitives.size(), 2u);
  std::map<size_t, PhColor> byTriangles;
  for (const auto &primitive : result.primitives)
    byTriangles[primitive.mesh.indices.size() / 3] =
        result.materials.at(primitive.material).baseColor;
  ASSERT_TRUE(byTriangles.contains(2) && byTriangles.contains(10));
  expectColor(byTriangles[2], 1.0f, 0.25f, 0.0f);
  expectColor(byTriangles[10], 0.0f, 0.0f, 1.0f);
}

TEST_F(PhStepTest, PaintsOneOccurrenceOfAPart) {
  StepFile file;
  const TDF_Label bolt = file.part(box(10, 20, 30), "Bolt");
  file.paint(bolt, 0.0f, 0.0f, 1.0f);
  const TDF_Label hinge = file.assembly("Hinge");
  const TDF_Label boltInHinge = file.place(hinge, bolt, moved(0, 0, 50));
  const TDF_Label door = file.assembly("Door");
  file.place(door, hinge, moved(0, 0, 0));
  const TDF_Label upper = file.place(door, hinge, moved(0, 0, 500));
  file.shapes->UpdateAssemblies();
  // "The bolt in the upper hinge": said of the path, not of any one part.
  NCollection_Sequence<TDF_Label> path;
  path.Append(upper);
  path.Append(boltInHinge);
  occ::handle<XCAFDoc_GraphNode> usage;
  ASSERT_TRUE(file.shapes->SetSHUO(path, usage));
  file.paint(usage->Label(), 1.0f, 0.0f, 0.0f);

  const Ph3dDecodeResult result = read(file.text());
  std::vector<PhColor> colors;
  for (const auto &node : result.nodes)
    for (const int primitive : node.primitives)
      colors.push_back(
          result.materials.at(result.primitives.at(primitive).material)
              .baseColor);
  ASSERT_EQ(colors.size(), 2u);
  expectColor(colors[0], 0.0f, 0.0f, 1.0f);
  expectColor(colors[1], 1.0f, 0.0f, 0.0f);
}

TEST_F(PhStepTest, ShowsALoneSurfaceFromBothSides) {
  StepFile file;
  file.part(tube(10, 20), "Tube");
  const Ph3dDecodeResult result = read(file.text());
  ASSERT_EQ(result.primitives.size(), 1u);
  EXPECT_TRUE(result.materials.at(result.primitives[0].material).doubleSided);

  const Ph3dDecodeResult solid = read(oneBox());
  ASSERT_EQ(solid.primitives.size(), 1u);
  EXPECT_FALSE(solid.materials.at(solid.primitives[0].material).doubleSided);
}

TEST_F(PhStepTest, FollowsACurveAsCloselyAsAsked) {
  StepFile file;
  file.part(tube(100, 20), "Tube");
  const std::string text = file.text();
  const auto triangles = [&](double maxError) {
    const Ph3dDecodeResult result =
        read(text, {{"maxError", PhVariant(maxError)}});
    return result.primitives.empty() ? 0
                                     : result.primitives[0].mesh.indices.size();
  };
  EXPECT_GT(triangles(0.00001), 2 * triangles(0.01));
}

TEST_F(PhStepTest, ReadsJapaneseNamesHoweverTheyAreWritten) {
  StepFile file;
  file.part(box(10, 20, 30), "NAMEHERE");
  const std::string text = file.text();
  ASSERT_NE(text.find("NAMEHERE"), std::string::npos);
  const std::string name = "\xE8\xBB\xB8\xE5\x8F\x97"; // 軸受
  for (const char *written : {
           "\xE8\xBB\xB8\xE5\x8F\x97", // UTF-8
           "\x8E\xB2\x8E\xF3",         // Shift_JIS
           "\\X2\\8EF853D7\\X0\\",     // as the standard asks
       }) {
    std::string other = text;
    replaceAll(other, "NAMEHERE", written);
    EXPECT_NE(nodeNamed(read(other), name), nullptr) << written;
  }
}

TEST_F(PhStepTest, RefusesWhatIsNoStepFile) {
  Ph3dDecodeResult result;
  EXPECT_FALSE(PhStepCodec().decode((_root / "none.step").string(), result));
  EXPECT_FALSE(PhStepCodec().decode(write("text.step", "hello"), result));
  EXPECT_FALSE(PhStepCodec().decode(write("empty.step", ""), result));
  const std::string whole = oneBox();
  // Cut short: whatever it makes of it, it neither crashes nor hangs.
  PhStepCodec().decode(write("half.step", whole.substr(0, whole.size() / 2)),
                       result);
  EXPECT_TRUE(result.primitives.empty() || !result.nodes.empty());
}

TEST_F(PhStepTest, ReadsItsCacheTheSecondTime) {
  const std::string path = write("model.step", oneBox());
  Ph3dDecodeResult first, second;
  ASSERT_TRUE(PhStepCodec().decode(path, first));
  ASSERT_EQ(entries().size(), 1u);
  // Nothing can be converted now.
  PhStepReader::stop();
  EXPECT_TRUE(PhStepCodec().decode(path, second));
  Ph3dDecodeResult other;
  EXPECT_FALSE(
      PhStepCodec().decode(write("other.step", oneBox() + "\n"), other));
  PhStepReader::start();
  EXPECT_EQ(PhStepCache::encode(first), PhStepCache::encode(second));
}

TEST_F(PhStepTest, ReplacesTheCacheOfAFileThatChanged) {
  const std::string path = write("model.step", oneBox());
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhStepCodec().decode(path, result));
  const std::vector<fs::path> before = entries();

  StepFile changed;
  changed.part(box(10, 20, 60), "Box");
  write("model.step", changed.text());
  ASSERT_TRUE(PhStepCodec().decode(path, result));
  expectNear(boundsOf(result.primitives.at(0).mesh).high, 0.01f, 0.06f, 0.02f);
  ASSERT_EQ(entries().size(), 1u);
  EXPECT_NE(entries(), before);
}

// Importing copies the file in after it was converted where it lay.
TEST_F(PhStepTest, KeepsTheCacheOfAFileThatWasCopied) {
  const std::string text = oneBox();
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhStepCodec().decode(write("download.step", text), result));
  const std::string copy = write("asset.step", text);
  PhStepReader::stop();
  EXPECT_TRUE(PhStepCodec().decode(copy, result));
  PhStepReader::start();
  const std::vector<fs::path> before = entries();
  // It is the copy's now: a new version of that one replaces it.
  ASSERT_TRUE(PhStepCodec().decode(write("asset.step", text + "\n"), result));
  EXPECT_EQ(entries().size(), 1u);
  EXPECT_NE(entries(), before);
}

TEST_F(PhStepTest, MakesABrokenCacheAgain) {
  const std::string path = write("model.step", oneBox());
  Ph3dDecodeResult result;
  ASSERT_TRUE(PhStepCodec().decode(path, result));
  const std::string good = PhStepCache::encode(result);
  ASSERT_EQ(entries().size(), 1u);
  fs::resize_file(entries()[0], fs::file_size(entries()[0]) / 2);
  Ph3dDecodeResult again;
  ASSERT_TRUE(PhStepCodec().decode(path, again));
  EXPECT_EQ(PhStepCache::encode(again), good);
  PhStepReader::stop();
  EXPECT_TRUE(PhStepCodec().decode(path, again)) << "not written again";
  PhStepReader::start();

  // However it is cut, it is refused rather than half read.
  for (size_t size = 0; size < good.size(); size += 7)
    EXPECT_FALSE(PhStepCache::decode(good.substr(0, size), again)) << size;
  EXPECT_FALSE(PhStepCache::decode(good + "x", again));
}

TEST_F(PhStepTest, AsksToBeConvertedAheadOnlyWhileThatTakesLong) {
  const PhStepCodec codec;
  EXPECT_FALSE(codec.needsConversion(write("small.step", oneBox())));
  EXPECT_FALSE(codec.needsConversion((_root / "none.step").string()));
  std::string large = oneBox();
  large += "/*" + std::string(1024 * 1024, ' ') + "*/\n";
  const std::string path = write("large.step", large);
  EXPECT_TRUE(codec.needsConversion(path));
  Ph3dDecodeResult result;
  ASSERT_TRUE(codec.decode(path, result));
  EXPECT_FALSE(codec.needsConversion(path));
  EXPECT_TRUE(PhActivity::current().empty());
}
