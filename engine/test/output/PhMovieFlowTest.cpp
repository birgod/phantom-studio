// A Scene Flow rendered into a movie: its states are on in the very frame they
// are asked for, however long they take to be read.

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "codec/PhCodecs.hpp"
#include "gpu/PhGpuServer.hpp"
#include "graph/PhGraph.hpp"
#include "os/PhFilePath.hpp"
#include "output/PhMovieRender.hpp"
#include "output/PhMovieRenderServer.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhProgramLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/graph/PhSceneFlow.hpp"
#include "scene/graph/nodes/states/PhSceneFlowNodes.hpp"
#include "PhProject.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
constexpr int kSize = 32;

// What a writer is given, kept.
class MemoryCodec : public PhMovieCodecInterface {
public:
  mutable PhMovieFormat format;
  mutable std::vector<std::vector<uint8_t>> frames;

  const char *name() const override { return "Memory"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> kExtensions{"memory"};
    return kExtensions;
  }
  bool accept(const fs::path &, PhMovieFormat &, std::string &) const override {
    return true;
  }
  std::unique_ptr<PhMovieWriter> create(const fs::path &,
                                        const PhMovieFormat &given,
                                        std::string &) const override {
    format = given;
    frames.clear();
    return std::make_unique<Writer>(*this);
  }

private:
  class Writer : public PhMovieWriter {
  public:
    explicit Writer(const MemoryCodec &codec) : _codec(codec) {}
    bool writeFrame(const uint8_t *rgba) override {
      const auto &format = _codec.format;
      _codec.frames.emplace_back(rgba, rgba + size_t(format.width) *
                                                  format.height *
                                                  phMovieBytesPerPixel(format));
      return true;
    }
    bool writeSound(const float *, int) override { return true; }
    bool finish() override { return true; }
    std::string error() const override { return {}; }

  private:
    const MemoryCodec &_codec;
  };
};

class PhMovieFlowTest : public ::testing::Test {
protected:
  void SetUp() override {
    PhEngineConfig config = PhEngineConfig::fromEnvironment();
    config.sceneThreads = false;
    if (!engine.initialize(config))
      GTEST_SKIP() << "engine init failed";
    if (!engine.getSubsystem<PhGpuServer>().device())
      GTEST_SKIP() << "no GPU";
    codec = std::make_shared<MemoryCodec>();
    PhMovieCodecs().add(codec);
    root = fs::temp_directory_path() /
           (std::string("PhMovieFlowTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root)), nullptr);
    makeCanvas("Red", kSize, [](PhLayer &layer) {
      layer.getComponent<PhRendererLayerComponent>()->setTint(
          {1.0f, 0.0f, 0.0f, 1.0f});
    });
    makeCanvas("Blue", kSize, [](PhLayer &layer) {
      layer.getComponent<PhRendererLayerComponent>()->setTint(
          {0.0f, 0.0f, 1.0f, 1.0f});
    });
    settings.scenes = {path("Flow")};
    settings.file = "show.memory";
    settings.frameRate = PhFrameRatio{10, 1};
    settings.duration = 1.5;
  }
  void TearDown() override {
    if (codec) {
      PhMovieCodecs().remove("Memory");
      scenes().closeAllScenes();
      engine.closeProject();
      std::error_code ignored;
      fs::remove_all(root, ignored);
    }
    engine.finalize();
  }

  PhSceneServer &scenes() { return engine.getSubsystem<PhSceneServer>(); }
  PhAssetServer &assets() { return engine.getSubsystem<PhAssetServer>(); }
  std::string path(const std::string &name) const {
    return PhFilePath::toUtf8(root / "assets" / (name + ".asset"));
  }
  std::string assetId(const std::string &name) {
    return assets().assetByPath(path(name)).id;
  }
  // Each in its file, and closed.
  void make(const std::string &name, const std::string &type,
            const std::function<void(PhScene &)> &fill) {
    ASSERT_TRUE(assets().createAsset(type, path(name)));
    const std::string id = scenes().openSceneAsset(path(name));
    ASSERT_FALSE(id.empty());
    scenes().findRuntimeForSceneId(id)->runTaskSync(fill);
    ASSERT_TRUE(scenes().saveSceneAsset(path(name)));
    ASSERT_TRUE(scenes().unregisterScene(path(name)));
  }
  // With one layer all over it.
  void makeCanvas(const std::string &name, int width,
                  const std::function<void(PhLayer &)> &fill) {
    make(name, "SceneComposite", [&](PhScene &scene) {
      auto *canvas =
          dynamic_cast<PhSceneComposite &>(scene).rootLayer()->addChild(
              std::make_unique<PhLayer>("Canvas"));
      canvas->setSize({float(width), float(kSize)});
      canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
      auto *layer = canvas->addChild(std::make_unique<PhLayer>("Layer"));
      layer->setSize(canvas->size());
      layer->addComponent(std::make_shared<PhRendererLayerComponent>());
      fill(*layer);
    });
  }
  // Red, and after half a second blue, which takes so long to take over.
  void makeFlow(double seconds,
                const std::function<void(PhSceneFlow &)> &also = {}) {
    make("Flow", "SceneFlow", [&](PhScene &scene) {
      auto &flow = dynamic_cast<PhSceneFlow &>(scene);
      PhGraph &graph = flow.graph();
      PhSceneStateNode *one = nullptr;
      for (PhGraphNode *node : graph.nodes())
        if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
          one = state;
      one->setName("One");
      one->setScenes({assetId("Red")});
      auto *two =
          dynamic_cast<PhSceneStateNode *>(graph.createNode("SceneStateNode"));
      two->setName("Two");
      two->setScenes({assetId("Blue")});
      auto *way = addWay(graph, one, two, 0.5);
      way->setTransition(seconds > 0.0 ? PhTransition::Crossfade
                                       : PhTransition::Cut);
      way->setDuration(seconds);
      way->setEasing(PhTweenEasing::Linear);
      if (also)
        also(flow);
    });
  }
  static PhSceneTransitionNode *addWay(PhGraph &graph, PhSceneStateNode *from,
                                       PhSceneStateNode *to, double after) {
    auto *way = dynamic_cast<PhSceneTransitionNode *>(
        graph.createNode("SceneTransitionNode"));
    way->setWhen(PhSceneTransitionWhen::After);
    way->setSeconds(after);
    EXPECT_TRUE(graph.connectByPortNames(from, "onward", way, "from"));
    EXPECT_TRUE(graph.connectByPortNames(way, "to", to, "enter"));
    return way;
  }

  // The middle of a frame: how red and how blue.
  struct Pixel {
    double red, blue;
  };
  Pixel at(size_t frame) const {
    const auto &format = codec->format;
    const size_t i =
        (size_t(format.height) / 2 * format.width + format.width / 2) * 4;
    return {codec->frames.at(frame)[i] / 255.0,
            codec->frames.at(frame)[i + 2] / 255.0};
  }

  PhEngine &engine = PhEngine::instance();
  PhMovieRenderSettings settings;
  std::shared_ptr<MemoryCodec> codec;
  fs::path root;
};

TEST_F(PhMovieFlowTest, EachStateIsOnInTheFrameItIsAskedFor) {
  makeFlow(0.4);
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  EXPECT_EQ(codec->format.width, kSize);
  ASSERT_EQ(codec->frames.size(), 15u);
  // The first frame is a tenth of a second in.
  for (const size_t i : {0u, 3u, 4u}) {
    EXPECT_GT(at(i).red, 0.98) << i;
    EXPECT_LT(at(i).blue, 0.02) << i;
  }
  for (size_t i = 5; i < 8; ++i) {
    const double done = double(i - 4) / 4.0;
    EXPECT_NEAR(at(i).red, 1.0 - done, 0.02) << i;
    EXPECT_NEAR(at(i).blue, done, 0.02) << i;
  }
  for (const size_t i : {8u, 9u, 14u}) {
    EXPECT_LT(at(i).red, 0.02) << i;
    EXPECT_GT(at(i).blue, 0.98) << i;
  }
}

// Of a show with a canvas of its own, that one is what is rendered.
TEST_F(PhMovieFlowTest, TheCanvasThatShowsItIsTheMovies) {
  makeCanvas("Wall", 2 * kSize, [](PhLayer &layer) {
    layer.addComponent(std::make_shared<PhProgramLayerComponent>());
  });
  makeFlow(0.0, [&](PhSceneFlow &flow) {
    auto *always =
        dynamic_cast<PhAlwaysOnNode *>(flow.graph().createNode("AlwaysOnNode"));
    always->setScenes({assetId("Wall")});
  });
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  EXPECT_EQ(codec->format.width, 2 * kSize);
  ASSERT_EQ(codec->frames.size(), 15u);
  EXPECT_GT(at(0).red, 0.98);
  EXPECT_GT(at(3).red, 0.98);
  EXPECT_GT(at(4).blue, 0.98) << "cut in that frame";
  EXPECT_LT(at(4).red, 0.02);
}

// Each of whose states is a flow, which has one of its own on at once.
TEST_F(PhMovieFlowTest, AFlowWithinAFlowLosesNoFrame) {
  for (const auto &[name, scene] :
       {std::pair{"First", "Red"}, std::pair{"Second", "Blue"}})
    make(name, "SceneFlow", [&](PhScene &made) {
      for (PhGraphNode *node :
           dynamic_cast<PhSceneFlow &>(made).graph().nodes())
        if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
          state->setScenes({assetId(scene)});
    });
  makeFlow(0.0, [&](PhSceneFlow &flow) {
    for (PhGraphNode *node : flow.graph().nodes())
      if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
        state->setScenes(
            {assetId(state->name() == "One" ? "First" : "Second")});
  });
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  ASSERT_EQ(codec->frames.size(), 15u);
  EXPECT_EQ(codec->format.width, kSize);
  EXPECT_GT(at(0).red, 0.98);
  EXPECT_GT(at(3).red, 0.98);
  EXPECT_GT(at(4).blue, 0.98) << "cut in that frame";
  EXPECT_LT(at(4).red, 0.02);
}

TEST_F(PhMovieFlowTest, StatesThatLeadToEachOtherAtOnceTakeAFrameEach) {
  makeFlow(0.0, [&](PhSceneFlow &flow) {
    std::vector<PhSceneStateNode *> states;
    for (PhGraphNode *node : flow.graph().nodes()) {
      if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
        states.push_back(state);
      if (auto *way = dynamic_cast<PhSceneTransitionNode *>(node))
        way->setSeconds(0.0);
    }
    ASSERT_EQ(states.size(), 2u);
    addWay(flow.graph(), states[1], states[0], 0.0);
  });
  settings.duration = 0.6;
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  ASSERT_EQ(codec->frames.size(), 6u);
  for (size_t i = 1; i < 6; ++i)
    EXPECT_NE(at(i).red > 0.5, at(i - 1).red > 0.5) << i;
}

TEST_F(PhMovieFlowTest, WithoutAPictureItSaysSo) {
  make("Flow", "SceneFlow", [](PhScene &scene) { scene.setName("Empty"); });
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Error);
  EXPECT_NE(result.message.find("has no canvas and no camera"),
            std::string::npos)
      << result.message;
}

TEST_F(PhMovieFlowTest, AnOpenFlowIsOfferedToBeRendered) {
  makeFlow(0.0);
  const auto &renders = engine.getSubsystem<PhMovieRenderServer>();
  ASSERT_FALSE(scenes().openSceneAsset(path("Flow")).empty());
  engine.update();
  auto views = renders.views(path("Flow"));
  ASSERT_EQ(views.size(), 1u);
  EXPECT_TRUE(views[0].id.empty());
  EXPECT_EQ(views[0].name, "Program");
  EXPECT_EQ(views[0].width, 1920) << "nothing of it is open to tell";
  ASSERT_FALSE(scenes().openSceneAsset(path("Blue")).empty());
  engine.update();
  views = renders.views(path("Flow"));
  ASSERT_EQ(views.size(), 1u);
  EXPECT_EQ(views[0].width, kSize);
  EXPECT_GT(renders.settingsFor(path("Flow")).duration, 0.0);
}

} // namespace
