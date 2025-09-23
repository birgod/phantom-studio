#include <PhClass.hpp>
#include <PhClassInfo.hpp>
#include <PhObject.hpp>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>

// Test classes for testing
class TestClass : public PhClass {
  PH_CLASS(TestClass, PhClass)
public:
  PH_CONSTRUCTOR(TestClass)
  PH_CONSTRUCTOR(TestClass, int value)
  PH_CONSTRUCTOR(TestClass, int value, const std::string &name)
  PH_CONSTRUCTOR(TestClass, int value, const std::string &name, double factor)

  PH_METHOD(int, compute, int x, int y)
  PH_METHOD(std::string, concat, const std::string &str)
  PH_METHOD(void, voidMethod)

private:
  PH_PROPERTY(int, Value)
  PH_PROPERTY(std::string, Name)
  PH_PROPERTY(double, Factor, 1.0)
};

TestClass::TestClass() : _Value(0) {}

TestClass::TestClass(int value) : _Value(value) {}

TestClass::TestClass(int value, const std::string &name)
    : _Value(value), _Name(name) {}

TestClass::TestClass(int value, const std::string &name, double factor)
    : _Value(value), _Name(name), _Factor(factor) {}

int TestClass::compute(int x, int y) { return x + y + _Value.toInt(); }

std::string TestClass::concat(const std::string &str) {
  return _Name.toString() + str;
}

void TestClass::voidMethod() { _Value = 999; }

PH_REGISTER_CLASS(TestClass)

class DerivedClass : public TestClass {
  PH_CLASS(DerivedClass, TestClass)
public:
  PH_CONSTRUCTOR(DerivedClass)
  PH_CONSTRUCTOR(DerivedClass, int value)
};

DerivedClass::DerivedClass() : TestClass() {}

DerivedClass::DerivedClass(int value) : TestClass(value) {}

PH_REGISTER_CLASS(DerivedClass)

class SingletonClass : public PhClass {
  PH_SINGLETON_CLASS(SingletonClass, PhClass)
private:
  SingletonClass() : _Value(42) {}
  PH_PROPERTY(int64_t, Value, -1)
};

PH_REGISTER_SINGLETON_CLASS(SingletonClass)

// ==================== PhParameterInfoParser Tests ====================

TEST(PhParameterInfoParserTest, ParseEmptyString) {
  auto params = PhParameterInfoParser::parse("");
  EXPECT_TRUE(params.empty());
}

TEST(PhParameterInfoParserTest, ParseSingleParameter) {
  auto params = PhParameterInfoParser::parse("int value");
  ASSERT_EQ(params.size(), 1);
  EXPECT_EQ(params[0].name, "value");
  EXPECT_EQ(params[0].typeName, "int");
  EXPECT_FALSE(params[0].hasDefault());
}

TEST(PhParameterInfoParserTest, ParseMultipleParameters) {
  auto params =
      PhParameterInfoParser::parse("int x, double y, std::string name");
  ASSERT_EQ(params.size(), 3);

  EXPECT_EQ(params[0].name, "x");
  EXPECT_EQ(params[0].typeName, "int");

  EXPECT_EQ(params[1].name, "y");
  EXPECT_EQ(params[1].typeName, "double");

  EXPECT_EQ(params[2].name, "name");
  EXPECT_EQ(params[2].typeName, "std::string");
}

TEST(PhParameterInfoParserTest, ParseWithDefaultValues) {
  auto params = PhParameterInfoParser::parse(
      "int x = 10, bool flag = true, std::string text = \"hello\"");
  ASSERT_EQ(params.size(), 3);

  EXPECT_EQ(params[0].name, "x");
  EXPECT_TRUE(params[0].hasDefault());
  EXPECT_EQ(params[0].defaultValue.getValue<int>(), 10);

  EXPECT_EQ(params[1].name, "flag");
  EXPECT_TRUE(params[1].hasDefault());
  EXPECT_EQ(params[1].defaultValue.getValue<bool>(), true);

  EXPECT_EQ(params[2].name, "text");
  EXPECT_TRUE(params[2].hasDefault());
  EXPECT_EQ(params[2].defaultValue.getValue<std::string>(), "hello");
}

TEST(PhParameterInfoParserTest, ParseComplexTypes) {
  auto params = PhParameterInfoParser::parse(
      "std::shared_ptr<PhClass> obj, const std::vector<int>& nums");
  ASSERT_EQ(params.size(), 2);

  EXPECT_EQ(params[0].name, "obj");
  EXPECT_EQ(params[0].typeName, "std::shared_ptr<PhClass>");

  EXPECT_EQ(params[1].name, "nums");
  EXPECT_EQ(params[1].typeName, "std::vector<int>");
}

TEST(PhParameterInfoParserTest, ParseWithParentheses) {
  auto params = PhParameterInfoParser::parse("(int x, double y = 3.14)");
  ASSERT_EQ(params.size(), 2);

  EXPECT_EQ(params[0].name, "x");
  EXPECT_FALSE(params[0].hasDefault());

  EXPECT_EQ(params[1].name, "y");
  EXPECT_TRUE(params[1].hasDefault());
  EXPECT_DOUBLE_EQ(params[1].defaultValue.getValue<double>(), 3.14);
}

TEST(PhParameterInfoParserTest, ParsePointerTypes) {
  auto params =
      PhParameterInfoParser::parse("int* ptr, const char* str = nullptr");
  ASSERT_EQ(params.size(), 2);

  EXPECT_EQ(params[0].name, "ptr");
  EXPECT_EQ(params[0].typeName, "int");

  EXPECT_EQ(params[1].name, "str");
  EXPECT_EQ(params[1].typeName, "char");
  EXPECT_TRUE(params[1].hasDefault());
  EXPECT_TRUE(params[1].defaultValue == nullptr);
}

TEST(PhParameterInfoParserTest, ParseNegativeDefaults) {
  auto params = PhParameterInfoParser::parse("int x = -100, double y = -3.14");
  ASSERT_EQ(params.size(), 2);

  EXPECT_EQ(params[0].defaultValue.getValue<int64_t>(), -100);
  EXPECT_DOUBLE_EQ(params[1].defaultValue.getValue<double>(), -3.14);
}

// ==================== PhConstructorInfo Tests ====================

TEST(PhConstructorInfoTest, BasicConstructorInfo) {
  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse("int value");

  EXPECT_EQ(ctor.getMinArgs(), 1);
  EXPECT_EQ(ctor.getMaxArgs(), 1);
  EXPECT_TRUE(ctor.acceptsArgCount(1));
  EXPECT_FALSE(ctor.acceptsArgCount(0));
  EXPECT_FALSE(ctor.acceptsArgCount(2));
}

TEST(PhConstructorInfoTest, ConstructorWithDefaults) {
  PhConstructorInfoOld ctor;
  ctor.parameters =
      PhParameterInfoParser::parse("int x, int y = 10, int z = 20");

  EXPECT_EQ(ctor.getMinArgs(), 1);
  EXPECT_EQ(ctor.getMaxArgs(), 3);
  EXPECT_TRUE(ctor.acceptsArgCount(1));
  EXPECT_TRUE(ctor.acceptsArgCount(2));
  EXPECT_TRUE(ctor.acceptsArgCount(3));
  EXPECT_FALSE(ctor.acceptsArgCount(0));
  EXPECT_FALSE(ctor.acceptsArgCount(4));
}

TEST(PhConstructorInfoTest, ApplyDefaults) {
  PhConstructorInfoOld ctor;
  ctor.parameters =
      PhParameterInfoParser::parse("int x, int y = 10, int z = 20");

  // Provide only required argument
  std::vector<PhVariant> args = {PhVariant(5)};
  auto result = ctor.applyDefaults(args);

  ASSERT_EQ(result.size(), 3);
  EXPECT_EQ(result[0].getValue<int>(), 5);
  EXPECT_EQ(result[1].getValue<int>(), 10);
  EXPECT_EQ(result[2].getValue<int>(), 20);

  // Provide two arguments
  args = {PhVariant(5), PhVariant(15)};
  result = ctor.applyDefaults(args);

  ASSERT_EQ(result.size(), 3);
  EXPECT_EQ(result[0].getValue<int>(), 5);
  EXPECT_EQ(result[1].getValue<int>(), 15);
  EXPECT_EQ(result[2].getValue<int>(), 20);
}

TEST(PhConstructorInfoTest, ApplyDefaultsError) {
  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse("int x, int y, int z = 20");

  // Missing required parameter
  std::vector<PhVariant> args = {PhVariant(5)};
  EXPECT_THROW(ctor.applyDefaults(args), std::runtime_error);

  // Too many arguments
  args = {PhVariant(1), PhVariant(2), PhVariant(3), PhVariant(4)};
  EXPECT_THROW(ctor.applyDefaults(args), std::runtime_error);
}

TEST(PhConstructorInfoTest, ResolveNamedArgs) {
  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse(
      "int x, int y = 10, std::string name = \"default\"");

  std::unordered_map<std::string, PhVariant> namedArgs = {
      {"x", PhVariant(5)}, {"name", PhVariant(std::string("test"))}};

  auto result = ctor.resolveNamedArgs(namedArgs);
  ASSERT_EQ(result.size(), 3);
  EXPECT_EQ(result[0].getValue<int>(), 5);
  EXPECT_EQ(result[1].getValue<int>(), 10); // Default value
  EXPECT_EQ(result[2].getValue<std::string>(), "test");
}

TEST(PhConstructorInfoTest, ResolveNamedArgsMissingRequired) {
  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse("int x, int y");

  std::unordered_map<std::string, PhVariant> namedArgs = {{"x", PhVariant(5)}};

  EXPECT_THROW(ctor.resolveNamedArgs(namedArgs), std::runtime_error);
}

TEST(PhConstructorInfoTest, CanConstructWithNamed) {
  PhConstructorInfoOld ctor;
  ctor.parameters =
      PhParameterInfoParser::parse("int x, int y = 10, int z = 20");

  EXPECT_TRUE(ctor.canConstructWithNamed({{"x", PhVariant(5)}}));
  EXPECT_TRUE(
      ctor.canConstructWithNamed({{"x", PhVariant(5)}, {"y", PhVariant(15)}}));
  EXPECT_FALSE(ctor.canConstructWithNamed({})); // Missing required 'x'
  EXPECT_FALSE(
      ctor.canConstructWithNamed({{"y", PhVariant(10)}})); // Missing 'x'
}

// ==================== PhClassInfo Tests ====================

TEST(PhClassInfoTest, BasicClassInfo) {
  PhClassInfo info;
  info.name = "TestClass";

  EXPECT_EQ(info.name, "TestClass");
  EXPECT_FALSE(info.isSingleton());
  EXPECT_FALSE(info.isAbstract());
  EXPECT_FALSE(info.isInstantiable()); // No constructors
}

TEST(PhClassInfoTest, SingletonClass) {
  PhClassInfo info;
  info.name = "SingletonClass";
  info.getSingletonInstance = []() -> std::unique_ptr<PhClass> {
    return std::make_unique<TestClass>();
  };

  EXPECT_TRUE(info.isSingleton());
  EXPECT_FALSE(info.isAbstract());
  EXPECT_TRUE(info.isInstantiable());
}

TEST(PhClassInfoTest, AbstractClass) {
  PhClassInfo info;
  info.name = "AbstractClass";
  info.pureVirtualMethods = {"virtualMethod1", "virtualMethod2"};

  EXPECT_FALSE(info.isSingleton());
  EXPECT_TRUE(info.isAbstract());
  EXPECT_FALSE(info.isInstantiable());
}

TEST(PhClassInfoTest, InstantiableClass) {
  PhClassInfo info;
  info.name = "TestClass";

  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse("int value");
  info.constructors.push_back(ctor);

  EXPECT_TRUE(info.isInstantiable());
  EXPECT_FALSE(info.isAbstract());
}

TEST(PhClassInfoTest, PropertyAccess) {
  PhClassInfo info;

  PhPropertyInfoOld prop1;
  prop1.name = "value";
  info.properties["value"] = prop1;

  PhPropertyInfoOld prop2;
  prop2.name = "name";
  info.properties["name"] = prop2;

  EXPECT_NE(info.getProperty("value"), nullptr);
  EXPECT_EQ(info.getProperty("value")->name, "value");
  EXPECT_NE(info.getProperty("name"), nullptr);
  EXPECT_EQ(info.getProperty("nonexistent"), nullptr);
}

TEST(PhClassInfoTest, MethodAccess) {
  PhClassInfo info;

  PhMethodInfoOld method1;
  method1.name = "compute";
  info.methods["compute"] = method1;

  PhMethodInfoOld method2;
  method2.name = "process";
  info.methods["process"] = method2;

  EXPECT_NE(info.getMethod("compute"), nullptr);
  EXPECT_EQ(info.getMethod("compute")->name, "compute");
  EXPECT_NE(info.getMethod("process"), nullptr);
  EXPECT_EQ(info.getMethod("nonexistent"), nullptr);
}

TEST(PhClassInfoTest, FindConstructorByArgCount) {
  PhClassInfo info;

  PhConstructorInfoOld ctor1;
  ctor1.parameters = PhParameterInfoParser::parse("int x");
  info.constructors.push_back(ctor1);

  PhConstructorInfoOld ctor2;
  ctor2.parameters = PhParameterInfoParser::parse("int x, int y");
  info.constructors.push_back(ctor2);

  PhConstructorInfoOld ctor3;
  ctor3.parameters =
      PhParameterInfoParser::parse("int x, int y = 10, int z = 20");
  info.constructors.push_back(ctor3);

  EXPECT_NE(info.findConstructor(1), nullptr);
  EXPECT_NE(info.findConstructor(2), nullptr);
  EXPECT_NE(info.findConstructor(3), nullptr);
  EXPECT_EQ(info.findConstructor(0), nullptr);
  EXPECT_EQ(info.findConstructor(4), nullptr);
}

TEST(PhClassInfoTest, FindConstructorByArgs) {
  PhClassInfo info;

  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse("int x, double y = 3.14");
  info.constructors.push_back(ctor);

  std::vector<PhVariant> args1 = {PhVariant(10)};
  EXPECT_NE(info.findConstructor(args1), nullptr);

  std::vector<PhVariant> args2 = {PhVariant(10), PhVariant(2.5)};
  EXPECT_NE(info.findConstructor(args2), nullptr);

  std::vector<PhVariant> args3 = {PhVariant(1), PhVariant(2), PhVariant(3)};
  EXPECT_EQ(info.findConstructor(args3), nullptr);
}

TEST(PhClassInfoTest, FindConstructorByNamedArgs) {
  PhClassInfo info;

  PhConstructorInfoOld ctor;
  ctor.parameters = PhParameterInfoParser::parse(
      "int x, double y = 3.14, std::string name = \"test\"");
  info.constructors.push_back(ctor);

  std::unordered_map<std::string, PhVariant> named1 = {{"x", PhVariant(10)}};
  EXPECT_NE(info.findConstructor(named1), nullptr);

  std::unordered_map<std::string, PhVariant> named2 = {
      {"x", PhVariant(10)}, {"name", PhVariant(std::string("custom"))}};
  EXPECT_NE(info.findConstructor(named2), nullptr);

  std::unordered_map<std::string, PhVariant> named3 = {{"y", PhVariant(2.5)}};
  EXPECT_EQ(info.findConstructor(named3), nullptr); // Missing required 'x'
}

// ==================== Builder Tests ====================

TEST(PhPropertyBuilderTest, BuildProperties) {
  PhClassInfo info;
  PhPropertyBuilder<TestClass> builder;

  // Note: This test is conceptual as we'd need actual getter/setter methods
  // In practice, these would be member function pointers
  builder.build(&info);

  // Verify the builder executed without errors
  EXPECT_TRUE(
      info.properties.empty()); // No properties added in this simple test
}

TEST(PhMethodBuilderTest, BuildMethods) {
  PhClassInfo info;
  PhMethodBuilder<TestClass> builder;

  builder.method("compute", "int x, int y", &TestClass::compute)
      .method("concat", "std::string str", &TestClass::concat)
      .method("voidMethod", "", &TestClass::voidMethod);

  builder.build(&info);

  EXPECT_EQ(info.methods.size(), 3);
  EXPECT_NE(info.getMethod("compute"), nullptr);
  EXPECT_NE(info.getMethod("concat"), nullptr);
  EXPECT_NE(info.getMethod("voidMethod"), nullptr);

  // Check parameter info
  auto computeMethod = info.getMethod("compute");
  EXPECT_EQ(computeMethod->parameters.size(), 2);
  EXPECT_EQ(computeMethod->parameters[0].name, "x");
  EXPECT_EQ(computeMethod->parameters[1].name, "y");
}

TEST(PhVirtualMethodBuilderTest, BuildVirtualMethods) {
  PhClassInfo info;
  PhVirtualMethodBuilder<TestClass> builder;

  builder.method("pureVirtual1", "int x")
      .method("pureVirtual2", "double y, std::string z");

  builder.build(&info);

  EXPECT_EQ(info.pureVirtualMethods.size(), 2);
  EXPECT_TRUE(std::find(info.pureVirtualMethods.begin(),
                        info.pureVirtualMethods.end(),
                        "pureVirtual1") != info.pureVirtualMethods.end());
  EXPECT_TRUE(std::find(info.pureVirtualMethods.begin(),
                        info.pureVirtualMethods.end(),
                        "pureVirtual2") != info.pureVirtualMethods.end());
  EXPECT_TRUE(info.isAbstract());
}

TEST(PhConstructorBuilderTest, BuildConstructors) {
  PhClassInfo info;
  PhConstructorBuilder<TestClass> builder;

  builder.add<>("")
      .add<int>("int value")
      .add<int, std::string>("int value, std::string name");

  builder.build(&info);

  EXPECT_EQ(info.constructors.size(), 3);
  EXPECT_TRUE(info.isInstantiable());

  EXPECT_NE(info.findConstructor(0), nullptr);
  EXPECT_NE(info.findConstructor(1), nullptr);
  EXPECT_NE(info.findConstructor(2), nullptr);
  EXPECT_EQ(info.findConstructor(3), nullptr);
}

// ==================== Integration Tests ====================

TEST(PhClassInfoIntegrationTest, CompleteClassSetup) {
  PhClassInfo info;
  info.name = "TestClass";

  // Add constructors
  PhConstructorBuilder<TestClass> ctorBuilder;
  ctorBuilder.add<>("")
      .add<int>("int value")
      .add<int, std::string>("int value, std::string name = \"default\"");
  ctorBuilder.build(&info);

  // Add methods
  PhMethodBuilder<TestClass> methodBuilder;
  methodBuilder.method("compute", "int x, int y", &TestClass::compute)
      .method("concat", "std::string str", &TestClass::concat);
  methodBuilder.build(&info);

  // Verify complete class info
  EXPECT_EQ(info.name, "TestClass");
  EXPECT_TRUE(info.isInstantiable());
  EXPECT_FALSE(info.isAbstract());
  EXPECT_EQ(info.constructors.size(), 3);
  EXPECT_EQ(info.methods.size(), 2);

  // Test constructor finding
  EXPECT_NE(info.findConstructor(0), nullptr);
  EXPECT_NE(info.findConstructor(1), nullptr);
  EXPECT_NE(info.findConstructor(2), nullptr);

  // Test method finding
  EXPECT_NE(info.getMethod("compute"), nullptr);
  EXPECT_NE(info.getMethod("concat"), nullptr);
}

TEST(PhClassInfoIntegrationTest, InheritanceChain) {
  // Base class info
  PhClassInfo baseInfo;
  baseInfo.name = "TestClass";

  // Derived class info
  PhClassInfo derivedInfo;
  derivedInfo.name = "DerivedClass";
  derivedInfo.getBaseClassInfo = []() -> const PhClassInfo * {
    static PhClassInfo base;
    base.name = "TestClass";
    return &base;
  };

  // Test base class retrieval
  auto baseClass = derivedInfo.getBaseClassInfo();
  EXPECT_NE(baseClass, nullptr);
  EXPECT_EQ(baseClass->name, "TestClass");
}

// ==================== Edge Cases ====================

TEST(PhParameterInfoParserTest, EdgeCases) {
  // Empty parameter with spaces
  auto params = PhParameterInfoParser::parse("   ");
  EXPECT_TRUE(params.empty());

  // Template with nested angle brackets
  params = PhParameterInfoParser::parse(
      "std::map<std::string, std::vector<int>> data");
  ASSERT_EQ(params.size(), 1);
  EXPECT_EQ(params[0].name, "data");
  EXPECT_EQ(params[0].typeName, "std::map<std::string, std::vector<int>>");

  // Function pointer type
  params = PhParameterInfoParser::parse("void (*callback)(int, double)");
  ASSERT_EQ(params.size(), 1);
  EXPECT_EQ(params[0].name, "callback");

  // Array type
  params = PhParameterInfoParser::parse("int arr[10]");
  ASSERT_EQ(params.size(), 1);
  // Note: array handling might need special consideration
}

TEST(PhConstructorInfoTest, EdgeCases) {
  PhConstructorInfoOld ctor;

  // No parameters
  ctor.parameters = {};
  EXPECT_EQ(ctor.getMinArgs(), 0);
  EXPECT_EQ(ctor.getMaxArgs(), 0);
  EXPECT_TRUE(ctor.acceptsArgCount(0));

  // All parameters have defaults
  ctor.parameters = PhParameterInfoParser::parse("int x = 1, int y = 2");
  EXPECT_EQ(ctor.getMinArgs(), 0);
  EXPECT_EQ(ctor.getMaxArgs(), 2);
  EXPECT_TRUE(ctor.acceptsArgCount(0));
  EXPECT_TRUE(ctor.acceptsArgCount(1));
  EXPECT_TRUE(ctor.acceptsArgCount(2));
}

// ==================== Performance Tests ====================

TEST(PhClassInfoPerformanceTest, LargeNumberOfProperties) {
  PhClassInfo info;

  // Add many properties
  for (int i = 0; i < 1000; ++i) {
    PhPropertyInfoOld prop;
    prop.name = "prop" + std::to_string(i);
    info.properties[prop.name] = prop;
  }

  // Test lookup performance
  auto start = std::chrono::high_resolution_clock::now();
  for (int i = 0; i < 1000; ++i) {
    auto prop = info.getProperty("prop" + std::to_string(i));
    EXPECT_NE(prop, nullptr);
  }
  auto end = std::chrono::high_resolution_clock::now();

  // Just verify it completes in reasonable time
  auto duration =
      std::chrono::duration_cast<std::chrono::milliseconds>(end - start);
  EXPECT_LT(duration.count(), 100); // Should complete within 100ms
}

TEST(PhClassInfoPerformanceTest, ManyConstructors) {
  PhClassInfo info;

  // Add constructors with varying parameter counts
  for (int i = 0; i < 100; ++i) {
    PhConstructorInfoOld ctor;
    for (int j = 0; j <= i % 10; ++j) {
      PhParameterInfo param;
      param.name = "param" + std::to_string(j);
      param.typeName = "int";
      if (j > 0) {
        param.defaultValue = PhVariant(j);
      }
      ctor.parameters.push_back(param);
    }
    info.constructors.push_back(ctor);
  }

  for (int i = 1; i <= 10; ++i) {
    auto ctor = info.findConstructor(i);
    EXPECT_NE(ctor, nullptr)
        << "Failed to find a constructor for " << i << " arguments.";
  }

  EXPECT_EQ(info.findConstructor(0), nullptr);
}
