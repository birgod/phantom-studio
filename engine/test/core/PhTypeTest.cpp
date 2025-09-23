#include <PhReflection.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <string>

// Test classes
class TestBase {
public:
  virtual ~TestBase() = default;
  virtual std::string getClassName() const { return "TestBase"; }
};

class TestClass : public TestBase {
public: // Make member public for direct access test
  float _speed = 1.0f;

private:
  int _value = 0;
  std::string _name;
  bool _enabled = true;

public:
  TestClass() = default;
  TestClass(int v) : _value(v) {}
  TestClass(int v, const std::string &n) : _value(v), _name(n) {}

  int getValue() const { return _value; }
  void setValue(int v) { _value = v; }

  const std::string &getName() const { return _name; }
  void setName(const std::string &n) { _name = n; }

  float getSpeed() const { return _speed; }
  void setSpeed(float s) { _speed = s; }

  bool isEnabled() const { return _enabled; }
  void setEnabled(bool e) { _enabled = e; }

  int calculate(int x, int y) { return _value + x * y; }
  void voidMethod() { _value++; }
  float constMethod(float x) const { return _speed * x; }

  static int staticMethod(int a, int b) { return a + b; }
  static void staticVoidMethod() {}

  std::string getClassName() const override { return "TestClass"; }
};

class DerivedClass : public TestClass {
private:
  double _extra = 0.0;

public:
  DerivedClass() = default;
  DerivedClass(int v, double e) : TestClass(v), _extra(e) {}

  double getExtra() const { return _extra; }
  void setExtra(double e) { _extra = e; }

  std::string getClassName() const override { return "DerivedClass"; }
};

class SimpleClass {
private:
  int _id = 0;
  std::string _data;

public:
  SimpleClass() = default;
  SimpleClass(int id, const std::string &data) : _id(id), _data(data) {}

  int getId() const { return _id; }
  void setId(int id) { _id = id; }

  const std::string &getData() const { return _data; }
  void setData(const std::string &data) { _data = data; }
};

// Registration
PH_REGISTRATION {
  PhType<TestBase>("TestBase")
      .constructor<>()
      .method("getClassName", &TestBase::getClassName);

  PhType<TestClass>("TestClass")
      .constructor<>()
      .constructor<int>()
      .constructor<int, std::string>()
      .property("value", &TestClass::getValue, &TestClass::setValue)
      .property("name", &TestClass::getName, &TestClass::setName)
      .property("speed",
                &TestClass::_speed) // Direct member access (now public)
      .property("speedProperty", &TestClass::getSpeed,
                &TestClass::setSpeed) // Via getter/setter
      .property("enabled", &TestClass::isEnabled, &TestClass::setEnabled)
      .readOnlyProperty("readOnlySpeed", &TestClass::getSpeed)
      .method("calculate", &TestClass::calculate)
      .method("voidMethod", &TestClass::voidMethod)
      .method("constMethod", &TestClass::constMethod)
      .staticMethod("staticMethod", &TestClass::staticMethod)
      .staticMethod("staticVoidMethod", &TestClass::staticVoidMethod)
      .base_class<TestBase>()
      .metadata("version", 1.0)
      .metadata("author", "Test");

  PhType<DerivedClass>("DerivedClass")
      .constructor<>()
      .constructor<int, double>()
      .property("extra", &DerivedClass::getExtra, &DerivedClass::setExtra)
      .base_class<TestClass>()
      .metadata("derived", true);

  PhType<SimpleClass>("SimpleClass")
      .constructor<>()
      .constructor<int, std::string>()
      .property("id", &SimpleClass::getId, &SimpleClass::setId)
      .property("data", &SimpleClass::getData, &SimpleClass::setData);
}

// Basic type registration
TEST(PhTypeTest, TypeRegistration) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getName(), "TestClass");
  EXPECT_EQ(type->getSize(), sizeof(TestClass));
  EXPECT_EQ(type->getAlignment(), alignof(TestClass));

  auto *typeByName = PhTypeRegistry::getTypeByName("TestClass");
  EXPECT_EQ(type, typeByName);
}

TEST(PhTypeTest, TypeTraits) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  EXPECT_TRUE(type->isCopyConstructible());
  EXPECT_TRUE(type->isMoveConstructible());
  EXPECT_FALSE(type->isAbstract());
}

// Constructor tests
TEST(PhTypeTest, DefaultConstructor) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  PhVariant obj = type->create();
  EXPECT_TRUE(obj.isObjectRef());

  auto instance = std::static_pointer_cast<TestClass>(obj.getObjectRef());
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(instance->getValue(), 0);
}

TEST(PhTypeTest, ParameterizedConstructor) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  std::vector<PhVariant> args1 = {42};
  PhVariant obj1 = type->create(args1);
  auto instance1 = std::static_pointer_cast<TestClass>(obj1.getObjectRef());
  ASSERT_NE(instance1, nullptr);
  EXPECT_EQ(instance1->getValue(), 42);

  std::vector<PhVariant> args2 = {100, std::string("Test")};
  PhVariant obj2 = type->create(args2);
  auto instance2 = std::static_pointer_cast<TestClass>(obj2.getObjectRef());
  ASSERT_NE(instance2, nullptr);
  EXPECT_EQ(instance2->getValue(), 100);
  EXPECT_EQ(instance2->getName(), "Test");
}

// Property tests
TEST(PhTypeTest, PropertyGetterSetter) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  auto obj = type->create();
  auto *instance = obj.getObjectRef().get();

  auto *prop = type->getProperty("value");
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->name, "value");
  EXPECT_FALSE(prop->isReadOnly);

  prop->setValue(instance, PhVariant(42));
  PhVariant value = prop->getValue(instance);
  EXPECT_EQ(value.toInt(), 42);

  type->setPropertyValue(instance, "name", PhVariant("TestName"));
  PhVariant name = type->getPropertyValue(instance, "name");
  EXPECT_EQ(name.toString(), "TestName");
}

TEST(PhTypeTest, DirectMemberProperty) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  auto obj = type->create();
  auto *instance = obj.getObjectRef().get();

  // Test direct member access
  auto *prop = type->getProperty("speed");
  ASSERT_NE(prop, nullptr);

  prop->setValue(instance, PhVariant(2.5f));
  PhVariant value = prop->getValue(instance);
  EXPECT_FLOAT_EQ(value.toFloat(), 2.5f);
}

TEST(PhTypeTest, PropertyViaGetterSetter) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  auto obj = type->create();
  auto *instance = obj.getObjectRef().get();

  // Test getter/setter property
  auto *prop = type->getProperty("speedProperty");
  ASSERT_NE(prop, nullptr);

  prop->setValue(instance, PhVariant(3.5f));
  PhVariant value = prop->getValue(instance);
  EXPECT_FLOAT_EQ(value.toFloat(), 3.5f);
}

TEST(PhTypeTest, ReadOnlyProperty) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  auto obj = type->create();
  auto *instance = obj.getObjectRef().get();

  auto *prop = type->getProperty("readOnlySpeed");
  ASSERT_NE(prop, nullptr);
  EXPECT_TRUE(prop->isReadOnly);

  PhVariant value = prop->getValue(instance);
  EXPECT_FLOAT_EQ(value.toFloat(), 1.0f);

  bool result = prop->setValue(instance, PhVariant(5.0f));
  EXPECT_FALSE(result);
}

// Method tests
TEST(PhTypeTest, MethodInvocation) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  auto obj = type->create({10});
  auto *instance = obj.getObjectRef().get();

  std::vector<PhVariant> args = {5, 3};
  PhVariant result = type->invoke("calculate", instance, args);
  EXPECT_EQ(result.toInt(), 25);
}

TEST(PhTypeTest, VoidMethod) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  auto obj = type->create({10});
  auto *instance = obj.getObjectRef().get();

  type->invoke("voidMethod", instance, {});
  PhVariant value = type->getPropertyValue(instance, "value");
  EXPECT_EQ(value.toInt(), 11);
}

TEST(PhTypeTest, StaticMethod) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  std::vector<PhVariant> args = {10, 20};
  PhVariant result = type->invoke("staticMethod", nullptr, args);
  EXPECT_EQ(result.toInt(), 30);

  type->invoke("staticVoidMethod", nullptr, {});
}

// Inheritance tests
TEST(PhTypeTest, BaseClassRegistration) {
  auto *derivedType = PhTypeRegistry::getType<DerivedClass>();
  auto *baseType = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(derivedType, nullptr);
  ASSERT_NE(baseType, nullptr);

  EXPECT_TRUE(derivedType->isDerivedFrom(baseType));
  EXPECT_TRUE(PhTypeRegistry::isDerivedFrom(derivedType, baseType));
}

// Metadata tests
TEST(PhTypeTest, TypeMetadata) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  EXPECT_TRUE(type->hasMetadata("version"));
  EXPECT_TRUE(type->hasMetadata("author"));

  PhVariant version = type->getMetadata("version");
  EXPECT_DOUBLE_EQ(version.toDouble(), 1.0);
}

// Registry tests
TEST(PhTypeTest, TypeRegistry) {
  EXPECT_TRUE(PhTypeRegistry::isRegistered<TestClass>());
  EXPECT_TRUE(PhTypeRegistry::isRegistered("TestClass"));

  auto allTypes = PhTypeRegistry::getAllTypes();
  EXPECT_GE(allTypes.size(), 4);
}

// Edge cases
TEST(PhTypeTest, NullInstanceHandling) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  PhVariant value = type->getPropertyValue(nullptr, "value");
  EXPECT_FALSE(value.isValid());

  PhVariant result = type->invoke("calculate", nullptr, {1, 2});
  EXPECT_FALSE(result.isValid());
}
