#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/PhAudioPlayer.hpp>
#include <codec/PhCodecs.hpp>
#include <command/PhCommandServer.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhShaderMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResource.hpp>
#include <resource/PhResourceContainer.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <resource/text/PhTextResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhMediaTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scripting/PhScriptingLanguage.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::filesystem::path uniqueTempPath(const std::string &extension) {
  static std::atomic<uint64_t> counter{0};
  const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("phantom-script-resource-" + std::to_string(now) + "-" +
          std::to_string(counter.fetch_add(1, std::memory_order_relaxed)) +
          extension);
}

// Points assets:// somewhere for one test and puts it back afterwards, even
// when an ASSERT leaves early -- otherwise every later test resolves into a
// folder that was already deleted.
class AssetsRootScope {
public:
  explicit AssetsRootScope(std::filesystem::path root)
      : _old(PhFilePath::assetsRoot()) {
    PhFilePath::setAssetsRoot(std::move(root));
  }
  ~AssetsRootScope() { PhFilePath::setAssetsRoot(_old); }
  AssetsRootScope(const AssetsRootScope &) = delete;
  AssetsRootScope &operator=(const AssetsRootScope &) = delete;

private:
  std::filesystem::path _old;
};

void writeText(const std::filesystem::path &path, const std::string &text) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  ASSERT_TRUE(file.is_open());
  file << text;
}

// A script resource only knows a language once a backend claims its extension,
// so the language tests need a registered one.
class TestScriptLanguage : public PhScriptingLanguage {
public:
  const std::string &name() override {
    static const std::string name = "resource-test-lang";
    return name;
  }
  const std::string &extension() override {
    static const std::string extension = ".tscript";
    return extension;
  }
  PhScriptResult runString(const std::string &) override {
    return PhScriptResult::ok();
  }
};

class PhScriptResourceLanguageTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }

  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<TestScriptLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    if (server)
      server->unregisterLanguage(language->name());
    language.reset();
  }

  PhScriptingServer *server = nullptr;
  std::shared_ptr<TestScriptLanguage> language;
};

} // namespace

// ============================================================================
// Concrete resource for testing (no GPU dependency)
// ============================================================================

class TestResource : public PhResource {
public:
  // A reflected value of its own, for edits to land in.
  size_t weight = 0;
  // What it says about its content (releaseUnused).
  size_t bytes = 0;
  bool releasable = false;
  size_t contentBytes() const override { return isLoaded() ? bytes : 0; }
  bool canReleaseContent() const override { return releasable; }

  int updateCallCount = 0;
  int loadCallCount = 0;
  int unloadCallCount = 0;
  int enableCallCount = 0;
  int disableCallCount = 0;

protected:
  void onLoad() override { ++loadCallCount; }
  void onUnload() override { ++unloadCallCount; }
  void onEnable() override { ++enableCallCount; }
  void onDisable() override { ++disableCallCount; }
};

PH_REGISTRATION {
  PhType<TestResource>("TestResource")
      .base<PhResource>()
      .property("weight", &TestResource::weight);
}

TEST(PhRenderTextureTest, DefaultsToTransparentClearColor) {
  PhRenderTextureResource texture;

  EXPECT_EQ(texture.clearColor(), PhColor::Transparent);

  const PhColor opaqueColor{0.1f, 0.2f, 0.3f, 1.0f};
  texture.setClearColor(opaqueColor);
  EXPECT_EQ(texture.clearColor(), opaqueColor);
}

TEST(PhRenderTextureTest, DefaultsToEightBitFormat) {
  PhRenderTextureResource texture;

  EXPECT_EQ(texture.format(), PhRenderTextureFormat::RGBA8);

  texture.setFormat(PhRenderTextureFormat::RGBA16F);
  EXPECT_EQ(texture.format(), PhRenderTextureFormat::RGBA16F);
}

// Off unless asked for: a chain costs memory and a pass per frame, and most
// targets are shown at their own size.
TEST(PhRenderTextureTest, MipmapsAreOffByDefault) {
  PhRenderTextureResource texture;

  EXPECT_FALSE(texture.mipmaps());

  texture.setMipmaps(true);
  EXPECT_TRUE(texture.mipmaps());
}

TEST(PhTextureResourceTest, AnisotropicFilteringIsOffByDefaultAndNotifies) {
  PhRenderTextureResource texture;
  std::vector<std::string> changed;
  texture.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  EXPECT_FALSE(texture.anisotropicFiltering());
  texture.setAnisotropicFiltering(true);
  EXPECT_TRUE(texture.anisotropicFiltering());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "anisotropicFiltering"),
            changed.end());
}

// PhAudioPlayer: transport control (device-independent; the audio server is
// absent here, so position advances only via seek, not real playback).
TEST(PhAudioPlayerTest, TransportControl) {
  constexpr int channels = 2;
  constexpr int sampleRate = 48000;
  constexpr int frames = sampleRate * 2; // 2 seconds
  auto pcm = std::make_shared<std::vector<float>>(
      static_cast<size_t>(frames) * channels, 0.0f);

  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setClip(std::make_shared<PhAudioClip>(pcm, channels, sampleRate));

  PhAudioPlayer player;
  player.setClip(clip);
  player.open();
  ASSERT_TRUE(player.isOpen());
  EXPECT_NEAR(player.duration(), 2.0, 1e-6);
  EXPECT_FALSE(player.isPlaying());
  EXPECT_NEAR(player.position(), 0.0, 1e-6);

  player.play();
  EXPECT_TRUE(player.isPlaying());

  player.seek(1.0);
  EXPECT_NEAR(player.position(), 1.0, 1e-3);

  player.pause();
  EXPECT_FALSE(player.isPlaying());
  EXPECT_NEAR(player.position(), 1.0, 1e-3); // pause keeps the position

  // Seeking past the end clamps to the duration.
  player.seek(10.0);
  EXPECT_NEAR(player.position(), 2.0, 1e-3);

  player.stop();
  EXPECT_FALSE(player.isPlaying());
  EXPECT_NEAR(player.position(), 0.0, 1e-6);
}

// ============================================================================
// Async test helpers
// ============================================================================

// Self-online resources (isSelfEnabled) are the ones the server brings online
// and background-loads on creation, so they drive the async pipeline tests.
class SlowResource : public PhResource {
public:
  std::atomic<bool> loadCalled{false};

  bool isSelfEnabled() const override { return true; }

protected:
  void onEnable() override {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    loadCalled.store(true, std::memory_order_release);
  }
};

class SlowReloadResource : public PhResource {
public:
  std::atomic<bool> loadStarted{false};
  std::atomic<int> loadCallCount{0};
  std::atomic<int> reloadCallCount{0};

protected:
  void onLoad() override {
    loadStarted.store(true, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    loadCallCount.fetch_add(1, std::memory_order_acq_rel);
  }

  void onReload() override {
    reloadCallCount.fetch_add(1, std::memory_order_acq_rel);
  }
};

static void waitUntilReady(const std::shared_ptr<PhResource> &r,
                           int timeoutMs = 2000) {
  r->waitLoaded(std::chrono::milliseconds(timeoutMs));
}

// Made and cached now, loaded on a loading thread.
template <typename T>
std::shared_ptr<T> createInBackground(PhResourceServer &server,
                                      const std::string &id) {
  return std::static_pointer_cast<T>(server.createInternal(
      id, [] { return std::make_shared<T>(); }, PhResourceLoad::InBackground));
}

// ============================================================================
// PhResource: dirty tracking & versioning
// ============================================================================

TEST(PhResourceTest, InitialState) {
  TestResource r;
  EXPECT_FALSE(r.isDirty());
  EXPECT_EQ(r.version(), 0u);
  EXPECT_FALSE(r.id().empty());
  EXPECT_FALSE(r.isLoaded());
  EXPECT_FALSE(r.isEnabled());
}

TEST(PhResourceTest, DirtyTracking) {
  TestResource r;
  r.markDirty();
  EXPECT_TRUE(r.isDirty());

  r.clearDirty();
  EXPECT_FALSE(r.isDirty());
}

TEST(PhResourceTest, VersionIncrement) {
  TestResource r;
  r.incrementVersion();
  EXPECT_EQ(r.version(), 1u);
  r.incrementVersion();
  EXPECT_EQ(r.version(), 2u);
}

TEST(PhResourceTest, Id) {
  TestResource r;
  r.setId("test-id-1234");
  EXPECT_EQ(r.id(), "test-id-1234");
}

TEST(PhResourceTest, LoadUnloadCallbacksRunOnce) {
  TestResource r;

  r.load();
  EXPECT_TRUE(r.isLoaded());
  EXPECT_EQ(r.loadCallCount, 1);

  r.load();
  EXPECT_TRUE(r.isLoaded());
  EXPECT_EQ(r.loadCallCount, 1);

  r.unload();
  EXPECT_FALSE(r.isLoaded());
  EXPECT_EQ(r.unloadCallCount, 1);

  r.unload();
  EXPECT_FALSE(r.isLoaded());
  EXPECT_EQ(r.unloadCallCount, 1);
}

TEST(PhResourceTest, EnableDisableCallbacksUseReferenceCount) {
  TestResource r;

  EXPECT_FALSE(r.isEnabled());
  EXPECT_EQ(r.enableCount(), 0);

  r.enable();
  EXPECT_TRUE(r.isLoaded());
  EXPECT_TRUE(r.isEnabled());
  EXPECT_EQ(r.enableCount(), 1);
  EXPECT_EQ(r.loadCallCount, 1);
  EXPECT_EQ(r.enableCallCount, 1);

  r.enable();
  EXPECT_TRUE(r.isEnabled());
  EXPECT_EQ(r.enableCount(), 2);
  EXPECT_EQ(r.enableCallCount, 1);

  r.disable();
  EXPECT_TRUE(r.isEnabled());
  EXPECT_EQ(r.enableCount(), 1);
  EXPECT_EQ(r.disableCallCount, 0);

  r.disable();
  EXPECT_FALSE(r.isEnabled());
  EXPECT_TRUE(r.isLoaded());
  EXPECT_EQ(r.enableCount(), 0);
  EXPECT_EQ(r.disableCallCount, 1);

  r.disable();
  EXPECT_FALSE(r.isEnabled());
  EXPECT_EQ(r.enableCount(), 0);
  EXPECT_EQ(r.disableCallCount, 1);
}

TEST(PhResourceTest, UnloadDisablesBeforeUnloadCallback) {
  TestResource r;

  r.enable();
  r.enable();
  EXPECT_EQ(r.enableCount(), 2);

  r.unload();
  EXPECT_FALSE(r.isLoaded());
  EXPECT_FALSE(r.isEnabled());
  EXPECT_EQ(r.disableCallCount, 1);
  EXPECT_EQ(r.unloadCallCount, 1);
}

TEST(PhResourceTest, ReloadRefreshesWhilePreservingResidency) {
  TestResource r;

  r.enable();
  EXPECT_EQ(r.loadCallCount, 1);
  EXPECT_EQ(r.enableCount(), 1);
  const uint64_t version = r.version();

  r.reload();

  // The load hooks re-run, but loaded/online claims survive and the version /
  // dirty flag advance so dependent GPU handles re-prepare.
  EXPECT_EQ(r.unloadCallCount, 1);
  EXPECT_EQ(r.loadCallCount, 2);
  EXPECT_TRUE(r.isLoaded());
  EXPECT_EQ(r.enableCount(), 1);
  EXPECT_EQ(r.version(), version + 1);
  EXPECT_TRUE(r.isDirty());
}

TEST(PhResourceTest, ReloadIsNoOpWhenNotLoaded) {
  TestResource r;

  r.reload();

  EXPECT_FALSE(r.isLoaded());
  EXPECT_EQ(r.loadCallCount, 0);
  EXPECT_EQ(r.unloadCallCount, 0);
  EXPECT_EQ(r.version(), 0u);
}

TEST(PhScriptResourceTest, InlineCodeUpdatesSizeAndDirtyState) {
  PhScriptResource script;

  EXPECT_TRUE(script.empty());
  script.setText("print('hello')");

  EXPECT_FALSE(script.empty());
  EXPECT_EQ(script.text(), "print('hello')");
  EXPECT_EQ(script.contentBytes(), std::string("print('hello')").size());
  EXPECT_TRUE(script.isDirty());
}

// A script asset created from the editor has to be a real file of its
// language's format. Anything else could not be opened in another editor,
// watched for changes, or imported by name from another script.
TEST_F(PhScriptResourceLanguageTest, NewScriptAssetIsBackedByARealFile) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomScriptFileAsset";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Spinner.asset";
  const std::string extension = language->extension();

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assets);
  const AssetsRootScope assetsRoot(assets);

  PhAssetServer assetServer;
  PhResourceServer resourceServer;
  assetServer.setResourceServer(&resourceServer);
  ASSERT_TRUE(assetServer.initialize());
  ASSERT_TRUE(resourceServer.initialize());

  // Named, because the engine's own languages are loaded too.
  ASSERT_TRUE(assetServer.createAsset(
      "ScriptResource", PhFilePath::toUtf8(assetPath), extension));

  const PhAsset *asset = assetServer.findByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(asset, nullptr);
  // A file of the language's own kind, not a .res of serialized properties.
  EXPECT_TRUE(asset->source.ends_with(extension)) << asset->source;
  const auto sourceFile = assets / ("Spinner" + extension);
  EXPECT_TRUE(std::filesystem::exists(sourceFile));
  EXPECT_EQ(asset->mode, PhAssetMode::Copy);

  auto resource = std::dynamic_pointer_cast<PhScriptResource>(
      assetServer.openAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_TRUE(resource);
  // The resource points at that file, which is what an external editor opens
  // and what the file watcher watches.
  EXPECT_FALSE(resource->sourcePath().empty());

  // Editing and saving goes back to the same file.
  resource->setText("print('hello')\n");
  ASSERT_TRUE(resource->saveSource());
  PhFile written(PhFilePath::toUtf8(sourceFile));
  ASSERT_TRUE(written.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_EQ(written.readAll(), "print('hello')\n");
  written.close();

  resourceServer.finalize();
  assetServer.finalize();
  std::filesystem::remove_all(root);
}

TEST_F(PhScriptResourceLanguageTest, ScriptResourceCanBeCreatedAndPersisted) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhAssetServerTest_script";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Scripts" / "hello.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  const AssetsRootScope assetsRoot(assets);

  PhAssetServer assetServer;
  PhResourceServer resourceServer;
  assetServer.setResourceServer(&resourceServer);
  ASSERT_TRUE(assetServer.initialize());
  ASSERT_TRUE(resourceServer.initialize());

  const auto types = assetServer.availableAssetTypes();
  EXPECT_NE(std::find(types.begin(), types.end(), "ScriptResource"),
            types.end());

  // Named, because the engine's own languages are loaded too.
  ASSERT_TRUE(assetServer.createAsset(
      "ScriptResource", PhFilePath::toUtf8(assetPath), language->extension()));
  const PhAsset *asset = assetServer.findByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->typeName, "ScriptResource");

  ASSERT_TRUE(assetServer.openAsset(PhFilePath::toUtf8(assetPath)) != nullptr);
  auto resource = std::dynamic_pointer_cast<PhScriptResource>(
      resourceServer.findById(asset->id));
  ASSERT_TRUE(resource);
  EXPECT_TRUE(resource->text().empty());
  // File-backed: the script is a real file an external editor can open.
  EXPECT_FALSE(resource->sourcePath().empty());

  resource->setText("print('persisted')\n");
  ASSERT_TRUE(resource->saveSource());

  const std::string assetId = asset->id;
  resourceServer.destroy(assetId);
  ASSERT_TRUE(assetServer.openAsset(PhFilePath::toUtf8(assetPath)) != nullptr);

  auto reloaded = std::dynamic_pointer_cast<PhScriptResource>(
      resourceServer.findById(assetId));
  ASSERT_TRUE(reloaded);
  EXPECT_EQ(reloaded->text(), "print('persisted')\n");
  EXPECT_FALSE(reloaded->sourcePath().empty());

  resourceServer.finalize();
  assetServer.finalize();
  std::filesystem::remove_all(root);
}

TEST_F(PhScriptResourceLanguageTest, LoadSourceReadsTextAndInfersLanguage) {
  const auto path = uniqueTempPath(".tscript");
  writeText(path, "print('from file')\n");

  PhScriptResource script;
  EXPECT_TRUE(script.loadSource(PhFilePath::toUtf8(path)));
  EXPECT_EQ(script.language(), language->name());

  script.load();

  EXPECT_EQ(script.text(), "print('from file')\n");
  EXPECT_EQ(script.contentBytes(), script.text().size());

  std::filesystem::remove(path);
}

// The mapping belongs to the registered backends: an extension nothing claims
// leaves the resource without a language rather than guessing one.
TEST_F(PhScriptResourceLanguageTest, UnclaimedExtensionLeavesLanguageEmpty) {
  const auto path = uniqueTempPath(".unclaimed");
  writeText(path, "whatever");

  PhScriptResource script;
  EXPECT_TRUE(script.loadSource(PhFilePath::toUtf8(path)));
  EXPECT_TRUE(script.language().empty());

  std::filesystem::remove(path);
}

// Inference never clears: deserializing sets properties in archive order, so a
// sourcePath applied after the language must not undo it.
TEST_F(PhScriptResourceLanguageTest, UnclaimedPathKeepsAnAlreadySetLanguage) {
  PhScriptResource script;
  script.setLanguage("hand-picked");
  script.setSourcePath("/tmp/phantom-script.unclaimed");
  EXPECT_EQ(script.language(), "hand-picked");

  script.setSourcePath("");
  EXPECT_EQ(script.language(), "hand-picked");
}

TEST_F(PhScriptResourceLanguageTest, ReloadRereadsSourceFile) {
  const auto path = uniqueTempPath(".tscript");
  writeText(path, "first");

  PhScriptResource script;
  script.loadSource(PhFilePath::toUtf8(path));
  script.load();
  EXPECT_EQ(script.language(), language->name());
  EXPECT_EQ(script.text(), "first");

  writeText(path, "second");
  const uint64_t version = script.version();
  script.reload();

  EXPECT_EQ(script.text(), "second");
  EXPECT_EQ(script.version(), version + 1);
  EXPECT_TRUE(script.isDirty());

  std::filesystem::remove(path);
}

TEST_F(PhScriptResourceLanguageTest, SaveSourceWritesTextAndClearsDirty) {
  const auto path = uniqueTempPath(".tscript");

  PhScriptResource script;
  script.setText("print('saved')\n");

  ASSERT_TRUE(script.saveSource(PhFilePath::toUtf8(path)));
  // Resolved: under the project the path is stored as project://.
  EXPECT_EQ(PhFilePath::resolve(script.sourcePath()), path);
  EXPECT_EQ(script.language(), language->name());
  EXPECT_FALSE(script.isDirty());

  PhFile file(PhFilePath::toUtf8(path));
  ASSERT_TRUE(file.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_EQ(file.readAll(), "print('saved')\n");
  file.close();

  std::filesystem::remove(path);
}

TEST(PhTextResourceTest, InlineTextUpdatesSizeDirtyStateAndLineCount) {
  PhTextResource text;

  EXPECT_TRUE(text.empty());
  EXPECT_EQ(text.lineCount(), 0u);

  text.setText("hello\nworld");

  EXPECT_FALSE(text.empty());
  EXPECT_EQ(text.text(), "hello\nworld");
  EXPECT_EQ(text.contentBytes(), std::string("hello\nworld").size());
  EXPECT_EQ(text.lineCount(), 2u);
  EXPECT_TRUE(text.isDirty());
}

TEST(PhTextResourceTest, LoadSourceReadsText) {
  const auto path = uniqueTempPath(".txt");
  writeText(path, "from file\nsecond line");

  PhTextResource text;
  EXPECT_TRUE(text.loadSource(PhFilePath::toUtf8(path)));
  // Resolved: under the project the path is stored as project://.
  EXPECT_EQ(PhFilePath::resolve(text.sourcePath()), path);

  text.load();

  EXPECT_EQ(text.text(), "from file\nsecond line");
  EXPECT_EQ(text.contentBytes(), text.text().size());
  EXPECT_EQ(text.lineCount(), 2u);
  EXPECT_FALSE(text.isDirty()) << "opened, and shown as unsaved";

  std::filesystem::remove(path);
}

TEST(PhTextResourceTest, ReloadRereadsSourceFile) {
  const auto path = uniqueTempPath(".md");
  writeText(path, "first");

  PhTextResource text;
  text.loadSource(PhFilePath::toUtf8(path));
  text.load();
  EXPECT_EQ(text.text(), "first");

  writeText(path, "second\nthird");
  const uint64_t version = text.version();
  text.reload();

  EXPECT_EQ(text.text(), "second\nthird");
  EXPECT_EQ(text.lineCount(), 2u);
  EXPECT_EQ(text.version(), version + 1);
  EXPECT_TRUE(text.isDirty());

  std::filesystem::remove(path);
}

// An edit is not a reload: the users follow (the version moves), and the text
// written stays -- re-reading the file here threw every edit to a file-backed
// text away. Only an edit that moves the source reads the new file.
TEST(PhTextResourceTest, AnEditKeepsWhatWasWrittenAndFollowsANewSource) {
  const auto first = uniqueTempPath(".txt");
  const auto second = uniqueTempPath(".txt");
  writeText(first, "from the file");
  writeText(second, "from the other file");

  PhTextResource text;
  text.loadSource(PhFilePath::toUtf8(first));
  text.load();
  text.setText("written");
  const uint64_t version = text.version();
  text.edited();
  EXPECT_EQ(text.text(), "written");
  EXPECT_EQ(text.version(), version + 1);

  text.setSourcePath(PhFilePath::toUtf8(second));
  text.edited();
  EXPECT_EQ(text.text(), "from the other file");

  std::filesystem::remove(first);
  std::filesystem::remove(second);
}

TEST(PhTextResourceTest, SaveSourceWritesTextAndClearsDirty) {
  const auto path = uniqueTempPath(".txt");

  PhTextResource text;
  text.setText("saved text\n");

  ASSERT_TRUE(text.saveSource(PhFilePath::toUtf8(path)));
  // Resolved: under the project the path is stored as project://.
  EXPECT_EQ(PhFilePath::resolve(text.sourcePath()), path);
  EXPECT_FALSE(text.isDirty());

  PhFile file(PhFilePath::toUtf8(path));
  ASSERT_TRUE(file.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_EQ(file.readAll(), "saved text\n");
  file.close();

  std::filesystem::remove(path);
}

TEST(PhMediaTextureTest, AuthoringAndPlayingSettersNotify) {
  PhMediaTextureResource texture;
  std::vector<std::string> changed;
  texture.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  texture.setLoop(true);
  texture.setAutoPlay(true);
  texture.setVolume(0.5f);
  texture.setMute(true);
  texture.setPlaying(true);

  EXPECT_NE(std::find(changed.begin(), changed.end(), "loop"), changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "autoPlay"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "volume"), changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "mute"), changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "playing"),
            changed.end());
}

TEST(PhMaterial3dTest, ResourceDefinitionSettersNotify) {
  PhPbrMaterial3dResource pbr;
  std::vector<std::string> changed;
  pbr.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  auto texture = std::make_shared<PhImageTextureResource>();
  pbr.setBaseColor(PhColor::Red);
  pbr.setBaseMetalness(0.25f);
  pbr.setSpecularRoughness(0.75f);
  pbr.setUvScale({10.0f, 5.0f});
  pbr.setEmissionColorMap(PhRef<PhTextureResource>(
      std::static_pointer_cast<PhTextureResource>(texture)));

  EXPECT_NE(std::find(changed.begin(), changed.end(), "baseColor"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "baseMetalness"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "specularRoughness"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "uvScale"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "emissionColorMap"),
            changed.end());
}

TEST(PhMaterial3dTest, UnlitResourceDefinitionSettersNotify) {
  PhUnlitMaterial3dResource material;
  std::vector<std::string> changed;
  material.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  auto texture = std::make_shared<PhImageTextureResource>();
  material.setBaseColor(PhColor::Blue);
  material.setBaseColorMap(PhRef<PhTextureResource>(
      std::static_pointer_cast<PhTextureResource>(texture)));

  EXPECT_NE(std::find(changed.begin(), changed.end(), "baseColor"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "baseColorMap"),
            changed.end());
}

TEST(PhImageTextureTest, DefinitionSettersNotify) {
  PhImageTextureResource texture;
  std::vector<std::string> changed;
  texture.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    changed.push_back(event.propertyPath);
  });

  auto image = std::make_shared<PhImage>(2, 2, PhImage::Format::RGBA8);
  texture.setSourcePath("/tmp/phantom-test-texture.png");
  texture.setImage(image);

  EXPECT_NE(std::find(changed.begin(), changed.end(), "sourcePath"),
            changed.end());
  EXPECT_NE(std::find(changed.begin(), changed.end(), "image"), changed.end());
}

// A reload reads the file again and puts the new picture in place of the old
// one whole; a file that does not read leaves the picture there, so a draw
// never meets none in between.
TEST(PhImageTextureTest, ReloadReReadsSourceBackedImage) {
  const auto path = uniqueTempPath(".png");
  ASSERT_TRUE(PhWriteImage(PhFilePath::toUtf8(path),
                           PhImage(4, 4, PhImage::Format::RGBA8)));
  PhImageTextureResource tex;
  tex.setSourcePath(PhFilePath::toUtf8(path));
  tex.load();
  ASSERT_NE(tex.image(), nullptr);
  EXPECT_EQ(tex.image()->width(), 4);

  ASSERT_TRUE(PhWriteImage(PhFilePath::toUtf8(path),
                           PhImage(8, 2, PhImage::Format::RGBA8)));
  tex.reload();
  ASSERT_NE(tex.image(), nullptr);
  EXPECT_EQ(tex.image()->width(), 8);

  std::filesystem::remove(path);
  const auto kept = tex.image();
  tex.reload();
  EXPECT_EQ(tex.image(), kept);
}

TEST(PhImageTextureTest, ReloadKeepsImageWhenNotSourceBacked) {
  PhImageTextureResource tex;
  auto image = std::make_shared<PhImage>(2, 2, PhImage::Format::RGBA8);
  tex.setImage(image);
  tex.load();

  // No source to re-read: reloading leaves the in-memory image untouched.
  tex.reload();
  EXPECT_EQ(tex.image(), image);
}

// ============================================================================
// PhResourceServer: ID cache & lifecycle
// ============================================================================

TEST(PhResourceServerTest, CreateAndCache) {
  PhResourceServer server;
  server.initialize();

  auto r1 = server.create<TestResource>("id-foo");
  ASSERT_NE(r1, nullptr);
  // Holder-driven resources are cached alive and Ready, but stay offline until
  // an active holder claims them (no auto-enable).
  EXPECT_TRUE(r1->isLoaded());
  EXPECT_EQ(r1->enableCallCount, 0);

  // Same ID returns the same instance
  auto r2 = server.create<TestResource>("id-foo");
  EXPECT_EQ(r1.get(), r2.get());

  EXPECT_EQ(server.cacheSize(), 1u);
  EXPECT_TRUE(server.isCreated("id-foo"));

  server.finalize();
}

TEST(PhResourceServerTest, Destroy) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("id-bar");
  ASSERT_NE(r, nullptr);
  r->enable(); // simulate an active holder claim

  server.destroy("id-bar");
  EXPECT_FALSE(server.isCreated("id-bar"));
  EXPECT_EQ(r->disableCallCount, 1);
  EXPECT_EQ(r->unloadCallCount, 1);

  server.finalize();
}

TEST(PhResourceServerTest, DestroyAll) {
  PhResourceServer server;
  server.initialize();

  server.create<TestResource>("id-a");
  server.create<TestResource>("id-b");
  EXPECT_EQ(server.cacheSize(), 2u);

  server.destroyAll();
  EXPECT_EQ(server.cacheSize(), 0u);

  server.finalize();
}

TEST(PhResourceServerTest, PathResolution) {
  const AssetsRootScope assetsRoot("/project");

  EXPECT_EQ(PhFilePath::resolve("assets://textures/t.png"),
            std::filesystem::path("/project/textures/t.png"));
  EXPECT_EQ(PhFilePath::resolveString("/abs/path.bin"), "/abs/path.bin");
}

TEST(PhResourceServerTest, CreatedIds) {
  PhResourceServer server;
  server.initialize();

  server.create<TestResource>("id-x");
  server.create<TestResource>("id-y");

  auto ids = server.createdIds();
  EXPECT_EQ(ids.size(), 2u);

  server.finalize();
}

TEST(PhResourceServerTest, SyncCreateSetsReadyState) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("sync-state-id");
  ASSERT_NE(r, nullptr);
  EXPECT_TRUE(r->isLoaded());
  EXPECT_EQ(r->loadStatus(), PhResourceStatus::Ready);

  server.finalize();
}

TEST(PhResourceServerTest, CreateByTypeNameConstructsReflectedResource) {
  PhResourceServer server;
  server.initialize();

  auto resource = server.create("TextResource", "typed-text");

  auto text = std::dynamic_pointer_cast<PhTextResource>(resource);
  ASSERT_TRUE(text);
  EXPECT_EQ(text->id(), "typed-text");
  EXPECT_TRUE(text->isLoaded());
  EXPECT_TRUE(text->isLoaded());
  EXPECT_EQ(server.findById("typed-text"), text);

  EXPECT_EQ(server.create("__MissingResourceType", "missing"), nullptr);
  EXPECT_EQ(server.create("Object", "not-resource"), nullptr);

  server.finalize();
}

TEST(PhResourceServerTest, CreateAsyncByTypeNameEventuallyCreatesResource) {
  PhResourceServer server;
  server.initialize();

  auto resource =
      createInBackground<PhTextResource>(server, "typed-text-async");
  ASSERT_TRUE(resource);

  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));

  auto text = std::dynamic_pointer_cast<PhTextResource>(
      server.findById("typed-text-async"));
  ASSERT_TRUE(text);
  EXPECT_TRUE(text->isLoaded());

  server.finalize();
}

TEST(PhResourceServerTest, FactoryCanResolveAndCreateResources) {
  PhResourceServer server;
  server.initialize();

  auto dependency = server.create<TestResource>("dependency");
  std::shared_ptr<PhResource> nested;
  std::shared_ptr<PhResource> owner;

  EXPECT_NO_THROW(owner = server.createInternal(
                      "owner",
                      [&]() -> std::shared_ptr<PhResource> {
                        EXPECT_EQ(server.findById("dependency"), dependency);
                        nested = server.create<TestResource>("nested");
                        return std::make_shared<TestResource>();
                      },
                      PhResourceLoad::InBackground));

  ASSERT_NE(owner, nullptr);
  EXPECT_EQ(server.findById("owner"), owner);
  EXPECT_EQ(server.findById("nested"), nested);

  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));
  EXPECT_TRUE(owner->isLoaded());
  server.finalize();
}

// ============================================================================
// PhResourceServer: async loading
// ============================================================================

TEST(PhResourceServerTest, AsyncCreateEventuallyReady) {
  PhResourceServer server;
  server.initialize();

  auto r = createInBackground<SlowResource>(server, "async-id-1");
  ASSERT_NE(r, nullptr);

  // The whole of it, bringing it online included (Ready is only the data).
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));

  EXPECT_TRUE(r->isLoaded());
  EXPECT_TRUE(r->loadCalled.load());

  server.finalize();
}

TEST(PhResourceServerTest, ReloadQueueDrainsOnApply) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("reload-id");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->loadCallCount, 1);
  EXPECT_FALSE(r->isDirty());

  // Requesting a reload does not touch the live resource yet.
  server.queueReload("reload-id");
  EXPECT_EQ(r->loadCallCount, 1);
  EXPECT_TRUE(r->isDirty());

  // The safe point applies it.
  server.processQueuedReloads();
  EXPECT_EQ(r->unloadCallCount, 1);
  EXPECT_EQ(r->loadCallCount, 2);

  // Queue is drained: a second apply is a no-op.
  server.processQueuedReloads();
  EXPECT_EQ(r->loadCallCount, 2);

  server.finalize();
}

TEST(PhResourceServerTest, QueueReloadResourceMarksDirty) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("resource-reload");
  ASSERT_NE(r, nullptr);
  EXPECT_FALSE(r->isDirty());

  server.queueReload(*r);

  EXPECT_TRUE(r->isDirty());
  EXPECT_EQ(r->loadCallCount, 1);

  server.processQueuedReloads();
  EXPECT_EQ(r->unloadCallCount, 1);
  EXPECT_EQ(r->loadCallCount, 2);

  server.finalize();
}

TEST(PhResourceServerTest, CommandAfterApplyCanQueueReloadOnUndoRedo) {
  PhResourceServer server;
  server.initialize();
  PhCommandServer commands;

  auto r = server.create<TestResource>("command-reload");
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(r->loadCallCount, 1);

  auto afterApply = [&server](PhObject *object) {
    auto *resource = dynamic_cast<PhResource *>(object);
    ASSERT_NE(resource, nullptr);
    server.queueReload(*resource);
  };

  commands.execute(std::make_unique<PhSetPropertyCommand>(
      r.get(), "weight", PhVariant(static_cast<size_t>(64)), 0, afterApply));
  server.processQueuedReloads();
  EXPECT_EQ(r->weight, 64u);
  EXPECT_EQ(r->unloadCallCount, 1);
  EXPECT_EQ(r->loadCallCount, 2);

  commands.undo();
  server.processQueuedReloads();
  EXPECT_EQ(r->weight, 0u);
  EXPECT_EQ(r->unloadCallCount, 2);
  EXPECT_EQ(r->loadCallCount, 3);

  commands.redo();
  server.processQueuedReloads();
  EXPECT_EQ(r->weight, 64u);
  EXPECT_EQ(r->unloadCallCount, 3);
  EXPECT_EQ(r->loadCallCount, 4);

  server.finalize();
}

TEST(PhResourceServerTest, ReloadRequestForUnknownIdIsIgnored) {
  PhResourceServer server;
  server.initialize();

  server.queueReload("missing-id");
  server.processQueuedReloads(); // must not throw

  server.finalize();
}

TEST(PhResourceServerTest, AQueuedReloadIsAppliedWhereItIsAskedFor) {
  PhResourceServer server;
  server.initialize();

  auto reloadable = server.create<TestResource>("safe-point-reload");
  ASSERT_NE(reloadable, nullptr);
  server.queueReload("safe-point-reload");
  server.processQueuedReloads();
  EXPECT_EQ(reloadable->unloadCallCount, 1);
  EXPECT_EQ(reloadable->loadCallCount, 2);

  server.finalize();
}

TEST(PhResourceServerTest, ReloadRequestWaitsForPendingAsyncLoad) {
  PhResourceServer server;
  server.initialize();

  auto resource =
      std::static_pointer_cast<SlowReloadResource>(server.createInternal(
          "pending-reload",
          []() { return std::make_shared<SlowReloadResource>(); },
          PhResourceLoad::InBackground));
  ASSERT_NE(resource, nullptr);

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!resource->loadStarted.load() &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  ASSERT_TRUE(resource->loadStarted.load());

  server.queueReload("pending-reload");
  server.processQueuedReloads();
  EXPECT_EQ(resource->reloadCallCount.load(), 0);

  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));
  EXPECT_TRUE(resource->isLoaded());
  server.processQueuedReloads();
  EXPECT_EQ(resource->reloadCallCount.load(), 1);

  server.finalize();
}

TEST(PhResourceServerTest, AsyncCreateSameIdReturnsSameInstance) {
  PhResourceServer server;
  server.initialize();

  auto r1 = createInBackground<SlowResource>(server, "async-id-2");
  auto r2 = createInBackground<SlowResource>(server, "async-id-2");
  EXPECT_EQ(r1.get(), r2.get());

  waitUntilReady(r1);
  EXPECT_TRUE(r1->isLoaded());

  server.finalize();
}

TEST(PhResourceServerTest, WaitForLoadsBlocksUntilEveryLoadIsOver) {
  PhResourceServer server;
  server.initialize();

  createInBackground<SlowResource>(server, "wait-id-1");
  createInBackground<SlowResource>(server, "wait-id-2");
  createInBackground<SlowResource>(server, "wait-id-3");

  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));

  for (const auto &id : server.createdIds())
    EXPECT_TRUE(server.findById(id)->isLoaded()) << id << " not ready";

  server.finalize();
}

namespace {

// Fails its first load, then loads.
class FlakyResource : public PhResource {
public:
  int attempts = 0;

protected:
  void onLoad() override {
    if (++attempts == 1)
      throw std::runtime_error("the file is not there yet");
  }
};

// Loads itself again from inside its own load, as a type's helper can.
class ReentrantResource : public PhResource {
protected:
  void onLoad() override { load(); }
};

} // namespace

// Whoever moves its file has the loads of others wait, and not its own.
TEST(PhResourceTest, APausedLoadBeginsOnceItIsResumed) {
  SlowReloadResource resource;
  ASSERT_TRUE(resource.pauseLoads(std::chrono::seconds(1)));
  std::thread other([&] { resource.load(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(resource.loadStarted);
  EXPECT_EQ(resource.loadStatus(), PhResourceStatus::Unloaded);
  resource.resumeLoads();
  other.join();
  EXPECT_TRUE(resource.isLoaded());

  resource.unload();
  ASSERT_TRUE(resource.pauseLoads(std::chrono::seconds(1)));
  resource.load();
  EXPECT_TRUE(resource.isLoaded());
  resource.resumeLoads();

  // One that runs already is waited for.
  resource.unload();
  resource.loadStarted = false;
  std::thread running([&] { resource.load(); });
  while (!resource.loadStarted)
    std::this_thread::yield();
  EXPECT_FALSE(resource.pauseLoads(std::chrono::milliseconds(0)));
  EXPECT_TRUE(resource.pauseLoads(std::chrono::seconds(5)));
  EXPECT_TRUE(resource.isLoaded());
  resource.resumeLoads();
  running.join();
}

// A load asked for comes on a loading thread and is told: Loading, then Ready.
TEST(PhResourceServerTest, ARequestedLoadIsToldWhenItIsReady) {
  PhResourceServer server;
  server.initialize();
  auto resource = server.createInternal(
      "requested", [] { return std::make_shared<SlowReloadResource>(); },
      PhResourceLoad::InBackground);
  std::mutex heardMutex;
  std::condition_variable heardSome;
  std::vector<PhResourceStatus> heard;
  const uint64_t listening =
      resource->changed().connect([&](const PhResourceChangedEvent &event) {
        const std::lock_guard lock(heardMutex);
        heard.push_back(event.status);
        heardSome.notify_all();
      });
  EXPECT_TRUE(resource->waitLoaded(std::chrono::seconds(5)));
  EXPECT_EQ(resource->loadStatus(), PhResourceStatus::Ready);
  {
    // Told just after the waiters wake, from the loading thread: it may still
    // be on its way.
    std::unique_lock lock(heardMutex);
    EXPECT_TRUE(heardSome.wait_for(lock, std::chrono::seconds(5), [&] {
      return !heard.empty() && heard.back() == PhResourceStatus::Ready;
    }));
  }
  resource->changed().disconnect(listening);
  server.finalize();
}

// A load on this thread while a loading thread is at it waits for that one:
// the resource is read once.
TEST(PhResourceServerTest, ALoadMeetingOneUnderWayWaitsForIt) {
  PhResourceServer server;
  server.initialize();
  auto resource =
      std::static_pointer_cast<SlowReloadResource>(server.createInternal(
          "met", [] { return std::make_shared<SlowReloadResource>(); },
          PhResourceLoad::InBackground));
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!resource->loadStarted.load() &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  ASSERT_TRUE(resource->loadStarted.load());
  resource->load();
  EXPECT_TRUE(resource->isLoaded());
  EXPECT_EQ(resource->loadCallCount.load(), 1);
  server.finalize();
}

// A load that threw says why and is tried again by the next load.
TEST(PhResourceTest, AFailedLoadSaysWhyAndIsTriedAgain) {
  FlakyResource resource;
  EXPECT_THROW(resource.load(), std::runtime_error);
  EXPECT_EQ(resource.loadStatus(), PhResourceStatus::Failed);
  EXPECT_EQ(resource.loadError(), "the file is not there yet");
  resource.load();
  EXPECT_EQ(resource.loadStatus(), PhResourceStatus::Ready);
  EXPECT_TRUE(resource.loadError().empty());
}

// A load from inside the load returns instead of waiting for itself.
TEST(PhResourceTest, ALoadFromInsideTheLoadReturns) {
  ReentrantResource resource;
  resource.load();
  EXPECT_TRUE(resource.isLoaded());
}

TEST(PhResourceServerTest, AsyncThenSyncReturnsSameReadyInstance) {
  PhResourceServer server;
  server.initialize();

  auto r1 = createInBackground<SlowResource>(server, "async-sync-id");
  waitUntilReady(r1);

  // Sync create after async has finished should return the same cached instance
  auto r2 = server.create<SlowResource>("async-sync-id");
  EXPECT_EQ(r1.get(), r2.get());
  EXPECT_TRUE(r2->isLoaded());

  server.finalize();
}

// ============================================================================
// PhAssetServer: project-local source paths
// ============================================================================

TEST(PhAssetServerTest, MakeAssetSourcePathUsesAssetsUriForProjectFiles) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhAssetServerTest_assets";
  const auto assets = root / "assets";
  const auto model = assets / "Models" / "sample.glb";
  const auto external = root / "external.glb";

  std::filesystem::create_directories(model.parent_path());
  const AssetsRootScope assetsRoot(assets);

  EXPECT_EQ(PhAssetServer::makeAssetSourcePath(model.string()),
            "assets://Models/sample.glb");
  EXPECT_EQ(PhAssetServer::makeAssetSourcePath(external.string()),
            std::filesystem::absolute(external).lexically_normal().string());
}

// Every mode names its data file directly: project-owned data through an
// assets:// URI, an external reference through an absolute path.
TEST(PhAssetServerTest, ResolveSourceSupportsAssetsUri) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhAssetServerTest_resolve";
  const auto assets = root / "assets";
  const auto model = assets / "Models" / "sample.glb";
  const auto external = root / "external" / "sample.glb";

  std::filesystem::create_directories(model.parent_path());
  std::filesystem::create_directories(external.parent_path());
  const AssetsRootScope assetsRoot(assets);

  PhAsset copied;
  copied.mode = PhAssetMode::Copy;
  copied.source = "assets://Models/sample.glb";
  EXPECT_EQ(std::filesystem::path(PhAssetServer::resolveSource(copied)),
            std::filesystem::absolute(model).lexically_normal());

  PhAsset internal;
  internal.mode = PhAssetMode::Internal;
  internal.source = "assets://Models/sample.glb";
  EXPECT_EQ(std::filesystem::path(PhAssetServer::resolveSource(internal)),
            std::filesystem::absolute(model).lexically_normal());

  // A reference points outside the project and resolves to itself.
  PhAsset referenced;
  referenced.mode = PhAssetMode::Reference;
  referenced.source = external.string();
  EXPECT_EQ(PhAssetServer::resolveSource(referenced), external.string());
}

TEST(PhAssetServerTest, TextResourceCanBeCreatedAndPersisted) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhAssetServerTest_text";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Texts" / "note.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  const AssetsRootScope assetsRoot(assets);

  PhAssetServer assetServer;
  PhResourceServer resourceServer;
  assetServer.setResourceServer(&resourceServer);
  ASSERT_TRUE(assetServer.initialize());
  ASSERT_TRUE(resourceServer.initialize());

  const auto types = assetServer.availableAssetTypes();
  EXPECT_NE(std::find(types.begin(), types.end(), "TextResource"), types.end());

  ASSERT_TRUE(
      assetServer.createAsset("TextResource", PhFilePath::toUtf8(assetPath)));
  const PhAsset *asset = assetServer.findByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(asset, nullptr);
  EXPECT_EQ(asset->typeName, "TextResource");

  ASSERT_TRUE(assetServer.openAsset(PhFilePath::toUtf8(assetPath)) != nullptr);
  auto resource = std::dynamic_pointer_cast<PhTextResource>(
      resourceServer.findById(asset->id));
  ASSERT_TRUE(resource);
  EXPECT_TRUE(resource->text().empty());
  EXPECT_FALSE(resource->sourcePath().empty());

  resource->setText("persisted note\n");
  ASSERT_TRUE(resource->saveSource());

  const std::string assetId = asset->id;
  resourceServer.destroy(assetId);
  ASSERT_TRUE(assetServer.openAsset(PhFilePath::toUtf8(assetPath)) != nullptr);

  auto reloaded = std::dynamic_pointer_cast<PhTextResource>(
      resourceServer.findById(assetId));
  ASSERT_TRUE(reloaded);
  EXPECT_EQ(reloaded->text(), "persisted note\n");
  EXPECT_FALSE(reloaded->sourcePath().empty());

  resourceServer.finalize();
  assetServer.finalize();
  std::filesystem::remove_all(root);
}

// A text asset whose file is gone loads as empty and says so. Deleting a script
// from disk, or opening a project where one was removed, must not be fatal: the
// paths that ask a resource to load are not the ones that could do anything
// about a missing file, so throwing there ends the process.
TEST(PhTextResourceTest, AMissingSourceFileLoadsEmptyInsteadOfThrowing) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "PhTextResource_missing";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const fs::path script = dir / "Gone.py";

  {
    std::ofstream out(script);
    out << "speed = 1.0\n";
  }

  PhScriptResource resource;
  ASSERT_TRUE(resource.loadSource(PhFilePath::toUtf8(script)));
  EXPECT_FALSE(resource.text().empty());

  // The file goes away behind its back, which is what deleting an asset does,
  // and something asks it to load again -- the path that used to abort.
  fs::remove(script);
  EXPECT_NO_THROW(resource.loadSource(PhFilePath::toUtf8(script)));
  EXPECT_TRUE(resource.text().empty());
  // It still knows what it is, so putting the file back is all it takes.
  EXPECT_NE(resource.sourcePath().find("Gone.py"), std::string::npos);

  // And loading one that never existed is equally survivable.
  PhScriptResource never;
  EXPECT_NO_THROW(never.loadSource(PhFilePath::toUtf8(dir / "NeverThere.py")));
  EXPECT_TRUE(never.text().empty());

  fs::remove_all(dir);
}

// A model's material is shown by its own name everywhere it is referenced,
// not by "<model>#mat:materials/0".
TEST(PhResourceContainerTest, ASubresourceCarriesTheNameItWasFiledUnder) {
  PhResourceContainer container;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  container.addResource("mat:materials/0", "Brushed Steel",
                        "PbrMaterial3dResource", material);
  EXPECT_EQ(material->name(), "Brushed Steel");

  auto unnamed = std::make_shared<PhPbrMaterial3dResource>();
  unnamed->setName("Kept");
  container.addResource("mat:materials/1", "", "PbrMaterial3dResource",
                        unnamed);
  EXPECT_EQ(unnamed->name(), "Kept");
}

// A view keeps the geometry it was taken with, whole: a replacement made after
// it (a skin bending, an edit regenerating a primitive) is the next view's.
TEST(PhMesh3dResourceTest, AViewKeepsTheGeometryItWasTakenWith) {
  PhMesh3dResource mesh(PhPrimitiveMesh3d::makeBoxGeometry());
  const PhMesh3dResource::View taken = mesh.view();
  const uint32_t before = taken.mesh().vertexCount();
  mesh.setMesh(PhPrimitiveMesh3d::makeSphereGeometry());
  EXPECT_EQ(taken.mesh().vertexCount(), before);
  EXPECT_NE(mesh.view().mesh().vertexCount(), before);
}

// What a draw reads from one view agrees with itself however often another
// thread replaces the geometry: its counts and its data are one geometry's.
TEST(PhMesh3dResourceTest, AViewNeverMixesTwoGeometries) {
  PhMesh3dResource mesh(PhPrimitiveMesh3d::makeBoxGeometry());
  std::atomic<bool> stop{false};
  std::thread replacing([&] {
    for (int i = 0; !stop; ++i)
      mesh.setMesh(i % 2 ? PhPrimitiveMesh3d::makeBoxGeometry()
                         : PhPrimitiveMesh3d::makeSphereGeometry());
  });
  int mixed = 0;
  for (int i = 0; i < 20000; ++i) {
    const PhMesh3dResource::View view = mesh.view();
    const PhMesh3d &geometry = view.mesh();
    if (geometry.vertexData().size() !=
        geometry.vertexCount() * sizeof(PhMesh3d::Vertex))
      ++mixed;
  }
  stop = true;
  replacing.join();
  EXPECT_EQ(mixed, 0);
}

// Text read on a scene's thread (a script compiling) while the engine's thread
// replaces it: every read is one whole version, never a string half written.
TEST(PhTextResourceTest, TextReadWhileReplacedIsOneWholeVersion) {
  PhTextResource text;
  const std::string a(4096, 'a');
  const std::string b(8192, 'b');
  text.setText(a);
  std::atomic<bool> stop{false};
  std::thread replacing([&] {
    for (int i = 0; !stop; ++i)
      text.setText(i % 2 ? a : b);
  });
  int torn = 0;
  for (int i = 0; i < 20000; ++i) {
    const std::string read = text.text();
    if (read != a && read != b)
      ++torn;
  }
  stop = true;
  replacing.join();
  EXPECT_EQ(torn, 0);
}

// A draw walks a shader material's textures and parameters while the engine's
// thread adds to them. Walking the maps themselves crashed when one grew under
// it; a draw now walks the version it took.
TEST(PhMaterialSnapshotTest, AShaderMaterialGrowingWhileDrawnIsWalkedWhole) {
  PhShaderMaterial3dResource material;
  std::atomic<bool> stop{false};
  std::thread setting([&] {
    for (int i = 0; !stop; ++i) {
      material.setFloat("f" + std::to_string(i % 512), static_cast<float>(i));
      material.setTexture("t" + std::to_string(i % 64),
                          std::make_shared<PhImageTextureResource>());
    }
  });
  int walked = 0;
  for (int i = 0; i < 20000; ++i) {
    material.updateTextures();
    walked += material.hasLiveTexture() ? 0 : 1;
  }
  stop = true;
  setting.join();
  EXPECT_EQ(walked, 20000);
}

// The same for a PBR material's maps: a draw copies them while a setter
// replaces them, which with one shared field could free a texture mid-copy.
TEST(PhMaterialSnapshotTest, APbrMaterialsMapsReplacedWhileDrawnStayWhole) {
  PhPbrMaterial3dResource material;
  auto first = std::make_shared<PhImageTextureResource>();
  auto second = std::make_shared<PhImageTextureResource>();
  std::atomic<bool> stop{false};
  std::thread setting([&] {
    for (int i = 0; !stop; ++i) {
      material.setBaseColorMap(
          PhRef<PhTextureResource>(i % 2 ? first : second));
      material.setNormalMap(PhRef<PhTextureResource>(i % 2 ? second : first));
    }
  });
  for (int i = 0; i < 20000; ++i) {
    material.updateTextures();
    EXPECT_FALSE(material.hasLiveTexture());
  }
  stop = true;
  setting.join();
}

// Content is let go only while nothing holds the resource online, and read
// again when something takes it up.
TEST(PhResourceReleaseTest, OnlyWhatNothingHoldsIsLetGoAndItIsReadAgain) {
  TestResource r;
  r.releasable = true;
  r.bytes = 100;
  r.enable();
  EXPECT_FALSE(r.releaseIfUnused()) << "held: a scene draws it";
  r.disable();
  EXPECT_TRUE(r.releaseIfUnused());
  EXPECT_EQ(r.loadStatus(), PhResourceStatus::Unloaded);
  EXPECT_EQ(r.unloadCallCount, 1);
  EXPECT_FALSE(r.releaseIfUnused()) << "nothing left to let go";

  r.enable();
  EXPECT_TRUE(r.isLoaded());
  EXPECT_EQ(r.loadCallCount, 2);
  r.disable();
}

// Content that could not be read again as it is -- made in code, typed into --
// stays, however far over the budget memory is.
TEST(PhResourceReleaseTest, WhatCannotBeReadAgainStays) {
  PhResourceServer server;
  server.initialize();
  auto kept = server.create<TestResource>("release-kept");
  kept->bytes = 1000;
  EXPECT_EQ(server.releaseUnused(0, std::chrono::milliseconds(0)), 0u);
  EXPECT_TRUE(kept->isLoaded());
  server.finalize();
}

// Over the budget, the longest unused goes first, and only until it fits;
// what was used a moment ago stays even then.
TEST(PhResourceReleaseTest, OverTheBudgetTheLongestUnusedGoesFirst) {
  PhResourceServer server;
  server.initialize();
  std::vector<std::shared_ptr<TestResource>> made;
  for (const char *id :
       {"release-oldest", "release-middle", "release-newest"}) {
    auto r = server.create<TestResource>(id);
    r->releasable = true;
    r->bytes = 100;
    // Used, then let go: in this order.
    r->enable();
    r->disable();
    made.push_back(r);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(server.contentBytes(), 300u);

  EXPECT_EQ(server.releaseUnused(150, std::chrono::milliseconds(0)), 200u);
  EXPECT_FALSE(made[0]->isLoaded());
  EXPECT_FALSE(made[1]->isLoaded());
  EXPECT_TRUE(made[2]->isLoaded());

  made[0]->enable();
  made[0]->disable();
  EXPECT_EQ(server.releaseUnused(0, std::chrono::hours(1)), 0u)
      << "nothing has been unused for an hour";
  server.finalize();
}

// A claim racing a release: whoever enables finds it loaded, never let go
// under it.
TEST(PhResourceReleaseTest, AClaimMadeWhileReleasingFindsItLoaded) {
  TestResource r;
  r.releasable = true;
  r.bytes = 100;
  r.load();
  std::atomic<bool> stop{false};
  std::thread releasing([&] {
    while (!stop)
      r.releaseIfUnused();
  });
  int foundGone = 0;
  for (int i = 0; i < 20000; ++i) {
    r.enable();
    if (!r.isLoaded())
      ++foundGone;
    r.disable();
  }
  stop = true;
  releasing.join();
  EXPECT_EQ(foundGone, 0);
}

// A picture read from its file is let go and read again; one handed over in
// code has no file to come back from and stays.
TEST(PhResourceReleaseTest, APictureFromItsFileIsLetGoAndReadAgain) {
  const auto dir =
      std::filesystem::temp_directory_path() / "ph_release_picture_test";
  std::filesystem::create_directories(dir);
  const auto file = dir / "picture.png";
  auto pixels = PhImage::createSolid(8, 8, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  ASSERT_TRUE(pixels && PhWriteImage(PhFilePath::toUtf8(file), *pixels));

  PhImageTextureResource texture;
  texture.loadSource(PhFilePath::toUtf8(file));
  texture.load();
  ASSERT_NE(texture.image(), nullptr);
  EXPECT_GT(texture.contentBytes(), 0u);
  EXPECT_TRUE(texture.canReleaseContent());
  EXPECT_TRUE(texture.releaseIfUnused());
  EXPECT_EQ(texture.image(), nullptr);
  EXPECT_EQ(texture.contentBytes(), 0u);

  texture.load();
  ASSERT_NE(texture.image(), nullptr);
  EXPECT_EQ(texture.image()->width(), 8);

  texture.setImage(PhImage::createSolid(4, 4, PhColor::White));
  EXPECT_FALSE(texture.canReleaseContent()) << "made in code";
  EXPECT_FALSE(texture.releaseIfUnused());
  std::filesystem::remove_all(dir);
}

// Read ahead only while there is room: past the memory budget a read-ahead
// would be let go again, so it waits until something uses it.
TEST(PhResourceReleaseTest, AReadAheadPastTheBudgetWaitsToBeUsed) {
  PhResourceServer server;
  server.initialize();
  auto big = server.create<TestResource>("ahead-big");
  big->bytes = std::numeric_limits<size_t>::max() / 4;
  const auto make = [] { return std::make_shared<TestResource>(); };
  auto ahead =
      server.createInternal("ahead-waits", make, PhResourceLoad::IfRoom);
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));
  EXPECT_FALSE(ahead->isLoaded());

  big->bytes = 0;
  auto room = server.createInternal("ahead-room", make, PhResourceLoad::IfRoom);
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(5)));
  EXPECT_TRUE(room->isLoaded());
  server.finalize();
}
