#include <PhAsset.hpp>
#include <PhAssetServer.hpp>
#include <PhFile.hpp>
#include <PhFilePath.hpp>
#include <PhReflection.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <thread>

// ============================================================================
// Concrete resource for testing (no GPU dependency)
// ============================================================================

class TestResource : public PhResource {
public:
  int updateCallCount = 0;
  bool enabledCalled = false;
  bool disabledCalled = false;

  void enabled() override { enabledCalled = true; }
  void disabled() override { disabledCalled = true; }
};

// ============================================================================
// Async test helpers
// ============================================================================

class SlowResource : public PhResource {
public:
  std::atomic<bool> loadCalled{false};

  void enabled() override {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    loadCalled.store(true, std::memory_order_release);
  }
};

class MainThreadResource : public PhResource {
public:
  std::atomic<bool> bgLoadCalled{false};
  std::atomic<bool> mainFinalizeCalled{false};

  void enabled() override {
    bgLoadCalled.store(true, std::memory_order_release);
  }

  bool needsMainThreadFinalize() const override { return true; }

  void finalizeOnMainThread() override {
    mainFinalizeCalled.store(true, std::memory_order_release);
  }
};

static void waitUntilReady(const std::shared_ptr<PhResource> &r,
                           int timeoutMs = 2000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (!r->isReady() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

// ============================================================================
// PhResource: dirty tracking & versioning
// ============================================================================

TEST(PhResourceTest, InitialState) {
  TestResource r;
  EXPECT_FALSE(r.isDirty());
  EXPECT_EQ(r.getVersion(), 0u);
  EXPECT_FALSE(r.getId().empty());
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
  EXPECT_EQ(r.getVersion(), 1u);
  r.incrementVersion();
  EXPECT_EQ(r.getVersion(), 2u);
}

TEST(PhResourceTest, IdAndSize) {
  TestResource r;
  r.setId("test-id-1234");
  EXPECT_EQ(r.getId(), "test-id-1234");

  r.setSize(1024);
  EXPECT_EQ(r.getSize(), 1024u);
}

// ============================================================================
// PhResourceServer: ID cache & lifecycle
// ============================================================================

TEST(PhResourceServerTest, CreateAndCache) {
  PhResourceServer server;
  server.initialize();

  auto r1 = server.create<TestResource>("id-foo");
  ASSERT_NE(r1, nullptr);
  EXPECT_TRUE(r1->enabledCalled);

  // Same ID returns the same instance
  auto r2 = server.create<TestResource>("id-foo");
  EXPECT_EQ(r1.get(), r2.get());

  EXPECT_EQ(server.getCacheSize(), 1u);
  EXPECT_TRUE(server.isCreated("id-foo"));

  server.finalize();
}

TEST(PhResourceServerTest, Destroy) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("id-bar");
  ASSERT_NE(r, nullptr);

  server.destroy("id-bar");
  EXPECT_FALSE(server.isCreated("id-bar"));
  EXPECT_TRUE(r->disabledCalled);

  server.finalize();
}

TEST(PhResourceServerTest, DestroyAll) {
  PhResourceServer server;
  server.initialize();

  server.create<TestResource>("id-a");
  server.create<TestResource>("id-b");
  EXPECT_EQ(server.getCacheSize(), 2u);

  server.destroyAll();
  EXPECT_EQ(server.getCacheSize(), 0u);

  server.finalize();
}

TEST(PhResourceServerTest, PathResolution) {
  PhResourceServer server;
  server.initialize();
  server.setProjectRoot("/project");

  EXPECT_EQ(server.resolvePath("assets://textures/t.png"),
            "/project/textures/t.png");
  EXPECT_EQ(server.resolvePath("/abs/path.bin"), "/abs/path.bin");

  server.finalize();
}

TEST(PhResourceServerTest, NamedResources) {
  PhResourceServer server;
  server.initialize();

  auto res = std::make_shared<TestResource>();
  EXPECT_TRUE(server.registerResource("myRes", res));
  EXPECT_TRUE(server.hasResource("myRes"));

  auto retrieved = server.getResource("myRes");
  EXPECT_EQ(retrieved.get(), res.get());

  EXPECT_TRUE(server.unregisterResource("myRes"));
  EXPECT_FALSE(server.hasResource("myRes"));

  server.finalize();
}

TEST(PhResourceServerTest, GetCreatedIds) {
  PhResourceServer server;
  server.initialize();

  server.create<TestResource>("id-x");
  server.create<TestResource>("id-y");

  auto ids = server.getCreatedIds();
  EXPECT_EQ(ids.size(), 2u);

  server.finalize();
}

TEST(PhResourceServerTest, SyncCreateSetsReadyState) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("sync-state-id");
  ASSERT_NE(r, nullptr);
  EXPECT_TRUE(r->isReady());
  EXPECT_EQ(r->getState(), ResourceState::Ready);

  server.finalize();
}

// ============================================================================
// PhResourceServer: async loading
// ============================================================================

TEST(PhResourceServerTest, AsyncCreateEventuallyReady) {
  PhResourceServer server;
  server.initialize();

  auto r = server.createAsync<SlowResource>("async-id-1");
  ASSERT_NE(r, nullptr);

  waitUntilReady(r);

  EXPECT_TRUE(r->isReady());
  EXPECT_TRUE(r->loadCalled.load());

  server.finalize();
}

TEST(PhResourceServerTest, AsyncCreateSameIdReturnsSameInstance) {
  PhResourceServer server;
  server.initialize();

  auto r1 = server.createAsync<SlowResource>("async-id-2");
  auto r2 = server.createAsync<SlowResource>("async-id-2");
  EXPECT_EQ(r1.get(), r2.get());

  waitUntilReady(r1);
  EXPECT_TRUE(r1->isReady());

  server.finalize();
}

TEST(PhResourceServerTest, AsyncCreateWithMainThreadFinalize) {
  PhResourceServer server;
  server.initialize();

  auto r = server.createAsync<MainThreadResource>("async-id-3");
  ASSERT_NE(r, nullptr);

  // Wait for background load
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!r->bgLoadCalled.load() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));

  EXPECT_TRUE(r->bgLoadCalled.load());
  // Not Ready yet — needs main-thread finalization
  EXPECT_FALSE(r->isReady());

  server.processPendingLoads();

  EXPECT_TRUE(r->mainFinalizeCalled.load());
  EXPECT_TRUE(r->isReady());

  server.finalize();
}

TEST(PhResourceServerTest, WaitAllBlocksUntilReady) {
  PhResourceServer server;
  server.initialize();

  server.createAsync<SlowResource>("wait-id-1");
  server.createAsync<SlowResource>("wait-id-2");
  server.createAsync<SlowResource>("wait-id-3");

  server.waitAll();

  for (const auto &id : server.getCreatedIds())
    EXPECT_TRUE(server.getById(id)->isReady()) << id << " not ready";

  server.finalize();
}

TEST(PhResourceServerTest, WaitAllWithMainThreadFinalize) {
  PhResourceServer server;
  server.initialize();

  auto r = server.createAsync<MainThreadResource>("wait-main-id");

  // waitAll processes pending main-thread finalizations internally
  server.waitAll();

  EXPECT_TRUE(r->isReady());
  EXPECT_TRUE(r->mainFinalizeCalled.load());

  server.finalize();
}

TEST(PhResourceServerTest, AsyncThenSyncReturnsSameReadyInstance) {
  PhResourceServer server;
  server.initialize();

  auto r1 = server.createAsync<SlowResource>("async-sync-id");
  waitUntilReady(r1);

  // Sync create after async has finished should return the same cached instance
  auto r2 = server.create<SlowResource>("async-sync-id");
  EXPECT_EQ(r1.get(), r2.get());
  EXPECT_TRUE(r2->isReady());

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
  PhFilePath::setAssetsRoot(assets);

  EXPECT_EQ(PhAssetServer::makeAssetSourcePath(model.string()),
            "assets://Models/sample.glb");
  EXPECT_EQ(PhAssetServer::makeAssetSourcePath(external.string()),
            std::filesystem::absolute(external).lexically_normal().string());
}

TEST(PhAssetServerTest, ResolveSourceSupportsAssetsUri) {
  const auto root =
      std::filesystem::temp_directory_path() / "PhAssetServerTest_resolve";
  const auto assets = root / "assets";
  const auto model = assets / "Models" / "sample.glb";
  const auto ref = assets / "Refs" / "sample.ref";

  std::filesystem::create_directories(model.parent_path());
  std::filesystem::create_directories(ref.parent_path());
  PhFilePath::setAssetsRoot(assets);

  PhFile refFile(ref.string());
  ASSERT_TRUE(
      refFile.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text));
  ASSERT_TRUE(refFile.write("source: assets://Models/sample.glb\n"));
  refFile.close();

  PhAsset copied;
  copied.mode = "copy";
  copied.source = "assets://Models/sample.glb";
  EXPECT_EQ(PhAssetServer::resolveSource(copied),
            std::filesystem::absolute(model).lexically_normal().string());

  PhAsset referenced;
  referenced.mode = "reference";
  referenced.source = "assets://Refs/sample.ref";
  EXPECT_EQ(PhAssetServer::resolveSource(referenced),
            std::filesystem::absolute(model).lexically_normal().string());
}
