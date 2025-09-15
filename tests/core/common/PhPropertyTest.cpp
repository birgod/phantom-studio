#include <PhProperty.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <sstream>

// Mock PhObject for testing
class PhObject {
public:
  int id;
  explicit PhObject(int id = 0) : id(id) {}
  virtual ~PhObject() = default;
};

// Basic type constructors and getValue/setValue
TEST(PhPropertyTest, BoolType) {
  PhProperty prop(true);
  EXPECT_TRUE(prop.isBool());
  EXPECT_TRUE(prop.getValue<bool>());
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::BOOL);

  prop.setValue(false);
  EXPECT_FALSE(prop.getValue<bool>());
}

TEST(PhPropertyTest, IntType) {
  PhProperty prop(42);
  EXPECT_TRUE(prop.isInt());
  EXPECT_EQ(prop.getValue<int>(), 42);
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::INT);

  prop.setValue(100);
  EXPECT_EQ(prop.getValue<int>(), 100);
}

TEST(PhPropertyTest, Int64Type) {
  PhProperty prop(int64_t(9223372036854775807LL));
  EXPECT_TRUE(prop.isInt64());
  EXPECT_EQ(prop.getValue<int64_t>(), 9223372036854775807LL);
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::INT64);
}

TEST(PhPropertyTest, FloatType) {
  PhProperty prop(3.14f);
  EXPECT_TRUE(prop.isFloat());
  EXPECT_FLOAT_EQ(prop.getValue<float>(), 3.14f);
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::FLOAT);
}

TEST(PhPropertyTest, DoubleType) {
  PhProperty prop(3.14159265359);
  EXPECT_TRUE(prop.isDouble());
  EXPECT_DOUBLE_EQ(prop.getValue<double>(), 3.14159265359);
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::DOUBLE);
}

TEST(PhPropertyTest, StringType) {
  PhProperty prop(std::string("Hello, World!"));
  EXPECT_TRUE(prop.isString());
  EXPECT_EQ(prop.getValue<std::string>(), "Hello, World!");
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::STRING);

  PhProperty prop2("Test String");
  EXPECT_TRUE(prop2.isString());
  EXPECT_EQ(prop2.getValue<std::string>(), "Test String");
}

TEST(PhPropertyTest, SharedPtrType) {
  auto obj = std::make_shared<PhObject>(123);
  PhProperty prop(obj);
  EXPECT_TRUE(prop.isObjectRef());
  EXPECT_EQ(prop.getObjectRef()->id, 123);
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::OBJECT_SHARED);
}

TEST(PhPropertyTest, WeakPtrType) {
  auto obj = std::make_shared<PhObject>(456);
  std::weak_ptr<PhObject> weakObj = obj;
  PhProperty prop(weakObj);
  EXPECT_TRUE(prop.isObjectRef());
  EXPECT_EQ(prop.getWeakRef().lock()->id, 456);
  EXPECT_EQ(prop.getValueType(), PhProperty::ValueType::OBJECT_WEAK);
}

// Assignment operators
TEST(PhPropertyTest, AssignmentOperators) {
  PhProperty prop;

  prop = true;
  EXPECT_TRUE(prop.isBool());
  EXPECT_TRUE(prop.getValue<bool>());

  prop = 42;
  EXPECT_TRUE(prop.isInt());
  EXPECT_EQ(prop.getValue<int>(), 42);

  prop = int64_t(1000000000000LL);
  EXPECT_TRUE(prop.isInt64());
  EXPECT_EQ(prop.getValue<int64_t>(), 1000000000000LL);

  prop = 2.5f;
  EXPECT_TRUE(prop.isFloat());
  EXPECT_FLOAT_EQ(prop.getValue<float>(), 2.5f);

  prop = 3.14159;
  EXPECT_TRUE(prop.isDouble());
  EXPECT_DOUBLE_EQ(prop.getValue<double>(), 3.14159);

  prop = std::string("Test");
  EXPECT_TRUE(prop.isString());
  EXPECT_EQ(prop.getValue<std::string>(), "Test");

  prop = "Direct C String";
  EXPECT_TRUE(prop.isString());
  EXPECT_EQ(prop.getValue<std::string>(), "Direct C String");

  auto obj = std::make_shared<PhObject>(789);
  prop = obj;
  EXPECT_TRUE(prop.isObjectRef());
  EXPECT_EQ(prop.getObjectRef()->id, 789);
}

// Named conversions
TEST(PhPropertyTest, NamedConversions) {
  PhProperty boolProp(true);
  bool boolValue = boolProp.toBool();
  EXPECT_TRUE(boolValue);

  PhProperty intProp(42);
  int intValue = intProp.toInt();
  EXPECT_EQ(intValue, 42);

  PhProperty int64Prop(int64_t(1000000));
  int64_t int64Value = int64Prop.toInt64();
  EXPECT_EQ(int64Value, 1000000);

  PhProperty floatProp(3.14f);
  float floatValue = floatProp.toFloat();
  EXPECT_FLOAT_EQ(floatValue, 3.14f);

  PhProperty doubleProp(2.71828);
  double doubleValue = doubleProp.toDouble();
  EXPECT_DOUBLE_EQ(doubleValue, 2.71828);

  PhProperty stringProp("Test");
  std::string stringValue = stringProp.toString();
  EXPECT_EQ(stringValue, "Test");

  auto obj = std::make_shared<PhObject>(999);
  PhProperty objProp(obj);
  std::shared_ptr<PhObject> objValue = objProp.toSharedPtr();
  ASSERT_NE(objValue, nullptr);
  EXPECT_EQ(objValue->id, 999);
}

// Arithmetic operators
TEST(PhPropertyTest, AdditionOperator) {
  PhProperty a(10);
  PhProperty b(20);
  PhProperty result = a + b;
  EXPECT_EQ(result.getValue<int>(), 30);

  PhProperty floatProp(2.5f);
  PhProperty intProp(3);
  PhProperty mixedResult = floatProp + intProp;
  EXPECT_FLOAT_EQ(mixedResult.getValue<float>(), 5.5f);

  PhProperty str1("Hello ");
  PhProperty str2("World");
  PhProperty strResult = str1 + str2;
  EXPECT_EQ(strResult.getValue<std::string>(), "Hello World");
}

TEST(PhPropertyTest, SubtractionOperator) {
  PhProperty a(30);
  PhProperty b(10);
  PhProperty result = a - b;
  EXPECT_EQ(result.getValue<int>(), 20);

  PhProperty doubleProp(5.5);
  PhProperty intProp(2);
  PhProperty mixedResult = doubleProp - intProp;
  EXPECT_DOUBLE_EQ(mixedResult.getValue<double>(), 3.5);
}

TEST(PhPropertyTest, MultiplicationOperator) {
  PhProperty a(5);
  PhProperty b(4);
  PhProperty result = a * b;
  EXPECT_EQ(result.getValue<int>(), 20);

  PhProperty floatProp(2.5f);
  PhProperty intProp(3);
  PhProperty mixedResult = floatProp * intProp;
  EXPECT_FLOAT_EQ(mixedResult.getValue<float>(), 7.5f);
}

TEST(PhPropertyTest, DivisionOperator) {
  PhProperty a(20);
  PhProperty b(4);
  PhProperty result = a / b;
  EXPECT_EQ(result.getValue<int>(), 5);

  PhProperty doubleProp(7.5);
  PhProperty intProp(3);
  PhProperty mixedResult = doubleProp / intProp;
  EXPECT_DOUBLE_EQ(mixedResult.getValue<double>(), 2.5);
}

// Compound assignment operators
TEST(PhPropertyTest, CompoundAssignmentOperators) {
  PhProperty prop(10);

  prop += 5;
  EXPECT_EQ(prop.getValue<int>(), 15);

  prop -= 3;
  EXPECT_EQ(prop.getValue<int>(), 12);

  prop *= 2;
  EXPECT_EQ(prop.getValue<int>(), 24);

  prop /= 4;
  EXPECT_EQ(prop.getValue<int>(), 6);
}

TEST(PhPropertyTest, CompoundAssignmentWithProperties) {
  PhProperty a(10);
  PhProperty b(5);

  a += b;
  EXPECT_EQ(a.getValue<int>(), 15);

  a -= b;
  EXPECT_EQ(a.getValue<int>(), 10);

  a *= b;
  EXPECT_EQ(a.getValue<int>(), 50);

  a /= b;
  EXPECT_EQ(a.getValue<int>(), 10);
}

// Increment/Decrement operators
TEST(PhPropertyTest, IncrementDecrementOperators) {
  PhProperty prop(10);

  ++prop;
  EXPECT_EQ(prop.getValue<int>(), 11);

  PhProperty result = prop++;
  EXPECT_EQ(result.getValue<int>(), 11);
  EXPECT_EQ(prop.getValue<int>(), 12);

  --prop;
  EXPECT_EQ(prop.getValue<int>(), 11);

  result = prop--;
  EXPECT_EQ(result.getValue<int>(), 11);
  EXPECT_EQ(prop.getValue<int>(), 10);
}

// Comparison operators
TEST(PhPropertyTest, EqualityOperators) {
  PhProperty a(42);
  PhProperty b(42);
  PhProperty c(100);

  EXPECT_TRUE(a == b);
  EXPECT_FALSE(a == c);
  EXPECT_FALSE(a != b);
  EXPECT_TRUE(a != c);

  PhProperty intProp(10);
  PhProperty doubleProp(10.0);
  EXPECT_TRUE(intProp == doubleProp);

  EXPECT_TRUE(a == 42);
  EXPECT_FALSE(a == 100);
}

TEST(PhPropertyTest, RelationalOperators) {
  PhProperty a(10);
  PhProperty b(20);
  PhProperty c(10);

  EXPECT_TRUE(a < b);
  EXPECT_FALSE(b < a);
  EXPECT_FALSE(a < c);

  EXPECT_TRUE(a <= b);
  EXPECT_TRUE(a <= c);
  EXPECT_FALSE(b <= a);

  EXPECT_TRUE(b > a);
  EXPECT_FALSE(a > b);
  EXPECT_FALSE(a > c);

  EXPECT_TRUE(b >= a);
  EXPECT_TRUE(a >= c);
  EXPECT_FALSE(a >= b);
}

// Dirty flag management
TEST(PhPropertyTest, DirtyFlagManagement) {
  PhProperty prop(42);

  EXPECT_FALSE(prop.isDirty());

  prop.markDirty();
  EXPECT_TRUE(prop.isDirty());

  prop.clearDirty();
  EXPECT_FALSE(prop.isDirty());
}

// Type checking methods
TEST(PhPropertyTest, TypeCheckingMethods) {
  PhProperty intProp(42);
  EXPECT_TRUE(intProp.isNumeric());
  EXPECT_TRUE(intProp.isInt());
  EXPECT_FALSE(intProp.isFloat());
  EXPECT_FALSE(intProp.isString());

  PhProperty floatProp(3.14f);
  EXPECT_TRUE(floatProp.isNumeric());
  EXPECT_TRUE(floatProp.isFloat());
  EXPECT_FALSE(floatProp.isInt());

  PhProperty doubleProp(2.718);
  EXPECT_TRUE(doubleProp.isNumeric());
  EXPECT_TRUE(doubleProp.isDouble());

  PhProperty stringProp("test");
  EXPECT_FALSE(stringProp.isNumeric());
  EXPECT_TRUE(stringProp.isString());

  PhProperty boolProp(true);
  EXPECT_FALSE(boolProp.isNumeric());
  EXPECT_TRUE(boolProp.isBool());
}

// Stream operator
TEST(PhPropertyTest, StreamOperator) {
  PhProperty prop(42);
  std::ostringstream oss;
  oss << prop;
  EXPECT_EQ(oss.str(), "42");

  PhProperty stringProp("Test String");
  std::ostringstream oss2;
  oss2 << stringProp;
  EXPECT_EQ(oss2.str(), "Test String");
}

// Copy/Move semantics
TEST(PhPropertyTest, CopyConstructor) {
  PhProperty original(42);
  PhProperty copy(original);

  EXPECT_EQ(copy.getValue<int>(), 42);
  EXPECT_TRUE(copy.isInt());

  copy.setValue(100);
  EXPECT_EQ(original.getValue<int>(), 42);
  EXPECT_EQ(copy.getValue<int>(), 100);
}

TEST(PhPropertyTest, MoveConstructor) {
  PhProperty original(std::string("Large String Data"));
  PhProperty moved(std::move(original));

  EXPECT_EQ(moved.getValue<std::string>(), "Large String Data");
  EXPECT_TRUE(moved.isString());
}

TEST(PhPropertyTest, CopyAssignment) {
  PhProperty original(42);
  PhProperty copy;
  copy = original;

  EXPECT_EQ(copy.getValue<int>(), 42);
  EXPECT_TRUE(copy.isInt());
}

TEST(PhPropertyTest, MoveAssignment) {
  PhProperty original(std::string("Large String Data"));
  PhProperty moved;
  moved = std::move(original);

  EXPECT_EQ(moved.getValue<std::string>(), "Large String Data");
  EXPECT_TRUE(moved.isString());
}

// WeakPtr expiry
TEST(PhPropertyTest, WeakPtrExpired) {
  PhProperty prop;
  {
    auto obj = std::make_shared<PhObject>(123);
    std::weak_ptr<PhObject> weakObj = obj;
    prop = weakObj;
    EXPECT_FALSE(prop.getWeakRef().expired());
  }
  EXPECT_TRUE(prop.getWeakRef().expired());
}

// Complex operations
TEST(PhPropertyTest, ChainedOperations) {
  PhProperty a(10);
  PhProperty b(20);
  PhProperty c(30);

  PhProperty result = (a + b) * c / PhProperty(2);
  EXPECT_EQ(result.getValue<int>(), 450);
}

TEST(PhPropertyTest, MixedTypeOperations) {
  PhProperty intProp(10);
  PhProperty floatProp(2.5f);
  PhProperty doubleProp(1.5);

  PhProperty result = intProp * floatProp + doubleProp;
  EXPECT_NEAR(result.getValue<float>(), 26.5f, 0.001f);
}

TEST(PhPropertyTest, StringConcatenationChain) {
  PhProperty str1("Hello");
  PhProperty str2(" ");
  PhProperty str3("World");
  PhProperty str4("!");

  PhProperty result = str1 + str2 + str3 + str4;
  EXPECT_EQ(result.getValue<std::string>(), "Hello World!");
}

// Performance test
TEST(PhPropertyTest, LargeNumberOfOperations) {
  PhProperty sum(0);
  for (int i = 1; i <= 100; ++i) {
    sum += i;
  }
  EXPECT_EQ(sum.getValue<int>(), 5050);
}
