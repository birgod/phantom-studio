#include <PhObject.hpp>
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
