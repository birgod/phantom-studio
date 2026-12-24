#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "tvgPaint.h"
#include "tvgScene.h"
#include "tvgShape.h"
#include <gtest/gtest.h>
#include <thorvg.h>
#include <thorvg_lottie.h>

// What conan/recipes/thorvg changes in ThorVG, which every new version of it
// has to keep: a Lottie file comes from anywhere, and the expressions and the
// numbers in it may neither stop the application nor take it down.
//
// No test asks for more than some MB even where nothing is limited.

namespace {

// A bar of 100 x 20 in the middle of 200 x 200, turned by an expression. The
// angle without one is 0.
std::string bar(const std::string &name, const std::string &expression) {
  std::string quoted;
  for (char c : expression) {
    if (c == '"' || c == '\\')
      quoted += '\\';
    quoted += c;
  }
  const std::string turn =
      expression.empty() ? "" : R"(,"x":"var $bm_rt; )" + quoted + '"';
  return R"({"ty":4,"nm":")" + name +
         R"(","ip":0,"op":60,"st":0,"sr":1,"ks":{"r":{"a":0,"k":0)" + turn +
         R"(},"p":{"a":0,"k":[100,100,0]}},"shapes":[{"ty":"gr","it":[)"
         R"({"ty":"rc","d":1,"s":{"a":0,"k":[100,20]},"p":{"a":0,"k":[0,0]},"r":{"a":0,"k":0}},)"
         R"({"ty":"fl","c":{"a":0,"k":[1,0,0,1]},"o":{"a":0,"k":100}},{"ty":"tr"}]}]})";
}

std::string file(const std::string &layers) {
  return R"({"v":"5.7.0","fr":30,"ip":0,"op":60,"w":200,"h":200,"layers":[)" +
         layers + "]}";
}

// Plays a file and measures its shapes, in the order they are found in.
class Player {
public:
  explicit Player(const std::string &json)
      : m_animation(tvg::LottieAnimation::gen()) {
    m_loads = m_animation->picture()->load(json.data(), uint32_t(json.size()),
                                           "lottie+json", nullptr,
                                           true) == tvg::Result::Success;
    if (!m_loads)
      return;
    const std::unique_ptr<tvg::Accessor> accessor(tvg::Accessor::gen());
    accessor->set(
        m_animation->picture(),
        [this](const tvg::Paint *paint, void *) {
          if (paint->type() == tvg::Type::Scene)
            m_root = const_cast<tvg::Paint *>(paint);
          return m_root == nullptr;
        },
        nullptr);
  }

  bool loads() const { return m_loads && m_root; }
  uint32_t abandoned() const { return m_animation->abandonedExpressions(); }

  struct Shape {
    float angle = 0.f; // of its first edge, 0 to 180
    size_t points = 0;
  };

  std::vector<Shape> at(float frame) {
    m_animation->frame(frame);
    std::vector<Shape> shapes;
    walk(m_root, tvg::Matrix{1, 0, 0, 0, 1, 0, 0, 0, 1}, shapes);
    return shapes;
  }

  float angle(float frame, size_t shape = 0) {
    const auto shapes = at(frame);
    return shape < shapes.size() ? shapes[shape].angle : -1.f;
  }

private:
  static void walk(tvg::Paint *paint, const tvg::Matrix &parent,
                   std::vector<Shape> &shapes) {
    const tvg::Matrix m = parent * paint->transform();
    if (paint->type() == tvg::Type::Scene) {
      for (auto *child :
           tvg::to<::SceneImpl>(static_cast<tvg::Scene *>(paint))->paints)
        walk(child, m, shapes);
    } else if (paint->type() == tvg::Type::Shape) {
      const auto &points =
          tvg::to<tvg::ShapeImpl>(static_cast<tvg::Shape *>(paint))
              ->rs.path.pts;
      Shape shape{.points = points.count};
      // The edge along the bar is the longer one of the first two.
      if (points.count > 2) {
        const auto a = points[0] * m, b = points[1] * m, c = points[2] * m;
        const float ab = std::hypot(b.x - a.x, b.y - a.y),
                    bc = std::hypot(c.x - b.x, c.y - b.y);
        const float angle = ab > bc ? std::atan2(b.y - a.y, b.x - a.x)
                                    : std::atan2(c.y - b.y, c.x - b.x);
        shape.angle = std::fmod(angle * 57.29578f + 360.005f, 180.f) - .005f;
      }
      shapes.push_back(shape);
    }
  }

  std::unique_ptr<tvg::LottieAnimation> m_animation;
  tvg::Paint *m_root = nullptr;
  bool m_loads = false;
};

class PhLottieExpressionTest : public ::testing::Test {
protected:
  // Without workers, as the engine plays them.
  void SetUp() override {
    ASSERT_EQ(tvg::Initializer::init(0), tvg::Result::Success);
  }
  void TearDown() override { tvg::Initializer::term(); }
};

} // namespace

TEST_F(PhLottieExpressionTest, AnExpressionTurnsAShape) {
  Player player(file(bar("a", "$bm_rt = time * 90;")));
  ASSERT_TRUE(player.loads());
  EXPECT_NEAR(player.angle(15), 45.f, .1f);
  EXPECT_NEAR(player.angle(30), 90.f, .1f);
}

TEST_F(PhLottieExpressionTest, WhatDoesNotEndIsLeftAndTheRestGoesOn) {
  for (const std::string endless : {
           "while(true){}",
           "for(var i=0;i<10;i--){}",
           "while(true){try{while(true){}}catch(e){}finally{continue;}}",
           "function f(n){return n<2?n:f(n-1)+f(n-2);} $bm_rt=f(60);",
           "function f(){try{f();}catch(e){f();}} f(); $bm_rt=1;",
           "$bm_rt={get 0(){while(true){}}};",
           "Array.prototype.indexOf.call({length:4294967295},1); $bm_rt=1;",
       }) {
    SCOPED_TRACE(endless);
    Player player(
        file(bar("a", endless) + "," + bar("b", "$bm_rt = time * 90;")));
    ASSERT_TRUE(player.loads());
    // The last layer is drawn first.
    EXPECT_NEAR(player.angle(15, 0), 45.f, .1f);
    EXPECT_NEAR(player.angle(15, 1), 0.f, .1f);
    EXPECT_NEAR(player.angle(30, 0), 90.f, .1f);
    EXPECT_EQ(player.abandoned(), 1u);
  }
}

TEST_F(PhLottieExpressionTest, WhatGoesTooDeepOrTakesTooMuchIsLeft) {
  for (const std::string greedy : {
           "function f(x){return f(x+1)+1;} $bm_rt=f(0);",
           "var a=[]; while(true){a.push('x'+a.length);}",
           "var s='abcdefgh'; while(true){s=s+s;}",
       }) {
    SCOPED_TRACE(greedy);
    Player player(
        file(bar("a", greedy) + "," + bar("b", "$bm_rt = time * 90;")));
    ASSERT_TRUE(player.loads());
    EXPECT_NEAR(player.angle(15, 0), 45.f, .1f);
    EXPECT_NEAR(player.angle(15, 1), 0.f, .1f);
  }
}

TEST_F(PhLottieExpressionTest, AFileFullOfEndlessOnesIsDoneWithSoon) {
  std::string layers = bar("good", "");
  for (int i = 0; i < 300; ++i)
    layers += "," + bar("a", "while(true){}");
  Player player(file(layers));
  ASSERT_TRUE(player.loads());
  EXPECT_EQ(player.at(15).size(), 301u);
  EXPECT_LE(player.abandoned(), 8u);
}

TEST_F(PhLottieExpressionTest, AnOrdinaryLoopIsNotLeft) {
  Player player(file(
      bar("a", "var s=0; for(var i=0;i<20000;i++){s+=1;} $bm_rt = s/1000;")));
  ASSERT_TRUE(player.loads());
  EXPECT_NEAR(player.angle(15), 20.f, .1f);
  EXPECT_EQ(player.abandoned(), 0u);
}

TEST_F(PhLottieExpressionTest, MistakesLeaveThePropertyAsItIs) {
  for (const std::string mistake : {
           "$bm_rt = wiggle();",
           "$bm_rt = thisLayer;",
           "$bm_rt = valueAtTime;",
           "$bm_rt = $bm_sum(value, undefined);",
           "$bm_rt = $bm_mul(thisComp.layer('a').nothing, 2);",
           "$bm_rt = thisComp.layer(1)(1);",
           "$bm_rt = loopOut('cycle', 99);",
           "$bm_rt = valueAtTime(0/0);",
           "$bm_rt = 1/0;",
           "$bm_rt = null;",
       }) {
    SCOPED_TRACE(mistake);
    Player player(file(bar("a", mistake)));
    ASSERT_TRUE(player.loads());
    EXPECT_NEAR(player.angle(15), 0.f, .1f);
    EXPECT_NEAR(player.angle(30), 0.f, .1f);
  }
}

TEST_F(PhLottieExpressionTest, ALayerIsFoundByAJapaneseName) {
  const std::string name = "\xE5\x88\xA5\xE3\x81\xAE\xE3\x83\xAC\xE3\x82\xA4"
                           "\xE3\x83\xA4\xE3\x83\xBC";
  Player player(file(bar("a", "$bm_rt = $bm_sum(thisComp.layer('" + name +
                                  "').transform.position[0], -70);") +
                     "," + bar(name, "")));
  ASSERT_TRUE(player.loads());
  EXPECT_NEAR(player.angle(15, 1), 30.f, .1f);
}

TEST_F(PhLottieExpressionTest, AFrameIsTheSameWhateverWasShownBefore) {
  const std::string json = file(bar("a", "$bm_rt = $bm_mul(random(), 180);") +
                                "," + bar("b", "$bm_rt = wiggle(3, 90);"));
  Player forwards(json), backwards(json);
  ASSERT_TRUE(forwards.loads() && backwards.loads());
  std::vector<std::vector<Player::Shape>> seen;
  for (int i = 0; i < 20; ++i)
    seen.push_back(forwards.at(float(i * 3)));
  for (int i = 19; i >= 0; --i) {
    const auto again = backwards.at(float(i * 3));
    ASSERT_EQ(again.size(), 2u);
    EXPECT_EQ(again[0].angle, seen[i][0].angle);
    EXPECT_EQ(again[1].angle, seen[i][1].angle);
  }
  EXPECT_NE(seen[1][1].angle, seen[2][1].angle);
}

TEST_F(PhLottieExpressionTest, AFileKnowsNothingOfAnother) {
  Player first(file(bar("a", "left = 40; $bm_rt = left;")));
  ASSERT_TRUE(first.loads());
  EXPECT_NEAR(first.angle(15), 40.f, .1f);
  Player second(
      file(bar("a", "$bm_rt = typeof left == 'undefined' ? 10 : 80;")));
  ASSERT_TRUE(second.loads());
  EXPECT_NEAR(second.angle(15), 10.f, .1f);
}

TEST_F(PhLottieExpressionTest, ThreadsMayPlayAtTheSameTime) {
  const std::string json =
      file(bar("a", "$bm_rt = time * 90;") + "," + bar("b", "while(true){}"));
  std::vector<int> wrong(4, 0);
  std::vector<std::thread> threads;
  for (int &count : wrong)
    threads.emplace_back([&json, &count] {
      for (int i = 0; i < 10; ++i) {
        Player player(json);
        count += !player.loads() || std::abs(player.angle(15, 1) - 45.f) > .1f;
      }
    });
  for (auto &thread : threads)
    thread.join();
  EXPECT_EQ(wrong, std::vector<int>(4, 0));
}

TEST_F(PhLottieExpressionTest, CountsInAFileAreLimited) {
  const auto layer = [](const std::string &shapes) {
    return file(
        R"({"ty":4,"nm":"a","ip":0,"op":60,"st":0,"sr":1,"ks":{},"shapes":[)" +
        shapes + "]}");
  };
  const std::string fill =
      R"({"ty":"fl","c":{"a":0,"k":[1,0,0,1]},"o":{"a":0,"k":100}})";

  Player star(layer(
      R"({"ty":"sr","sy":1,"d":1,"pt":{"a":0,"k":100000},"p":{"a":0,"k":[0,0]},"r":{"a":0,"k":0},)"
      R"("ir":{"a":0,"k":20},"is":{"a":0,"k":0},"or":{"a":0,"k":50},"os":{"a":0,"k":0}},)" +
      fill));
  ASSERT_TRUE(star.loads());
  const auto shapes = star.at(15);
  ASSERT_EQ(shapes.size(), 1u);
  EXPECT_GT(shapes[0].points, 10000u);
  EXPECT_LE(shapes[0].points, 20002u);

  Player copies(layer(
      R"({"ty":"rc","d":1,"s":{"a":0,"k":[9,9]},"p":{"a":0,"k":[0,0]},"r":{"a":0,"k":0}},)" +
      fill +
      R"(,{"ty":"rp","c":{"a":0,"k":12000},"o":{"a":0,"k":0},"m":1,"tr":{"p":{"a":0,"k":[1,0]}}})"));
  ASSERT_TRUE(copies.loads());
  EXPECT_EQ(copies.at(15).size(), 10000u);
}
