#include <PhVariant.hpp>
#include <gtest/gtest.h>
#include <list>
#include <memory>
#include <sstream>
#include <string>
#include <typeindex>

struct TestObject {
  int32_t id;
};

struct AnotherObject {
  std::string name;
};

// Basic type constructors and getValue/setValue
TEST(PhVariantTest, BoolType) {
  PhVariant prop(true);
  EXPECT_TRUE(prop.isBool());
  EXPECT_TRUE(prop.getValue<bool>());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::BOOL);

  prop.setValue(false);
  EXPECT_FALSE(prop.getValue<bool>());
}

TEST(PhVariantTest, Int8Type) {
  PhVariant prop(int8_t(127));
  EXPECT_TRUE(prop.isInt8());
  EXPECT_EQ(prop.getValue<int8_t>(), 127);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INT8);

  prop.setValue(int8_t(-128));
  EXPECT_EQ(prop.getValue<int8_t>(), -128);
}

TEST(PhVariantTest, Int16Type) {
  PhVariant prop(int16_t(32767));
  EXPECT_TRUE(prop.isInt16());
  EXPECT_EQ(prop.getValue<int16_t>(), 32767);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INT16);
}

TEST(PhVariantTest, Int32Type) {
  PhVariant prop(int32_t(42));
  EXPECT_TRUE(prop.isInt32());
  EXPECT_EQ(prop.getValue<int32_t>(), 42);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INT32);

  prop.setValue(int32_t(100));
  EXPECT_EQ(prop.getValue<int32_t>(), 100);
}

TEST(PhVariantTest, Int64Type) {
  PhVariant prop(int64_t(9223372036854775807LL));
  EXPECT_TRUE(prop.isInt64());
  EXPECT_EQ(prop.getValue<int64_t>(), 9223372036854775807LL);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INT64);
}

TEST(PhVariantTest, UInt8Type) {
  PhVariant prop(uint8_t(255));
  EXPECT_TRUE(prop.isUInt8());
  EXPECT_EQ(prop.getValue<uint8_t>(), 255);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::UINT8);
}

TEST(PhVariantTest, UInt16Type) {
  PhVariant prop(uint16_t(65535));
  EXPECT_TRUE(prop.isUInt16());
  EXPECT_EQ(prop.getValue<uint16_t>(), 65535);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::UINT16);
}

TEST(PhVariantTest, UInt32Type) {
  PhVariant prop(uint32_t(4294967295));
  EXPECT_TRUE(prop.isUInt32());
  EXPECT_EQ(prop.getValue<uint32_t>(), 4294967295);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::UINT32);
}

TEST(PhVariantTest, UInt64Type) {
  PhVariant prop(uint64_t(18446744073709551615ULL));
  EXPECT_TRUE(prop.isUInt64());
  EXPECT_EQ(prop.getValue<uint64_t>(), 18446744073709551615ULL);
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::UINT64);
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
  auto obj = std::make_shared<TestObject>(TestObject{123});
  PhVariant prop(obj);
  EXPECT_TRUE(prop.isObjectRef());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::OBJECT_SHARED);

  auto base = prop.getObjectRef();
  EXPECT_NE(base, nullptr);

  auto derived = prop.getAs<TestObject>();
  EXPECT_NE(derived, nullptr);
  EXPECT_EQ(derived->id, 123);
}

TEST(PhVariantTest, WeakPtrType) {
  auto obj = std::make_shared<TestObject>(TestObject{456});
  std::weak_ptr<TestObject> weakObj = obj;
  PhVariant prop(weakObj);
  EXPECT_TRUE(prop.isObjectRef());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::OBJECT_WEAK);

  auto locked = prop.getWeakRef().lock();
  EXPECT_NE(locked, nullptr);

  auto derived = prop.getAs<TestObject>();
  EXPECT_NE(derived, nullptr);
  EXPECT_EQ(derived->id, 456);
}

TEST(PhVariantTest, GenericObjectHolder) {
  auto obj = std::make_shared<TestObject>(TestObject{789});
  PhVariant prop(obj);
  EXPECT_TRUE(prop.holdsType<TestObject>());
  EXPECT_FALSE(prop.holdsType<AnotherObject>());

  auto retrieved = prop.getAs<TestObject>();
  EXPECT_NE(retrieved, nullptr);
  EXPECT_EQ(retrieved->id, 789);

  auto another_obj = std::make_shared<AnotherObject>(AnotherObject{"test"});
  prop = another_obj;
  EXPECT_TRUE(prop.holdsType<AnotherObject>());
  EXPECT_FALSE(prop.holdsType<TestObject>());
}

TEST(PhVariantTest, GetTypeIndex) {
  EXPECT_EQ(PhVariant(true).getTypeIndex(), std::type_index(typeid(bool)));
  EXPECT_EQ(PhVariant(int8_t(1)).getTypeIndex(),
            std::type_index(typeid(int8_t)));
  EXPECT_EQ(PhVariant(int16_t(1)).getTypeIndex(),
            std::type_index(typeid(int16_t)));
  EXPECT_EQ(PhVariant(int32_t(123)).getTypeIndex(),
            std::type_index(typeid(int32_t)));
  EXPECT_EQ(PhVariant(int64_t(123)).getTypeIndex(),
            std::type_index(typeid(int64_t)));
  EXPECT_EQ(PhVariant(uint8_t(1)).getTypeIndex(),
            std::type_index(typeid(uint8_t)));
  EXPECT_EQ(PhVariant(uint16_t(1)).getTypeIndex(),
            std::type_index(typeid(uint16_t)));
  EXPECT_EQ(PhVariant(uint32_t(123)).getTypeIndex(),
            std::type_index(typeid(uint32_t)));
  EXPECT_EQ(PhVariant(uint64_t(123)).getTypeIndex(),
            std::type_index(typeid(uint64_t)));
  EXPECT_EQ(PhVariant(3.14f).getTypeIndex(), std::type_index(typeid(float)));
  EXPECT_EQ(PhVariant(3.14).getTypeIndex(), std::type_index(typeid(double)));
  EXPECT_EQ(PhVariant(std::string("test")).getTypeIndex(),
            std::type_index(typeid(std::string)));

  auto obj = std::make_shared<TestObject>();
  EXPECT_EQ(PhVariant(obj).getTypeIndex(), std::type_index(typeid(TestObject)));

  auto another_obj = std::make_shared<AnotherObject>();
  EXPECT_EQ(PhVariant(another_obj).getTypeIndex(),
            std::type_index(typeid(AnotherObject)));

  EXPECT_EQ(PhVariant().getTypeIndex(),
            std::type_index(typeid(std::monostate)));
  EXPECT_EQ(PhVariant(nullptr).getTypeIndex(),
            std::type_index(typeid(std::nullptr_t)));
}

TEST(PhVariantTest, InvalidStateTest) {
  PhVariant prop;
  EXPECT_FALSE(prop.isValid());
  EXPECT_FALSE(prop.isNull());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::INVALID);
  EXPECT_EQ(prop.toString(), "[invalid]");
  EXPECT_THROW(prop.getValue<int32_t>(), std::bad_variant_access);
}

TEST(PhVariantTest, NullStateTest) {
  PhVariant prop(nullptr);
  EXPECT_TRUE(prop.isValid());
  EXPECT_TRUE(prop.isNull());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::NULLPTR);
  EXPECT_EQ(prop.toString(), "[null]");
  EXPECT_TRUE(prop == nullptr);

  prop = int32_t(42);
  EXPECT_FALSE(prop.isNull());
  prop = nullptr;
  EXPECT_TRUE(prop.isNull());
  EXPECT_THROW(prop.getValue<int32_t>(), std::bad_variant_access);
}

TEST(PhVariantTest, AssignmentOperators) {
  PhVariant prop;
  prop = true;
  EXPECT_TRUE(prop.isBool());
  prop = int8_t(10);
  EXPECT_TRUE(prop.isInt8());
  prop = int16_t(1000);
  EXPECT_TRUE(prop.isInt16());
  prop = int32_t(42);
  EXPECT_TRUE(prop.isInt32());
  prop = int64_t(1000000000000LL);
  EXPECT_TRUE(prop.isInt64());
  prop = uint8_t(255);
  EXPECT_TRUE(prop.isUInt8());
  prop = uint16_t(60000);
  EXPECT_TRUE(prop.isUInt16());
  prop = uint32_t(4000000000);
  EXPECT_TRUE(prop.isUInt32());
  prop = uint64_t(10000000000000ULL);
  EXPECT_TRUE(prop.isUInt64());
  prop = 2.5f;
  EXPECT_TRUE(prop.isFloat());
  prop = 3.14159;
  EXPECT_TRUE(prop.isDouble());
  prop = std::string("Test");
  EXPECT_TRUE(prop.isString());
  prop = "Direct C String";
  EXPECT_TRUE(prop.isString());
  auto obj = std::make_shared<TestObject>(TestObject{789});
  prop = obj;
  EXPECT_TRUE(prop.isObjectRef());
  auto retrieved = prop.getAs<TestObject>();
  EXPECT_NE(retrieved, nullptr);
  EXPECT_EQ(retrieved->id, 789);
}

TEST(PhVariantTest, NamedConversions) {
  EXPECT_TRUE(PhVariant(true).toBool());
  EXPECT_EQ(PhVariant(int8_t(10)).toInt8(), 10);
  EXPECT_EQ(PhVariant(int16_t(1000)).toInt16(), 1000);
  EXPECT_EQ(PhVariant(int32_t(42)).toInt32(), 42);
  EXPECT_EQ(PhVariant(int64_t(1000000)).toInt64(), 1000000);
  EXPECT_EQ(PhVariant(uint8_t(200)).toUInt8(), 200);
  EXPECT_EQ(PhVariant(uint16_t(50000)).toUInt16(), 50000);
  EXPECT_EQ(PhVariant(uint32_t(3000000000)).toUInt32(), 3000000000);
  EXPECT_EQ(PhVariant(uint64_t(10000000000ULL)).toUInt64(), 10000000000ULL);
  EXPECT_FLOAT_EQ(PhVariant(3.14f).toFloat(), 3.14f);
  EXPECT_DOUBLE_EQ(PhVariant(2.71828).toDouble(), 2.71828);

  PhVariant stringProp("Test");
  EXPECT_EQ(stringProp.toString(), "Test");

  auto obj = std::make_shared<TestObject>(TestObject{999});
  PhVariant objProp(obj);
  std::shared_ptr<void> objValue = objProp.toSharedPtr();
  ASSERT_NE(objValue, nullptr);
  auto derived = std::static_pointer_cast<TestObject>(objValue);
  EXPECT_EQ(derived->id, 999);
}

// New tests for toInteger() and toReal()
TEST(PhVariantTest, ToIntegerConversion) {
  // All integer types should convert to int64_t
  EXPECT_EQ(PhVariant(int8_t(10)).toInteger(), 10);
  EXPECT_EQ(PhVariant(int16_t(1000)).toInteger(), 1000);
  EXPECT_EQ(PhVariant(int32_t(100000)).toInteger(), 100000);
  EXPECT_EQ(PhVariant(int64_t(1000000)).toInteger(), 1000000);
  EXPECT_EQ(PhVariant(uint8_t(200)).toInteger(), 200);
  EXPECT_EQ(PhVariant(uint16_t(50000)).toInteger(), 50000);
  EXPECT_EQ(PhVariant(uint32_t(3000000000)).toInteger(), 3000000000);
  EXPECT_EQ(PhVariant(uint64_t(10000000000ULL)).toInteger(), 10000000000LL);

  // Floating point should truncate
  EXPECT_EQ(PhVariant(3.14f).toInteger(), 3);
  EXPECT_EQ(PhVariant(9.99).toInteger(), 9);

  // String conversion
  EXPECT_EQ(PhVariant("42").toInteger(), 42);
  EXPECT_EQ(PhVariant("-100").toInteger(), -100);

  // Invalid states return 0
  EXPECT_EQ(PhVariant().toInteger(), 0);
  EXPECT_EQ(PhVariant(nullptr).toInteger(), 0);
  EXPECT_EQ(PhVariant("not a number").toInteger(), 0);
}

TEST(PhVariantTest, ToRealConversion) {
  // All numeric types should convert to double
  EXPECT_DOUBLE_EQ(PhVariant(int8_t(10)).toReal(), 10.0);
  EXPECT_DOUBLE_EQ(PhVariant(int16_t(1000)).toReal(), 1000.0);
  EXPECT_DOUBLE_EQ(PhVariant(int32_t(100000)).toReal(), 100000.0);
  EXPECT_DOUBLE_EQ(PhVariant(int64_t(1000000)).toReal(), 1000000.0);
  EXPECT_DOUBLE_EQ(PhVariant(uint8_t(200)).toReal(), 200.0);
  EXPECT_DOUBLE_EQ(PhVariant(uint16_t(50000)).toReal(), 50000.0);
  EXPECT_DOUBLE_EQ(PhVariant(uint32_t(3000000000)).toReal(), 3000000000.0);
  EXPECT_DOUBLE_EQ(PhVariant(float(3.14f)).toReal(),
                   static_cast<double>(3.14f));
  EXPECT_DOUBLE_EQ(PhVariant(2.71828).toReal(), 2.71828);

  // String conversion
  EXPECT_DOUBLE_EQ(PhVariant("3.14").toReal(), 3.14);
  EXPECT_DOUBLE_EQ(PhVariant("-2.5").toReal(), -2.5);

  // Invalid states return 0.0
  EXPECT_DOUBLE_EQ(PhVariant().toReal(), 0.0);
  EXPECT_DOUBLE_EQ(PhVariant(nullptr).toReal(), 0.0);
  EXPECT_DOUBLE_EQ(PhVariant("not a number").toReal(), 0.0);
}

TEST(PhVariantTest, IsIntegerCheck) {
  EXPECT_FALSE(PhVariant(true).isInteger());
  EXPECT_TRUE(PhVariant(int8_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(int16_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(int32_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(int64_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(uint8_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(uint16_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(uint32_t(1)).isInteger());
  EXPECT_TRUE(PhVariant(uint64_t(1)).isInteger());
  EXPECT_FALSE(PhVariant(3.14f).isInteger());
  EXPECT_FALSE(PhVariant(3.14).isInteger());
  EXPECT_FALSE(PhVariant("test").isInteger());
}

TEST(PhVariantTest, IsRealCheck) {
  EXPECT_FALSE(PhVariant(true).isReal());
  EXPECT_FALSE(PhVariant(int32_t(1)).isReal());
  EXPECT_TRUE(PhVariant(3.14f).isReal());
  EXPECT_TRUE(PhVariant(3.14).isReal());
  EXPECT_FALSE(PhVariant("test").isReal());
}

TEST(PhVariantTest, IsNumericCheck) {
  EXPECT_FALSE(PhVariant(true).isNumeric());
  EXPECT_TRUE(PhVariant(int8_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(int16_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(int32_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(int64_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(uint8_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(uint16_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(uint32_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(uint64_t(1)).isNumeric());
  EXPECT_TRUE(PhVariant(3.14f).isNumeric());
  EXPECT_TRUE(PhVariant(3.14).isNumeric());
  EXPECT_FALSE(PhVariant("test").isNumeric());
}

TEST(PhVariantTest, AdditionOperator) {
  PhVariant result = PhVariant(int32_t(10)) + PhVariant(int32_t(20));
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 30.0);

  PhVariant strResult = PhVariant("Hello ") + PhVariant("World");
  EXPECT_EQ(strResult.getValue<std::string>(), "Hello World");
}

TEST(PhVariantTest, SubtractionOperator) {
  PhVariant result = PhVariant(int32_t(30)) - PhVariant(int32_t(10));
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 20.0);
}

TEST(PhVariantTest, MultiplicationOperator) {
  PhVariant result = PhVariant(int32_t(5)) * PhVariant(int32_t(4));
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 20.0);
}

TEST(PhVariantTest, DivisionOperator) {
  PhVariant result = PhVariant(int32_t(20)) / PhVariant(int32_t(4));
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 5.0);
}

TEST(PhVariantTest, InvalidOperations) {
  PhVariant valid(int32_t(10)), invalid, null(nullptr);
  EXPECT_THROW(valid + invalid, std::runtime_error);
  EXPECT_THROW(invalid + valid, std::runtime_error);
  EXPECT_THROW(valid + null, std::runtime_error);
  EXPECT_THROW(null + valid, std::runtime_error);
}

TEST(PhVariantTest, CompoundAssignmentOperators) {
  PhVariant prop(int32_t(10));
  prop += 5;
  EXPECT_TRUE(prop.isDouble());
  EXPECT_EQ(prop.getValue<double>(), 15.0);
  prop -= 3;
  EXPECT_EQ(prop.getValue<double>(), 12.0);
  prop *= 2;
  EXPECT_EQ(prop.getValue<double>(), 24.0);
  prop /= 4;
  EXPECT_EQ(prop.getValue<double>(), 6.0);
}

TEST(PhVariantTest, CompoundAssignmentWithProperties) {
  PhVariant a(int32_t(10));
  PhVariant b(int32_t(5));
  a += b;
  EXPECT_EQ(a.getValue<double>(), 15.0);
}

TEST(PhVariantTest, IncrementDecrementOperators) {
  PhVariant prop(int32_t(10));
  ++prop;
  EXPECT_EQ(prop.getValue<double>(), 11.0);
  PhVariant result = prop++;
  EXPECT_EQ(result.getValue<double>(), 11.0);
  EXPECT_EQ(prop.getValue<double>(), 12.0);
  --prop;
  EXPECT_EQ(prop.getValue<double>(), 11.0);
  result = prop--;
  EXPECT_EQ(result.getValue<double>(), 11.0);
  EXPECT_EQ(prop.getValue<double>(), 10.0);
}

TEST(PhVariantTest, EqualityOperators) {
  EXPECT_TRUE(PhVariant(int32_t(42)) == PhVariant(int32_t(42)));
  EXPECT_FALSE(PhVariant(int32_t(42)) == PhVariant(int32_t(100)));
  EXPECT_TRUE(PhVariant(int32_t(10)) == PhVariant(10.0));
  EXPECT_TRUE(PhVariant(int32_t(10)) == 10);
}

TEST(PhVariantTest, RelationalOperators) {
  EXPECT_TRUE(PhVariant(int32_t(10)) < PhVariant(int32_t(20)));
  EXPECT_FALSE(PhVariant(int32_t(20)) < PhVariant(int32_t(10)));
  EXPECT_TRUE(PhVariant(int32_t(20)) > PhVariant(int32_t(10)));
  EXPECT_TRUE(PhVariant(int32_t(10)) <= PhVariant(int32_t(10)));
  EXPECT_TRUE(PhVariant(int32_t(10)) >= PhVariant(int32_t(10)));
}

TEST(PhVariantTest, StatefulComparison) {
  PhVariant invalid, null(nullptr), valid(int32_t(42));
  EXPECT_TRUE(invalid == PhVariant());
  EXPECT_FALSE(invalid == valid);
  EXPECT_FALSE(invalid == null);
  EXPECT_TRUE(null == nullptr);
  EXPECT_FALSE(null == valid);
  EXPECT_FALSE(invalid < valid);
  EXPECT_FALSE(null < valid);
}

TEST(PhVariantTest, DirtyFlagManagement) {
  PhVariant prop(int32_t(42));
  EXPECT_FALSE(prop.isDirty());
  prop.markDirty();
  EXPECT_TRUE(prop.isDirty());
  prop.clearDirty();
  EXPECT_FALSE(prop.isDirty());
}

TEST(PhVariantTest, StreamOperator) {
  std::ostringstream oss;
  oss << PhVariant(int32_t(42));
  EXPECT_EQ(oss.str(), "42");

  std::ostringstream oss2;
  oss2 << PhVariant("Test String");
  EXPECT_EQ(oss2.str(), "Test String");

  auto obj = std::make_shared<TestObject>(TestObject{123});
  std::ostringstream oss3;
  oss3 << PhVariant(obj);
  std::string output = oss3.str();
  EXPECT_EQ(output.rfind("[object @ 0x", 0), 0);
  EXPECT_NE(output.find(']'), std::string::npos);
}

TEST(PhVariantTest, CopyConstructor) {
  PhVariant original(int32_t(42));
  PhVariant copy(original);
  EXPECT_EQ(copy.getValue<int32_t>(), 42);
  copy.setValue(int32_t(100));
  EXPECT_EQ(original.getValue<int32_t>(), 42);
}

TEST(PhVariantTest, MoveConstructor) {
  PhVariant original(std::string("Large String"));
  PhVariant moved(std::move(original));
  EXPECT_EQ(moved.getValue<std::string>(), "Large String");
}

TEST(PhVariantTest, CopyAssignment) {
  PhVariant original(int32_t(42));
  PhVariant copy;
  copy = original;
  EXPECT_EQ(copy.getValue<int32_t>(), 42);
}

TEST(PhVariantTest, MoveAssignment) {
  PhVariant original(std::string("Large String"));
  PhVariant moved;
  moved = std::move(original);
  EXPECT_EQ(moved.getValue<std::string>(), "Large String");
}

TEST(PhVariantTest, WeakPtrExpired) {
  PhVariant prop;
  {
    auto obj = std::make_shared<TestObject>(TestObject{123});
    prop = std::weak_ptr<TestObject>(obj);
    EXPECT_FALSE(prop.getWeakRef().expired());
  }
  EXPECT_TRUE(prop.getWeakRef().expired());
  EXPECT_EQ(prop.toString(), "[expired]");
}

TEST(PhVariantTest, ChainedOperations) {
  PhVariant result = (PhVariant(int32_t(10)) + PhVariant(int32_t(20))) *
                     PhVariant(int32_t(30)) / PhVariant(int32_t(2));
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 450.0);
}

TEST(PhVariantTest, MixedTypeOperations) {
  PhVariant result = PhVariant(int32_t(10)) * PhVariant(2.5f) + PhVariant(1.5);
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 26.5);
}

TEST(PhVariantTest, StringConcatenationChain) {
  PhVariant result =
      PhVariant("Hello") + PhVariant(" ") + PhVariant("World") + PhVariant("!");
  EXPECT_EQ(result.getValue<std::string>(), "Hello World!");
}

TEST(PhVariantTest, LargeNumberOfOperations) {
  PhVariant sum(int32_t(0));
  for (int32_t i = 1; i <= 100; ++i) {
    sum += i;
  }
  EXPECT_TRUE(sum.isDouble());
  EXPECT_EQ(sum.getValue<double>(), 5050.0);
}

TEST(PhVariantTest, MixedIntegerSizeOperations) {
  PhVariant result = PhVariant(int8_t(10)) + PhVariant(int16_t(100)) +
                     PhVariant(int32_t(1000)) + PhVariant(int64_t(10000));
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 11110.0);
}

TEST(PhVariantTest, GenericIntegerConversion) {
  // Test that toInteger() works uniformly across all integer types
  std::vector<PhVariant> variants = {
      PhVariant(int8_t(42)),   PhVariant(int16_t(42)), PhVariant(int32_t(42)),
      PhVariant(int64_t(42)),  PhVariant(uint8_t(42)), PhVariant(uint16_t(42)),
      PhVariant(uint32_t(42)), PhVariant(uint64_t(42))};

  for (const auto &v : variants) {
    EXPECT_EQ(v.toInteger(), 42);
  }
}

TEST(PhVariantTest, GenericRealConversion) {
  // Test that toReal() works uniformly across all numeric types
  EXPECT_DOUBLE_EQ(PhVariant(int32_t(42)).toReal(), 42.0);
  EXPECT_DOUBLE_EQ(PhVariant(3.14f).toReal(), static_cast<double>(3.14f));
  EXPECT_DOUBLE_EQ(PhVariant(2.71828).toReal(), 2.71828);
}

// Raw pointer tests
TEST(PhVariantTest, RawPointerType) {
  std::vector<int> vec = {1, 2, 3, 4, 5};
  PhVariant prop = PhVariant::fromReference(vec);

  EXPECT_TRUE(prop.isValid());
  EXPECT_TRUE(prop.isRawRef());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::OBJECT_RAW);
  EXPECT_TRUE(prop.holdsType<std::vector<int>>());

  // Get reference and verify contents
  auto &vecRef = prop.getReference<std::vector<int>>();
  EXPECT_EQ(vecRef.size(), 5);
  EXPECT_EQ(vecRef[0], 1);
  EXPECT_EQ(vecRef[4], 5);
}

TEST(PhVariantTest, RawPointerModification) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromReference(vec);

  // Modify through reference
  auto &vecRef = prop.getReference<std::vector<int>>();
  vecRef.push_back(4);
  vecRef.push_back(5);

  // Original vector should be modified
  EXPECT_EQ(vec.size(), 5);
  EXPECT_EQ(vec[3], 4);
  EXPECT_EQ(vec[4], 5);
}

TEST(PhVariantTest, RawPointerMultipleReferences) {
  std::vector<int> vec = {10, 20, 30};
  PhVariant prop1 = PhVariant::fromReference(vec);
  PhVariant prop2 = PhVariant::fromReference(vec);

  // Modify through first reference
  prop1.getReference<std::vector<int>>().push_back(40);

  // Both references and original should reflect change
  EXPECT_EQ(vec.size(), 4);
  EXPECT_EQ(prop2.getReference<std::vector<int>>().size(), 4);
  EXPECT_EQ(vec[3], 40);
}

TEST(PhVariantTest, RawPointerTypeCheck) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromReference(vec);

  EXPECT_TRUE(prop.holdsType<std::vector<int>>());
  EXPECT_FALSE(prop.holdsType<std::vector<double>>());
  EXPECT_FALSE(prop.holdsType<std::list<int>>());

  EXPECT_THROW(prop.getReference<std::vector<double>>(),
               std::bad_variant_access);
  EXPECT_THROW(prop.getReference<int>(), std::bad_variant_access);
}

TEST(PhVariantTest, RawPointerGetRawPtr) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromReference(vec);

  void *rawPtr = prop.getRawPtr();
  EXPECT_NE(rawPtr, nullptr);
  EXPECT_EQ(rawPtr, static_cast<void *>(&vec));

  // Null variant returns nullptr
  PhVariant nullProp(nullptr);
  EXPECT_EQ(nullProp.getRawPtr(), nullptr);

  // Basic type returns nullptr
  PhVariant intProp(42);
  EXPECT_EQ(intProp.getRawPtr(), nullptr);
}

TEST(PhVariantTest, RawPointerToString) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromReference(vec);

  std::string str = prop.toString();
  EXPECT_EQ(str.rfind("[raw ref @ 0x", 0), 0);
  EXPECT_NE(str.find(']'), std::string::npos);
}

TEST(PhVariantTest, RawPointerStreamOperator) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromReference(vec);

  std::ostringstream oss;
  oss << prop;
  std::string output = oss.str();
  EXPECT_EQ(output.rfind("[raw ref @ 0x", 0), 0);
  EXPECT_NE(output.find(']'), std::string::npos);
}

TEST(PhVariantTest, RawPointerGetTypeIndex) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromReference(vec);

  EXPECT_EQ(prop.getTypeIndex(), std::type_index(typeid(std::vector<int>)));
}

TEST(PhVariantTest, ConstReferenceFromReference) {
  const std::vector<int> vec = {1, 2, 3};
  PhVariant prop = PhVariant::fromConstReference(vec);

  EXPECT_TRUE(prop.isRawRef());

  // Should be able to get const reference
  const auto &constRef = prop.getConstReference<std::vector<int>>();
  EXPECT_EQ(constRef.size(), 3);
  EXPECT_EQ(constRef[0], 1);
}

TEST(PhVariantTest, RawPointerWithCustomStruct) {
  TestObject obj{123};
  PhVariant prop = PhVariant::fromReference(obj);

  EXPECT_TRUE(prop.holdsType<TestObject>());

  auto &objRef = prop.getReference<TestObject>();
  EXPECT_EQ(objRef.id, 123);

  objRef.id = 456;
  EXPECT_EQ(obj.id, 456);
}

TEST(PhVariantTest, RawPointerWithMap) {
  std::map<std::string, int> map = {{"one", 1}, {"two", 2}};
  PhVariant prop = PhVariant::fromReference(map);

  EXPECT_TRUE((prop.holdsType<std::map<std::string, int>>()));

  auto &mapRef = prop.getReference<std::map<std::string, int>>();
  mapRef["three"] = 3;

  EXPECT_EQ(map.size(), 3);
  EXPECT_EQ(map["three"], 3);
}

TEST(PhVariantTest, RawPointerCopyBehavior) {
  std::vector<int> vec = {1, 2, 3};
  PhVariant prop1 = PhVariant::fromReference(vec);
  PhVariant prop2 = prop1; // Copy

  // Both should reference the same object
  prop1.getReference<std::vector<int>>().push_back(4);

  EXPECT_EQ(vec.size(), 4);
  EXPECT_EQ(prop2.getReference<std::vector<int>>().size(), 4);
}

TEST(PhVariantTest, DifferentPointerTypes) {
  std::vector<int> vec = {1, 2, 3};

  // Raw pointer
  PhVariant rawProp = PhVariant::fromReference(vec);
  EXPECT_TRUE(rawProp.isRawRef());
  EXPECT_FALSE(rawProp.isObjectRef());

  // Shared pointer
  auto sharedVec = std::make_shared<std::vector<int>>(vec);
  PhVariant sharedProp(sharedVec);
  EXPECT_FALSE(sharedProp.isRawRef());
  EXPECT_TRUE(sharedProp.isObjectRef());

  // Both hold the same type but different holder types
  EXPECT_TRUE(rawProp.holdsType<std::vector<int>>());
  EXPECT_TRUE(sharedProp.holdsType<std::vector<int>>());
}

TEST(PhVariantTest, RawPointerLifetimeSafety) {
  PhVariant prop;
  {
    std::vector<int> vec = {1, 2, 3};
    prop = PhVariant::fromReference(vec);
    EXPECT_EQ(prop.getReference<std::vector<int>>().size(), 3);
  }
  // vec is destroyed here - accessing prop would be undefined behavior
  // This test just verifies the variant still holds the pointer
  EXPECT_TRUE(prop.isRawRef());
  EXPECT_NE(prop.getRawPtr(), nullptr);
  // Note: Actually dereferencing would be UB - don't do it!
}
