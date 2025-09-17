#include <PhObject.hpp>
#include <PhVariant.hpp>
#include <gtest/gtest.h>

// A derived class for testing the protected interface of PhObject.
class TestObject : public PhObject {
  PH_PROPERTY(int, Value, 123)
public:
  TestObject(int64_t id, const std::string &name) : PhObject(id) {
    setName(name);
  }

  // Public wrapper to test protected getProperty.
  const PhVariant *testGetProperty(const std::string &key) const {
    return getProperty(key);
  }

  // Public wrapper to test protected addProperty.
  void testAddProperty(const std::string &key, PhVariant *prop) {
    addProperty(key, prop);
  }
};

TEST(PhObjectTest, ConstructorAndCoreProperties) {
  PhObject obj(101);
  EXPECT_EQ(obj.getId(), 101);
  EXPECT_EQ(obj.getName(), "");

  obj.setName("Test Object");
  EXPECT_EQ(obj.getName(), "Test Object");
}

TEST(PhObjectTest, DerivedClassProperties) {
  TestObject test_obj(202, "Derived");
  EXPECT_EQ(test_obj.getId(), 202);
  EXPECT_EQ(test_obj.getName(), "Derived");

  EXPECT_EQ(test_obj.getValue(), 123);

  test_obj.setValue(999);
  EXPECT_EQ(test_obj.getValue(), 999);
}

TEST(PhObjectTest, GenericPropertyAccess) {
  TestObject test_obj(303, "Generic");

  const PhVariant *id_prop = test_obj.testGetProperty("Id");
  ASSERT_NE(id_prop, nullptr);
  EXPECT_EQ(id_prop->toInt64(), 303);

  const PhVariant *name_prop = test_obj.testGetProperty("Name");
  ASSERT_NE(name_prop, nullptr);
  EXPECT_EQ(name_prop->toString(), "Generic");

  const PhVariant *value_prop = test_obj.testGetProperty("Value");
  ASSERT_NE(value_prop, nullptr);
  EXPECT_EQ(value_prop->toInt(), 123);

  const PhVariant *non_existent_prop = test_obj.testGetProperty("NonExistent");
  EXPECT_EQ(non_existent_prop, nullptr);
}

TEST(PhObjectTest, DynamicPropertyAddition) {
  TestObject test_obj(404, "Dynamic");
  PhVariant dynamic_prop(true);

  test_obj.testAddProperty("is_dynamic", &dynamic_prop);

  const PhVariant *retrieved_prop = test_obj.testGetProperty("is_dynamic");
  ASSERT_NE(retrieved_prop, nullptr);
  EXPECT_EQ(retrieved_prop->toBool(), true);

  // Verify that the map stores a pointer to the original property.
  EXPECT_EQ(retrieved_prop, &dynamic_prop);
}
