#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhPointCloud.hpp>
#include <core/PhProviderServer.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/points/PhPointCodeNode.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <plugin/PhProjectExport.hpp>
#include <render/PhGpuPoints.hpp>
#include <render/PhPointCode.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/graph/PhGraphResource.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhPointSource.hpp"
#include "PhShaderCode.hpp"
#include "PhShaderGraphTesting.hpp"
#include <PhProject.hpp>

#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <Eigen/Dense>
#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

using Points = std::shared_ptr<PhGpuPoints>;
using Names = std::vector<std::string>;

PhShaderCode readPoint(const std::string &code) {
  return PhShaderCode::read(code, PhShaderCode::Of::Point);
}

Names pins(const PhGraphNode &node) {
  Names names;
  for (const auto *port : node.allPorts())
    names.push_back((port->isInput() ? "" : ">") + port->name() + ":" +
                    (port->isExec() ? "exec" : port->dataType()));
  return names;
}

} // namespace

TEST(PhPointCodeText, KnowsWhatMainTakesAfterThePoint) {
  const auto code = readPoint(
      "float half_of(float x) { return x * 0.5; }\n"
      "void main(inout Point p, float amount = half_of(3), in float3 to,\n"
      "          int steps, bool on = true)\n"
      "{ p.position += to * amount; }\n");
  ASSERT_EQ(code.error, "");
  ASSERT_EQ(code.arguments.size(), 4u);
  EXPECT_EQ(code.arguments[0].name, "amount");
  EXPECT_EQ(code.arguments[0].otherwise, "half_of(3)");
  EXPECT_EQ(code.arguments[1].type, "float3");
  EXPECT_EQ(code.arguments[3].otherwise, "true");
  EXPECT_FALSE(code.usesClock);
  EXPECT_FALSE(code.usesPrevious);
  EXPECT_EQ(readPoint("void main(inout Point p) {}").error, "");
}

TEST(PhPointCodeText, KnowsWhetherItGoesOnByItself) {
  const auto with = [](const std::string &body) {
    return readPoint("#define T(x) (x)\nvoid main(inout Point p) { " + body +
                     " }");
  };
  EXPECT_TRUE(with("p.size = time;").usesClock);
  EXPECT_TRUE(with("p.size = deltaTime;").usesClock);
  EXPECT_TRUE(with("p.size = frame;").usesClock);
  EXPECT_TRUE(with("p = previous();").usesPrevious);
  EXPECT_FALSE(with("/* time */ p.size = sometime; // previous").usesClock);
  EXPECT_FALSE(with("/* time */ p.size = 1; // previous").usesPrevious);
  EXPECT_TRUE(with("Nearby n = nearby();").usesNearby);
  EXPECT_FALSE(with("Nearby n = nearby();").usesPrevious);
  EXPECT_FALSE(with("p.size = 1; // nearby").usesNearby);
  EXPECT_TRUE(
      readPoint("#define NOW time\nvoid main(inout Point p) {}").usesClock)
      << "a macro has it";
}

TEST(PhPointCodeText, SaysWhatIsWrongAndWhere) {
  const std::pair<const char *, const char *> kWrong[] = {
      {"", "Line 1: Write a main: void main(inout Point p)"},
      {"void main() {}", "Line 1: The first argument is the point"},
      {"\nvoid main(Point p) {}", "Line 2: The first argument is the point"},
      {"void main(float a, inout Point p) {}",
       "Line 1: The first argument is the point"},
      {"Point main(inout Point p) { return p; }",
       "Line 1: The point goes back by being written to"},
      {"void main(inout Point p, out float a) {}",
       "Line 1: Only the point goes back out"},
      {"void main(inout Point p, inout Point q) {}",
       "Line 1: Only the point goes back out"},
      {"void main(inout Point p, Picture source) {}",
       "Line 1: A pin cannot be a Picture"},
      {"void main(inout Point p, vec3 a) {}", "Line 1: Write float3 for vec3"},
      {"void main(inout Point p,\nfloat count) {}",
       "Line 2: An argument cannot be called count"},
      {"void main(inout Point p,) {}", "Line 1: There is an argument"},
      {"float speed = 1;\nvoid main(inout Point p) {}",
       "Line 1: Outside a function"}};
  for (const auto &[code, error] : kWrong)
    EXPECT_TRUE(readPoint(code).error.starts_with(error))
        << code << "\n-> " << readPoint(code).error;
  std::string many = "void main(inout Point p";
  for (size_t i = 0; i <= PhPointProgram::MaxValues; ++i)
    many += ",\nfloat a" + std::to_string(i);
  EXPECT_TRUE(phPointSource(many + ") {}")
                  .error.starts_with("Line 18: main has at most 16 arguments"));
}

// ── Compiled, and run ────────────────────────────────────────────────────────

namespace {

class PhantomPointCodeTest : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
    if (_engineReady)
      addCompiler();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  static void addCompiler() {
    PhEngine::instance()
        .getSubsystem<PhProviderServer>()
        .add<PhShaderGraphCompiler>(std::make_shared<PhShaderCross>(bundle()));
  }
  static void removeCompiler() {
    PhEngine::instance().getSubsystem<PhProviderServer>().remove("shaderGraph",
                                                                 "shadercross");
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }

  TempProject project;
  PhGraphScene graph;

  PhPointCodeNode *add(const std::string &code, int count = 0) {
    auto node = std::make_shared<PhPointCodeNode>();
    node->setCode(code);
    node->setCount(count);
    return static_cast<PhPointCodeNode *>(
        graph.graph().addNode(std::move(node)));
  }
  static Points sent(const std::vector<PhVector3f> &positions) {
    std::vector<PhPointCloud::Point> points;
    for (const PhVector3f &position : positions)
      points.push_back({position});
    PhPointCloud cloud;
    cloud.setPoints(points);
    return PhGpuPoints::fromCloud(cloud);
  }
  static void give(PhGraphNode *node, const char *pin, PhVariant value) {
    ASSERT_TRUE(node->findInput(pin)) << pin;
    node->findInput(pin)->setValue(std::move(value));
  }
  static bool built(const PhPointCodeNode *node) {
    return PhPointCode::of(node->code())->waitBuilt(60s);
  }
  static Points made(const PhGraphNode *node) {
    return node->findOutput("points")->value().getAs<PhGpuPoints>();
  }
  static float x(const PhGraphNode *node, size_t i = 0) {
    const Points points = made(node);
    return points && i < points->count() ? points->read()[i].position[0] : NAN;
  }
  // Frames that take no time, until the GPU has told where the points are. A
  // busy machine takes its time over it.
  void settle(const PhGraphNode *node) {
    const auto until = std::chrono::steady_clock::now() + 20s;
    do {
      graph.update(0.0);
      std::this_thread::sleep_for(2ms);
    } while (node->needsGraphTick() &&
             std::chrono::steady_clock::now() < until);
  }
  fs::path shaders() const {
    return project.path / ".phantom" / "shaders" /
           PhPluginManifest::platformTag();
  }
  size_t compiledOnes() const {
    size_t count = 0;
    std::error_code error;
    for (const auto &entry : fs::recursive_directory_iterator(shaders(), error))
      count +=
          entry.path().filename().string().find(".comp.") != std::string::npos;
    return count;
  }
};

bool PhantomPointCodeTest::_engineReady = false;

constexpr const char *kFall = R"(
void main(inout Point p, float speed = 2.0)
{
    if (frame > 0)
        p = previous();
    p.velocity.x += speed * deltaTime;
    p.position.x += p.velocity.x * deltaTime;
})";

} // namespace

TEST_F(PhantomPointCodeTest, ItsPinsAreItsArguments) {
  auto *node = add("void main(inout Point p, float a, float3 b, bool c, "
                   "int d, float4 e, float2 f) {}");
  EXPECT_EQ(pins(*node),
            (Names{"points:points", "reset:exec", ">points:points", "a:number",
                   "b:vec3", "c:bool", "d:number", "e:any", "f:vec2"}));
  const std::string wired = node->findInput("b")->id();
  // Half typed they stay, and what is asked for again comes back.
  node->setCode("void main(inout Point p, float a, ");
  EXPECT_TRUE(node->findInput("b"));
  node->setCode("void main(inout Point p, float a) {}");
  EXPECT_FALSE(node->findInput("b"));
  node->setCode("void main(inout Point p, float3 b, float a) {}");
  ASSERT_TRUE(node->findInput("b"));
  EXPECT_EQ(node->findInput("b")->id(), wired);
}

TEST_F(PhantomPointCodeTest, ASavedOneHasItsPinsOnce) {
  for (const char *code :
       {"void main(inout Point p, float3 to, float amount) {}",
        "void main(inout Point p, float3 to, float amount) {"}) {
    auto *node = add("void main(inout Point p, float3 to, float amount) {}");
    node->setCode(code);
    const Names before = pins(*node);
    const auto again =
        PhGraphArchive::createNode(PhGraphArchive::saveNode(*node));
    ASSERT_TRUE(again);
    EXPECT_EQ(pins(*again), before) << code;
  }
}

TEST_F(PhantomPointCodeTest, EveryPointIsWhatTheCodeMakesOfIt) {
  auto *node = add(R"(
#define TWICE(x) ((x) * 2)
float half_of(float x) { return x * 0.5; }
void main(inout Point p, float amount = half_of(3.0), float3 to, int steps,
          bool on, float4 tint = float4(0.1, 0.2, 0.3, 0.4), float3 all)
{
    p.velocity = float3(amount, TWICE(steps), on ? 1 : 0);
    p.position += to;
    p.color = tint;
    p.size = 3;
    p.custom = float4(index, count, all.x + all.y + all.z, incoming(index + 1).size);
    p.rotation = turnAbout(float3(0, 2, 0), 3.14159265 / 2);
})");
  std::vector<PhVector3f> positions;
  for (int i = 0; i < 150; ++i)
    positions.emplace_back(float(i), 1.0f, 2.0f);
  give(node, "points", PhVariant(sent(positions)));
  ASSERT_TRUE(built(node));
  graph.start();
  graph.update(0.1);
  ASSERT_TRUE(made(node)) << node->status().message;
  EXPECT_EQ(node->status().severity, PhSeverity::Ok);
  auto read = made(node)->read();
  ASSERT_EQ(read.size(), 150u);
  for (int i = 0; i < 150; ++i) {
    const PhGpuPoint &p = read[size_t(i)];
    ASSERT_EQ(p.position[0], float(i));
    ASSERT_EQ(p.velocity[0], 1.5f);
    ASSERT_EQ(p.velocity[1], 0.0f);
    ASSERT_EQ(p.velocity[2], 0.0f);
    ASSERT_NEAR(p.color[3], 0.4f, 1e-6f);
    ASSERT_EQ(p.size, 3.0f);
    ASSERT_EQ(p.custom[0], float(i));
    ASSERT_EQ(p.custom[1], 150.0f);
    ASSERT_EQ(p.custom[2], 0.0f);
    // Past the last there is none.
    ASSERT_EQ(p.custom[3], i < 149 ? 1.0f : 0.0f);
    ASSERT_NEAR(p.rotation[1], std::sqrt(0.5f), 1e-5f);
  }

  give(node, "amount", PhVariant(0.25));
  give(node, "to", PhVariant(std::make_shared<PhVector3f>(0.0f, 5.0f, 0.0f)));
  give(node, "steps", PhVariant(-3));
  give(node, "on", PhVariant(true));
  give(node, "tint", PhVariant(std::make_shared<PhColor>(1.f, 0.f, 0.f, 1.f)));
  // One number goes for all of a vector's.
  give(node, "all", PhVariant(2.0));
  graph.update(0.1);
  const PhGpuPoint p = made(node)->read()[7];
  EXPECT_EQ(p.velocity[0], 0.25f);
  EXPECT_EQ(p.velocity[1], -6.0f);
  EXPECT_EQ(p.velocity[2], 1.0f);
  EXPECT_EQ(p.position[1], 6.0f);
  EXPECT_EQ(p.color[0], 1.0f);
  EXPECT_EQ(p.color[1], 0.0f);
  EXPECT_EQ(p.custom[2], 6.0f);

  give(node, "to", PhVariant(std::string("there")));
  graph.update(0.1);
  EXPECT_EQ(node->status().severity, PhSeverity::Error);
  EXPECT_EQ(node->status().message,
            "to is not a number or a vector of up to 4");
  graph.stop();
}

// Made again only for something new.
TEST_F(PhantomPointCodeTest, CodeThatStandsStillIsRunOnce) {
  auto *node =
      add("void main(inout Point p, float by) { p.position.x += by; }");
  give(node, "points", PhVariant(sent({{0, 0, 0}, {1, 2, 3}})));
  ASSERT_TRUE(built(node));
  graph.start();
  graph.update(0.02);
  settle(node);
  const Points points = made(node);
  ASSERT_TRUE(points);
  EXPECT_FALSE(node->needsGraphTick());
  EXPECT_EQ(points->bounds().min.x(), 0.0f);
  EXPECT_EQ(points->bounds().max.x(), 1.0f);
  EXPECT_EQ(points->bounds().max.z(), 3.0f);
  for (int i = 0; i < 40; ++i)
    graph.update(0.02);
  EXPECT_EQ(made(node), points);
  give(node, "by", PhVariant(4.0));
  graph.update(0.02);
  EXPECT_NE(made(node), points);
  EXPECT_EQ(x(node, 1), 5.0f);
  settle(node);
  EXPECT_EQ(made(node)->bounds().min.x(), 4.0f);
  graph.stop();
}

TEST_F(PhantomPointCodeTest, TimeBeginsAtTheFirstStep) {
  auto *node = add("void main(inout Point p) { p.position = float3(time, "
                   "deltaTime, frame); }",
                   1);
  ASSERT_TRUE(built(node));
  const auto expect = [&](float time, float delta, float frame) {
    ASSERT_TRUE(made(node));
    const PhGpuPoint p = made(node)->read()[0];
    EXPECT_NEAR(p.position[0], time, 1e-6f);
    EXPECT_NEAR(p.position[1], delta, 1e-6f);
    EXPECT_EQ(p.position[2], frame);
  };
  graph.start();
  graph.update(0.25);
  expect(0.0f, 0.0f, 0.0f);
  graph.update(0.25);
  expect(0.25f, 0.25f, 1.0f);
  graph.update(0.5);
  expect(0.75f, 0.5f, 2.0f);
  // Not a step while no time passes.
  graph.update(0.0);
  expect(0.75f, 0.5f, 2.0f);
  graph.stop();
  graph.start();
  graph.update(0.25);
  expect(0.0f, 0.0f, 0.0f);
  graph.stop();
}

TEST_F(PhantomPointCodeTest, ItGoesOnFromTheStepBefore) {
  auto *node = add(kFall);
  give(node, "points", PhVariant(sent({{0, 0, 0}, {10, 0, 0}})));
  ASSERT_TRUE(built(node));
  graph.start();
  float at = 0.0f, speed = 0.0f;
  graph.update(0.1);
  EXPECT_EQ(x(node), 0.0f);
  for (int i = 0; i < 20; ++i) {
    graph.update(0.1);
    speed += 2.0f * 0.1f;
    at += speed * 0.1f;
    ASSERT_NEAR(x(node), at, 1e-4f) << i;
    ASSERT_NEAR(x(node, 1), 10.0f + at, 1e-4f) << i;
  }
  // A new value is for the next step, not one more.
  give(node, "speed", PhVariant(0.0));
  graph.update(0.0);
  EXPECT_NEAR(x(node), at, 1e-4f);

  // More points come in: those there were go on, the new ones begin.
  give(node, "points", PhVariant(sent({{0, 0, 0}, {10, 0, 0}, {50, 0, 0}})));
  graph.update(0.1);
  EXPECT_NEAR(x(node), at + speed * 0.1f, 1e-4f);
  EXPECT_NEAR(x(node, 2), 50.0f, 1e-4f);

  node->findInput("reset")->receivePulse();
  graph.update(0.0);
  EXPECT_EQ(x(node), 0.0f);
  EXPECT_EQ(x(node, 1), 10.0f);
  graph.stop();
}

TEST_F(PhantomPointCodeTest, AStepRateIsTheSameAtAnyFrameRate) {
  auto *node = add(kFall, 1);
  node->setStepRate(50.0f);
  ASSERT_TRUE(built(node));
  const auto after = [&](double frame, int frames) {
    graph.start();
    graph.update(0.0);
    for (int i = 0; i < frames; ++i)
      graph.update(frame);
    const float at = x(node);
    graph.stop();
    return at;
  };
  const float slow = after(1.0 / 25.0, 25);
  EXPECT_GT(slow, 0.9f);
  EXPECT_EQ(after(1.0 / 50.0, 50), slow);
  EXPECT_EQ(after(1.0 / 200.0, 200), slow);
  // What a frame that took too long is behind is let go of.
  const float once = after(10.0, 1);
  EXPECT_LT(once, 0.1f);
  EXPECT_GT(once, 0.0f);
}

// Those round each, no more and no fewer than going through all of them finds.
TEST_F(PhantomPointCodeTest, ItFindsThePointsNearby) {
  const std::string body = R"(
void main(inout Point p, float radius = 1.0)
{
    Nearby other = nearby(p.position, radius);
    float3 sum = 0;
    while (other.next()) {
        p.custom.x += other.weight;
        sum += other.away;
        if (any(abs(other.position - incoming(other.index).position) > 0) ||
            abs(length(other.away) - other.distance) > 1e-5 ||
            other.index == index)
            p.custom.w = 1;
    }
    p.velocity = sum;
    p.custom.z = nearbyReach;
})";
  auto *node = add(body);
  node->setNearbyReach(0.3f);
  EXPECT_TRUE(node->looksNearby());
  std::vector<PhVector3f> at;
  uint32_t state = 7;
  const auto next = [&state] {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8) / float(1u << 24);
  };
  for (int i = 0; i < 1500; ++i)
    at.emplace_back(next() * 2.0f - 1.0f, next() * 2.0f - 1.0f, next() - 0.5f);
  give(node, "points", PhVariant(sent(at)));
  ASSERT_TRUE(built(node)) << node->status().message;
  graph.start();
  const auto expect = [&](float radius) {
    ASSERT_TRUE(made(node)) << node->status().message;
    const auto read = made(node)->read();
    ASSERT_EQ(read.size(), at.size());
    size_t most = 0;
    for (size_t i = 0; i < at.size(); ++i) {
      size_t count = 0;
      Eigen::Vector3f sum = Eigen::Vector3f::Zero();
      bool onEdge = false; // either is right there
      for (size_t k = 0; k < at.size(); ++k) {
        const Eigen::Vector3f off = at[i].toEigen() - at[k].toEigen();
        onEdge = onEdge || std::abs(off.norm() - radius) < 1e-5f;
        if (k == i || off.norm() >= radius)
          continue;
        ++count;
        sum += off;
      }
      most = std::max(most, count);
      if (onEdge)
        continue;
      ASSERT_EQ(read[i].custom[0], float(count)) << i;
      ASSERT_EQ(read[i].custom[3], 0.0f) << i;
      for (int axis = 0; axis < 3; ++axis)
        ASSERT_NEAR(read[i].velocity[axis], sum[axis], 1e-3f) << i;
    }
    EXPECT_GT(most, 3u);
  };
  graph.update(0.1);
  expect(0.3f);
  EXPECT_NEAR(made(node)->read()[0].custom[2], 0.3f, 1e-6f);
  give(node, "radius", PhVariant(0.2));
  graph.update(0.1);
  expect(0.2f);
  // Another reach is something new.
  give(node, "radius", PhVariant(10.0));
  node->setNearbyReach(0.25f);
  graph.update(0.1);
  expect(0.25f);
  graph.stop();
}

// Of a simulation they are as the step before left them; and with none that
// came in, there is nobody near in the first.
TEST_F(PhantomPointCodeTest, ThoseNearbyAreOfTheStepBefore) {
  auto *node = add(R"(
void main(inout Point p)
{
    if (frame == 0) {
        p.position.x = index * 0.1;
        p.velocity = float3(0, index, 0);
        Nearby none = nearby();
        p.custom.y = none.next() ? 1 : 0;
        return;
    }
    p = previous();
    p.custom.x = 0;
    p.custom.z = 0;
    Nearby other = nearby();
    while (other.next()) {
        p.custom.x += 1;
        p.custom.z += other.velocity.y;
    }
    p.position.x *= 2;
})",
                   100);
  node->setNearbyReach(0.15f);
  ASSERT_TRUE(built(node)) << node->status().message;
  graph.start();
  graph.update(0.1);
  ASSERT_TRUE(made(node)) << node->status().message;
  for (const PhGpuPoint &p : made(node)->read())
    ASSERT_EQ(p.custom[1], 0.0f);
  graph.update(0.1);
  auto read = made(node)->read();
  EXPECT_EQ(read[0].custom[0], 1.0f);
  for (size_t i = 1; i + 1 < read.size(); ++i) {
    ASSERT_EQ(read[i].custom[0], 2.0f) << i;
    ASSERT_EQ(read[i].custom[2], float(2 * i)) << i;
  }
  // They are twice as far apart by now.
  graph.update(0.1);
  for (const PhGpuPoint &p : made(node)->read())
    ASSERT_EQ(p.custom[0], 0.0f);
  graph.stop();
}

// A point that is not shown is not found; of a crowd in one place some are
// looked at, which stand for all.
TEST_F(PhantomPointCodeTest, ACrowdNearbyIsSampled) {
  auto *node = add(R"(
void main(inout Point p)
{
    if (frame == 0) {
        p.position = 0.01 * float3(random(0), random(1), random(2));
        p.size = index < 1000 ? 1 : 0;
        return;
    }
    p = previous();
    p.custom = 0;
    Nearby other = nearby(float3(0.005, 0.005, 0.005));
    while (other.next())
        p.custom += float4(other.weight, 1, other.index >= 1000 ? 1 : 0, 0);
})",
                   1200);
  node->setNearbyReach(0.5f);
  ASSERT_TRUE(built(node)) << node->status().message;
  graph.start();
  graph.update(0.1);
  graph.update(0.1);
  ASSERT_TRUE(made(node)) << node->status().message;
  for (const PhGpuPoint &p : made(node)->read()) {
    if (p.size == 0.0f)
      continue;
    ASSERT_NEAR(p.custom[0], 1000.0f, 50.0f);
    ASSERT_LT(p.custom[1], 40.0f);
    ASSERT_EQ(p.custom[2], 0.0f);
  }
  graph.stop();
}

// Each point is seen as all of them were left.
TEST_F(PhantomPointCodeTest, OtherPointsAreAsTheStepBeforeLeftThem) {
  auto *node = add("void main(inout Point p)\n{\n"
                   "    if (frame == 0) { p.custom.x = index; return; }\n"
                   "    p = previous();\n"
                   "    p.custom.x = previous((index + 1) % count).custom.x;\n"
                   "    p.custom.y = previous(count).size;\n}",
                   300);
  ASSERT_TRUE(built(node));
  graph.start();
  for (int i = 0; i < 8; ++i)
    graph.update(0.1);
  ASSERT_TRUE(made(node)) << node->status().message;
  const auto read = made(node)->read();
  ASSERT_EQ(read.size(), 300u);
  for (size_t i = 0; i < read.size(); ++i) {
    ASSERT_EQ(read[i].custom[0], float((i + 7) % 300)) << i;
    ASSERT_EQ(read[i].custom[1], 0.0f) << "there is none past the last";
  }
  graph.stop();
}

TEST_F(PhantomPointCodeTest, ItBeginsWithAsManyAsItIsTold) {
  auto *node = add("void main(inout Point p) { p.position.x = index; "
                   "p.custom.x = random(3); p.custom.y = random(4); }");
  ASSERT_TRUE(built(node));
  graph.start();
  graph.update(0.1);
  EXPECT_FALSE(made(node));
  EXPECT_EQ(node->status().severity, PhSeverity::Info);
  node->setCount(1000);
  graph.update(0.1);
  ASSERT_TRUE(made(node));
  const auto read = made(node)->read();
  ASSERT_EQ(read.size(), 1000u);
  float sum = 0.0f;
  for (const PhGpuPoint &p : read) {
    ASSERT_TRUE(p.custom[0] >= 0.0f && p.custom[0] < 1.0f);
    ASSERT_NE(p.custom[0], p.custom[1]);
    sum += p.custom[0];
  }
  EXPECT_EQ(read[999].position[0], 999.0f);
  EXPECT_NEAR(sum / 1000.0f, 0.5f, 0.05f);
  node->setCount(0);
  graph.update(0.1);
  EXPECT_FALSE(made(node));
  graph.stop();
}

// Wherever the code puts them, what draws them is told, some frames late: more
// of them one time than another, and not all as long.
TEST_F(PhantomPointCodeTest, TheirBoundsFollowThem) {
  auto *node = add("void main(inout Point p) { p.position = float3(100 + time, "
                   "random() * 4, 0); p.size = 5; }",
                   500);
  ASSERT_TRUE(built(node));
  graph.start();
  // The first is where they start from: no time has passed.
  graph.update(0.02);
  settle(node);
  // How fast they go is known from the second answer on.
  graph.update(0.02);
  settle(node);
  float at = 100.02f;
  for (int i = 1; i < 120; ++i) {
    const float delta = i % 7 == 0 ? 0.05f : 0.02f;
    graph.update(delta);
    at += delta;
    std::this_thread::sleep_for(i / 10 % 2 == 0 ? 6ms : 1ms);
    if (i < 20)
      continue;
    const Points points = made(node);
    ASSERT_TRUE(points->bounds().isValid());
    ASSERT_LE(points->bounds().min.x(), at + 1e-3f) << i;
    ASSERT_GE(points->bounds().max.x(), at - 1e-3f) << i;
    ASSERT_LT(points->bounds().max.x() - points->bounds().min.x(), 2.0f) << i;
    ASSERT_GE(points->largest(), 5.0f);
  }
  graph.stop();
}

TEST_F(PhantomPointCodeTest, WhatDoesNotCompileLeavesTheLastThatDid) {
  auto *node = add("void main(inout Point p) { p.position.x = 1; }", 4);
  ASSERT_TRUE(built(node));
  graph.start();
  graph.update(0.1);
  EXPECT_EQ(x(node), 1.0f);
  node->setCode("void main(inout Point p)\n{\n    p.position.x = nothing;\n}");
  ASSERT_TRUE(built(node));
  PhEngine::instance().update();
  graph.update(0.1);
  EXPECT_EQ(x(node), 1.0f);
  EXPECT_EQ(node->status().severity, PhSeverity::Error);
  EXPECT_TRUE(node->status().message.starts_with("Line 3: ") &&
              node->status().message.find("nothing") != std::string::npos)
      << node->status().message;
  // What is no HLSL at all says so at once.
  node->setCode("void main(inout Point p) {");
  EXPECT_EQ(node->status().severity, PhSeverity::Error);
  EXPECT_EQ(node->status().message, "Line 1: This { is not closed");

  node->setCode("void main(inout Point p) { p.position.x = 2; }");
  ASSERT_TRUE(built(node));
  graph.update(0.1);
  EXPECT_EQ(x(node), 2.0f);
  EXPECT_EQ(node->status().severity, PhSeverity::Ok);
  graph.stop();
}

// In a graph that does not run, too.
TEST_F(PhantomPointCodeTest, ItsStatusIsToldWithoutTheGraphRunning) {
  auto *node = add("void main(inout Point p)\n{\n    p.position = no;\n}");
  EXPECT_EQ(node->status().message, "Compiling");
  ASSERT_TRUE(built(node));
  PhEngine::instance().update();
  EXPECT_TRUE(node->status().message.starts_with("Line 3: "))
      << node->status().message;
  node->setCode("void main(inout Point p) {}");
  ASSERT_TRUE(built(node));
  PhEngine::instance().update();
  EXPECT_EQ(node->status().severity, PhSeverity::Ok);
}

// What is typed over is taken off the disk, but for the one undo asks for.
TEST_F(PhantomPointCodeTest, CodeTypedOverLeavesNothingBehind) {
  const auto code = [](int value) {
    return "void main(inout Point p) { p.position.x = " +
           std::to_string(value) + "; }";
  };
  auto *other = add(code(0), 1);
  ASSERT_TRUE(built(other));
  auto *node = add(code(0), 1);
  graph.start();
  for (int i = 0; i <= 4; ++i) {
    node->setCode(code(i));
    ASSERT_TRUE(built(node));
    graph.update(0.1);
    ASSERT_EQ(x(node), float(i));
  }
  // The other's, and the last two.
  EXPECT_EQ(compiledOnes(), 3u);
  EXPECT_EQ(x(other), 0.0f);
  graph.stop();
}

// An exported project: what was compiled is there, and nothing to compile with.
TEST_F(PhantomPointCodeTest, WhatWasCompiledNeedsNoCompiler) {
  const std::string code =
      "void main(inout Point p, float by = 3) { p.position.x += by; }";
  {
    auto *node = add(code, 2);
    ASSERT_TRUE(built(node));
    node->findInput("by")->setValue(PhVariant(5.0));
    PhArchive saved = PhGraphArchive::saveNode(*node);
    graph.graph().removeNode(node);
    removeCompiler();
    auto again = PhGraphArchive::createNode(saved);
    ASSERT_TRUE(again);
    EXPECT_EQ(pins(*again), (Names{"points:points", "reset:exec",
                                   ">points:points", "by:number"}));
    auto *raw =
        static_cast<PhPointCodeNode *>(graph.graph().addNode(std::move(again)));
    EXPECT_TRUE(built(raw));
    graph.start();
    graph.update(0.1);
    EXPECT_EQ(x(raw, 1), 5.0f) << raw->status().message;
    // Code nobody compiled.
    raw->setCode("void main(inout Point p) { p.position.x = 9; }");
    EXPECT_TRUE(built(raw));
    graph.update(0.1);
    EXPECT_EQ(x(raw, 1), 5.0f);
    EXPECT_EQ(raw->status().message,
              "Not compiled: that needs the Shader Graph plugin");
    graph.stop();
    addCompiler();
    // The plugin is there now.
    PhPointCode::buildAll();
    EXPECT_TRUE(built(raw));
    graph.start();
    graph.update(0.1);
    EXPECT_EQ(x(raw, 1), 9.0f) << raw->status().message;
    graph.stop();
  }
}

TEST_F(PhantomPointCodeTest, AnExportHasWhatWasCompiled) {
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(project.path), "Show"));
  ASSERT_TRUE(
      engine.openProject(PhFilePath::toUtf8(project.path / "phantom.toml")));
  const auto save = [&](const char *name, const std::string &code) {
    PhGraph drawing;
    auto node = std::make_shared<PhPointCodeNode>();
    node->setCode(code);
    drawing.addNode(std::move(node));
    const PhArchive file = PhArchive::object(
        {{"__type", "Holder"}, {"graph", PhGraphArchive::saveGraph(drawing)}});
    std::ofstream(project.path / "assets" / name)
        << file.dump(PhArchive::Format::YAML);
  };
  save("Good.prefab", "void main(inout Point p) { p.size = 2; }");
  // Compiled for a graph that is open, which the export does not count on.
  auto *open = add("void main(inout Point p) { p.size = 2; }", 1);
  ASSERT_TRUE(built(open));
  engine.getSubsystem<PhResourceServer>().waitForLoads(60s);
  std::error_code error;
  fs::remove_all(shaders(), error);
  const PhExportReport good = phPlanExport();
  EXPECT_TRUE(good.errors.empty()) << ::testing::PrintToString(good.errors);
  EXPECT_EQ(compiledOnes(), 1u);

  save("Broken.prefab", "void main(inout Point p) { p.size = none; }");
  const PhExportReport bad = phPlanExport();
  ASSERT_EQ(bad.errors.size(), 1u) << ::testing::PrintToString(bad.errors);
  EXPECT_NE(bad.errors[0].find("Broken"), std::string::npos) << bad.errors[0];
  EXPECT_NE(bad.errors[0].find("Line 1"), std::string::npos) << bad.errors[0];
  engine.closeProject();
}
