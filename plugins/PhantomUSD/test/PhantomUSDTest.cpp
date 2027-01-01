#include <core/PhLog.hpp>
#include "PhUsdLibrary.hpp"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/diagnostic.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/metrics.h>

// The recipe's OpenUSD: that the parts a model is read with are in it.

namespace {

pxr::SdfLayerRefPtr layerOf(const std::string &text) {
  auto layer = pxr::SdfLayer::CreateAnonymous(".usda");
  EXPECT_TRUE(layer->ImportFromString("#usda 1.0\n" + text));
  return layer;
}

// As the plugin does when it starts.
struct Files : ::testing::Environment {
  void SetUp() override { phUsdKeepFilesFree(); }
};
const auto *const files = ::testing::AddGlobalTestEnvironment(new Files);

} // namespace

TEST(PhantomUSD, FindsItsSchemas) { EXPECT_TRUE(phUsdHasSchemas()); }

TEST(PhantomUSD, SaysWhatItHasToSayInTheEnginesLog) {
  struct Count : PhLog::Sink {
    std::atomic<int> warnings{0};
    void write(const PhLog::Record &record) override {
      if (record.message.starts_with("OpenUSD: "))
        ++warnings;
    }
  };
  using namespace pxr; // what the macro names
  const auto count = std::make_shared<Count>();
  PhLog::addSink(count);
  TF_WARN("before");
  EXPECT_EQ(count->warnings, 0);
  phUsdStartLogging();
  phUsdStartLogging(); // twice is once
  TF_WARN("heard");
  EXPECT_EQ(count->warnings, 1);
  phUsdStopLogging();
  TF_WARN("after");
  EXPECT_EQ(count->warnings, 1);
}

TEST(PhantomUSD, ComposesReferencesVariantsAndInstances) {
  const auto asset = layerOf(R"((
    defaultPrim = "Asset"
)
def Xform "Asset" (
    variants = { string color = "red" }
    prepend variantSets = "color"
)
{
    def Mesh "Plate"
    {
        point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
    }
    variantSet "color" = {
        "red" {
            over "Plate"
            {
                color3f[] primvars:displayColor = [(1, 0, 0)]
            }
        }
        "blue" {
            over "Plate"
            {
                color3f[] primvars:displayColor = [(0, 0, 1)]
            }
        }
    }
}
)");
  const std::string at = asset->GetIdentifier();
  const auto scene = layerOf(R"((
    metersPerUnit = 0.01
    upAxis = "Z"
)
def "A" ( instanceable = true
    prepend references = @)" +
                             at + R"(@ ) {}
def "B" ( instanceable = true
    prepend references = @)" +
                             at + R"(@ ) {}
def "C" ( prepend references = @)" +
                             at + R"(@
    variants = { string color = "blue" } ) {}
)");
  const auto stage = pxr::UsdStage::Open(scene);
  ASSERT_TRUE(stage);
  EXPECT_DOUBLE_EQ(pxr::UsdGeomGetStageMetersPerUnit(stage), 0.01);
  EXPECT_EQ(pxr::UsdGeomGetStageUpAxis(stage), pxr::UsdGeomTokens->z);
  // A and B are one asset drawn twice.
  EXPECT_EQ(stage->GetPrototypes().size(), 1u);

  std::vector<pxr::GfVec3f> colors;
  for (const auto &prim :
       pxr::UsdPrimRange::Stage(stage, pxr::UsdTraverseInstanceProxies()))
    if (const pxr::UsdGeomMesh mesh(prim); mesh) {
      pxr::VtVec3fArray color;
      ASSERT_TRUE(mesh.GetDisplayColorAttr().Get(&color));
      ASSERT_EQ(color.size(), 1u);
      colors.push_back(color[0]);
    }
  const pxr::GfVec3f red(1, 0, 0), blue(0, 0, 1);
  EXPECT_EQ(colors, (std::vector<pxr::GfVec3f>{red, red, blue}));
}
