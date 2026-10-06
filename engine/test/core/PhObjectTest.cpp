#include <PhObject.hpp>
#include <PhSignalInfo.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <string>

TEST(PhObjectTest, EmitsPropertyChangedSignalForName) {
  PhObject object("object-id");

  uint64_t receivedRevision = 0;
  std::string receivedProperty;
  PhObject *receivedObject = nullptr;

  object.onPropertyChanged([&](const PhPropertyChangeEvent &event) {
    receivedObject = event.object;
    receivedProperty = event.propertyPath;
    receivedRevision = event.revision;
  });

  object.setName("Camera");

  EXPECT_EQ(receivedObject, &object);
  EXPECT_EQ(receivedProperty, "name");
  EXPECT_EQ(receivedRevision, object.getPropertyRevision());
}

TEST(PhObjectTest, DisconnectPropertyChangedStopsCallbacks) {
  PhObject object("object-id");

  int callCount = 0;
  auto connection = object.onPropertyChanged(
      [&](const PhPropertyChangeEvent &) { ++callCount; });

  object.setName("A");
  object.disconnectPropertyChanged(connection);
  object.setName("B");

  EXPECT_EQ(callCount, 1);
}

// ──────────────────────────────────────────────────────────────────────────
// propertyChanged signal via reflection
// ──────────────────────────────────────────────────────────────────────────

TEST(PhObjectSignalReflectionTest, SignalRegistered) {
  auto *typeInfo = PhTypeRegistry::getType<PhObject>();
  ASSERT_NE(typeInfo, nullptr);

  auto *sig = typeInfo->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);
  // The same type, which is not to say the same object: a type the engine and
  // this binary both name has a type_info in each.
  ASSERT_NE(sig->getEventTypeId(), nullptr);
  EXPECT_TRUE(*sig->getEventTypeId() == typeid(PhPropertyChangeEvent));
}

TEST(PhObjectSignalReflectionTest, ConnectViaReflectionReceivesEvent) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");
  std::string receivedPath;
  uint64_t receivedRevision = 0;

  auto id = sig->connect(&object, [&](const void *ptr) {
    const auto *event = static_cast<const PhPropertyChangeEvent *>(ptr);
    receivedPath = event->propertyPath;
    receivedRevision = event->revision;
  });

  object.setName("reflected");

  EXPECT_EQ(receivedPath, "name");
  EXPECT_GT(receivedRevision, 0u);

  sig->disconnect(&object, id);
}

TEST(PhObjectSignalReflectionTest, DisconnectViaReflectionStopsCallbacks) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");
  int callCount = 0;
  auto id = sig->connect(&object, [&](const void *) { ++callCount; });

  object.setName("first");
  sig->disconnect(&object, id);
  object.setName("second");

  EXPECT_EQ(callCount, 1);
}

TEST(PhObjectSignalReflectionTest, MultipleConnectionsAllReceive) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");
  int count1 = 0, count2 = 0;
  auto id1 = sig->connect(&object, [&](const void *) { ++count1; });
  auto id2 = sig->connect(&object, [&](const void *) { ++count2; });

  object.setName("hello");

  EXPECT_EQ(count1, 1);
  EXPECT_EQ(count2, 1);

  sig->disconnect(&object, id1);
  sig->disconnect(&object, id2);
}

TEST(PhObjectSignalReflectionTest, EventDataMatchesDirectCallback) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");

  PhPropertyChangeEvent directEvent;
  object.onPropertyChanged(
      [&](const PhPropertyChangeEvent &e) { directEvent = e; });

  PhPropertyChangeEvent reflectedEvent;
  auto id = sig->connect(&object, [&](const void *ptr) {
    reflectedEvent = *static_cast<const PhPropertyChangeEvent *>(ptr);
  });

  object.setName("sync-test");

  EXPECT_EQ(directEvent.propertyPath, reflectedEvent.propertyPath);
  EXPECT_EQ(directEvent.revision, reflectedEvent.revision);
  EXPECT_EQ(directEvent.object, reflectedEvent.object);

  sig->disconnect(&object, id);
}
