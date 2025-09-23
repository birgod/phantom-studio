#include <PhReflection.hpp>
#include <gtest/gtest.h>
#include <string>

// --- Test Classes ---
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

class DefaultArgClass {
public:
  int value1;
  int value2;
  std::string value3;
  DefaultArgClass(int v1, int v2 = 100, const std::string &v3 = "default")
      : value1(v1), value2(v2), value3(v3) {}
  int sum(int a, int b = 10, int c = 20) { return a + b + c; }
};

// A new singleton class for testing
class MySingleton {
private:
  int _data = 0;
  MySingleton() = default;

public:
  static std::shared_ptr<MySingleton> getInstance() {
    static std::shared_ptr<MySingleton> instance(new MySingleton());
    return instance;
  }
  MySingleton(const MySingleton &) = delete;
  MySingleton &operator=(const MySingleton &) = delete;

  int getData() const { return _data; }
  void setData(int data) { _data = data; }
};

class UnregisteredClass {};

// --- Registration ---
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

  PhType<DefaultArgClass>("DefaultArgClass")
      .constructor<int, int, const std::string &>()
      .defaults({100, std::string("default")})
      .method("sum", &DefaultArgClass::sum)
      .defaults({10, 20});

  // Register the singleton class
  PhType<MySingleton>("MySingleton")
      .singleton_instance(&MySingleton::getInstance)
      .property("data", &MySingleton::getData, &MySingleton::setData);
}

// --- Tests ---
TEST(PhInstanceTest, ValidityAndOperators) {
  auto instance = PhType<TestClass>::create(42);
  EXPECT_TRUE(instance);
  EXPECT_EQ(instance->getValue(), 42);
}

TEST(PhTypeTest, TypeRegistrationAndTraits) {
  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getName(), "TestClass");
}

TEST(PhTypeTest, Constructor) {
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
}

TEST(PhTypeTest, SingletonCreation) {
  // First call to create should return the singleton instance
  auto instance1 = PhType<MySingleton>::create();
  ASSERT_TRUE(instance1);
  instance1->setData(123);
  EXPECT_EQ(instance1->getData(), 123);

  // Second call should return the exact same instance
  auto instance2 = PhType<MySingleton>::create();
  ASSERT_TRUE(instance2);
  EXPECT_EQ(instance2->getData(), 123);

  // Verify that the memory addresses are the same
  EXPECT_EQ(instance1.get(), instance2.get());

  // Changing data through one handle affects the other
  instance2->setData(456);
  EXPECT_EQ(instance1->getData(), 456);

  // Attempting to create with constructor arguments should fail
  // because no constructors are registered for the singleton.
  auto failed_instance = PhType<MySingleton>::create(123);
  EXPECT_FALSE(failed_instance);
}

TEST(PhTypeTest, DefaultArguments) {
  auto *type = PhTypeRegistry::getType<DefaultArgClass>();
  ASSERT_NE(type, nullptr);

  auto instance = PhType<DefaultArgClass>::create(0);
  ASSERT_TRUE(instance);

  EXPECT_EQ(type->invoke("sum", instance.get(), {1, 2, 3}).toInt(), 6);
  EXPECT_EQ(type->invoke("sum", instance.get(), {1, 2}).toInt(), 23);
  EXPECT_EQ(type->invoke("sum", instance.get(), {1}).toInt(), 31);
  EXPECT_FALSE(type->invoke("sum", instance.get(), {}).isValid());

  auto obj1 = PhType<DefaultArgClass>::create(1);
  ASSERT_TRUE(obj1);
  EXPECT_EQ(obj1->value1, 1);
  EXPECT_EQ(obj1->value2, 100);
  EXPECT_EQ(obj1->value3, "default");

  auto obj2 = PhType<DefaultArgClass>::create(1, 2);
  ASSERT_TRUE(obj2);
  EXPECT_EQ(obj2->value2, 2);
  EXPECT_EQ(obj2->value3, "default");

  auto obj3 = PhType<DefaultArgClass>::create(1, 2, std::string("hello"));
  ASSERT_TRUE(obj3);
  EXPECT_EQ(obj3->value3, "hello");

  auto obj_fail = PhType<DefaultArgClass>::create();
  EXPECT_FALSE(obj_fail);
}

TEST(PhTypeTest, PropertyGetterSetter) {
  auto instance = PhType<TestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  void *objPtr = instance.get();

  type->setPropertyValue(objPtr, "value", 42);
  PhVariant value = type->getPropertyValue(objPtr, "value");
  EXPECT_EQ(value.toInt(), 42);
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
