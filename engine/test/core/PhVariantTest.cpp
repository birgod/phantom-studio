#include <PhClass.hpp>
#include <PhObject.hpp>
#include <PhVariant.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <sstream>

// Basic type constructors and getValue/setValue
TEST(PhVariantTest, BoolType) {
  PhVariant prop(true);
  EXPECT_TRUE(prop.isBool());
  EXPECT_TRUE(prop.getValue<bool>());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::BOOL);

  prop.setValue(false);
  EXPECT_FALSE(prop.getValue<bool>());
}

TEST(PhVariantTest, IntType) {
  PhVariant prop(42);
  EXPECT_TRUE(prop.isInt());
  EXPECT_EQ(prop.getValue<int>(), 42);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INT);

  prop.setValue(100);
  EXPECT_EQ(prop.getValue<int>(), 100);
}

TEST(PhVariantTest, Int64Type) {
  PhVariant prop(int64_t(9223372036854775807LL));
  EXPECT_TRUE(prop.isInt64());
  EXPECT_EQ(prop.getValue<int64_t>(), 9223372036854775807LL);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INT64);
}

TEST(PhVariantTest, FloatType) {
  PhVariant prop(3.14f);
  EXPECT_TRUE(prop.isFloat());
  EXPECT_FLOAT_EQ(prop.getValue<float>(), 3.14f);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::FLOAT);
}

TEST(PhVariantTest, DoubleType) {
  PhVariant prop(3.14159265359);
  EXPECT_TRUE(prop.isDouble());
  EXPECT_DOUBLE_EQ(prop.getValue<double>(), 3.14159265359);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::DOUBLE);
}

TEST(PhVariantTest, StringType) {
  PhVariant prop(std::string("Hello, World!"));
  EXPECT_TRUE(prop.isString());
  EXPECT_EQ(prop.getValue<std::string>(), "Hello, World!");
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::STRING);

  PhVariant prop2("Test String");
  EXPECT_TRUE(prop2.isString());
  EXPECT_EQ(prop2.getValue<std::string>(), "Test String");
}

TEST(PhVariantTest, SharedPtrType) {
  auto obj = std::make_shared<PhObject>(123);
  PhVariant prop(obj);
  EXPECT_TRUE(prop.isObjectRef());

  // Get as base class
  auto base = prop.getObjectRef();
  EXPECT_NE(base, nullptr);

  // Get as derived class
  auto derived = prop.getAs<PhObject>();
  EXPECT_NE(derived, nullptr);
  EXPECT_EQ(derived->getId(), 123);

  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::OBJECT_SHARED);
}

TEST(PhVariantTest, WeakPtrType) {
  auto obj = std::make_shared<PhObject>(456);
  std::weak_ptr<PhObject> weakObj = obj;
  PhVariant prop(weakObj);
  EXPECT_TRUE(prop.isObjectRef());

  auto locked = prop.getWeakRef().lock();
  EXPECT_NE(locked, nullptr);

  // Get as derived type
  auto derived = prop.getAs<PhObject>();
  EXPECT_NE(derived, nullptr);
  EXPECT_EQ(derived->getId(), 456);

  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::OBJECT_WEAK);
}

// PhClass derived type tests
TEST(PhVariantTest, PhClassDerivedTypes) {
  // Store PhObject in PhVariant
  auto obj = std::make_shared<PhObject>(789);
  PhVariant prop(obj);

  // 1. "is-a" relationship check (existing holdsType behavior)
  EXPECT_TRUE(prop.holdsType<PhObject>());
  EXPECT_TRUE(prop.holdsType<PhClass>());

  // 2. Exact type match check (using typeid directly in the test)
  auto base = prop.getObjectRef();
  ASSERT_NE(base, nullptr);

  // Get a reference to the object to avoid compiler warnings
  const auto &object_ref = *base;
  EXPECT_TRUE(typeid(object_ref) == typeid(PhObject));
  EXPECT_FALSE(typeid(object_ref) == typeid(PhClass));

  // 3. Retrieval test remains the same
  auto retrieved = prop.getAs<PhObject>();
  EXPECT_NE(retrieved, nullptr);
  EXPECT_EQ(retrieved->getId(), 789);
}

// === UPDATED STATE TESTS ===

// Test for the 'invalid' state (default constructed)
TEST(PhVariantTest, InvalidStateTest) {
  PhVariant prop; // Default constructed
  EXPECT_FALSE(prop.isValid());
  EXPECT_FALSE(prop.isNull());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INVALID);
  EXPECT_EQ(prop.toString(), "[invalid]");

  // An invalid variant is not equal to nullptr
  EXPECT_FALSE(prop == nullptr);
  EXPECT_TRUE(prop != nullptr);

  // Getting a value from an invalid variant should throw
  EXPECT_THROW(prop.getValue<int>(), std::bad_variant_access);
}

// Test for the 'null' state (constructed or assigned from nullptr)
TEST(PhVariantTest, NullStateTest) {
  // Construction with nullptr
  PhVariant prop(nullptr);
  EXPECT_TRUE(prop.isValid()); // A null variant is considered valid
  EXPECT_TRUE(prop.isNull());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::NULLPTR);
  EXPECT_EQ(prop.toString(), "[null]");

  // Equality with nullptr
  EXPECT_TRUE(prop == nullptr);
  EXPECT_FALSE(prop != nullptr);

  // Assignment from a valid type to nullptr
  prop = 42;
  EXPECT_FALSE(prop.isNull());
  prop = nullptr;
  EXPECT_TRUE(prop.isValid());
  EXPECT_TRUE(prop.isNull());

  // Getting a value from a null variant should throw
  EXPECT_THROW(prop.getValue<int>(), std::bad_variant_access);
}

// === END UPDATED STATE TESTS ===

// Assignment operators
TEST(PhVariantTest, AssignmentOperators) {
  PhVariant prop;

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
  auto retrieved = prop.getAs<PhObject>();
  EXPECT_NE(retrieved, nullptr);
  EXPECT_EQ(retrieved->getId(), 789);
}

// Named conversions
TEST(PhVariantTest, NamedConversions) {
  PhVariant boolProp(true);
  bool boolValue = boolProp.toBool();
  EXPECT_TRUE(boolValue);

  PhVariant intProp(42);
  int intValue = intProp.toInt();
  EXPECT_EQ(intValue, 42);

  PhVariant int64Prop(int64_t(1000000));
  int64_t int64Value = int64Prop.toInt64();
  EXPECT_EQ(int64Value, 1000000);

  PhVariant floatProp(3.14f);
  float floatValue = floatProp.toFloat();
  EXPECT_FLOAT_EQ(floatValue, 3.14f);

  PhVariant doubleProp(2.71828);
  double doubleValue = doubleProp.toDouble();
  EXPECT_DOUBLE_EQ(doubleValue, 2.71828);

  PhVariant stringProp("Test");
  std::string stringValue = stringProp.toString();
  EXPECT_EQ(stringValue, "Test");

  auto obj = std::make_shared<PhObject>(999);
  PhVariant objProp(obj);
  std::shared_ptr<PhClass> objValue = objProp.toSharedPtr();
  ASSERT_NE(objValue, nullptr);
  auto derived = std::dynamic_pointer_cast<PhObject>(objValue);
  EXPECT_NE(derived, nullptr);
  EXPECT_EQ(derived->getId(), 999);
}

// Arithmetic operators (MODIFIED for double results)
TEST(PhVariantTest, AdditionOperator) {
  PhVariant a(10);
  PhVariant b(20);
  PhVariant result = a + b;
  EXPECT_TRUE(result.isDouble()); // Numeric ops result in double
  EXPECT_EQ(result.getValue<double>(), 30.0);

  PhVariant floatProp(2.5f);
  PhVariant intProp(3);
  PhVariant mixedResult = floatProp + intProp;
  EXPECT_TRUE(mixedResult.isDouble());
  EXPECT_DOUBLE_EQ(mixedResult.getValue<double>(), 5.5);

  PhVariant str1("Hello ");
  PhVariant str2("World");
  PhVariant strResult = str1 + str2;
  EXPECT_EQ(strResult.getValue<std::string>(), "Hello World");
}

TEST(PhVariantTest, SubtractionOperator) {
  PhVariant a(30);
  PhVariant b(10);
  PhVariant result = a - b;
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 20.0);

  PhVariant doubleProp(5.5);
  PhVariant intProp(2);
  PhVariant mixedResult = doubleProp - intProp;
  EXPECT_TRUE(mixedResult.isDouble());
  EXPECT_DOUBLE_EQ(mixedResult.getValue<double>(), 3.5);
}

TEST(PhVariantTest, MultiplicationOperator) {
  PhVariant a(5);
  PhVariant b(4);
  PhVariant result = a * b;
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 20.0);

  PhVariant floatProp(2.5f);
  PhVariant intProp(3);
  PhVariant mixedResult = floatProp * intProp;
  EXPECT_TRUE(mixedResult.isDouble());
  EXPECT_DOUBLE_EQ(mixedResult.getValue<double>(), 7.5);
}

TEST(PhVariantTest, DivisionOperator) {
  PhVariant a(20);
  PhVariant b(4);
  PhVariant result = a / b;
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 5.0);

  PhVariant doubleProp(7.5);
  PhVariant intProp(3);
  PhVariant mixedResult = doubleProp / intProp;
  EXPECT_TRUE(mixedResult.isDouble());
  EXPECT_DOUBLE_EQ(mixedResult.getValue<double>(), 2.5);
}

// === UPDATED INVALID OPERATIONS TEST ===
TEST(PhVariantTest, InvalidOperations) {
  PhVariant valid(10);
  PhVariant invalid;
  PhVariant null(nullptr);

  // Operations with invalid
  EXPECT_THROW(valid + invalid, std::runtime_error);
  EXPECT_THROW(invalid + valid, std::runtime_error);
  EXPECT_THROW(valid - invalid, std::runtime_error);
  EXPECT_THROW(valid * invalid, std::runtime_error);
  EXPECT_THROW(valid / invalid, std::runtime_error);
  EXPECT_THROW(valid += invalid, std::runtime_error);
  EXPECT_THROW(invalid += valid, std::runtime_error);

  // Operations with null
  EXPECT_THROW(valid + null, std::runtime_error);
  EXPECT_THROW(null + valid, std::runtime_error);
  EXPECT_THROW(valid - null, std::runtime_error);
  EXPECT_THROW(valid * null, std::runtime_error);
  EXPECT_THROW(valid / null, std::runtime_error);
  EXPECT_THROW(valid += null, std::runtime_error);
  EXPECT_THROW(null += valid, std::runtime_error);
}

// Compound assignment operators (MODIFIED for double results)
TEST(PhVariantTest, CompoundAssignmentOperators) {
  PhVariant prop(10); // Starts as int

  prop += 5; // Becomes double
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 15.0);

  prop -= 3;
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 12.0);

  prop *= 2;
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 24.0);

  prop /= 4;
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 6.0);
}

TEST(PhVariantTest, CompoundAssignmentWithProperties) {
  PhVariant a(10);
  PhVariant b(5);

  a += b;
  EXPECT_TRUE(a.isDouble());
  EXPECT_EQ(a.getValue<double>(), 15.0);

  a -= b;
  EXPECT_TRUE(a.isDouble());
  EXPECT_EQ(a.getValue<double>(), 10.0);

  a *= b;
  EXPECT_TRUE(a.isDouble());
  EXPECT_EQ(a.getValue<double>(), 50.0);

  a /= b;
  EXPECT_TRUE(a.isDouble());
  EXPECT_EQ(a.getValue<double>(), 10.0);
}

// Increment/Decrement operators (MODIFIED for double results)
TEST(PhVariantTest, IncrementDecrementOperators) {
  PhVariant prop(10);

  ++prop; // Becomes double
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 11.0);

  PhVariant result = prop++;
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 11.0);
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 12.0);

  --prop;
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 11.0);

  result = prop--;
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 11.0);
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 10.0);
}

// Comparison operators
TEST(PhVariantTest, EqualityOperators) {
  PhVariant a(42);
  PhVariant b(42);
  PhVariant c(100);

  EXPECT_TRUE(a == b);
  EXPECT_FALSE(a == c);
  EXPECT_FALSE(a != b);
  EXPECT_TRUE(a != c);

  PhVariant intProp(10);
  PhVariant doubleProp(10.0);
  EXPECT_TRUE(intProp == doubleProp);

  EXPECT_TRUE(a == 42);
  EXPECT_FALSE(a == 100);
  EXPECT_TRUE(intProp == 10.0f); // Check mixed-type comparison
}

TEST(PhVariantTest, RelationalOperators) {
  PhVariant a(10);
  PhVariant b(20);
  PhVariant c(10);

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

// === UPDATED STATEFUL COMPARISON TEST ===
TEST(PhVariantTest, StatefulComparison) {
  PhVariant invalid1;
  PhVariant invalid2;
  PhVariant null1(nullptr);
  PhVariant null2(nullptr);
  PhVariant valid(42);

  // Comparisons with 'invalid'
  EXPECT_TRUE(invalid1 == invalid2);
  EXPECT_FALSE(invalid1 != invalid2);
  EXPECT_FALSE(invalid1 == valid);
  EXPECT_TRUE(invalid1 != valid);
  EXPECT_FALSE(invalid1 == null1);
  EXPECT_TRUE(invalid1 != null1);

  // Comparisons with 'null'
  EXPECT_TRUE(null1 == null2);
  EXPECT_TRUE(null1 == nullptr);
  EXPECT_FALSE(null1 != null2);
  EXPECT_FALSE(null1 == valid);
  EXPECT_TRUE(null1 != valid);

  // Relational comparisons with invalid/null are unordered (false)
  EXPECT_FALSE(invalid1 < valid);
  EXPECT_FALSE(invalid1 > valid);
  EXPECT_FALSE(null1 < valid);
  EXPECT_FALSE(null1 > valid);
  EXPECT_FALSE(valid < invalid1);
  EXPECT_FALSE(valid < null1);
}

// Dirty flag management
TEST(PhVariantTest, DirtyFlagManagement) {
  PhVariant prop(42);

  EXPECT_FALSE(prop.isDirty());

  prop.markDirty();
  EXPECT_TRUE(prop.isDirty());

  prop.clearDirty();
  EXPECT_FALSE(prop.isDirty());
}

// Type checking methods
TEST(PhVariantTest, TypeCheckingMethods) {
  PhVariant intProp(42);
  EXPECT_TRUE(intProp.isNumeric());
  EXPECT_TRUE(intProp.isInt());
  EXPECT_FALSE(intProp.isFloat());
  EXPECT_FALSE(intProp.isString());

  PhVariant floatProp(3.14f);
  EXPECT_TRUE(floatProp.isNumeric());
  EXPECT_TRUE(floatProp.isFloat());
  EXPECT_FALSE(floatProp.isInt());

  PhVariant doubleProp(2.718);
  EXPECT_TRUE(doubleProp.isNumeric());
  EXPECT_TRUE(doubleProp.isDouble());

  PhVariant stringProp("test");
  EXPECT_FALSE(stringProp.isNumeric());
  EXPECT_TRUE(stringProp.isString());

  PhVariant boolProp(true);
  EXPECT_FALSE(boolProp.isNumeric());
  EXPECT_TRUE(boolProp.isBool());
}

// Stream operator
TEST(PhVariantTest, StreamOperator) {
  PhVariant prop(42);
  std::ostringstream oss;
  oss << prop;
  EXPECT_EQ(oss.str(), "42");

  PhVariant stringProp("Test String");
  std::ostringstream oss2;
  oss2 << stringProp;
  EXPECT_EQ(oss2.str(), "Test String");

  // Test PhClass-derived object stream output
  auto obj = std::make_shared<PhObject>(123);
  PhVariant objProp(obj);
  std::ostringstream oss3;
  oss3 << objProp;
  EXPECT_EQ(oss3.str(), "[PhObject]");
}

// Copy/Move semantics
TEST(PhVariantTest, CopyConstructor) {
  PhVariant original(42);
  PhVariant copy(original);

  EXPECT_EQ(copy.getValue<int>(), 42);
  EXPECT_TRUE(copy.isInt());

  copy.setValue(100);
  EXPECT_EQ(original.getValue<int>(), 42);
  EXPECT_EQ(copy.getValue<int>(), 100);
}

TEST(PhVariantTest, MoveConstructor) {
  PhVariant original(std::string("Large String Data"));
  PhVariant moved(std::move(original));

  EXPECT_EQ(moved.getValue<std::string>(), "Large String Data");
  EXPECT_TRUE(moved.isString());
}

TEST(PhVariantTest, CopyAssignment) {
  PhVariant original(42);
  PhVariant copy;
  copy = original;

  EXPECT_EQ(copy.getValue<int>(), 42);
  EXPECT_TRUE(copy.isInt());
}

TEST(PhVariantTest, MoveAssignment) {
  PhVariant original(std::string("Large String Data"));
  PhVariant moved;
  moved = std::move(original);

  EXPECT_EQ(moved.getValue<std::string>(), "Large String Data");
  EXPECT_TRUE(moved.isString());
}

// WeakPtr expiry
TEST(PhVariantTest, WeakPtrExpired) {
  PhVariant prop;
  {
    auto obj = std::make_shared<PhObject>(123);
    std::weak_ptr<PhObject> weakObj = obj;
    prop = weakObj;
    EXPECT_FALSE(prop.getWeakRef().expired());
  }
  EXPECT_TRUE(prop.getWeakRef().expired());

  // Test toString for expired weak_ptr
  EXPECT_EQ(prop.toString(), "[expired]");
}

// Complex operations (MODIFIED for double results)
TEST(PhVariantTest, ChainedOperations) {
  PhVariant a(10);
  PhVariant b(20);
  PhVariant c(30);

  PhVariant result = (a + b) * c / PhVariant(2);
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 450.0);
}

TEST(PhVariantTest, MixedTypeOperations) {
  PhVariant intProp(10);
  PhVariant floatProp(2.5f);
  PhVariant doubleProp(1.5);

  PhVariant result = intProp * floatProp + doubleProp;
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 26.5);
}

TEST(PhVariantTest, StringConcatenationChain) {
  PhVariant str1("Hello");
  PhVariant str2(" ");
  PhVariant str3("World");
  PhVariant str4("!");

  PhVariant result = str1 + str2 + str3 + str4;
  EXPECT_EQ(result.getValue<std::string>(), "Hello World!");
}

// Performance test
TEST(PhVariantTest, LargeNumberOfOperations) {
  PhVariant sum(0);
  for (int i = 1; i <= 100; ++i) {
    sum += i;
  }
  EXPECT_TRUE(sum.isDouble());
  EXPECT_EQ(sum.getValue<double>(), 5050.0);
}
