#include <PhReflection.hpp>
#include <PhSignal.hpp>
#include <PhSignalInfo.hpp>
#include <PhTypeTraits.hpp>
#include <gtest/gtest.h>
#include <stdexcept>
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
  int32_t _value = 0;
  std::string _name;
  bool _enabled = true;

public:
  TestClass() = default;
  TestClass(int32_t v) : _value(v) {}
  TestClass(int32_t v, const std::string &n) : _value(v), _name(n) {}

  int32_t getValue() const { return _value; }
  void setValue(int32_t v) { _value = v; }
  const std::string &getName() const { return _name; }
  void setName(const std::string &n) { _name = n; }
  float getSpeed() const { return _speed; }
  void setSpeed(float s) { _speed = s; }
  bool isEnabled() const { return _enabled; }
  void setEnabled(bool e) { _enabled = e; }
  int32_t calculate(int32_t x, int32_t y) { return _value + x * y; }
  void voidMethod() { _value++; }
  void throwingMethod() { throw std::runtime_error("requested failure"); }
  float constMethod(float x) const { return _speed * x; }
  static int32_t staticMethod(int32_t a, int32_t b) { return a + b; }
  static void staticVoidMethod() {}
  std::string getClassName() const override { return "TestClass"; }
};

class DerivedClass : public TestClass {
private:
  double _extra = 0.0;

public:
  DerivedClass() = default;
  DerivedClass(int32_t v, double e) : TestClass(v), _extra(e) {}
  double getExtra() const { return _extra; }
  void setExtra(double e) { _extra = e; }
  std::string getClassName() const override { return "DerivedClass"; }
};

class DefaultArgClass {
public:
  int32_t value1;
  int32_t value2;
  std::string value3;
  DefaultArgClass(int32_t v1, int32_t v2 = 100,
                  const std::string &v3 = "default")
      : value1(v1), value2(v2), value3(v3) {}
  int32_t sum(int32_t a, int32_t b = 10, int32_t c = 20) { return a + b + c; }
};

class MySingleton {
private:
  int32_t _data = 0;
  MySingleton() = default;

public:
  static std::shared_ptr<MySingleton> getInstance() {
    static std::shared_ptr<MySingleton> instance(new MySingleton());
    return instance;
  }
  MySingleton(const MySingleton &) = delete;
  MySingleton &operator=(const MySingleton &) = delete;

  int32_t getData() const { return _data; }
  void setData(int32_t data) { _data = data; }
};

class UnregisteredClass {};

class ContainerTestClass {
private:
  std::vector<int> _intVector;
  std::vector<std::string> _stringVector;
  std::map<std::string, int> _stringIntMap;

public:
  ContainerTestClass() {
    _intVector = {1, 2, 3};
    _stringVector = {"hello", "world"};
    _stringIntMap = {{"one", 1}, {"two", 2}};
  }

  const std::vector<int> &getIntVector() const { return _intVector; }
  void setIntVector(const std::vector<int> &v) { _intVector = v; }

  const std::vector<std::string> &getStringVector() const {
    return _stringVector;
  }
  void setStringVector(const std::vector<std::string> &v) { _stringVector = v; }

  const std::map<std::string, int> &getStringIntMap() const {
    return _stringIntMap;
  }
  void setStringIntMap(const std::map<std::string, int> &m) {
    _stringIntMap = m;
  }
};

class ContainerMethodTestClass {
public:
  std::vector<int> getNumbers() const { return {10, 20, 30}; }

  int sumVector(const std::vector<int> &nums) {
    int sum = 0;
    for (int n : nums)
      sum += n;
    return sum;
  }

  std::vector<std::string> convertToStrings(const std::vector<int> &nums) {
    std::vector<std::string> result;
    for (int n : nums) {
      result.push_back(std::to_string(n));
    }
    return result;
  }

  std::vector<int> mergeVectors(const std::vector<int> &a,
                                const std::vector<int> &b) {
    std::vector<int> result = a;
    result.insert(result.end(), b.begin(), b.end());
    return result;
  }

  int sumMapValues(const std::map<std::string, int> &m) {
    int sum = 0;
    for (const auto &[key, val] : m)
      sum += val;
    return sum;
  }

  std::map<std::string, int> createMap() const {
    return {{"a", 1}, {"b", 2}, {"c", 3}};
  }

  static std::vector<float> createDefaults() { return {1.0f, 2.0f, 3.0f}; }

  void printVector(const std::vector<int> &nums) {}
};

class ContainerConstructorTestClass {
  std::vector<int> _data;

public:
  ContainerConstructorTestClass() : _data{1, 2, 3} {}

  ContainerConstructorTestClass(const std::vector<int> &data) : _data(data) {}

  ContainerConstructorTestClass(const std::vector<int> &a,
                                const std::vector<int> &b) {
    _data = a;
    _data.insert(_data.end(), b.begin(), b.end());
  }

  const std::vector<int> &getData() const { return _data; }
};

// Pointer property test classes
class ReferencedClass {
private:
  std::string _name;
  int _id = 0;

public:
  ReferencedClass() = default;
  ReferencedClass(const std::string &name, int id) : _name(name), _id(id) {}

  const std::string &getName() const { return _name; }
  void setName(const std::string &name) { _name = name; }
  int getId() const { return _id; }
  void setId(int id) { _id = id; }
};

class PointerPropertyClass {
private:
  std::shared_ptr<ReferencedClass> _sharedPtr;
  std::weak_ptr<ReferencedClass> _weakPtr;
  ReferencedClass *_rawPtr = nullptr;

public:
  PointerPropertyClass() = default;

  std::shared_ptr<ReferencedClass> getSharedPtr() const { return _sharedPtr; }
  void setSharedPtr(std::shared_ptr<ReferencedClass> ptr) { _sharedPtr = ptr; }

  std::weak_ptr<ReferencedClass> getWeakPtr() const { return _weakPtr; }
  void setWeakPtr(std::weak_ptr<ReferencedClass> ptr) { _weakPtr = ptr; }

  ReferencedClass *getRawPtr() const { return _rawPtr; }
  void setRawPtr(ReferencedClass *ptr) { _rawPtr = ptr; }
};

class DirectPointerPropertyClass {
public:
  std::shared_ptr<ReferencedClass> sharedMember;
  std::weak_ptr<ReferencedClass> weakMember;
  ReferencedClass *rawMember = nullptr;

  DirectPointerPropertyClass() = default;
};

// --- Test Enums ---
enum class TestStatus { Idle = 0, Running = 1, Paused = 2, Stopped = 3 };

enum class TestFlags {
  None = 0,
  Read = 1 << 0,
  Write = 1 << 1,
  Execute = 1 << 2,
  All = Read | Write | Execute
};

class TestClassWithEnum {
public:
  enum class InnerState { Init = 0, Processing = 1, Complete = 2, Error = -1 };

private:
  InnerState _state = InnerState::Init;
  TestStatus _status = TestStatus::Idle;
  int32_t _flags = 0;

public:
  InnerState getState() const { return _state; }
  void setState(InnerState s) { _state = s; }
  TestStatus getStatus() const { return _status; }
  void setStatus(TestStatus s) { _status = s; }
  int32_t getFlags() const { return _flags; }
  void setFlags(int32_t f) { _flags = f; }
};

class TestDuplicateInnerEnumA {
public:
  enum class Mode { First = 0, Second = 1 };

private:
  Mode _mode = Mode::First;

public:
  Mode getMode() const { return _mode; }
  void setMode(Mode mode) { _mode = mode; }
};

class TestDuplicateInnerEnumB {
public:
  enum class Mode { Alpha = 0, Beta = 1 };

private:
  Mode _mode = Mode::Alpha;

public:
  Mode getMode() const { return _mode; }
  void setMode(Mode mode) { _mode = mode; }
};

enum class UnregisteredEnum { Value1 = 1, Value2 = 2 };

// --- Registration ---
PH_REGISTRATION {
  PhType<TestBase>("TestBase")
      .constructor<>()
      .method("getClassName", &TestBase::getClassName);

  PhType<TestClass>("TestClass")
      .constructor<>()
      .constructor<int32_t>()
      .constructor<int32_t, std::string>()
      .property("value", &TestClass::getValue, &TestClass::setValue)
      .property("name", &TestClass::getName, &TestClass::setName)
      .property("speed", &TestClass::_speed)
      .property("enabled", &TestClass::isEnabled, &TestClass::setEnabled)
      .readonly_property("readOnlySpeed", &TestClass::getSpeed)
      .method("calculate", &TestClass::calculate)
      .params({"x", "y"})
      .method("voidMethod", &TestClass::voidMethod)
      .method("throwingMethod", &TestClass::throwingMethod)
      .method("constMethod", &TestClass::constMethod)
      .static_method("staticMethod", &TestClass::staticMethod)
      .static_method("staticVoidMethod", &TestClass::staticVoidMethod)
      .base_class<TestBase>()
      .type_meta("version", 1.0);

  PhType<DerivedClass>("DerivedClass")
      .constructor<>()
      .constructor<int32_t, double>()
      .property("extra", &DerivedClass::getExtra, &DerivedClass::setExtra)
      .base_class<TestClass>();

  PhType<DefaultArgClass>("DefaultArgClass")
      .constructor<int32_t, int32_t, const std::string &>()
      .params({"v1", "v2", "v3"})
      .defaults({100, std::string("default")})
      .method("sum", &DefaultArgClass::sum)
      .params({"a", "b", "c"})
      .defaults({10, 20});

  PhType<MySingleton>("MySingleton")
      .singleton_instance(&MySingleton::getInstance)
      .property("data", &MySingleton::getData, &MySingleton::setData);

  PhType<ContainerTestClass>("ContainerTestClass")
      .constructor<>()
      .property("intVector", &ContainerTestClass::getIntVector,
                &ContainerTestClass::setIntVector)
      .property("stringVector", &ContainerTestClass::getStringVector,
                &ContainerTestClass::setStringVector)
      .property("stringIntMap", &ContainerTestClass::getStringIntMap,
                &ContainerTestClass::setStringIntMap);

  PhType<ContainerMethodTestClass>("ContainerMethodTestClass")
      .constructor<>()
      .method("getNumbers", &ContainerMethodTestClass::getNumbers)
      .method("sumVector", &ContainerMethodTestClass::sumVector)
      .method("convertToStrings", &ContainerMethodTestClass::convertToStrings)
      .method("mergeVectors", &ContainerMethodTestClass::mergeVectors)
      .method("sumMapValues", &ContainerMethodTestClass::sumMapValues)
      .method("createMap", &ContainerMethodTestClass::createMap)
      .static_method("createDefaults",
                     &ContainerMethodTestClass::createDefaults)
      .method("printVector", &ContainerMethodTestClass::printVector);

  PhType<ContainerConstructorTestClass>("ContainerConstructorTestClass")
      .constructor<>()
      .constructor<const std::vector<int> &>()
      .constructor<const std::vector<int> &, const std::vector<int> &>()
      .readonly_property("data", &ContainerConstructorTestClass::getData);

  PhType<ReferencedClass>("ReferencedClass")
      .constructor<>()
      .constructor<const std::string &, int>()
      .property("name", &ReferencedClass::getName, &ReferencedClass::setName)
      .property("id", &ReferencedClass::getId, &ReferencedClass::setId);

  PhType<PointerPropertyClass>("PointerPropertyClass")
      .constructor<>()
      .property("sharedPtr", &PointerPropertyClass::getSharedPtr,
                &PointerPropertyClass::setSharedPtr)
      .property("weakPtr", &PointerPropertyClass::getWeakPtr,
                &PointerPropertyClass::setWeakPtr)
      .property("rawPtr", &PointerPropertyClass::getRawPtr,
                &PointerPropertyClass::setRawPtr);

  PhType<DirectPointerPropertyClass>("DirectPointerPropertyClass")
      .constructor<>()
      .property("sharedMember", &DirectPointerPropertyClass::sharedMember)
      .property("weakMember", &DirectPointerPropertyClass::weakMember)
      .property("rawMember", &DirectPointerPropertyClass::rawMember);

  PhEnum<TestStatus>("TestStatus")
      .value("Idle", TestStatus::Idle)
      .value("Running", TestStatus::Running)
      .value("Paused", TestStatus::Paused)
      .value("Stopped", TestStatus::Stopped);

  PhEnum<TestFlags>("TestFlags")
      .flags()
      .value("None", TestFlags::None)
      .value("Read", TestFlags::Read)
      .value("Write", TestFlags::Write)
      .value("Execute", TestFlags::Execute)
      .value("All", TestFlags::All);

  PhType<TestClassWithEnum>("TestClassWithEnum")
      .constructor<>()
      .begin_enum<TestClassWithEnum::InnerState>("InnerState")
      .value("Init", TestClassWithEnum::InnerState::Init)
      .value("Processing", TestClassWithEnum::InnerState::Processing)
      .value("Complete", TestClassWithEnum::InnerState::Complete)
      .value("Error", TestClassWithEnum::InnerState::Error)
      .end_enum()
      .property("state", &TestClassWithEnum::getState,
                &TestClassWithEnum::setState)
      .property("status", &TestClassWithEnum::getStatus,
                &TestClassWithEnum::setStatus)
      .property("flags", &TestClassWithEnum::getFlags,
                &TestClassWithEnum::setFlags);

  PhType<TestDuplicateInnerEnumA>("TestDuplicateInnerEnumA")
      .constructor<>()
      .begin_enum<TestDuplicateInnerEnumA::Mode>("Mode")
      .value("First", TestDuplicateInnerEnumA::Mode::First)
      .value("Second", TestDuplicateInnerEnumA::Mode::Second)
      .end_enum()
      .property("mode", &TestDuplicateInnerEnumA::getMode,
                &TestDuplicateInnerEnumA::setMode);

  PhType<TestDuplicateInnerEnumB>("TestDuplicateInnerEnumB")
      .constructor<>()
      .begin_enum<TestDuplicateInnerEnumB::Mode>("Mode")
      .value("Alpha", TestDuplicateInnerEnumB::Mode::Alpha)
      .value("Beta", TestDuplicateInnerEnumB::Mode::Beta)
      .end_enum()
      .property("mode", &TestDuplicateInnerEnumB::getMode,
                &TestDuplicateInnerEnumB::setMode);
}

// --- Type name test types ---
struct NamedPoint {
  float x = 0.f;
  float y = 0.f;
};

struct NamedTransform {
  NamedPoint position;
  std::string label;
};

enum class NamedStatus : int32_t { Active = 0, Inactive = 1, Pending = 2 };

struct NamedWithEnum {
  NamedStatus status = NamedStatus::Active;
};

struct NamedWithContainers {
  std::vector<int32_t> ints;
  std::vector<float> floats;
  std::map<std::string, float> params;
};

PH_REGISTRATION {
  PhType<NamedPoint>("NamedPoint")
      .property("x", &NamedPoint::x)
      .property("y", &NamedPoint::y);

  PhType<NamedTransform>("NamedTransform")
      .property("label", &NamedTransform::label)
      .property("position", &NamedTransform::position);

  PhEnum<NamedStatus>("NamedStatus")
      .value("Active", NamedStatus::Active)
      .value("Inactive", NamedStatus::Inactive)
      .value("Pending", NamedStatus::Pending);

  PhType<NamedWithEnum>("NamedWithEnum")
      .property("status", &NamedWithEnum::status);

  PhType<NamedWithContainers>("NamedWithContainers")
      .property("ints", &NamedWithContainers::ints)
      .property("floats", &NamedWithContainers::floats)
      .property("params", &NamedWithContainers::params);
};

// --- Type name helpers ---
static bool containsDigitPrefix(const std::string &name) {
  return !name.empty() && std::isdigit(static_cast<unsigned char>(name[0]));
}

static bool looksMangled(const std::string &name) {
  if (containsDigitPrefix(name))
    return true;
  if (name.find("_Z") != std::string::npos)
    return true;
  return false;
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
  auto instance1 = PhType<MySingleton>::create();
  ASSERT_TRUE(instance1);
  instance1->setData(123);
  EXPECT_EQ(instance1->getData(), 123);

  auto instance2 = PhType<MySingleton>::create();
  ASSERT_TRUE(instance2);
  EXPECT_EQ(instance2->getData(), 123);

  EXPECT_EQ(instance1.get(), instance2.get());

  instance2->setData(456);
  EXPECT_EQ(instance1->getData(), 456);

  auto failed_instance = PhType<MySingleton>::create(123);
  EXPECT_FALSE(failed_instance);
}

TEST(PhTypeTest, DefaultArguments) {
  auto *type = PhTypeRegistry::getType<DefaultArgClass>();
  ASSERT_NE(type, nullptr);

  auto instance = PhType<DefaultArgClass>::create(0);
  ASSERT_TRUE(instance);

  EXPECT_EQ(type->invoke("sum", instance.get(), {1, 2, 3}).toInt32(), 6);
  EXPECT_EQ(type->invoke("sum", instance.get(), {1, 2}).toInt32(), 23);
  EXPECT_EQ(type->invoke("sum", instance.get(), {1}).toInt32(), 31);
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

TEST(PhTypeTest, TryCreateReportsSuccessAndDiagnostics) {
  auto *type = PhTypeRegistry::getType<DefaultArgClass>();
  ASSERT_NE(type, nullptr);

  PhCreateResult ok = type->tryCreate({1});
  ASSERT_TRUE(ok.success) << ok.diagnostic;
  auto instance = ok.value.getObjectRef();
  ASSERT_TRUE(instance);
  auto *object = static_cast<DefaultArgClass *>(instance.get());
  EXPECT_EQ(object->value1, 1);
  EXPECT_EQ(object->value2, 100);
  EXPECT_EQ(object->value3, "default");

  PhCreateResult wrongCount = type->tryCreate({});
  EXPECT_FALSE(wrongCount.success);
  EXPECT_NE(wrongCount.diagnostic.find("constructor"), std::string::npos);

  PhCreateResult wrongType = type->tryCreate({std::string("bad")});
  EXPECT_FALSE(wrongType.success);
  EXPECT_NE(wrongType.diagnostic.find("type mismatch"), std::string::npos);

  auto *singletonType = PhTypeRegistry::getType<MySingleton>();
  ASSERT_NE(singletonType, nullptr);

  PhCreateResult singletonOk = singletonType->tryCreate();
  EXPECT_TRUE(singletonOk.success) << singletonOk.diagnostic;

  PhCreateResult singletonWrongCount = singletonType->tryCreate({1});
  EXPECT_FALSE(singletonWrongCount.success);
  EXPECT_NE(singletonWrongCount.diagnostic.find("singleton"),
            std::string::npos);
}

TEST(PhTypeTest, PropertyGetterSetter) {
  auto instance = PhType<TestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  void *objPtr = instance.get();

  type->setPropertyValue(objPtr, "value", 42);
  PhVariant value = type->getPropertyValue(objPtr, "value");
  EXPECT_EQ(value.toInt32(), 42);
}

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
  EXPECT_TRUE(prop->isReadOnly());

  PhVariant value = prop->getValue(instance.get());
  EXPECT_FLOAT_EQ(value.toFloat(), 1.0f);

  bool result = prop->setValue(instance.get(), 5.0f);
  EXPECT_FALSE(result);
}

TEST(PhTypeTest, TryPropertyAccessReportsDiagnostics) {
  auto instance = PhType<TestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  PhPropertyResult getOk = type->tryGetPropertyValue(instance.get(), "value");
  ASSERT_TRUE(getOk.success) << getOk.diagnostic;
  EXPECT_EQ(getOk.value.toInt32(), 0);

  PhPropertyResult setOk =
      type->trySetPropertyValue(instance.get(), "value", 7);
  EXPECT_TRUE(setOk.success) << setOk.diagnostic;
  EXPECT_EQ(instance->getValue(), 7);

  PhPropertyResult missing =
      type->tryGetPropertyValue(instance.get(), "missing");
  EXPECT_FALSE(missing.success);
  EXPECT_NE(missing.diagnostic.find("missing"), std::string::npos);

  PhPropertyResult nullObject = type->tryGetPropertyValue(nullptr, "value");
  EXPECT_FALSE(nullObject.success);
  EXPECT_NE(nullObject.diagnostic.find("requires an object"),
            std::string::npos);

  PhPropertyResult readOnly =
      type->trySetPropertyValue(instance.get(), "readOnlySpeed", 1.0f);
  EXPECT_FALSE(readOnly.success);
  EXPECT_NE(readOnly.diagnostic.find("read-only"), std::string::npos);

  PhPropertyResult wrongType =
      type->trySetPropertyValue(instance.get(), "name", 123);
  EXPECT_FALSE(wrongType.success);
  EXPECT_NE(wrongType.diagnostic.find("type mismatch"), std::string::npos);
}

TEST(PhTypeTest, MethodInvocation) {
  auto instance = PhType<TestClass>::create(10);
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();

  PhVariant result = type->invoke("calculate", instance.get(), {5, 3});
  EXPECT_EQ(result.toInt32(), 25);
}

TEST(PhTypeTest, TryInvokeReportsSuccessAndDiagnostics) {
  auto instance = PhType<TestClass>::create(10);
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(type, nullptr);

  PhInvokeResult ok = type->tryInvoke("calculate", instance.get(), {5, 3});
  ASSERT_TRUE(ok.success) << ok.diagnostic;
  EXPECT_TRUE(ok.diagnostic.empty());
  EXPECT_EQ(ok.value.toInt32(), 25);

  PhInvokeResult missing = type->tryInvoke("missing", instance.get(), {});
  EXPECT_FALSE(missing.success);
  EXPECT_NE(missing.diagnostic.find("missing"), std::string::npos);

  PhInvokeResult nullInstance = type->tryInvoke("calculate", nullptr, {1, 2});
  EXPECT_FALSE(nullInstance.success);
  EXPECT_NE(nullInstance.diagnostic.find("requires an object"),
            std::string::npos);

  PhInvokeResult wrongCount = type->tryInvoke("calculate", instance.get(), {1});
  EXPECT_FALSE(wrongCount.success);
  EXPECT_NE(wrongCount.diagnostic.find("expects"), std::string::npos);

  PhInvokeResult wrongType =
      type->tryInvoke("calculate", instance.get(), {std::string("bad"), 2});
  EXPECT_FALSE(wrongType.success);
  EXPECT_NE(wrongType.diagnostic.find("type mismatch"), std::string::npos);

  PhInvokeResult thrown = type->tryInvoke("throwingMethod", instance.get(), {});
  EXPECT_FALSE(thrown.success);
  EXPECT_NE(thrown.diagnostic.find("requested failure"), std::string::npos);
}

TEST(PhTypeTest, TryInvokeAppliesDefaultArguments) {
  auto instance = PhType<DefaultArgClass>::create(0);
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<DefaultArgClass>();
  ASSERT_NE(type, nullptr);

  PhInvokeResult result = type->tryInvoke("sum", instance.get(), {1});
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.value.toInt32(), 31);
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
  EXPECT_EQ(result.toInt32(), 30);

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

TEST(PhContainerTest, AutoRegistration) {
  auto *vectorIntType = PhTypeRegistry::getType<std::vector<int>>();
  ASSERT_NE(vectorIntType, nullptr);
  EXPECT_TRUE(vectorIntType->isContainer());

  auto *containerInfo = vectorIntType->getContainerInfo();
  ASSERT_NE(containerInfo, nullptr);
  EXPECT_EQ(containerInfo->getType(), PhContainerType::Sequential);
}

TEST(PhContainerTest, PropertyRegistration) {
  auto *type = PhTypeRegistry::getType<ContainerTestClass>();
  ASSERT_NE(type, nullptr);

  auto *prop = type->getProperty("intVector");
  ASSERT_NE(prop, nullptr);

  auto *propType = prop->getType();
  ASSERT_NE(propType, nullptr);
  EXPECT_TRUE(propType->isContainer());
}

TEST(PhContainerTest, VectorIntPropertyAccess) {
  auto instance = PhType<ContainerTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerTestClass>();

  PhVariant value = type->getPropertyValue(instance.get(), "intVector");
  ASSERT_TRUE(value.isValid());
  ASSERT_TRUE(value.isObjectRef());

  auto vecPtr = value.getAs<std::vector<int>>();
  ASSERT_NE(vecPtr, nullptr);
  ASSERT_EQ(vecPtr->size(), 3);
  EXPECT_EQ((*vecPtr)[0], 1);
  EXPECT_EQ((*vecPtr)[1], 2);
  EXPECT_EQ((*vecPtr)[2], 3);
}

TEST(PhContainerTest, VectorIntPropertySet) {
  auto instance = PhType<ContainerTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerTestClass>();

  std::vector<int> newVec = {10, 20, 30, 40};
  auto newVecPtr = std::make_shared<std::vector<int>>(newVec);

  bool success =
      type->setPropertyValue(instance.get(), "intVector", PhVariant(newVecPtr));
  EXPECT_TRUE(success);

  const auto &actualVec = instance->getIntVector();
  ASSERT_EQ(actualVec.size(), 4);
  EXPECT_EQ(actualVec[0], 10);
  EXPECT_EQ(actualVec[3], 40);
}

TEST(PhContainerTest, ContainerInfoOperations) {
  auto *vectorIntType = PhTypeRegistry::getType<std::vector<int>>();
  ASSERT_NE(vectorIntType, nullptr);

  auto *containerInfo = vectorIntType->getContainerInfo();
  ASSERT_NE(containerInfo, nullptr);

  std::vector<int> testVec = {100, 200, 300};
  void *ptr = &testVec;

  EXPECT_EQ(containerInfo->getSize(ptr), 3);
  EXPECT_FALSE(containerInfo->isEmpty(ptr));

  PhVariant val = containerInfo->getAt(ptr, 1);
  EXPECT_EQ(val.toInt32(), 200);

  containerInfo->setAt(ptr, 1, PhVariant(250));
  EXPECT_EQ(testVec[1], 250);

  containerInfo->pushBack(ptr, PhVariant(400));
  EXPECT_EQ(testVec.size(), 4);
  EXPECT_EQ(testVec[3], 400);

  auto variants = containerInfo->toVector(ptr);
  ASSERT_EQ(variants.size(), 4);
  EXPECT_EQ(variants[0].toInt32(), 100);
  EXPECT_EQ(variants[3].toInt32(), 400);

  containerInfo->clear(ptr);
  EXPECT_TRUE(testVec.empty());
  EXPECT_TRUE(containerInfo->isEmpty(ptr));
}

TEST(PhContainerTest, VectorStringProperty) {
  auto instance = PhType<ContainerTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerTestClass>();

  PhVariant value = type->getPropertyValue(instance.get(), "stringVector");
  auto vecPtr = value.getAs<std::vector<std::string>>();
  ASSERT_NE(vecPtr, nullptr);
  ASSERT_EQ(vecPtr->size(), 2);
  EXPECT_EQ((*vecPtr)[0], "hello");
  EXPECT_EQ((*vecPtr)[1], "world");
}

TEST(PhContainerTest, MapPropertyAccess) {
  auto instance = PhType<ContainerTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerTestClass>();

  PhVariant value = type->getPropertyValue(instance.get(), "stringIntMap");
  auto mapPtr = value.getAs<std::map<std::string, int>>();
  ASSERT_NE(mapPtr, nullptr);
  ASSERT_EQ(mapPtr->size(), 2);
  EXPECT_EQ((*mapPtr)["one"], 1);
  EXPECT_EQ((*mapPtr)["two"], 2);
}

TEST(PhContainerTest, MapContainerInfo) {
  auto *mapType = PhTypeRegistry::getType<std::map<std::string, int>>();
  ASSERT_NE(mapType, nullptr);
  EXPECT_TRUE(mapType->isContainer());

  auto *containerInfo = mapType->getContainerInfo();
  ASSERT_NE(containerInfo, nullptr);
  EXPECT_EQ(containerInfo->getType(), PhContainerType::Associative);

  std::map<std::string, int> testMap = {{"a", 1}, {"b", 2}};
  void *ptr = &testMap;

  EXPECT_EQ(containerInfo->getSize(ptr), 2);

  PhVariant val = containerInfo->getValue(ptr, PhVariant(std::string("a")));
  EXPECT_EQ(val.toInt32(), 1);

  containerInfo->setValue(ptr, PhVariant(std::string("c")), PhVariant(3));
  EXPECT_EQ(testMap.size(), 3);
  EXPECT_EQ(testMap["c"], 3);

  EXPECT_TRUE(containerInfo->hasKey(ptr, PhVariant(std::string("a"))));
  EXPECT_FALSE(containerInfo->hasKey(ptr, PhVariant(std::string("z"))));

  auto keys = containerInfo->getKeys(ptr);
  EXPECT_EQ(keys.size(), 3);
}

TEST(PhContainerTest, MultipleContainerTypes) {
  auto *vecIntType = PhTypeRegistry::getType<std::vector<int>>();
  auto *vecStringType = PhTypeRegistry::getType<std::vector<std::string>>();
  auto *mapType = PhTypeRegistry::getType<std::map<std::string, int>>();

  ASSERT_NE(vecIntType, nullptr);
  ASSERT_NE(vecStringType, nullptr);
  ASSERT_NE(mapType, nullptr);

  EXPECT_NE(vecIntType, vecStringType);
  EXPECT_NE(vecIntType, mapType);

  auto *vecIntContainerInfo = vecIntType->getContainerInfo();
  auto *vecStringContainerInfo = vecStringType->getContainerInfo();

  EXPECT_EQ(*vecIntContainerInfo->getElementTypeId(), typeid(int));
  EXPECT_EQ(*vecStringContainerInfo->getElementTypeId(), typeid(std::string));
}

TEST(PhContainerMethodTest, ContainerReturnType) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();
  ASSERT_NE(type, nullptr);

  PhVariant result = type->invoke("getNumbers", instance.get());
  ASSERT_TRUE(result.isValid());
  ASSERT_TRUE(result.isObjectRef());

  auto vecPtr = result.getAs<std::vector<int>>();
  ASSERT_NE(vecPtr, nullptr);
  ASSERT_EQ(vecPtr->size(), 3);
  EXPECT_EQ((*vecPtr)[0], 10);
  EXPECT_EQ((*vecPtr)[1], 20);
  EXPECT_EQ((*vecPtr)[2], 30);
}

TEST(PhContainerMethodTest, ContainerArgument) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();

  std::vector<int> input = {5, 10, 15};
  auto inputPtr = std::make_shared<std::vector<int>>(input);

  PhVariant result =
      type->invoke("sumVector", instance.get(), {PhVariant(inputPtr)});
  ASSERT_TRUE(result.isValid());
  EXPECT_EQ(result.toInt32(), 30);
}

TEST(PhContainerMethodTest, ContainerBothWays) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();

  std::vector<int> input = {1, 2, 3};
  auto inputPtr = std::make_shared<std::vector<int>>(input);

  PhVariant result =
      type->invoke("convertToStrings", instance.get(), {PhVariant(inputPtr)});
  ASSERT_TRUE(result.isValid());

  auto resultPtr = result.getAs<std::vector<std::string>>();
  ASSERT_NE(resultPtr, nullptr);
  ASSERT_EQ(resultPtr->size(), 3);
  EXPECT_EQ((*resultPtr)[0], "1");
  EXPECT_EQ((*resultPtr)[1], "2");
  EXPECT_EQ((*resultPtr)[2], "3");
}

TEST(PhContainerMethodTest, MultipleContainerArguments) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();

  std::vector<int> vec1 = {1, 2, 3};
  std::vector<int> vec2 = {4, 5, 6};
  auto ptr1 = std::make_shared<std::vector<int>>(vec1);
  auto ptr2 = std::make_shared<std::vector<int>>(vec2);

  PhVariant result = type->invoke("mergeVectors", instance.get(),
                                  {PhVariant(ptr1), PhVariant(ptr2)});

  auto resultPtr = result.getAs<std::vector<int>>();
  ASSERT_NE(resultPtr, nullptr);
  ASSERT_EQ(resultPtr->size(), 6);
  EXPECT_EQ((*resultPtr)[0], 1);
  EXPECT_EQ((*resultPtr)[5], 6);
}

TEST(PhContainerMethodTest, MapArgument) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();

  std::map<std::string, int> input = {{"x", 10}, {"y", 20}, {"z", 30}};
  auto inputPtr = std::make_shared<std::map<std::string, int>>(input);

  PhVariant result =
      type->invoke("sumMapValues", instance.get(), {PhVariant(inputPtr)});
  ASSERT_TRUE(result.isValid());
  EXPECT_EQ(result.toInt32(), 60);
}

TEST(PhContainerMethodTest, MapReturnType) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();

  PhVariant result = type->invoke("createMap", instance.get());
  ASSERT_TRUE(result.isValid());

  auto mapPtr = result.getAs<std::map<std::string, int>>();
  ASSERT_NE(mapPtr, nullptr);
  ASSERT_EQ(mapPtr->size(), 3);
  EXPECT_EQ((*mapPtr)["a"], 1);
  EXPECT_EQ((*mapPtr)["b"], 2);
  EXPECT_EQ((*mapPtr)["c"], 3);
}

TEST(PhContainerMethodTest, StaticMethodWithContainer) {
  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();
  ASSERT_NE(type, nullptr);

  PhVariant result = type->invoke("createDefaults", nullptr);
  ASSERT_TRUE(result.isValid());

  auto vecPtr = result.getAs<std::vector<float>>();
  ASSERT_NE(vecPtr, nullptr);
  ASSERT_EQ(vecPtr->size(), 3);
  EXPECT_FLOAT_EQ((*vecPtr)[0], 1.0f);
  EXPECT_FLOAT_EQ((*vecPtr)[1], 2.0f);
  EXPECT_FLOAT_EQ((*vecPtr)[2], 3.0f);
}

TEST(PhContainerMethodTest, VoidMethodWithContainer) {
  auto instance = PhType<ContainerMethodTestClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();

  std::vector<int> input = {1, 2, 3};
  auto inputPtr = std::make_shared<std::vector<int>>(input);

  PhVariant result =
      type->invoke("printVector", instance.get(), {PhVariant(inputPtr)});
  EXPECT_FALSE(result.isValid());
}

TEST(PhContainerMethodTest, MethodRegistrationAutoRegisterContainer) {
  auto *vecIntType = PhTypeRegistry::getType<std::vector<int>>();
  auto *vecStringType = PhTypeRegistry::getType<std::vector<std::string>>();
  auto *vecFloatType = PhTypeRegistry::getType<std::vector<float>>();
  auto *mapType = PhTypeRegistry::getType<std::map<std::string, int>>();

  ASSERT_NE(vecIntType, nullptr);
  ASSERT_NE(vecStringType, nullptr);
  ASSERT_NE(vecFloatType, nullptr);
  ASSERT_NE(mapType, nullptr);

  EXPECT_TRUE(vecIntType->isContainer());
  EXPECT_TRUE(vecStringType->isContainer());
  EXPECT_TRUE(vecFloatType->isContainer());
  EXPECT_TRUE(mapType->isContainer());
}

TEST(PhContainerMethodTest, MethodParameterTypeInfo) {
  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();
  ASSERT_NE(type, nullptr);

  auto *method = type->getMethod("sumVector");
  ASSERT_NE(method, nullptr);

  const auto &paramTypes = method->getParameterTypes();
  ASSERT_EQ(paramTypes.size(), 1);
  EXPECT_EQ(*paramTypes[0], typeid(std::vector<int>));
}

TEST(PhTypeTest, MethodParameterInfoNamesAndDefaults) {
  auto *type = PhTypeRegistry::getType<DefaultArgClass>();
  ASSERT_NE(type, nullptr);

  auto *method = type->getMethod("sum");
  ASSERT_NE(method, nullptr);

  const auto &parameters = method->getParameters();
  ASSERT_EQ(parameters.size(), 3);
  EXPECT_EQ(parameters[0].getName(), "a");
  EXPECT_EQ(parameters[1].getName(), "b");
  EXPECT_EQ(parameters[2].getName(), "c");
  ASSERT_NE(parameters[0].getTypeId(), nullptr);
  EXPECT_EQ(*parameters[0].getTypeId(), typeid(int32_t));
  ASSERT_NE(parameters[0].getType(), nullptr);
  EXPECT_EQ(parameters[0].getType()->getKind(), PhTypeKind::Primitive);
  EXPECT_FALSE(parameters[0].hasDefaultValue());
  ASSERT_TRUE(parameters[1].hasDefaultValue());
  ASSERT_TRUE(parameters[2].hasDefaultValue());
  EXPECT_EQ(parameters[1].getDefaultValue().toInt32(), 10);
  EXPECT_EQ(parameters[2].getDefaultValue().toInt32(), 20);
}

TEST(PhTypeTest, ConstructorParameterInfoNamesAndDefaults) {
  auto *type = PhTypeRegistry::getType<DefaultArgClass>();
  ASSERT_NE(type, nullptr);

  ASSERT_EQ(type->getConstructorCount(), 1);
  const auto *constructor = type->getConstructorAt(0);
  ASSERT_NE(constructor, nullptr);

  const auto &parameters = constructor->getParameters();
  ASSERT_EQ(parameters.size(), 3);
  EXPECT_EQ(parameters[0].getName(), "v1");
  EXPECT_EQ(parameters[1].getName(), "v2");
  EXPECT_EQ(parameters[2].getName(), "v3");
  EXPECT_FALSE(parameters[0].hasDefaultValue());
  ASSERT_TRUE(parameters[1].hasDefaultValue());
  ASSERT_TRUE(parameters[2].hasDefaultValue());
  EXPECT_EQ(parameters[1].getDefaultValue().toInt32(), 100);
  EXPECT_EQ(parameters[2].getDefaultValue().toString(), "default");
}

TEST(PhContainerMethodTest, MethodReturnTypeInfo) {
  auto *type = PhTypeRegistry::getType<ContainerMethodTestClass>();
  ASSERT_NE(type, nullptr);

  auto *method = type->getMethod("getNumbers");
  ASSERT_NE(method, nullptr);

  // Both representations agree: the typeid drives matching, the PhTypeInfo is
  // what bindings describe.
  ASSERT_NE(method->getReturnTypeId(), nullptr);
  EXPECT_EQ(*method->getReturnTypeId(), typeid(std::vector<int>));
  ASSERT_NE(method->getReturnType(), nullptr);
  EXPECT_TRUE(method->getReturnType()->isContainer());
}

TEST(PhContainerConstructorTest, VectorArgument) {
  std::vector<int> input = {10, 20, 30};
  auto inputPtr = std::make_shared<std::vector<int>>(input);

  auto instance =
      PhType<ContainerConstructorTestClass>::create(PhVariant(inputPtr));

  ASSERT_TRUE(instance);
  EXPECT_EQ(instance->getData().size(), 3);
  EXPECT_EQ(instance->getData()[0], 10);
}

TEST(PhContainerConstructorTest, MultipleVectorArguments) {
  std::vector<int> vec1 = {1, 2};
  std::vector<int> vec2 = {3, 4};
  auto ptr1 = std::make_shared<std::vector<int>>(vec1);
  auto ptr2 = std::make_shared<std::vector<int>>(vec2);

  auto instance = PhType<ContainerConstructorTestClass>::create(
      PhVariant(ptr1), PhVariant(ptr2));

  ASSERT_TRUE(instance);
  EXPECT_EQ(instance->getData().size(), 4);
}

// --- Pointer Property Tests ---
TEST(PhPointerPropertyTest, SharedPtrPropertyGetterSetter) {
  auto instance = PhType<PointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<PointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  // Create referenced object
  auto refObj = std::make_shared<ReferencedClass>("TestObject", 42);

  // Set via reflection
  bool setResult =
      type->setPropertyValue(instance.get(), "sharedPtr", PhVariant(refObj));
  EXPECT_TRUE(setResult);

  // Get via reflection
  PhVariant value = type->getPropertyValue(instance.get(), "sharedPtr");
  ASSERT_TRUE(value.isValid());
  ASSERT_TRUE(value.isObjectRef());

  auto retrievedPtr = value.getAs<ReferencedClass>();
  ASSERT_NE(retrievedPtr, nullptr);
  EXPECT_EQ(retrievedPtr->getName(), "TestObject");
  EXPECT_EQ(retrievedPtr->getId(), 42);

  // Verify same pointer
  EXPECT_EQ(retrievedPtr.get(), refObj.get());
}

TEST(PhPointerPropertyTest, WeakPtrPropertyGetterSetter) {
  auto instance = PhType<PointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<PointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  auto refObj = std::make_shared<ReferencedClass>("WeakTest", 123);
  std::weak_ptr<ReferencedClass> weakRef = refObj;

  // Set via reflection
  bool setResult =
      type->setPropertyValue(instance.get(), "weakPtr", PhVariant(weakRef));
  EXPECT_TRUE(setResult);

  // Get via reflection
  PhVariant value = type->getPropertyValue(instance.get(), "weakPtr");
  ASSERT_TRUE(value.isValid());

  auto retrievedWeak = value.getWeakAs<ReferencedClass>();
  EXPECT_FALSE(retrievedWeak.expired());

  auto locked = retrievedWeak.lock();
  ASSERT_NE(locked, nullptr);
  EXPECT_EQ(locked->getName(), "WeakTest");
  EXPECT_EQ(locked->getId(), 123);
}

TEST(PhPointerPropertyTest, RawPtrPropertyGetterSetter) {
  auto instance = PhType<PointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<PointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  ReferencedClass stackObj("RawTest", 999);

  // Set via reflection
  bool setResult =
      type->setPropertyValue(instance.get(), "rawPtr", PhVariant(&stackObj));
  EXPECT_TRUE(setResult);

  // Get via reflection
  PhVariant value = type->getPropertyValue(instance.get(), "rawPtr");
  ASSERT_TRUE(value.isValid());

  auto *retrievedPtr = value.getValue<ReferencedClass *>();
  ASSERT_NE(retrievedPtr, nullptr);
  EXPECT_EQ(retrievedPtr->getName(), "RawTest");
  EXPECT_EQ(retrievedPtr->getId(), 999);

  // Verify same pointer
  EXPECT_EQ(retrievedPtr, &stackObj);
}

TEST(PhPointerPropertyTest, DirectSharedPtrMember) {
  auto instance = PhType<DirectPointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<DirectPointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  auto refObj = std::make_shared<ReferencedClass>("DirectTest", 777);

  // Set via reflection
  bool setResult =
      type->setPropertyValue(instance.get(), "sharedMember", PhVariant(refObj));
  EXPECT_TRUE(setResult);

  // Verify direct member access
  ASSERT_NE(instance->sharedMember, nullptr);
  EXPECT_EQ(instance->sharedMember->getName(), "DirectTest");
  EXPECT_EQ(instance->sharedMember->getId(), 777);

  // Get via reflection
  PhVariant value = type->getPropertyValue(instance.get(), "sharedMember");
  auto retrievedPtr = value.getAs<ReferencedClass>();
  ASSERT_NE(retrievedPtr, nullptr);
  EXPECT_EQ(retrievedPtr.get(), refObj.get());
}

TEST(PhPointerPropertyTest, DirectWeakPtrMember) {
  auto instance = PhType<DirectPointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<DirectPointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  auto refObj = std::make_shared<ReferencedClass>("WeakDirect", 888);
  std::weak_ptr<ReferencedClass> weakRef = refObj;

  // Set via reflection
  bool setResult =
      type->setPropertyValue(instance.get(), "weakMember", PhVariant(weakRef));
  EXPECT_TRUE(setResult);

  // Verify direct member access
  EXPECT_FALSE(instance->weakMember.expired());
  auto locked = instance->weakMember.lock();
  ASSERT_NE(locked, nullptr);
  EXPECT_EQ(locked->getName(), "WeakDirect");
}

TEST(PhPointerPropertyTest, DirectRawPtrMember) {
  auto instance = PhType<DirectPointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<DirectPointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  ReferencedClass stackObj("RawDirect", 555);

  // Set via reflection
  bool setResult =
      type->setPropertyValue(instance.get(), "rawMember", PhVariant(&stackObj));
  EXPECT_TRUE(setResult);

  // Verify direct member access
  ASSERT_NE(instance->rawMember, nullptr);
  EXPECT_EQ(instance->rawMember->getName(), "RawDirect");
  EXPECT_EQ(instance->rawMember->getId(), 555);
}

TEST(PhPointerPropertyTest, NullPointerHandling) {
  auto instance = PhType<PointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<PointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  // Set null shared_ptr
  type->setPropertyValue(instance.get(), "sharedPtr",
                         PhVariant(std::shared_ptr<ReferencedClass>(nullptr)));

  PhVariant value = type->getPropertyValue(instance.get(), "sharedPtr");
  EXPECT_TRUE(value.isValid());
  auto ptr = value.getAs<ReferencedClass>();
  EXPECT_EQ(ptr, nullptr);

  // Set null raw pointer
  type->setPropertyValue(instance.get(), "rawPtr",
                         PhVariant(static_cast<ReferencedClass *>(nullptr)));

  value = type->getPropertyValue(instance.get(), "rawPtr");
  EXPECT_TRUE(value.isValid());
  auto *rawPtr = value.getValue<ReferencedClass *>();
  EXPECT_EQ(rawPtr, nullptr);
}

TEST(PhPointerPropertyTest, PropertyTypeRegistration) {
  auto *type = PhTypeRegistry::getType<PointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  auto *sharedProp = type->getProperty("sharedPtr");
  ASSERT_NE(sharedProp, nullptr);

  // Property type should be ReferencedClass (element type)
  auto *propType = sharedProp->getType();
  ASSERT_NE(propType, nullptr);
  EXPECT_EQ(propType->getName(), "ReferencedClass");
}

TEST(PhPointerPropertyTest, WeakPtrExpiration) {
  auto instance = PhType<PointerPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<PointerPropertyClass>();
  ASSERT_NE(type, nullptr);

  {
    auto refObj = std::make_shared<ReferencedClass>("Expiring", 111);
    std::weak_ptr<ReferencedClass> weakRef = refObj;

    type->setPropertyValue(instance.get(), "weakPtr", PhVariant(weakRef));

    PhVariant value = type->getPropertyValue(instance.get(), "weakPtr");
    auto retrievedWeak = value.getWeakAs<ReferencedClass>();
    EXPECT_FALSE(retrievedWeak.expired());
  }

  // refObj is now destroyed
  PhVariant value = type->getPropertyValue(instance.get(), "weakPtr");
  auto retrievedWeak = value.getWeakAs<ReferencedClass>();
  EXPECT_TRUE(retrievedWeak.expired());
}

// --- Enum Tests ---
TEST(PhEnumTest, StandaloneEnumRegistration) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestStatus>();
  ASSERT_NE(enumInfo, nullptr);
  EXPECT_EQ(enumInfo->getName(), "TestStatus");
  EXPECT_FALSE(enumInfo->isFlags());
}

TEST(PhEnumTest, EnumToString) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestStatus>();
  ASSERT_NE(enumInfo, nullptr);

  EXPECT_EQ(enumInfo->toString(0), "Idle");
  EXPECT_EQ(enumInfo->toString(1), "Running");
  EXPECT_EQ(enumInfo->toString(2), "Paused");
  EXPECT_EQ(enumInfo->toString(3), "Stopped");
  EXPECT_EQ(enumInfo->toString(999), "999");
}

TEST(PhEnumTest, StringToEnum) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestStatus>();
  ASSERT_NE(enumInfo, nullptr);

  EXPECT_EQ(enumInfo->fromString("Idle"), 0);
  EXPECT_EQ(enumInfo->fromString("Running"), 1);
  EXPECT_EQ(enumInfo->fromString("Paused"), 2);
  EXPECT_EQ(enumInfo->fromString("Stopped"), 3);
  EXPECT_EQ(enumInfo->fromString("42"), 42);
}

TEST(PhEnumTest, EnumValidation) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestStatus>();
  ASSERT_NE(enumInfo, nullptr);

  EXPECT_TRUE(enumInfo->isValid(0));
  EXPECT_TRUE(enumInfo->isValid(1));
  EXPECT_TRUE(enumInfo->isValid(2));
  EXPECT_TRUE(enumInfo->isValid(3));
  EXPECT_FALSE(enumInfo->isValid(999));
}

TEST(PhEnumTest, FlagsEnum) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestFlags>();
  ASSERT_NE(enumInfo, nullptr);
  EXPECT_TRUE(enumInfo->isFlags());

  EXPECT_EQ(enumInfo->toString(0), "None");
  EXPECT_EQ(enumInfo->toString(1), "Read");
  EXPECT_EQ(enumInfo->toString(2), "Write");
  EXPECT_EQ(enumInfo->toString(4), "Execute");

  EXPECT_EQ(enumInfo->toString(3), "Read | Write");
  EXPECT_EQ(enumInfo->toString(5), "Read | Execute");
  EXPECT_EQ(enumInfo->toString(7), "Read | Write | Execute");
}

TEST(PhEnumTest, FlagsFromString) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestFlags>();
  ASSERT_NE(enumInfo, nullptr);

  EXPECT_EQ(enumInfo->fromString("None"), 0);
  EXPECT_EQ(enumInfo->fromString("Read"), 1);
  EXPECT_EQ(enumInfo->fromString("Write"), 2);
  EXPECT_EQ(enumInfo->fromString("Execute"), 4);
  EXPECT_EQ(enumInfo->fromString("All"), 7);

  EXPECT_EQ(enumInfo->fromString("Read | Write"), 3);
  EXPECT_EQ(enumInfo->fromString("Read | Execute"), 5);
}

TEST(PhEnumTest, FlagsValidation) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestFlags>();
  ASSERT_NE(enumInfo, nullptr);

  EXPECT_TRUE(enumInfo->isValid(0));
  EXPECT_TRUE(enumInfo->isValid(1));
  EXPECT_TRUE(enumInfo->isValid(3));
  EXPECT_TRUE(enumInfo->isValid(7));
  EXPECT_FALSE(enumInfo->isValid(8));
  EXPECT_FALSE(enumInfo->isValid(15));
}

TEST(PhEnumTest, InnerEnumRegistration) {
  auto *typeInfo = PhTypeRegistry::getType<TestClassWithEnum>();
  ASSERT_NE(typeInfo, nullptr);

  auto *enumInfo = typeInfo->getInnerEnum("InnerState");
  ASSERT_NE(enumInfo, nullptr);
  EXPECT_EQ(enumInfo->getName(), "InnerState");
  EXPECT_TRUE(enumInfo->isInnerEnum());
  EXPECT_EQ(enumInfo->getParentType(), typeInfo);
}

TEST(PhEnumTest, DuplicateInnerEnumNamesKeepTypeInfoAlive) {
  auto *typeA = PhTypeRegistry::getType<TestDuplicateInnerEnumA>();
  auto *typeB = PhTypeRegistry::getType<TestDuplicateInnerEnumB>();
  ASSERT_NE(typeA, nullptr);
  ASSERT_NE(typeB, nullptr);

  auto *propA = typeA->getProperty("mode");
  auto *propB = typeB->getProperty("mode");
  ASSERT_NE(propA, nullptr);
  ASSERT_NE(propB, nullptr);

  auto *enumTypeA = propA->getType();
  auto *enumTypeB = propB->getType();
  ASSERT_NE(enumTypeA, nullptr);
  ASSERT_NE(enumTypeB, nullptr);
  EXPECT_NE(enumTypeA, enumTypeB);
  ASSERT_TRUE(enumTypeA->isEnum());
  ASSERT_TRUE(enumTypeB->isEnum());

  auto *enumA = enumTypeA->getEnumInfo();
  auto *enumB = enumTypeB->getEnumInfo();
  ASSERT_NE(enumA, nullptr);
  ASSERT_NE(enumB, nullptr);
  EXPECT_EQ(enumA->getName(), "Mode");
  EXPECT_EQ(enumB->getName(), "Mode");
  EXPECT_EQ(enumA->toString(1), "Second");
  EXPECT_EQ(enumB->toString(1), "Beta");
}

TEST(PhEnumTest, InnerEnumValues) {
  auto *typeInfo = PhTypeRegistry::getType<TestClassWithEnum>();
  ASSERT_NE(typeInfo, nullptr);

  auto *enumInfo = typeInfo->getInnerEnum("InnerState");
  ASSERT_NE(enumInfo, nullptr);

  EXPECT_EQ(enumInfo->toString(0), "Init");
  EXPECT_EQ(enumInfo->toString(1), "Processing");
  EXPECT_EQ(enumInfo->toString(2), "Complete");
  EXPECT_EQ(enumInfo->toString(-1), "Error");

  EXPECT_EQ(enumInfo->fromString("Init"), 0);
  EXPECT_EQ(enumInfo->fromString("Processing"), 1);
  EXPECT_EQ(enumInfo->fromString("Complete"), 2);
  EXPECT_EQ(enumInfo->fromString("Error"), -1);
}

TEST(PhEnumTest, EnumWithPhVariant) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestStatus>();
  ASSERT_NE(enumInfo, nullptr);

  PhVariant var =
      enumInfo->toVariant(static_cast<int64_t>(TestStatus::Running));
  EXPECT_TRUE(var.isInteger());

  int64_t value = enumInfo->fromVariant(var);
  EXPECT_EQ(value, 1);

  PhVariant strVar("Paused");
  value = enumInfo->fromVariant(strVar);
  EXPECT_EQ(value, 2);
}

TEST(PhEnumTest, GetAllEnumValues) {
  auto *enumInfo = PhTypeRegistry::getEnumInfo<TestStatus>();
  ASSERT_NE(enumInfo, nullptr);

  auto values = enumInfo->getValues();
  EXPECT_EQ(values.size(), 4);

  bool hasIdle = false, hasRunning = false, hasPaused = false,
       hasStopped = false;
  for (const auto &enumValue : values) {
    const std::string &name = enumValue.getName();
    const int64_t value = enumValue.getValue();
    if (name == "Idle" && value == 0)
      hasIdle = true;
    if (name == "Running" && value == 1)
      hasRunning = true;
    if (name == "Paused" && value == 2)
      hasPaused = true;
    if (name == "Stopped" && value == 3)
      hasStopped = true;
  }

  EXPECT_TRUE(hasIdle);
  EXPECT_TRUE(hasRunning);
  EXPECT_TRUE(hasPaused);
  EXPECT_TRUE(hasStopped);
}

TEST(PhEnumTest, EnumRegistryLookup) {
  EXPECT_TRUE(PhTypeRegistry::isEnumRegistered<TestStatus>());
  EXPECT_TRUE(PhTypeRegistry::isEnumRegistered("TestStatus"));
  EXPECT_FALSE(PhTypeRegistry::isEnumRegistered<UnregisteredEnum>());
  EXPECT_FALSE(PhTypeRegistry::isEnumRegistered("UnregisteredEnum"));

  auto *enumInfo = PhTypeRegistry::getEnumInfoByName("TestFlags");
  ASSERT_NE(enumInfo, nullptr);
  EXPECT_TRUE(enumInfo->isFlags());

  auto allEnums = PhTypeRegistry::getAllEnums();
  EXPECT_GE(allEnums.size(), 2);
}

TEST(PhEnumTest, NonEnumTypeCheck) {
  auto *enumInfo = PhTypeRegistry::getEnumInfoByName("TestClass");
  EXPECT_EQ(enumInfo, nullptr);

  auto *typeInfo = PhTypeRegistry::getType<TestClass>();
  ASSERT_NE(typeInfo, nullptr);
  EXPECT_FALSE(typeInfo->isEnum());
}

// --- Overload tests ---

namespace {
struct OverloadTarget {
  std::string last;
  void set(int32_t v) { last = "int:" + std::to_string(v); }
  void set(const std::string &v) { last = "string:" + v; }
  void set(int32_t a, int32_t b) {
    last = "pair:" + std::to_string(a) + "," + std::to_string(b);
  }
};
} // namespace

PH_REGISTRATION {
  PhType<OverloadTarget>("OverloadTarget")
      .constructor<>()
      .method("set", PhOverload<void(int32_t)>::of(&OverloadTarget::set))
      .params({"value"})
      .method("set",
              PhOverload<void(const std::string &)>::of(&OverloadTarget::set))
      .params({"text"})
      .method("set",
              PhOverload<void(int32_t, int32_t)>::of(&OverloadTarget::set))
      .params({"a", "b"});
}

TEST(PhOverloadTest, AllOverloadsAreReachable) {
  auto *type = PhTypeRegistry::getType<OverloadTarget>();
  ASSERT_NE(type, nullptr);

  auto overloads = type->getMethodOverloads("set");
  ASSERT_EQ(overloads.size(), 3u);
  EXPECT_EQ(overloads[0]->getParameterCount(), 1u);
  EXPECT_EQ(overloads[0]->getParameters()[0].getName(), "value");
  EXPECT_EQ(overloads[2]->getParameterCount(), 2u);

  EXPECT_TRUE(type->getMethodOverloads("missing").empty());
}

TEST(PhOverloadTest, ResolvesByArgumentList) {
  auto *type = PhTypeRegistry::getType<OverloadTarget>();
  ASSERT_NE(type, nullptr);
  OverloadTarget target;

  // Same name, three signatures: each call must reach a different one.
  ASSERT_TRUE(type->tryInvoke("set", &target, {PhVariant(int32_t(7))}).success);
  EXPECT_EQ(target.last, "int:7");

  ASSERT_TRUE(
      type->tryInvoke("set", &target, {PhVariant(std::string("hi"))}).success);
  EXPECT_EQ(target.last, "string:hi");

  ASSERT_TRUE(type->tryInvoke("set", &target,
                              {PhVariant(int32_t(1)), PhVariant(int32_t(2))})
                  .success);
  EXPECT_EQ(target.last, "pair:1,2");
}

TEST(PhOverloadTest, UnmatchedArgumentCountFails) {
  auto *type = PhTypeRegistry::getType<OverloadTarget>();
  ASSERT_NE(type, nullptr);
  OverloadTarget target;

  PhInvokeResult result = type->tryInvoke(
      "set", &target, {PhVariant(1), PhVariant(2), PhVariant(3)});
  EXPECT_FALSE(result.success);
  EXPECT_FALSE(result.diagnostic.empty());
}

// --- Type name tests ---
TEST(PhTypeNameTest, DemangledBasicTypes) {
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<int32_t>()));
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<float>()));
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<double>()));
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<bool>()));
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<std::string>()));
}

TEST(PhTypeNameTest, DemangledUserTypes) {
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<NamedPoint>()));
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<NamedTransform>()));
  EXPECT_FALSE(looksMangled(PhTypeTraits::typeNameOf<NamedStatus>()));
}

TEST(PhTypeNameTest, ExplicitlyRegisteredNames) {
  auto *ti = PhTypeRegistry::getType<NamedPoint>();
  ASSERT_NE(ti, nullptr);
  EXPECT_EQ(ti->getName(), "NamedPoint");
  EXPECT_FALSE(looksMangled(ti->getName()));
}

TEST(PhTypeNameTest, NestedStructTypeName) {
  auto *ti = PhTypeRegistry::getType<NamedTransform>();
  ASSERT_NE(ti, nullptr);
  EXPECT_EQ(ti->getName(), "NamedTransform");
  EXPECT_FALSE(looksMangled(ti->getName()));
}

TEST(PhTypeNameTest, EnumTypeName) {
  auto *ti = PhTypeRegistry::getType<NamedStatus>();
  ASSERT_NE(ti, nullptr);
  EXPECT_EQ(ti->getName(), "NamedStatus");
  EXPECT_FALSE(looksMangled(ti->getName()));
  EXPECT_TRUE(ti->isEnum());
}

TEST(PhTypeNameTest, AutoRegisteredNestedStructName) {
  auto *posType = PhTypeRegistry::getType<NamedPoint>();
  ASSERT_NE(posType, nullptr);
  EXPECT_FALSE(looksMangled(posType->getName()));
}

TEST(PhTypeNameTest, AutoRegisteredEnumPlaceholderName) {
  auto *statusType = PhTypeRegistry::getType<NamedStatus>();
  ASSERT_NE(statusType, nullptr);
  EXPECT_EQ(statusType->getName(), "NamedStatus");
  EXPECT_FALSE(looksMangled(statusType->getName()));
}

TEST(PhTypeNameTest, VectorContainerTypeName) {
  auto *ti = PhTypeRegistry::getType<std::vector<int32_t>>();
  ASSERT_NE(ti, nullptr);
  EXPECT_FALSE(looksMangled(ti->getName()));
  EXPECT_NE(ti->getName().find("vector"), std::string::npos);
}

TEST(PhTypeNameTest, MapContainerTypeName) {
  auto *ti = PhTypeRegistry::getType<std::map<std::string, float>>();
  ASSERT_NE(ti, nullptr);
  EXPECT_FALSE(looksMangled(ti->getName()));
}

TEST(PhTypeNameTest, VectorFloatContainerName) {
  auto *ti = PhTypeRegistry::getType<std::vector<float>>();
  ASSERT_NE(ti, nullptr);
  const std::string &name = ti->getName();
  EXPECT_FALSE(looksMangled(name));
  EXPECT_NE(name.find("vector"), std::string::npos);
}

TEST(PhTypeNameTest, PropertyTypeNameForNestedStruct) {
  auto *transformType = PhTypeRegistry::getType<NamedTransform>();
  ASSERT_NE(transformType, nullptr);

  auto *posProp = transformType->getProperty("position");
  ASSERT_NE(posProp, nullptr);

  auto *propType = posProp->getType();
  ASSERT_NE(propType, nullptr);
  EXPECT_FALSE(looksMangled(propType->getName()));
}

TEST(PhTypeNameTest, PropertyTypeNameForEnum) {
  auto *withEnumType = PhTypeRegistry::getType<NamedWithEnum>();
  ASSERT_NE(withEnumType, nullptr);

  auto *statusProp = withEnumType->getProperty("status");
  ASSERT_NE(statusProp, nullptr);

  auto *propType = statusProp->getType();
  ASSERT_NE(propType, nullptr);
  EXPECT_FALSE(looksMangled(propType->getName()));
  EXPECT_TRUE(propType->isEnum());
  EXPECT_EQ(propType->getName(), "NamedStatus");
}

TEST(PhTypeNameTest, PropertyTypeNameForContainer) {
  auto *withConType = PhTypeRegistry::getType<NamedWithContainers>();
  ASSERT_NE(withConType, nullptr);

  auto *intsProp = withConType->getProperty("ints");
  ASSERT_NE(intsProp, nullptr);

  auto *propType = intsProp->getType();
  ASSERT_NE(propType, nullptr);
  EXPECT_FALSE(looksMangled(propType->getName()));
  EXPECT_TRUE(propType->isContainer());
}

// --- Lambda Property Tests ---

struct Vec2 {
  float x = 0.f;
  float y = 0.f;
};

class LambdaPropertyClass {
  Vec2 _position;

public:
  float speed = 1.f;

  LambdaPropertyClass() = default;

  const Vec2 &getPosition() const { return _position; }
  void setPosition(const Vec2 &v) { _position = v; }
};

PH_REGISTRATION {
  PhType<Vec2>("Vec2").property("x", &Vec2::x).property("y", &Vec2::y);

  PhType<LambdaPropertyClass>("LambdaPropertyClass")
      .constructor<>()
      // lambda getter+setter for scalar
      .property(
          "speed", [](const LambdaPropertyClass &o) { return o.speed; },
          [](LambdaPropertyClass &o, float v) { o.speed = v; })
      // member-function getter (returns const Vec2&) + setter
      .property("position", &LambdaPropertyClass::getPosition,
                &LambdaPropertyClass::setPosition)
      // lambda readonly
      .readonly_property("readonlySpeed",
                         [](const LambdaPropertyClass &o) { return o.speed; });
}

TEST(PhLambdaPropertyTest, LambdaScalarGetSet) {
  auto instance = PhType<LambdaPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<LambdaPropertyClass>();
  ASSERT_NE(type, nullptr);

  PhVariant v = type->getPropertyValue(instance.get(), "speed");
  EXPECT_FLOAT_EQ(v.toFloat(), 1.f);

  type->setPropertyValue(instance.get(), "speed", PhVariant(5.f));
  EXPECT_FLOAT_EQ(instance->speed, 5.f);
}

TEST(PhLambdaPropertyTest, ClassTypeConstGetterSetter) {
  auto instance = PhType<LambdaPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<LambdaPropertyClass>();
  ASSERT_NE(type, nullptr);

  // getter returns const Vec2& — should produce a copy via make_shared
  PhVariant v = type->getPropertyValue(instance.get(), "position");
  ASSERT_TRUE(v.isValid());
  auto posPtr = v.getAs<Vec2>();
  ASSERT_NE(posPtr, nullptr);
  EXPECT_FLOAT_EQ(posPtr->x, 0.f);

  // setter
  auto newPosPtr = std::make_shared<Vec2>(Vec2{3.f, 4.f});
  bool ok =
      type->setPropertyValue(instance.get(), "position", PhVariant(newPosPtr));
  EXPECT_TRUE(ok);
  EXPECT_FLOAT_EQ(instance->getPosition().x, 3.f);
  EXPECT_FLOAT_EQ(instance->getPosition().y, 4.f);
}

TEST(PhLambdaPropertyTest, LambdaReadonlyProperty) {
  auto instance = PhType<LambdaPropertyClass>::create();
  ASSERT_TRUE(instance);

  auto *type = PhTypeRegistry::getType<LambdaPropertyClass>();
  ASSERT_NE(type, nullptr);

  auto *prop = type->getProperty("readonlySpeed");
  ASSERT_NE(prop, nullptr);
  EXPECT_TRUE(prop->isReadOnly());

  PhVariant v = prop->getValue(instance.get());
  EXPECT_FLOAT_EQ(v.toFloat(), 1.f);

  bool result = prop->setValue(instance.get(), PhVariant(9.f));
  EXPECT_FALSE(result);
}

// ──────────────────────────────────────────────────────────────────────────
// Signal reflection tests
// ──────────────────────────────────────────────────────────────────────────

struct TestEvent {
  int value = 0;
  std::string message;
};

class TestEmitter {
public:
  using Callback = std::function<void(const TestEvent &)>;

  uint64_t onEvent(Callback cb) { return _signal.connect(std::move(cb)); }
  void disconnectEvent(uint64_t id) { _signal.disconnect(id); }
  void emit(const TestEvent &e) { _signal.notify(e); }

private:
  PhSignal<TestEvent> _signal;
};

PH_REGISTRATION {
  PhType<TestEmitter>("TestEmitter")
      .constructor<>()
      .signal<TestEvent>("event", &TestEmitter::onEvent,
                         &TestEmitter::disconnectEvent);
}

TEST(PhSignalInfoTest, ConnectReceivesEvent) {
  PhSignalInfo info;
  info.setName("event");
  info.setEventTypeId(&typeid(TestEvent));

  TestEmitter emitter;
  info.setConnect(
      [](void *obj, std::function<void(const void *)> cb) -> uint64_t {
        return static_cast<TestEmitter *>(obj)->onEvent(
            [cb](const TestEvent &e) { cb(&e); });
      });
  info.setDisconnect([](void *obj, uint64_t id) {
    static_cast<TestEmitter *>(obj)->disconnectEvent(id);
  });

  int received = 0;
  auto id = info.connect(&emitter, [&](const void *ptr) {
    received = static_cast<const TestEvent *>(ptr)->value;
  });

  emitter.emit({42, "hello"});

  EXPECT_NE(id, 0u);
  EXPECT_EQ(received, 42);
}

TEST(PhSignalInfoTest, DisconnectStopsDelivery) {
  PhSignalInfo info;
  info.setName("event");
  info.setEventTypeId(&typeid(TestEvent));

  TestEmitter emitter;
  info.setConnect(
      [](void *obj, std::function<void(const void *)> cb) -> uint64_t {
        return static_cast<TestEmitter *>(obj)->onEvent(
            [cb](const TestEvent &e) { cb(&e); });
      });
  info.setDisconnect([](void *obj, uint64_t id) {
    static_cast<TestEmitter *>(obj)->disconnectEvent(id);
  });

  int callCount = 0;
  auto id = info.connect(&emitter, [&](const void *) { ++callCount; });

  emitter.emit({1, ""});
  info.disconnect(&emitter, id);
  emitter.emit({2, ""});

  EXPECT_EQ(callCount, 1);
}

TEST(PhSignalInfoTest, ConnectWithNoFunctionReturnsZero) {
  PhSignalInfo info;
  TestEmitter emitter;
  auto id = info.connect(&emitter, [](const void *) {});
  EXPECT_EQ(id, 0u);
}

TEST(PhSignalInfoTest, DisconnectWithNoFunctionDoesNotCrash) {
  PhSignalInfo info;
  TestEmitter emitter;
  EXPECT_NO_THROW(info.disconnect(&emitter, 1));
}

TEST(PhTypeInfoSignalTest, GetSignalByName) {
  auto *typeInfo = PhTypeRegistry::getType<TestEmitter>();
  ASSERT_NE(typeInfo, nullptr);

  auto *sig = typeInfo->getSignal("event");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->getName(), "event");
  EXPECT_EQ(sig->getEventTypeId(), &typeid(TestEvent));
}

TEST(PhTypeInfoSignalTest, GetSignalByNameReturnsNullForUnknown) {
  auto *typeInfo = PhTypeRegistry::getType<TestEmitter>();
  ASSERT_NE(typeInfo, nullptr);
  EXPECT_EQ(typeInfo->getSignal("nonexistent"), nullptr);
}

TEST(PhTypeInfoSignalTest, SignalCount) {
  auto *typeInfo = PhTypeRegistry::getType<TestEmitter>();
  ASSERT_NE(typeInfo, nullptr);
  EXPECT_EQ(typeInfo->getSignalCount(), 1u);
}

TEST(PhTypeInfoSignalTest, GetSignalAt) {
  auto *typeInfo = PhTypeRegistry::getType<TestEmitter>();
  ASSERT_NE(typeInfo, nullptr);

  auto *sig = typeInfo->getSignalAt(0);
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->getName(), "event");

  EXPECT_EQ(typeInfo->getSignalAt(1), nullptr);
}

TEST(PhTypeInfoSignalTest, ConnectViaTypeInfo) {
  auto *typeInfo = PhTypeRegistry::getType<TestEmitter>();
  ASSERT_NE(typeInfo, nullptr);
  auto *sig = typeInfo->getSignal("event");
  ASSERT_NE(sig, nullptr);

  TestEmitter emitter;
  std::string received;
  auto id = sig->connect(&emitter, [&](const void *ptr) {
    received = static_cast<const TestEvent *>(ptr)->message;
  });

  emitter.emit({0, "via-typeinfo"});
  EXPECT_EQ(received, "via-typeinfo");

  sig->disconnect(&emitter, id);
}

// Files written by an older build can spell an enum value differently. Reading
// that as the first enumerator is silent corruption -- an asset whose mode is
// misread as Copy stops being saved at all -- so the lookup falls back to a
// case-insensitive match before giving up.
TEST(PhEnumInfoTest, ParsesAValueWrittenWithDifferentCase) {
  PhEnumInfo *mode = PhTypeRegistry::getEnumInfoByName("PhAssetMode");
  ASSERT_NE(mode, nullptr);

  const int64_t internalValue = mode->fromString("Internal");
  EXPECT_NE(internalValue, mode->fromString("Copy"));

  // The spelling an older project file uses.
  EXPECT_EQ(mode->fromString("internal"), internalValue);
  EXPECT_EQ(mode->fromString("reference"), mode->fromString("Reference"));

  // An exact match still wins, and nonsense still falls through.
  EXPECT_EQ(mode->fromString("Copy"), mode->fromString("copy"));
}
