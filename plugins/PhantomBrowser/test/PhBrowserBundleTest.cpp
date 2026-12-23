#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/device/PhDeviceResource.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

#include <gtest/gtest.h>
#if defined(__linux__)
#include <csignal>

#include <unistd.h>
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
    root = fs::temp_directory_path() / "ph-browser-bundle-test";
    fs::remove_all(root);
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
