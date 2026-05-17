#include <PhReflection.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <gtest/gtest.h>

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
// PhResource: dirty tracking & versioning
// ============================================================================

TEST(PhResourceTest, InitialState) {
  TestResource r;
  EXPECT_FALSE(r.isDirty());
  EXPECT_EQ(r.getVersion(), 0u);
  EXPECT_TRUE(r.getPath().empty());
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

TEST(PhResourceTest, PathAndSize) {
  TestResource r;
  r.setPath("res://textures/test.png");
  EXPECT_EQ(r.getPath(), "res://textures/test.png");

  r.setSize(1024);
  EXPECT_EQ(r.getSize(), 1024u);
}

// ============================================================================
// PhResourceServer: path cache & lifecycle
// ============================================================================

TEST(PhResourceServerTest, CreateAndCache) {
  PhResourceServer server;
  server.initialize();

  auto r1 = server.create<TestResource>("res://test/foo.bin");
  ASSERT_NE(r1, nullptr);
  EXPECT_TRUE(r1->enabledCalled);

  // Same path returns the same instance
  auto r2 = server.create<TestResource>("res://test/foo.bin");
  EXPECT_EQ(r1.get(), r2.get());

  EXPECT_EQ(server.getCacheSize(), 1u);
  EXPECT_TRUE(server.isCreated("res://test/foo.bin"));

  server.finalize();
}

TEST(PhResourceServerTest, Destroy) {
  PhResourceServer server;
  server.initialize();

  auto r = server.create<TestResource>("res://test/bar.bin");
  ASSERT_NE(r, nullptr);

  server.destroy("res://test/bar.bin");
  EXPECT_FALSE(server.isCreated("res://test/bar.bin"));
  EXPECT_TRUE(r->disabledCalled);

  server.finalize();
}

TEST(PhResourceServerTest, DestroyAll) {
  PhResourceServer server;
  server.initialize();

  server.create<TestResource>("res://a.bin");
  server.create<TestResource>("res://b.bin");
  EXPECT_EQ(server.getCacheSize(), 2u);

  server.destroyAll();
  EXPECT_EQ(server.getCacheSize(), 0u);

  server.finalize();
}

TEST(PhResourceServerTest, PathResolution) {
  PhResourceServer server;
  server.initialize();
  server.setProjectRoot("/project");

  EXPECT_EQ(server.resolvePath("res://textures/t.png"),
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

TEST(PhResourceServerTest, GetCreatedPaths) {
  PhResourceServer server;
  server.initialize();

  server.create<TestResource>("res://x.bin");
  server.create<TestResource>("res://y.bin");

  auto paths = server.getCreatedPaths();
  EXPECT_EQ(paths.size(), 2u);

  server.finalize();
}
