#include <core/PhObject.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scripting/PhScriptHandle.hpp>

#include <memory>
#include <string>

#include <gtest/gtest.h>

// What a script binding keeps for an object between calls.
namespace {

TEST(PhScriptHandleTest, AWatchedObjectThatIsGoneSaysWhatItWas) {
  auto node = std::make_unique<PhNode3d>("Target");
  const std::string id = node->getId();
  const auto handle = PhScriptHandle::watching(node.get());
  ASSERT_NE(handle, nullptr);
  EXPECT_TRUE(handle->isObject());
  EXPECT_EQ(handle->object(), node.get());
  EXPECT_TRUE(handle->isAlive());

  node.reset();
  EXPECT_FALSE(handle->isAlive());
  EXPECT_EQ(handle->get(), nullptr);
  EXPECT_EQ(handle->object(), nullptr);
  try {
    handle->resolve();
    FAIL() << "a gone object resolved";
  } catch (const PhObjectGoneError &gone) {
    const std::string what = gone.what();
    EXPECT_NE(what.find("Node3d"), std::string::npos) << what;
    EXPECT_NE(what.find(id), std::string::npos) << what;
  }
}

TEST(PhScriptHandleTest, AMovedObjectIsFollowed) {
  PhObject first;
  const auto handle = PhScriptHandle::watching(&first);
  PhObject second(std::move(first));
  EXPECT_EQ(handle->object(), &second);
  EXPECT_EQ(handle->get(), &second);
}

// The scene's object, not the script's: a handle let go of on a collector's
// thread must not be what destroys it.
TEST(PhScriptHandleTest, AnEngineObjectHandedOverSharedIsOnlyWatched) {
  auto node = std::make_shared<PhNode3d>("Shared");
  const auto handle =
      PhScriptHandle::of(PhVariant::fromSharedPtr(node, &typeid(PhNode3d)));
  ASSERT_NE(handle, nullptr);
  EXPECT_EQ(node.use_count(), 1);
  EXPECT_EQ(handle->shared(), nullptr);
  node.reset();
  EXPECT_FALSE(handle->isAlive());
}

// A value the call made would die with the call; the handle keeps it.
TEST(PhScriptHandleTest, AValueHandedOverSharedIsOwned) {
  auto value = std::make_shared<PhVector3f>(1.0f, 2.0f, 3.0f);
  const auto handle =
      PhScriptHandle::of(PhVariant::fromSharedPtr(value, &typeid(PhVector3f)));
  ASSERT_NE(handle, nullptr);
  EXPECT_FALSE(handle->isObject());
  value.reset();
  ASSERT_TRUE(handle->isAlive());
  EXPECT_EQ(static_cast<PhVector3f *>(handle->get())->y(), 2.0f);
}

TEST(PhScriptHandleTest, ANonObjectIsNoHandle) {
  EXPECT_EQ(PhScriptHandle::of(PhVariant(3.0)), nullptr);
  EXPECT_EQ(PhScriptHandle::watching(nullptr), nullptr);
}

} // namespace
