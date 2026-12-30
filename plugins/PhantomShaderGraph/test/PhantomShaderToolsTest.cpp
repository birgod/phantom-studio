#include <core/PhLease.hpp>
#include <render/PhColorLut.hpp>
#include <resource/color/PhColorLutResource.hpp>
#include "PhShaderColorNodes.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderObjectNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderVectorNodes.hpp"

#include <cmath>
#include <numbers>
#include <utility>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

// Nodes that turn directions, lean normals and change colours, held against the
// same worked out here.
namespace {

class PhShaderToolsRender : public PhShaderValueTest {
protected:
  PhNode3d *floor = nullptr;
  void SetUp() override {
    PhShaderValueTest::SetUp();
    if (_engineReady)
      floor = place(PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f),
                    {0.0f, 0.3f, 0.0f});
  }
};

// By Eigen, which the shader has none of.
template <typename Turn>
PhVector3f turned(const Turn &turn, const PhVector3f &value) {
  const Eigen::Vector3f out =
      turn * Eigen::Vector3f(value.x(), value.y(), value.z());
  return {out.x(), out.y(), out.z()};
}
Eigen::Vector3f plain3(const PhVector3f &v) { return {v.x(), v.y(), v.z()}; }

float onScreen(float light) { return std::pow(light, 1.0f / 2.2f); }
float asLight(float signal) { return std::pow(signal, 2.2f); }

} // namespace

TEST_F(PhShaderToolsRender, TurnsAsANodeDoes) {
  Drawing drawing;
  auto *in = drawing.add<PhShaderVector3Node>();
  auto *turn = drawing.add<PhShaderTurnNode>();
  drawing.wire(in, "out", turn, "in");
  const PhVector3f value(0.5f, 0.3f, -0.6f);
  in->setValue(value);
  // As the node that is turned about y by so much has it.
  auto *node = add("Turned");
  node->setEulerAngles({0.0f, 50.0f, 0.0f});
  turn->setAngle(50.0f);
  EXPECT_VECTOR_NEAR(of(drawing, turn, "out"),
                     PhVector3f(node->transform().rotation() * value), 0.02f);
  // About any axis, however long, through any place.
  const PhVector3f axis(1.0f, -2.0f, 0.5f);
  const PhVector3f center(0.1f, 0.2f, -0.1f);
  turn->setAxis(axis);
  turn->setCenter(center);
  turn->setAngle(-130.0f);
  const Eigen::AngleAxisf expected(-130.0f * std::numbers::pi_v<float> / 180.0f,
                                   plain3(axis.normalized()));
  EXPECT_VECTOR_NEAR(
      of(drawing, turn, "out"),
      PhVector3f(center + turned(expected, PhVector3f(value - center))), 0.02f);
}

TEST_F(PhShaderToolsRender, ANormalLeansAsMuchOnAnother) {
  Drawing drawing;
  auto *blend = drawing.add<PhShaderBlendNormalsNode>();
  const PhVector3f up(0.0f, 1.0f, 0.0f);
  EXPECT_VECTOR_NEAR(of(drawing, blend, "normal"), up, 0.02f);
  auto *base = drawing.add<PhShaderVector3Node>();
  auto *detail = drawing.add<PhShaderVector3Node>();
  const PhVector3f folds = PhVector3f(0.6f, 0.7f, 0.2f).normalized();
  const PhVector3f pores = PhVector3f(-0.2f, 0.9f, 0.5f).normalized();
  // Not of length 1: it is only a direction.
  base->setValue(folds * 0.5f);
  detail->setValue(pores * 2.0f);
  drawing.wire(detail, "out", blend, "detail");
  EXPECT_VECTOR_NEAR(of(drawing, blend, "normal"), pores, 0.02f);
  drawing.wire(base, "out", blend, "base");
  EXPECT_VECTOR_NEAR(
      of(drawing, blend, "normal"),
      turned(Eigen::Quaternionf::FromTwoVectors(plain3(up), plain3(folds)),
             pores),
      0.02f);
}

// A slope, from either side.
TEST_F(PhShaderToolsRender, AHeightIsASlope) {
  Drawing drawing;
  auto *split = drawing.add<PhShaderSplitNode>();
  drawing.wire(drawing.add<PhShaderGeometryNode>(), "position", split, "in");
  auto *bumps = drawing.add<PhShaderHeightNormalNode>();
  bumps->setStrength(0.5f);
  for (const bool alongX : {true, false})
    for (const bool behind : {false, true}) {
      SCOPED_TRACE((alongX ? "x" : "z") +
                   std::string(behind ? ", behind" : ""));
      floor->setEulerAngles({behind ? 180.0f : 0.0f, 0.0f, 0.0f});
      drawing.wire(split, alongX ? "x" : "z", bumps, "height");
      const PhVector3f out(0.0f, behind ? -1.0f : 1.0f, 0.0f);
      const PhVector3f along(alongX ? 0.5f : 0.0f, 0.0f, alongX ? 0.0f : 0.5f);
      EXPECT_VECTOR_NEAR(of(drawing, bumps, "normal"),
                         PhVector3f((out - along).normalized()), 0.02f);
    }
}

TEST_F(PhShaderToolsRender, ContrastAndChannelsAreOfWhatIsSeen) {
  const PhVector3f light(0.6f, 0.2f, 0.05f);
  const PhColor color(light.x(), light.y(), light.z(), 1.0f);
  Drawing drawing;
  auto *contrast = drawing.add<PhShaderContrastNode>();
  contrast->setColor(color);
  EXPECT_VECTOR_NEAR(of(drawing, contrast, "color"), light, 0.02f);
  contrast->setContrast(0.6f);
  contrast->setPivot(0.4f);
  const auto nearer = [](float number) {
    return asLight(0.4f + (onScreen(number) - 0.4f) * 0.6f);
  };
  EXPECT_VECTOR_NEAR(
      of(drawing, contrast, "color"),
      PhVector3f(nearer(light.x()), nearer(light.y()), nearer(light.z())),
      0.02f);

  auto *mixer = drawing.add<PhShaderChannelMixerNode>();
  mixer->setColor(color);
  EXPECT_VECTOR_NEAR(of(drawing, mixer, "color"), light, 0.02f);
  mixer->setRed({0.0f, 1.0f, 0.0f});
  mixer->setGreen({0.5f, 0.5f, 0.0f});
  mixer->setBlue({-1.0f, 0.0f, 1.0f});
  EXPECT_VECTOR_NEAR(of(drawing, mixer, "color"),
                     PhVector3f(light.y(),
                                asLight(0.5f * onScreen(light.x()) +
                                        0.5f * onScreen(light.y())),
                                0.0f),
                     0.02f);
}

TEST_F(PhShaderToolsRender, CurvesGoThroughTheirPointsWithoutABump) {
  Drawing drawing;
  auto *curves = drawing.add<PhShaderColorCurvesNode>();
  const auto grey = [](float v) { return PhColor(v, v, v, 1.0f); };
  const auto bent = [&](float v) {
    curves->setColor(grey(v));
    return of(drawing, curves, "color");
  };
  for (const float v : {0.0f, 0.1f, 0.25f, 0.4f, 0.66f, 0.9f, 1.0f}) {
    SCOPED_TRACE(v);
    EXPECT_VECTOR_NEAR(bent(v), PhVector3f(v, v, v), 0.02f);
  }
  // Red alone gets more contrast, green is upside down, blue is flat and then
  // not.
  curves->setBlacks(PhColor(0.0f, 1.0f, 0.3f, 1.0f));
  curves->setShadows(PhColor(0.1f, 0.75f, 0.3f, 1.0f));
  curves->setMidtones(PhColor(0.5f, 0.5f, 0.3f, 1.0f));
  curves->setLights(PhColor(0.9f, 0.25f, 0.8f, 1.0f));
  curves->setWhites(PhColor(1.0f, 0.0f, 0.8f, 1.0f));
  EXPECT_VECTOR_NEAR(bent(0.0f), PhVector3f(0.0f, 1.0f, 0.3f), 0.02f);
  EXPECT_VECTOR_NEAR(bent(0.25f), PhVector3f(0.1f, 0.75f, 0.3f), 0.02f);
  EXPECT_VECTOR_NEAR(bent(0.5f), PhVector3f(0.5f, 0.5f, 0.3f), 0.02f);
  EXPECT_VECTOR_NEAR(bent(0.75f), PhVector3f(0.9f, 0.25f, 0.8f), 0.02f);
  EXPECT_VECTOR_NEAR(bent(1.0f), PhVector3f(1.0f, 0.0f, 0.8f), 0.02f);
  // Between them, worked out in Python by the same cubic.
  EXPECT_VECTOR_NEAR(bent(0.66f), PhVector3f(0.7914f, 0.34f, 0.6523f), 0.02f);
  EXPECT_VECTOR_NEAR(bent(0.9f), PhVector3f(0.9658f, 0.1f, 0.8f), 0.02f);
  float before = 0.0f;
  for (int i = 0; i <= 10; ++i) {
    SCOPED_TRACE(i);
    const PhVector3f color = bent(i / 10.0f);
    EXPECT_GE(color.x(), before - 0.005f) << "it only rises";
    before = color.x();
    EXPECT_NEAR(color.y(), 1.0f - i / 10.0f, 0.02f);
    EXPECT_GE(color.z(), 0.29f) << "nor goes past its points";
    EXPECT_LE(color.z(), 0.81f);
  }
}

// Of light, by how it is seen.
TEST_F(PhShaderToolsRender, ATableIsOfWhatIsSeen) {
  PhColorLut table = PhColorLut::identity(9);
  for (int b = 0; b < 9; ++b)
    for (int g = 0; g < 9; ++g)
      for (int r = 0; r < 9; ++r)
        table.setEntry(r, g, b,
                       PhColor(table.inputAt(b), 1.0f - table.inputAt(r),
                               0.5f * table.inputAt(g), 1.0f));
  auto lut = std::make_shared<PhColorLutResource>();
  const PhLease<PhColorLutResource> use(lut);
  lut->setLut(table);
  Drawing drawing;
  auto *node = drawing.add<PhShaderLutNode>();
  node->setLut("grade");
  const PhVector3f light(0.6f, 0.2f, 0.05f);
  node->setColor(PhColor(light.x(), light.y(), light.z(), 1.0f));
  EXPECT_VECTOR_NEAR(of(drawing, node, "color"), light, 0.02f);
  material->setLut("grade", lut);
  EXPECT_VECTOR_NEAR(of(drawing, node, "color"),
                     PhVector3f(light.z(), asLight(1.0f - onScreen(light.x())),
                                asLight(0.5f * onScreen(light.y()))),
                     0.02f);
}

TEST_F(PhShaderToolsRender, KnowsTheColourOfLight) {
  Drawing drawing;
  auto *glow = drawing.add<PhShaderColorTemperatureNode>();
  const auto glows = [&](float kelvin) {
    glow->setTemperature(kelvin);
    return of(drawing, glow, "color");
  };
  // Of the same fit worked out in Python, which is Planck's law to 0.004.
  EXPECT_VECTOR_NEAR(glows(1700.0f), PhVector3f(1.0f, 0.1834f, 0.0f), 0.02f);
  EXPECT_VECTOR_NEAR(glows(2700.0f), PhVector3f(1.0f, 0.4172f, 0.1f), 0.02f);
  EXPECT_VECTOR_NEAR(glows(10000.0f), PhVector3f(0.6101f, 0.6953f, 1.0f),
                     0.02f);
  const PhVector3f day = glows(6500.0f);
  EXPECT_VECTOR_NEAR(day, PhVector3f(1.0f, 0.9434f, 0.9924f), 0.02f);

  // What such a light falls on is as in daylight.
  auto *balance = drawing.add<PhShaderWhiteBalanceNode>();
  drawing.wire(glow, "color", balance, "color");
  for (const float kelvin : {2700.0f, 3500.0f, 9000.0f}) {
    SCOPED_TRACE(kelvin);
    glow->setTemperature(kelvin);
    balance->setTemperature(kelvin);
    const PhVector3f seen = of(drawing, balance, "color");
    EXPECT_GT(seen.norm(), 0.7f);
    EXPECT_LT(seen.x(), 0.95f);
    EXPECT_VECTOR_NEAR(seen.normalized(), PhVector3f(day.normalized()), 0.03f);
  }
  auto *grey = drawing.add<PhShaderColorNode>();
  grey->setValue(PhColor(0.4f, 0.4f, 0.4f, 1.0f));
  drawing.wire(grey, "color", balance, "color");
  balance->setTemperature(6500.0f);
  EXPECT_VECTOR_NEAR(of(drawing, balance, "color"),
                     PhVector3f(0.4f, 0.4f, 0.4f), 0.02f);
  balance->setTemperature(9000.0f);
  const PhVector3f warm = of(drawing, balance, "color");
  EXPECT_GT(warm.x(), warm.z() + 0.05f);
  balance->setTemperature(6500.0f);
  balance->setTint(0.6f);
  const PhVector3f magenta = of(drawing, balance, "color");
  EXPECT_GT(magenta.x(), magenta.y() + 0.03f);
  EXPECT_GT(magenta.z(), magenta.y() + 0.03f);
}
