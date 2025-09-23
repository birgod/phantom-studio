#include <PhReflection.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <string>

// --- Test Classes (no changes) ---
class TestBase {
public:
  virtual ~TestBase() = default;
  virtual std::string getClassName() const { return "TestBase"; }
};

class TestClass : public TestBase {
public:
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

class UnregisteredClass {};

// --- Registration (no changes) ---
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
      .property("speed", &TestClass::_speed)
      .property("enabled", &TestClass::isEnabled, &TestClass::setEnabled)
      .readOnlyProperty("readOnlySpeed", &TestClass::getSpeed)
      .method("calculate", &TestClass::calculate)
      .method("voidMethod", &TestClass::voidMethod)
      .method("constMethod", &TestClass::constMethod)
      .staticMethod("staticMethod", &TestClass::staticMethod)
      .staticMethod("staticVoidMethod", &TestClass::staticVoidMethod)
      .base_class<TestBase>()
      .metadata("version", 1.0);

  PhType<DerivedClass>("DerivedClass")
      .constructor<>()
      .constructor<int, double>()
      .property("extra", &DerivedClass::getExtra, &DerivedClass::setExtra)
      .base_class<TestClass>();
}

// --- PhInstanceTest (no changes) ---
TEST(PhInstanceTest, ValidityAndOperators) {
  auto instance = PhType<TestClass>::create(42);
  EXPECT_TRUE(instance);
  EXPECT_EQ(instance->getValue(), 42);
  ASSERT_NE(instance.get(), nullptr);
  EXPECT_EQ(instance.get()->getValue(), 42);

  auto invalidInstance = PhType<UnregisteredClass>::create();
  EXPECT_FALSE(invalidInstance);
}

// --- Refactored Tests ---
TEST(PhTypeTest, TypeRegistrationAndTraits) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getName(), "TestClass");
  EXPECT_EQ(type->getSize(), sizeof(TestClass));
  EXPECT_TRUE(type->isCopyConstructible());
  EXPECT_FALSE(type->isAbstract());

  auto *typeByName = PhTypeRegistry::getTypeByName("TestClass");
  EXPECT_EQ(type, typeByName);
}

TEST(PhTypeTest, Constructor) {
  // Test variadic syntax (without {})
  auto instanceDefault = PhType<TestClass>::create();
  ASSERT_TRUE(instanceDefault);
  EXPECT_EQ(instanceDefault->getValue(), 0);

  auto instanceInt = PhType<TestClass>::create(42);
  ASSERT_TRUE(instanceInt);
  EXPECT_EQ(instanceInt->getValue(), 42);

  auto instanceIntString = PhType<TestClass>::create(100, std::string("Test"));
  ASSERT_TRUE(instanceIntString);
  EXPECT_EQ(instanceIntString->getValue(), 100);
  EXPECT_EQ(instanceIntString->getName(), "Test");

  // Test initializer_list syntax (with {})
  auto instanceInt_il = PhType<TestClass>::create({42});
  ASSERT_TRUE(instanceInt_il);
  EXPECT_EQ(instanceInt_il->getValue(), 42);
}

TEST(PhTypeTest, PropertyGetterSetter) {
  auto instance = PhType<TestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  void *objPtr = instance.get();

  type->setPropertyValue(objPtr, "value", 42);
  PhVariant value = type->getPropertyValue(objPtr, "value");
  EXPECT_EQ(value.toInt(), 42);
  EXPECT_EQ(instance->getValue(), 42);
}

// ... other tests remain the same ...
TEST(PhTypeTest, DirectMemberProperty) {
  auto instance = PhType<TestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  type->setPropertyValue(instance.get(), "speed", 2.5f);
  EXPECT_FLOAT_EQ(instance->_speed, 2.5f);
}

TEST(PhTypeTest, ReadOnlyProperty) {
  auto instance = PhType<TestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  auto *prop = type->getProperty("readOnlySpeed");
  ASSERT_NE(prop, nullptr);
  EXPECT_TRUE(prop->isReadOnly);

  PhVariant value = prop->getValue(instance.get());
  EXPECT_FLOAT_EQ(value.toFloat(), 1.0f);

  bool result = prop->setValue(instance.get(), 5.0f);
  EXPECT_FALSE(result);
}

TEST(PhTypeTest, MethodInvocation) {
  auto instance = PhType<TestClass>::create(10);
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();

  PhVariant result = type->invoke("calculate", instance.get(), {5, 3});
  EXPECT_EQ(result.toInt(), 25);
}

TEST(PhTypeTest, VoidMethod) {
  auto instance = PhType<TestClass>::create(10);
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  type->invoke("voidMethod", instance.get());
  EXPECT_EQ(instance->getValue(), 11);
}

TEST(PhTypeTest, StaticMethod) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  PhVariant result = type->invoke("staticMethod", nullptr, {10, 20});
  EXPECT_EQ(result.toInt(), 30);

  type->invoke("staticVoidMethod", nullptr);
}

TEST(PhTypeTest, Inheritance) {
  auto *derivedType = PhTypeRegistry::getType<DerivedClass>();
  auto *baseType = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(derivedType, nullptr);
  ASSERT_NE(baseType, nullptr);

  EXPECT_TRUE(derivedType->isDerivedFrom(baseType));
  EXPECT_FALSE(baseType->isDerivedFrom(derivedType));

  auto instance = PhType<DerivedClass>::create(123, 9.8);
  ASSERT_TRUE(instance);
  EXPECT_EQ(instance->getValue(), 123);
  EXPECT_EQ(instance->getClassName(), "DerivedClass");
}

TEST(PhTypeTest, Metadata) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  EXPECT_TRUE(type->hasMetadata("version"));
  PhVariant version = type->getMetadata("version");
  EXPECT_DOUBLE_EQ(version.toDouble(), 1.0);
}

TEST(PhTypeTest, Registry) {
  EXPECT_TRUE(PhTypeRegistry::isRegistered<TestClass>());
  EXPECT_TRUE(PhTypeRegistry::isRegistered("TestClass"));
  EXPECT_GE(PhTypeRegistry::getTypeCount(), 3);
}

TEST(PhTypeTest, NullInstanceHandling) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  PhVariant value = type->getPropertyValue(nullptr, "value");
  EXPECT_FALSE(value.isValid());

  PhVariant result = type->invoke("calculate", nullptr, {1, 2});
  EXPECT_FALSE(result.isValid());
}
