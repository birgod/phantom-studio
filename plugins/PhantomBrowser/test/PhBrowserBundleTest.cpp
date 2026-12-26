#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <input/PhTextInput.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/texture/PhMediaTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#if defined(__linux__) || defined(__APPLE__)
#include <csignal>

#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <libproc.h>
#endif

// Pages of a project, shown by the browser of the built bundle. Nothing here
// goes to the internet.

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = 60s) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

class PhBrowserBundleTest : public ::testing::Test {
protected:
  static bool engineReady;
  static bool pluginReady;
  static fs::path root;

  static void SetUpTestSuite() {
    // One of its own, as more than one of these may run at a time.
    root = fs::temp_directory_path() /
           ("ph-browser-bundle-test-" + std::to_string(std::random_device{}()));
    fs::create_directories(root / "assets" / "lib");
    PhFilePath::setProjectRoot(root);
    PhFilePath::setAssetsRoot(root / "assets");
    PhFilePath::setLocalRoot(root / "local");
    engineReady = PhEngine::instance().initialize();
    if (engineReady)
      pluginReady =
          PhEngine::instance().getSubsystem<PhPluginServer>().loadBundle(
              PH_BROWSER_BUNDLE) != nullptr;
  }
  static void TearDownTestSuite() {
    if (engineReady)
      PhEngine::instance().finalize();
    PhFilePath::setLocalRoot({});
    PhFilePath::setAssetsRoot({});
    PhFilePath::setProjectRoot({});
    std::error_code error;
    fs::remove_all(root, error);
  }

  // Whether kForm is in the picture, by its green corner.
  bool isDrawn() const {
    const PhVideoFrame now = page->frame();
    if (!now.isValid() || now.width != 400 || now.height != 300)
      return false;
    const uint8_t *at = now.planeData[0] + (290 * now.width + 390) * 4;
    return at[0] < 40 && at[1] > 200 && at[2] < 40;
  }

  // A page asset, and what is asked of it.
  struct Page {
    std::shared_ptr<PhDeviceResource> asset;
    bool shown = false;

    Page() {
      PhTypeInfo *type = PhTypeRegistry::findType("WebBrowserResource");
      if (!type)
        return;
      asset = PhVariantCast::convert<std::shared_ptr<PhDeviceResource>>(
                  type->create())
                  .value_or(nullptr);
      set("width", 64);
      set("height", 48);
    }
    ~Page() { hide(); }

    void set(const char *property, const PhVariant &value) {
      EXPECT_TRUE(asset->setProperty(property, value)) << property;
    }
    std::string title() const { return asset->getProperty("title").toString(); }
    PhDiagnostic status() const { return asset->status(); }

    void show(const std::string &url) {
      set("url", url);
      if (!shown)
        asset->enable();
      shown = true;
    }
    void hide() {
      if (shown)
        asset->disable();
      shown = false;
    }

    PhVideoFrame frame() const {
      const auto source = asset->findService<PhMediaService>()->openSource();
      return source ? source->acquireFrame() : PhVideoFrame{};
    }
    // The pixel in the middle, as 0xRRGGBBAA; 0 without a picture.
    uint32_t middle() const {
      const PhVideoFrame now = frame();
      if (!now.isValid())
        return 0;
      const uint8_t *at =
          now.planeData[0] +
          (static_cast<size_t>(now.height / 2) * now.width + now.width / 2) * 4;
      return (uint32_t{at[0]} << 24) | (uint32_t{at[1]} << 16) |
             (uint32_t{at[2]} << 8) | at[3];
    }
    bool becomes(uint32_t colour) const {
      return waitFor([&] { return middle() == colour; });
    }
    bool becomes(PhSeverity severity) const {
      return waitFor([&] { return status().severity == severity; });
    }
  };

  void SetUp() override {
    if (!engineReady)
      GTEST_SKIP() << "engine init failed";
    ASSERT_TRUE(pluginReady);
    page = std::make_unique<Page>();
    ASSERT_NE(page->asset, nullptr);
  }
  void TearDown() override { page.reset(); }

  static void write(const std::string &name, const std::string &content) {
    std::ofstream(root / "assets" / name, std::ios::binary) << content;
  }
  // A page that is one colour, in the way CSS writes it.
  static std::string coloured(const std::string &colour) {
    return "<!doctype html><style>html{background:" + colour +
           "}</style><title>" + colour + "</title>";
  }

  std::unique_ptr<Page> page;
};

bool PhBrowserBundleTest::engineReady = false;
bool PhBrowserBundleTest::pluginReady = false;
fs::path PhBrowserBundleTest::root;

} // namespace

TEST_F(PhBrowserBundleTest, AProjectsPageIsAPicture) {
  write("red.html", coloured("#ff0000"));
  page->show("assets://red.html");
  ASSERT_TRUE(page->becomes(0xff0000ffu)) << page->status().message;
  EXPECT_EQ(page->frame().width, 64);
  EXPECT_EQ(page->frame().height, 48);
  EXPECT_TRUE(waitFor([&] { return page->title() == "#ff0000"; }));
  EXPECT_TRUE(page->becomes(PhSeverity::Ok)) << page->status().message;
}

TEST_F(PhBrowserBundleTest, ItsBackgroundCanBeSeenThrough) {
  write("half.html", coloured("rgba(255,0,0,0.5)"));
  page->set("transparent", true);
  page->show("assets://half.html");
  EXPECT_TRUE(page->becomes(0xff000080u)) << std::hex << page->middle();
  page->set("transparent", false);
  // Over white.
  EXPECT_TRUE(waitFor([&] {
    const uint32_t now = page->middle();
    return (now >> 24) == 255 && (now & 255) == 255 &&
           std::abs(static_cast<int>((now >> 16) & 255) - 127) <= 1;
  })) << std::hex
      << page->middle();
}

TEST_F(PhBrowserBundleTest, TheSizeFollowsWithoutLoadingItAgain) {
  write("size.html",
        "<!doctype html><title>-</title><script>let n=0;const f=()=>{"
        "document.title=innerWidth+'x'+innerHeight+'@'+devicePixelRatio+' '+"
        "(++n);};f();onresize=f</script>");
  page->show("assets://size.html");
  ASSERT_TRUE(waitFor([&] { return page->title() == "64x48@1 1"; }))
      << page->title();
  // As when it is dragged.
  for (int width = 65; width <= 200; ++width)
    page->set("width", width);
  EXPECT_TRUE(waitFor([&] { return page->frame().width == 200; }));
  EXPECT_TRUE(waitFor([&] { return page->title().starts_with("200x48@1 "); }))
      << page->title();
  EXPECT_FALSE(page->title().ends_with("@1 1"));
  page->set("scale", 2.0f);
  EXPECT_TRUE(waitFor([&] { return page->title().starts_with("100x24@2 "); }))
      << page->title();
  EXPECT_EQ(page->frame().width, 200);
}

TEST_F(PhBrowserBundleTest, APageUsesWhatIsInTheAssetsAndNothingElse) {
  write("lib/m.mjs", "export const word = 'module';");
  write("lib/d.json", "{\"n\": 42}");
  std::ofstream(root / "secret.txt") << "secret";
  write("uses.html",
        "<!doctype html><script type=module>import {word} from './lib/m.mjs';"
        "const d=await (await fetch('lib/d.json')).json();"
        "const s=await fetch('%2e%2e%2fsecret.txt');"
        "const r=await fetch('lib/d.json',{headers:{Range:'bytes=1-3'}});"
        "document.title=[word,d.n,s.status,r.status,await r.text()].join(' ');"
        "</script>");
  page->show("assets://uses.html");
  EXPECT_TRUE(waitFor([&] { return page->title().starts_with("module"); }))
      << page->title();
  EXPECT_EQ(page->title(), "module 42 404 206 \"n\"");
}

TEST_F(PhBrowserBundleTest, APageInAFolderFindsWhatIsBesideIt) {
  write("lib/beside.css", "html{background:#00ff00}");
  write("lib/inside.html",
        "<!doctype html><link rel=stylesheet href=beside.css>");
  page->show("assets://lib/inside.html");
  EXPECT_TRUE(page->becomes(0x00ff00ffu)) << std::hex << page->middle();
}

TEST_F(PhBrowserBundleTest, ItIsLoadedAgainWhenAFileItUsesChanges) {
  write("style.css", "html{background:#00ff00}");
  write("styled.html", "<!doctype html><link rel=stylesheet href=style.css>");
  page->show("assets://styled.html");
  ASSERT_TRUE(page->becomes(0x00ff00ffu));
  std::this_thread::sleep_for(50ms); // another time on the file
  write("style.css", "html{background:#0000ff}");
  EXPECT_TRUE(page->becomes(0x0000ffffu));
}

TEST_F(PhBrowserBundleTest, WhatDoesNotLoadIsSaidAndTriedAgain) {
  const auto serve = [](PhHttpServer &server, uint16_t port) {
    server.get("/",
               [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
                 reply.set(200, coloured("#ff00ff"), "text/html");
               });
    return server.start(PhEndpoint(PhIpAddress::loopback(), port));
  };
  // A port nothing listens on, as far as anyone can know: one just let go.
  uint16_t port = 0;
  {
    PhHttpServer server;
    ASSERT_TRUE(serve(server, 0));
    port = server.port();
  }
  page->show("127.0.0.1:" + std::to_string(port) + "/");
  ASSERT_TRUE(page->becomes(PhSeverity::Error));
  EXPECT_NE(page->status().message.find("could not be loaded"),
            std::string::npos)
      << page->status().message;

  PhHttpServer server;
  if (!serve(server, port))
    GTEST_SKIP() << "someone else took the port";
  EXPECT_TRUE(page->becomes(0xff00ffffu)) << page->status().message;
}

TEST_F(PhBrowserBundleTest, NothingIsShownBeforeThePageIs) {
  // Every picture there is until it has the page's colour.
  const auto before = [](const Page &shown, uint32_t colour) {
    std::set<std::string> seen;
    EXPECT_TRUE(waitFor(
        [&] {
          const uint32_t now = shown.middle();
          if (now != 0 && now != colour)
            seen.insert(std::format("{:08x}", now));
          return now == colour;
        },
        10s))
        << shown.status().message;
    std::string all;
    for (const auto &each : seen)
      all += each + " ";
    return all;
  };
  std::atomic<int> asked = 0;
  PhHttpServer server;
  server.get("/slow",
             [&](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               ++asked;
               std::this_thread::sleep_for(300ms);
               reply.set(200, coloured("#00ff00"), "text/html");
             });
  // There, and with nothing to draw until its script is.
  server.get(
      "/late", [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
        reply.set(200,
                  "<!doctype html><style>html{background:#0000ff}</style>"
                  "<script src=/script></script>",
                  "text/html");
      });
  server.get("/script",
             [](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               std::this_thread::sleep_for(300ms);
               reply.set(200, "", "text/javascript");
             });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const std::string at = "127.0.0.1:" + std::to_string(server.port());

  page->show(at + "/slow");
  EXPECT_EQ(before(*page, 0x00ff00ffu), "");
  EXPECT_EQ(asked, 1);
  Page late;
  late.show(at + "/late");
  EXPECT_EQ(before(late, 0x0000ffffu), "");
  // One from the project, which is there at once.
  write("quick.html", coloured("#ff0000"));
  for (int i = 0; i < 20; ++i) {
    Page quick;
    quick.show("assets://quick.html");
    EXPECT_EQ(before(quick, 0xff0000ffu), "");
  }
  // A browser made anew for a page goes on with the picture there was.
  page->set("transparent", true);
  EXPECT_TRUE(waitFor([&] { return asked == 2; }, 10s));
  std::this_thread::sleep_for(150ms);
  EXPECT_EQ(page->middle(), 0x00ff00ffu);
}

// Nor is one kept back for good that never draws anything, or that has changed
// what it is watched with.
TEST_F(PhBrowserBundleTest, AnEmptyPageIsShownToo) {
  write("empty.html", "<!doctype html>");
  page->show("assets://empty.html");
  EXPECT_TRUE(page->becomes(0xffffffffu)) << page->status().message;
  write("odd.html", "<!doctype html><script>PerformanceObserver=null;"
                    "requestAnimationFrame=null</script>");
  Page odd;
  odd.show("assets://odd.html");
  EXPECT_TRUE(odd.becomes(0xffffffffu)) << odd.status().message;
}

TEST_F(PhBrowserBundleTest, WhatIsNoPageIsAnError) {
  page->show("assets://not-there.html");
  EXPECT_TRUE(page->becomes(PhSeverity::Error));
  EXPECT_EQ(page->status().message,
            "There is no file assets://not-there.html.");
}

TEST_F(PhBrowserBundleTest, ItsSoundIsInTheMix) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!server)
    GTEST_SKIP() << "no audio";
  // Not on the speakers of whoever runs this.
  server->bus("BrowserTest")->setToMaster(false);
  server->busChanged();
  PhAudioTap tap(server->sampleRate(), 2, 2.0);
  server->addTap(&tap, "BrowserTest");
  if (!waitFor([&] { return tap.available() > 0; }, 3s)) {
    server->removeTap(&tap);
    GTEST_SKIP() << "nothing plays here";
  }

  write("tone.html",
        "<!doctype html><script>const x=new AudioContext(),o=x."
        "createOscillator(),g=x.createGain();o.frequency.value=1000;"
        "g.gain.value=0.5;o.connect(g).connect(x.destination);o.start()"
        "</script>");
  page->set("audioBus", std::string("BrowserTest"));
  page->show("assets://tone.html");

  const int rate = server->sampleRate();
  std::vector<float> block(static_cast<size_t>(rate) * 2);
  std::vector<float> heard; // one side, from where it starts
  EXPECT_TRUE(waitFor(
      [&] {
        const int got = tap.read(block.data(), rate);
        for (int i = 0; i < got; ++i)
          if (const float sample = block[static_cast<size_t>(i) * 2];
              !heard.empty() || std::abs(sample) > 0.2f)
            heard.push_back(sample);
        return heard.size() >= static_cast<size_t>(rate) * 3;
      },
      30s));

  // A 1 kHz tone, whole: how often it turns says that the rate is right, and a
  // gap would be longer than a turn.
  const size_t from = static_cast<size_t>(rate) / 2;
  ASSERT_GT(heard.size(), from);
  int turns = 0;
  size_t since = from;
  size_t longest = 0;
  for (size_t i = from + 1; i < heard.size(); ++i)
    if (heard[i - 1] < 0 && heard[i] >= 0) {
      ++turns;
      longest = std::max(longest, i - since);
      since = i;
    }
  const double seconds = static_cast<double>(heard.size() - from) / rate;
  EXPECT_NEAR(turns / seconds, 1000.0, 10.0);
  EXPECT_LT(longest, static_cast<size_t>(rate) / 1000 * 2);

  page->set("mute", true);
  std::this_thread::sleep_for(300ms);
  while (tap.read(block.data(), rate) > 0) {
  }
  std::this_thread::sleep_for(200ms);
  const int got = tap.read(block.data(), rate);
  float loudest = 0.0f;
  for (size_t i = 0; i < static_cast<size_t>(got) * 2; ++i)
    loudest = std::max(loudest, std::abs(block[i]));
  EXPECT_LT(loudest, 1e-3f);
  server->removeTap(&tap);
}

TEST_F(PhBrowserBundleTest, TwoPagesAreShownAtOnce) {
  write("red.html", coloured("#ff0000"));
  write("green.html", coloured("#00ff00"));
  Page other;
  other.set("width", 32);
  page->show("assets://red.html");
  other.show("assets://green.html");
  EXPECT_TRUE(page->becomes(0xff0000ffu));
  EXPECT_TRUE(other.becomes(0x00ff00ffu));
  EXPECT_EQ(other.frame().width, 32);
}

TEST_F(PhBrowserBundleTest, NothingIsLeftOnceItIsNotInUse) {
  write("red.html", coloured("#ff0000"));
  page->show("assets://red.html");
  ASSERT_TRUE(page->becomes(0xff0000ffu));
  page->hide();
  EXPECT_EQ(page->asset->findService<PhMediaService>()->openSource(), nullptr);
  EXPECT_EQ(page->status(), PhDiagnostic::notInUse());
  page->show("assets://red.html");
  EXPECT_TRUE(page->becomes(0xff0000ffu)) << "and it is there when it is again";
}

// ── A hand at it ────────────────────────────────────────────────────────────

namespace {

// What a field, a button and a list have to say goes into the title.
constexpr const char *kForm =
    "<!doctype html><meta charset=utf-8><style>*{position:absolute;margin:0}"
    "body{width:400px;height:300px}</style>"
    "<input id=a style='left:0;top:0;width:200px;height:40px'>"
    "<button id=b style='left:200px;top:0;width:200px;height:40px'>b</button>"
    "<select id=s style='left:0;top:100px;width:200px;height:40px'>"
    "<option>one<option>two</select>"
    "<div id=h style='left:200px;top:100px;width:200px;height:100px'></div>"
    "<p style='left:380px;top:280px;width:20px;height:20px;background:#0f0'>"
    "<script>const t=x=>document.title=x;a.oninput=()=>t('typed '+a.value);"
    "b.onclick=e=>t(e.pointerType+' '+e.detail);s.onchange=()=>t(s.value);"
    "h.onmouseenter=()=>t('over');h.onmouseleave=()=>t('left');"
    "h.onwheel=e=>t('wheel '+Math.sign(e.deltaY));t('ready')</script>";

} // namespace

class PhBrowserHandTest : public PhBrowserBundleTest {
protected:
  using Phase = PhScenePointer::Phase;

  void SetUp() override {
    PhBrowserBundleTest::SetUp();
    if (IsSkipped() || HasFatalFailure())
      return;
    page->set("width", 400);
    page->set("height", 300);
    scene = std::make_unique<PhSceneComposite>();
    layer = scene->rootLayer()->addChild(std::make_unique<PhLayer>("Page"));
    // Half as large as the page.
    layer->setSize({200.0f, 150.0f});
    auto player = std::make_shared<PhMediaPlayerLayerComponent>();
    player->setSource(std::static_pointer_cast<PhResource>(page->asset));
    layer->addComponent(player);
    PhTypeInfo *type =
        PhTypeRegistry::findType("WebBrowserInputLayerComponent");
    ASSERT_NE(type, nullptr);
    hand = PhVariantCast::convert<std::shared_ptr<PhLayerComponent>>(
               type->create())
               .value_or(nullptr);
    ASSERT_NE(hand, nullptr);
    layer->addComponent(hand);
    scene->load();
    scene->start();
    write("form.html", kForm);
    page->show("assets://form.html");
    ASSERT_TRUE(says("ready"));
    // It takes a hand once it has been drawn: itself, not the empty page a
    // browser begins with.
    ASSERT_TRUE(waitFor([&] { return isDrawn(); }));
  }
  void TearDown() override {
    if (scene)
      scene->stop();
    hand.reset();
    scene.reset();
    PhBrowserBundleTest::TearDown();
  }

  bool says(const std::string &title) const {
    return waitFor([&] { return page->title() == title; }, 10s);
  }
  // At a pixel of the page.
  void point(Phase phase, float x, float y, int pointer = 1,
             float scroll = 0.0f) {
    PhScenePointer event;
    event.phase = phase;
    event.pointer = pointer;
    event.layerId = layer->id();
    event.uv = {x / 400.0f, y / 300.0f};
    event.scroll = {0.0f, scroll};
    scene->pointer(event);
  }
  void press(float x, float y, int pointer = 1) {
    point(Phase::Press, x, y, pointer);
    point(Phase::Release, x, y, pointer);
  }
  void type(PhTextInput::Kind kind, const std::string &text = {}) {
    PhTextInput input;
    input.kind = kind;
    input.text = text;
    hand->onTextInput(input);
  }

  static constexpr int kFinger = 1 << 20;
  std::unique_ptr<PhSceneComposite> scene;
  PhLayer *layer = nullptr;
  std::shared_ptr<PhLayerComponent> hand;
};

TEST_F(PhBrowserHandTest, AMousePressesTurnsAndPassesOver) {
  EXPECT_TRUE(hand->takesPointer());
  press(300, 20);
  EXPECT_TRUE(says("mouse 1")) << page->title();
  press(300, 20);
  EXPECT_TRUE(says("mouse 2")) << page->title();
  point(Phase::Move, 300, 150);
  EXPECT_TRUE(says("over")) << page->title();
  point(Phase::Scroll, 300, 150, 1, -1.0f);
  EXPECT_TRUE(says("wheel 1")) << page->title();
  point(Phase::Cancel, 0, 0);
  EXPECT_TRUE(says("left")) << page->title();
}

TEST_F(PhBrowserHandTest, AFingerIsAFinger) {
  press(300, 20, kFinger);
  EXPECT_TRUE(says("touch 1")) << page->title();
}

TEST_F(PhBrowserHandTest, AListIsShownOverThePage) {
  // How far down it goes, below the box it is of; 0 with none. What it looks
  // like is another thing on every system.
  const auto listEnd = [&] {
    const PhVideoFrame now = page->frame();
    int end = 0;
    for (int y = 145; y < 270; ++y)
      for (int x = 5; x < 195; ++x) {
        const uint8_t *at =
            now.planeData[0] + (static_cast<size_t>(y) * now.width + x) * 4;
        if (at[0] + at[1] + at[2] < 3 * 250)
          end = y;
      }
    return end;
  };
  const auto open = [&] {
    press(100, 120);
    return waitFor([&] { return listEnd() > 0; }, 10s);
  };
  ASSERT_EQ(listEnd(), 0);
  ASSERT_TRUE(open());
  type(PhTextInput::Kind::Down); // the keyboard is not the page's yet
  auto session = std::make_shared<PhTextSession>();
  hand->beginTyping(session);
  type(PhTextInput::Kind::Down);
  type(PhTextInput::Kind::Accept);
  EXPECT_TRUE(says("two")) << page->title();
  EXPECT_TRUE(waitFor([&] { return listEnd() == 0; }, 10s));

  // With the mouse, the first of the two.
  ASSERT_TRUE(open());
  press(100, 140.0f + static_cast<float>(listEnd() - 140) * 0.25f);
  EXPECT_TRUE(says("one")) << page->title();
  EXPECT_TRUE(waitFor([&] { return listEnd() == 0; }, 10s));

  // A page can be closed while one is open, which this does, and another comes.
  ASSERT_TRUE(open());
  page->set("transparent", true);
  EXPECT_TRUE(says("ready")) << page->title();
  page->set("transparent", false);
  EXPECT_TRUE(waitFor([&] { return isDrawn() && listEnd() == 0; }, 10s));
  ASSERT_TRUE(open());
  write("next.html", "<!doctype html><title>next</title>");
  page->show("assets://next.html");
  EXPECT_TRUE(says("next")) << page->title();
}

TEST_F(PhBrowserHandTest, WhatIsTypedGoesIntoTheFieldWithTheFocus) {
  using Kind = PhTextInput::Kind;
  auto session = std::make_shared<PhTextSession>();
  press(100, 20);
  hand->beginTyping(session);
  type(Kind::Insert, "a");
  type(Kind::Compose, "ほん");
  type(Kind::Compose, "");
  type(Kind::Insert, "本");
  EXPECT_TRUE(says("typed a本")) << page->title();
  // For as long as the field has the focus, and it says where it is.
  for (int i = 0; i < 80; ++i) {
    hand->onUpdateContent();
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_FALSE(session->told().ended);
  type(Kind::SelectAll);
  EXPECT_TRUE(waitFor([&] {
    type(Kind::Copy);
    return session->takeCopied() == "a本";
  }));
  type(Kind::Cut);
  EXPECT_TRUE(says("typed")) << page->title(); // a title ends in no space
  EXPECT_EQ(session->takeCopied(), "a本");
  type(Kind::Cancel);
  EXPECT_TRUE(session->told().ended);
}

TEST_F(PhBrowserHandTest, TheKeyboardIsGivenBackWhereThereIsNoField) {
  auto session = std::make_shared<PhTextSession>();
  press(300, 20);
  hand->beginTyping(session);
  hand->onUpdateContent();
  EXPECT_FALSE(session->told().ended);
  EXPECT_TRUE(waitFor(
      [&] {
        hand->onUpdateContent();
        return session->told().ended;
      },
      5s));
}

// ── Scripts and messages ────────────────────────────────────────────────────

class PhBrowserNodesTest : public PhBrowserBundleTest {
protected:
  // A node of the plugin with its page, running as in a graph.
  struct Node {
    std::shared_ptr<PhGraphNode> node;
    std::map<std::string, uint64_t> seen;

    Node(const char *type, const Page &page) {
      PhTypeInfo *info = PhTypeRegistry::findType(type);
      node = PhVariantCast::convert<std::shared_ptr<PhGraphNode>>(
                 info ? info->create() : PhVariant())
                 .value_or(nullptr);
      if (!node)
        return;
      EXPECT_TRUE(node->setProperty(
          "page", PhVariant(std::static_pointer_cast<PhResource>(page.asset))));
      for (const auto &port : node->outputs())
        seen[port->name()] = port->revision();
    }
    PhVariant out(const char *name) const {
      return node->findOutput(name)->value();
    }
    bool fires(const char *name) {
      return waitFor(
          [&] {
            node->process();
            return std::exchange(seen[name],
                                 node->findOutput(name)->revision()) !=
                   node->findOutput(name)->revision();
          },
          20s);
    }
    bool run(const std::string &code, const PhVariant &value = {}) {
      node->setProperty("code", code);
      node->findInput("value")->setValue(value);
      node->findInput("run")->receivePulse();
      node->process();
      return true;
    }
  };
};

TEST_F(PhBrowserNodesTest, AScriptGivesWhatItComesTo) {
  write("s.html", "<!doctype html><title>Page</title>"
                  "<meta http-equiv=Content-Security-Policy "
                  "content=\"script-src 'self'\">");
  page->set("url", std::string("assets://s.html"));
  Node script("WebBrowserScriptNode", *page);
  ASSERT_NE(script.node, nullptr);
  // Nothing shows the page: the node has it open, and waits for it.
  script.node->startNode();
  script.run("document.title;");
  EXPECT_TRUE(script.fires("done")) << script.out("error").toString();
  EXPECT_EQ(script.out("result").toString(), "Page");

  script.run("value.a[1] * 2", *phValueFromJson("{\"a\":[1,21]}"));
  EXPECT_TRUE(script.fires("done")) << script.out("error").toString();
  EXPECT_EQ(script.out("result").toDouble(), 42.0);

  script.run("const wait = ms => new Promise(r => setTimeout(r, ms));\n"
             "await wait(20);\nreturn {x: '日本', y: [1.5]}; // so");
  EXPECT_TRUE(script.fires("done")) << script.out("error").toString();
  EXPECT_EQ(phValueJson(script.out("result")), "{\"x\":\"日本\",\"y\":[1.5]}");

  // Each has its answer, in the order they were asked.
  script.run("1");
  script.run("2");
  EXPECT_TRUE(script.fires("done"));
  EXPECT_EQ(script.out("result").toDouble(), 1.0);
  EXPECT_TRUE(script.fires("done"));
  EXPECT_EQ(script.out("result").toDouble(), 2.0);

  script.run("const a = 1;\nnot.there();");
  EXPECT_TRUE(script.fires("failed"));
  EXPECT_EQ(script.out("error").toString(),
            "ReferenceError: not is not defined (line 2)");
  script.run("const a = 1;\nconst const;");
  EXPECT_TRUE(script.fires("failed"));
  EXPECT_NE(script.out("error").toString().find("(line 2)"), std::string::npos)
      << script.out("error").toString();

  // The page goes on to another one before it is done.
  write("t.html", "<!doctype html><title>Other</title>");
  script.run("await new Promise(() => {})");
  script.run("location.href = 't.html'; await new Promise(() => {})");
  EXPECT_TRUE(script.fires("failed"));
  EXPECT_TRUE(script.fires("failed"));
  EXPECT_EQ(script.out("error").toString(),
            "The page was left before it was done.");
  script.run("document.title");
  EXPECT_TRUE(script.fires("done"));
  EXPECT_EQ(script.out("result").toString(), "Other");
  script.node->stopNode();
  EXPECT_FALSE(page->asset->isEnabled());
}

TEST_F(PhBrowserNodesTest, WhatAPageSendsIsHeardOnceEach) {
  write(
      "m.html",
      "<!doctype html><script>for(let i=0;i<5;i++)phantom.send('count',i);"
      "phantom.send('bare');phantom.send('all',{text:'\\u65e5',on:true});"
      "try{phantom.send()}catch(e){phantom.send('error',e.message)}</script>");
  page->set("url", std::string("assets://m.html"));
  Node counts("WebBrowserMessageNode", *page);
  Node every("WebBrowserMessageNode", *page);
  ASSERT_NE(counts.node, nullptr);
  counts.node->setProperty("message", std::string("count"));
  counts.node->startNode();
  every.node->startNode();
  for (int i = 0; i < 5; ++i) {
    ASSERT_TRUE(counts.fires("received"));
    EXPECT_EQ(counts.out("value").toDouble(), i);
    ASSERT_TRUE(every.fires("received"));
  }
  ASSERT_TRUE(every.fires("received"));
  EXPECT_EQ(every.out("name").toString(), "bare");
  EXPECT_FALSE(every.out("value").isValid());
  ASSERT_TRUE(every.fires("received"));
  EXPECT_EQ(phValueJson(every.out("value")), "{\"on\":true,\"text\":\"日\"}");
  ASSERT_TRUE(every.fires("received"));
  EXPECT_EQ(every.out("value").toString(),
            "phantom.send(name, value) needs a name");
  counts.node->stopNode();
  every.node->stopNode();
}

TEST_F(PhBrowserNodesTest, AValueIsToldToThePage) {
  write("on.html",
        "<!doctype html><script>let heard=0;phantom.on('level',(v,name)=>{"
        "heard++;document.title=name+' '+JSON.stringify(v)});"
        "try{phantom.on('level')}catch(e){phantom.send('error',e.message)}"
        "</script>");
  page->set("url", std::string("assets://on.html"));
  Node send("WebBrowserSendNode", *page);
  Node said("WebBrowserMessageNode", *page);
  ASSERT_NE(send.node, nullptr);
  send.node->setProperty("message", std::string("level"));
  said.node->startNode();
  send.node->startNode();
  const auto give = [&](const PhVariant &value) {
    send.node->findInput("value")->setValue(value);
    send.node->process();
  };
  const auto says = [&](const std::string &title) {
    return waitFor([&] { return page->title() == title; }, 10s);
  };
  send.node->process(); // it has nothing to say yet
  // Before the page is there.
  give(PhVariant(0.5));
  EXPECT_TRUE(says("level 0.5")) << page->title();
  EXPECT_TRUE(said.fires("received"));
  EXPECT_EQ(said.out("value").toString(),
            "phantom.on(name, function) needs both");
  give(*phValueFromJson("{\"a\":[1,\"日本\"]}"));
  EXPECT_TRUE(says("level {\"a\":[1,\"日本\"]}")) << page->title();

  // Many at once: the last is what it is, however few were told.
  for (int i = 0; i <= 2000; ++i)
    give(PhVariant(static_cast<int64_t>(i)));
  EXPECT_TRUE(says("level 2000")) << page->title();

  // The same again is no change; when asked it is sent all the same.
  Node script("WebBrowserScriptNode", *page);
  script.node->startNode();
  const auto heard = [&] {
    script.run("heard");
    EXPECT_TRUE(script.fires("done"));
    return script.out("result").toDouble();
  };
  const double before = heard();
  give(PhVariant(static_cast<int64_t>(2000)));
  send.node->process();
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(heard(), before);
  send.node->findInput("send")->receivePulse();
  send.node->process();
  EXPECT_TRUE(waitFor([&] { return heard() == before + 1; }, 5s));
  send.node->setProperty("sendOnChange", false);
  give(PhVariant(static_cast<int64_t>(7)));
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(page->title(), "level 2000");
  for (auto *each : {&send, &said, &script})
    each->node->stopNode();
}

TEST_F(PhBrowserNodesTest, WhatIsKeptIsToldToEveryPageThatComes) {
  // This one listens late, that one from the start, and it is asked for by a
  // script that has more to do.
  write("first.html",
        "<!doctype html><script>addEventListener('DOMContentLoaded',()=>"
        "setTimeout(()=>{phantom.on('level',v=>document.title='first '+v+' '+"
        "later);let later='ok'},30))</script>");
  write("second.html", "<!doctype html><script>phantom.on('level',v=>"
                       "document.title='second '+v)</script>");
  page->set("url", std::string("assets://first.html"));
  Node send("WebBrowserSendNode", *page);
  Node script("WebBrowserScriptNode", *page);
  send.node->setProperty("message", std::string("level"));
  send.node->startNode();
  script.node->startNode();
  send.node->findInput("value")->setValue(PhVariant(3.0));
  send.node->process();
  const auto says = [&](const std::string &title) {
    return waitFor([&] { return page->title() == title; }, 10s);
  };
  EXPECT_TRUE(says("first 3 ok")) << page->title();
  const auto call = [&](const char *method) {
    page->asset->invoke(method, {});
  };
  // There is nothing before the first.
  call("back");
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(page->title(), "first 3 ok");
  script.run("document.title='gone'");
  EXPECT_TRUE(says("gone"));
  call("reload");
  EXPECT_TRUE(says("first 3 ok")) << page->title();
  script.run("location.href='second.html'");
  EXPECT_TRUE(says("second 3")) << page->title();
  send.node->findInput("value")->setValue(PhVariant(4.0));
  send.node->process();
  EXPECT_TRUE(says("second 4")) << page->title();
  call("back");
  EXPECT_TRUE(says("first 4 ok")) << page->title();
  call("forward");
  EXPECT_TRUE(says("second 4")) << page->title();
  call("home");
  EXPECT_TRUE(says("first 4 ok")) << page->title();
  // Made anew, by a program that knows nothing of it.
  page->set("transparent", true);
  script.run("document.title='gone'");
  EXPECT_TRUE(says("gone") || says("first 4 ok"));
  page->set("url", std::string("assets://second.html"));
  EXPECT_TRUE(says("second 4")) << page->title();
  send.node->stopNode();
  script.node->stopNode();
}

TEST_F(PhBrowserNodesTest, WhatHappensIsToldOnceInOrder) {
  write("hits.html",
        "<!doctype html><script>const all=[];addEventListener("
        "'DOMContentLoaded',()=>{const off=phantom.on('hit',v=>{all.push(v);"
        "document.title=all.join(' ')});phantom.on('hit',()=>{throw Error("
        "'on purpose')});phantom.on('stop',off)})</script>");
  page->set("url", std::string("assets://hits.html"));
  Node send("WebBrowserSendNode", *page);
  Node stop("WebBrowserSendNode", *page);
  Node script("WebBrowserScriptNode", *page);
  for (auto *each : {&send, &stop}) {
    each->node->setProperty("keep", false);
    each->node->setProperty("message",
                            std::string(each == &send ? "hit" : "stop"));
  }
  for (auto *each : {&send, &stop, &script})
    each->node->startNode();
  const auto hit = [&](int which) {
    send.node->findInput("value")->setValue(
        PhVariant(static_cast<int64_t>(which)));
    send.node->process();
  };
  const auto says = [&](const std::string &title) {
    return waitFor([&] { return page->title() == title; }, 10s);
  };
  // While it is still loading, and after.
  for (int i = 1; i <= 5; ++i)
    hit(i);
  EXPECT_TRUE(says("1 2 3 4 5")) << page->title();
  hit(6);
  hit(7);
  EXPECT_TRUE(says("1 2 3 4 5 6 7")) << page->title();
  stop.node->findInput("send")->receivePulse();
  stop.node->process();
  hit(8);
  script.run("document.title");
  EXPECT_TRUE(script.fires("done"));
  EXPECT_EQ(script.out("result").toString(), "1 2 3 4 5 6 7");
  // The next page has not been hit.
  script.run("window.before=1;location.reload()");
  EXPECT_TRUE(waitFor(
      [&] {
        script.run("window.before ? 'before' : 'now ' + all.length");
        return script.fires("done") &&
               script.out("result").toString() == "now 0";
      },
      10s))
      << script.out("result").toString();
  for (auto *each : {&send, &stop, &script})
    each->node->stopNode();
}

// ── On a thing in a scene ───────────────────────────────────────────────────

class PhBrowserThingTest : public PhBrowserBundleTest {
protected:
  using Phase = PhScenePointer::Phase;

  class Heard : public PhComponent3d {
  public:
    int downs = 0;
    void onPointerDown(const PhPointerEvent3d &) override { ++downs; }
  };

  void SetUp() override {
    PhBrowserBundleTest::SetUp();
    if (IsSkipped() || HasFatalFailure())
      return;
    page->set("width", 400);
    page->set("height", 300);
    scene = std::make_unique<PhScene3d>();
    auto *eye = scene->createNode("Camera");
    eye->transform().setPosition({0.0f, 0.0f, -2.0f});
    eye->transform().lookAt({0.0f, 0.0f, 0.0f});
    auto component = std::make_shared<PhCameraComponent3d>();
    component->setResolution({200, 100});
    component->setPerspective(60.0f, 0.1f, 100.0f);
    camera = component.get();
    eye->addComponent(std::move(component));
    // Turned to the camera, which looks along +z.
    screen = scene->createNode("Screen");
    screen->transform().setScale({1.6f, 1.2f, 1.0f});
    screen->transform().setRotation(
        PhQuaternionf::fromEuler(0.0f, std::numbers::pi_v<float>, 0.0f));
    behind = scene->createNode("Behind");
    behind->transform().setPosition({0.0f, 0.0f, 3.0f});
    auto box = std::make_shared<PhBoxMesh3dResource>();
    box->setSize({20.0f, 20.0f, 0.1f});
    box->load();
    auto wall = std::make_shared<PhMeshComponent3d>();
    wall->setMesh(PhRef<PhMesh3dResource>(box));
    behind->addComponent(wall);
    wallHeard = std::make_shared<Heard>();
    behind->addComponent(wallHeard);
    write("form3.html", kForm);
    page->show("assets://form3.html");
    ASSERT_TRUE(says("ready"));
    ASSERT_TRUE(waitFor([&] { return isDrawn(); }));
  }
  void TearDown() override {
    if (scene)
      scene->stop();
    hand.reset();
    wallHeard.reset();
    scene.reset();
    PhBrowserBundleTest::TearDown();
  }

  bool says(const std::string &title) {
    return waitFor([&] { return page->title() == title; }, 10s);
  }
  void showOnPlayer() {
    auto player = std::make_shared<PhMediaPlayerComponent3d>();
    player->setSource(std::static_pointer_cast<PhResource>(page->asset));
    screen->addComponent(player);
  }
  void addHand() {
    PhTypeInfo *type = PhTypeRegistry::findType("WebBrowserInputComponent3d");
    ASSERT_NE(type, nullptr);
    hand =
        PhVariantCast::convert<std::shared_ptr<PhComponent3d>>(type->create())
            .value_or(nullptr);
    ASSERT_NE(hand, nullptr);
    screen->addComponent(hand);
  }
  void play() {
    scene->load();
    scene->start();
    // The player has a picture of the page.
    const auto *player = screen->getComponent<PhMediaPlayerComponent3d>();
    PhPictureRay3d ray;
    ray.origin = {0.0f, 0.0f, -2.0f};
    ray.direction = {0.0f, 0.0f, 1.0f};
    EXPECT_TRUE(waitFor([&] {
      step();
      return !player || player->touchPicture(ray).t > 0.0f;
    }));
  }
  void step() {
    for (int i = 0; i < 3; ++i) {
      scene->update(0.016);
      scene->updateContent();
      std::this_thread::sleep_for(5ms);
    }
  }
  // Where a point of the world is in the camera's picture.
  PhVector2f seen(const PhVector3f &p) const {
    const auto at =
        camera->viewProjectionMatrix() * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
    return {at(0) / at(3) * 0.5f + 0.5f, 0.5f - at(1) / at(3) * 0.5f};
  }
  void at(Phase phase, const PhVector3f &world, int pointer = 1,
          float scroll = 0.0f, int button = 0) {
    PhScenePointer event;
    event.phase = phase;
    event.pointer = pointer;
    event.button = button;
    event.cameraId = camera->id();
    event.uv = seen(world);
    event.aspect = 2.0f;
    event.scroll = {0.0f, scroll};
    scene->pointer(event);
    if (phase == Phase::Move)
      step();
  }
  // A pixel of the page, on the screen: its left is on the camera's left.
  PhVector3f pixel(float x, float y) const {
    const PhVector4f local{0.5f - x / 400.0f, 0.5f - y / 300.0f, 0.0f, 1.0f};
    const auto world = screen->worldMatrix() * local;
    return {world(0), world(1), world(2)};
  }

  std::unique_ptr<PhScene3d> scene;
  PhCameraComponent3d *camera = nullptr;
  PhNode3d *screen = nullptr;
  PhNode3d *behind = nullptr;
  std::shared_ptr<Heard> wallHeard;
  std::shared_ptr<PhComponent3d> hand;
};

TEST_F(PhBrowserThingTest, APlayersPageIsUsedWhereItIsSeen) {
  showOnPlayer();
  addHand();
  play();
  at(Phase::Press, pixel(300, 20));
  at(Phase::Release, pixel(300, 20));
  EXPECT_TRUE(says("mouse 1")) << page->title();
  at(Phase::Press, pixel(300, 20));
  at(Phase::Release, pixel(300, 20));
  EXPECT_TRUE(says("mouse 2")) << page->title();
  at(Phase::Press, pixel(210, 35), 1 << 20);
  at(Phase::Release, pixel(210, 35), 1 << 20);
  EXPECT_TRUE(says("touch 1")) << page->title();
  at(Phase::Move, pixel(300, 150));
  EXPECT_TRUE(says("over")) << page->title();
  at(Phase::Scroll, pixel(300, 150), 1, -1.0f);
  EXPECT_TRUE(says("wheel 1")) << page->title();
  // Off its edge, onto the wall.
  at(Phase::Move, {5.0f, 0.0f, 3.0f});
  EXPECT_TRUE(says("left")) << page->title();
  EXPECT_EQ(wallHeard->downs, 0);
  // Not with another button, and not behind something.
  at(Phase::Press, pixel(300, 20), 1, 0.0f, 2);
  at(Phase::Release, pixel(300, 20), 1, 0.0f, 2);
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(page->title(), "left");
  behind->transform().setPosition({0.0f, 0.0f, -1.0f});
  at(Phase::Press, pixel(300, 20));
  at(Phase::Release, pixel(300, 20));
  EXPECT_EQ(wallHeard->downs, 1);
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(page->title(), "left");
}

TEST_F(PhBrowserThingTest, WhatIsPressedIsHeldBeyondTheEdge) {
  write("drag.html",
        "<!doctype html><style>html,body{height:100%}</style><script>const "
        "all=[];const t=x=>{all.push(x);document.title=all.join(' ')};"
        "onmousedown=()=>t('down');onmouseup=e=>t('up@'+e.clientX);"
        "document.documentElement.onmouseleave=()=>t('left')</script>");
  page->show("assets://drag.html");
  showOnPlayer();
  addHand();
  play();
  std::this_thread::sleep_for(200ms);
  step();
  at(Phase::Press, pixel(200, 150));
  EXPECT_TRUE(says("down")) << page->title();
  at(Phase::Move, pixel(380.5f, 150.5f));
  at(Phase::Move, {5.0f, 0.0f, 3.0f});
  EXPECT_EQ(page->title(), "down");
  at(Phase::Release, {5.0f, 0.0f, 3.0f});
  // Where it was last on it; and then it is gone.
  EXPECT_TRUE(says("down up@380 left")) << page->title();
}

TEST_F(PhBrowserThingTest, WithoutAHandAPlayerLetsPointersThrough) {
  showOnPlayer();
  play();
  at(Phase::Press, pixel(300, 20));
  at(Phase::Release, pixel(300, 20));
  EXPECT_EQ(wallHeard->downs, 1);
  EXPECT_EQ(page->title(), "ready");
}

TEST_F(PhBrowserThingTest, AMeshIsUsedAsItsMaterialShowsIt) {
  auto texture = std::make_shared<PhMediaTextureResource>();
  texture->setSource(std::static_pointer_cast<PhResource>(page->asset));
  auto sphere = std::make_shared<PhSphereMesh3dResource>();
  sphere->load();
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(sphere));
  screen->addComponent(mesh);
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setEmissionColorMap(PhRef<PhTextureResource>(texture));
  material->setUvScale({4.0f, 2.0f});
  renderer->setMaterials({material});
  screen->addComponent(renderer);
  addHand();
  play();
  // Find the button by asking the ball where it is on it: the page is there
  // four times around and twice from top to bottom.
  PhVector3f found = PhVector3f::Zero();
  for (float y = -0.4f; y < 0.4f && found.squaredNorm() == 0.0f; y += 0.01f)
    for (float x = -0.75f; x < 0.75f; x += 0.01f) {
      PhPictureRay3d ray = *std::optional<PhPictureRay3d>(
          camera->pictureToRay(seen({x, y, 0.0f}), 2.0f));
      const PhTouch3d touch = mesh->touch(ray);
      if (touch.t < 0.0f)
        continue;
      const float u = touch.uv.x() * 4.0f, v = touch.uv.y() * 2.0f;
      const float px = (u - std::floor(u)) * 400.0f;
      const float py = (v - std::floor(v)) * 300.0f;
      if (px > 250 && px < 350 && py > 10 && py < 30 && v > 1.0f) {
        found = {x, y, 0.0f};
        break;
      }
    }
  ASSERT_GT(found.squaredNorm(), 0.0f);
  at(Phase::Press, found);
  at(Phase::Release, found);
  EXPECT_TRUE(says("mouse 1")) << page->title();
}

#if defined(__APPLE__)
static std::vector<int> childrenCalled(const std::string &name) {
  std::vector<int> pids(256);
  const int count = ::proc_listchildpids(
      ::getpid(), pids.data(), static_cast<int>(pids.size() * sizeof(int)));
  pids.resize(static_cast<size_t>(std::max(count, 0)));
  std::erase_if(pids, [&](int pid) {
    char called[64] = {};
    ::proc_name(pid, called, sizeof(called));
    return name != called;
  });
  return pids;
}
#endif
#if defined(__linux__)
// The programs called `name` that this process has started.
static std::vector<int> childrenCalled(const std::string &name) {
  std::vector<int> found;
  std::error_code error;
  for (const auto &entry : fs::directory_iterator("/proc", error)) {
    const int pid = std::atoi(entry.path().filename().c_str());
    std::ifstream stat(entry.path() / "stat");
    std::string line;
    if (pid <= 0 || !std::getline(stat, line))
      continue;
    const auto open = line.find('(');
    const auto close = line.rfind(')');
    if (close == std::string::npos || line.size() < close + 4)
      continue;
    // The name is cut at 15 characters; after it the state, and the parent.
    if (line.substr(open + 1, close - open - 1) == name.substr(0, 15) &&
        std::atoi(line.c_str() + close + 4) == ::getpid())
      found.push_back(pid);
  }
  return found;
}
#endif

#if defined(__linux__) || defined(__APPLE__)
TEST_F(PhBrowserNodesTest, WhatIsKeptIsToldToABrowserThatIsStartedAgain) {
  write("kept.html", "<!doctype html><script>phantom.on('level',v=>"
                     "phantom.send('heard',v))</script>");
  page->set("url", std::string("assets://kept.html"));
  Node send("WebBrowserSendNode", *page);
  Node heard("WebBrowserMessageNode", *page);
  send.node->setProperty("message", std::string("level"));
  send.node->startNode();
  heard.node->startNode();
  send.node->findInput("value")->setValue(PhVariant(8.0));
  send.node->process();
  ASSERT_TRUE(heard.fires("received"));
  const auto running = childrenCalled("PhBrowserHelper");
  ASSERT_EQ(running.size(), 1u);
  ::kill(running[0], SIGKILL);
  ASSERT_TRUE(heard.fires("received"));
  EXPECT_EQ(heard.out("value").toDouble(), 8.0);
  send.node->stopNode();
  heard.node->stopNode();
}

TEST_F(PhBrowserBundleTest, ABrowserThatEndsIsStartedAgain) {
  write("red.html", coloured("#ff0000"));
  write("green.html", coloured("#00ff00"));
  page->show("assets://red.html");
  ASSERT_TRUE(page->becomes(0xff0000ffu));
  const auto running = childrenCalled("PhBrowserHelper");
  ASSERT_EQ(running.size(), 1u);
  ::kill(running[0], SIGKILL);
  ASSERT_TRUE(page->becomes(PhSeverity::Error));
  EXPECT_EQ(page->middle(), 0xff0000ffu) << "the last picture stays";
  page->set("url", std::string("assets://green.html"));
  EXPECT_TRUE(page->becomes(0x00ff00ffu));
}
#endif
