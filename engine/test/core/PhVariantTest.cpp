#include <PhVariant.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <sstream>
#include <string>
#include <typeindex>

// A simple struct for testing smart pointer storage.
struct TestObject {
  int id;
};

// Another unrelated struct to test type genericity.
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
  // Test primitive types
  EXPECT_EQ(PhVariant(true).getTypeIndex(), std::type_index(typeid(bool)));
  EXPECT_EQ(PhVariant(123).getTypeIndex(), std::type_index(typeid(int)));
  EXPECT_EQ(PhVariant(3.14f).getTypeIndex(), std::type_index(typeid(float)));
  EXPECT_EQ(PhVariant(std::string("test")).getTypeIndex(),
            std::type_index(typeid(std::string)));

  // Test object types
  auto obj = std::make_shared<TestObject>();
  EXPECT_EQ(PhVariant(obj).getTypeIndex(), std::type_index(typeid(TestObject)));

  auto another_obj = std::make_shared<AnotherObject>();
  EXPECT_EQ(PhVariant(another_obj).getTypeIndex(),
            std::type_index(typeid(AnotherObject)));

  // Test special states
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
  EXPECT_THROW(prop.getValue<int>(), std::bad_variant_access);
}

TEST(PhVariantTest, NullStateTest) {
  PhVariant prop(nullptr);
  EXPECT_TRUE(prop.isValid());
  EXPECT_TRUE(prop.isNull());
  EXPECT_EQ(prop.getValueType(), PhVariant::ValueType::NULLPTR);
  EXPECT_EQ(prop.toString(), "[null]");
  EXPECT_TRUE(prop == nullptr);

  prop = 42;
  EXPECT_FALSE(prop.isNull());
  prop = nullptr;
  EXPECT_TRUE(prop.isNull());
  EXPECT_THROW(prop.getValue<int>(), std::bad_variant_access);
}

TEST(PhVariantTest, AssignmentOperators) {
  PhVariant prop;
  prop = true;
  EXPECT_TRUE(prop.isBool());
  prop = 42;
  EXPECT_TRUE(prop.isInt());
  prop = int64_t(1000000000000LL);
  EXPECT_TRUE(prop.isInt64());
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
  EXPECT_EQ(PhVariant(42).toInt(), 42);
  EXPECT_EQ(PhVariant(int64_t(1000000)).toInt64(), 1000000);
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

TEST(PhVariantTest, AdditionOperator) {
  PhVariant result = PhVariant(10) + PhVariant(20);
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 30.0);

  PhVariant strResult = PhVariant("Hello ") + PhVariant("World");
  EXPECT_EQ(strResult.getValue<std::string>(), "Hello World");
}

TEST(PhVariantTest, SubtractionOperator) {
  PhVariant result = PhVariant(30) - PhVariant(10);
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 20.0);
}

TEST(PhVariantTest, MultiplicationOperator) {
  PhVariant result = PhVariant(5) * PhVariant(4);
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 20.0);
}

TEST(PhVariantTest, DivisionOperator) {
  PhVariant result = PhVariant(20) / PhVariant(4);
  EXPECT_TRUE(result.isDouble());
  EXPECT_EQ(result.getValue<double>(), 5.0);
}

TEST(PhVariantTest, InvalidOperations) {
  PhVariant valid(10), invalid, null(nullptr);
  EXPECT_THROW(valid + invalid, std::runtime_error);
  EXPECT_THROW(invalid + valid, std::runtime_error);
  EXPECT_THROW(valid + null, std::runtime_error);
  EXPECT_THROW(null + valid, std::runtime_error);
}

TEST(PhVariantTest, CompoundAssignmentOperators) {
  PhVariant prop(10);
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
  PhVariant a(10);
  PhVariant b(5);
  a += b;
  EXPECT_EQ(a.getValue<double>(), 15.0);
}

TEST(PhVariantTest, IncrementDecrementOperators) {
  PhVariant prop(10);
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
  EXPECT_TRUE(PhVariant(42) == PhVariant(42));
  EXPECT_FALSE(PhVariant(42) == PhVariant(100));
  EXPECT_TRUE(PhVariant(10) == PhVariant(10.0));
  EXPECT_TRUE(PhVariant(10) == 10);
}

TEST(PhVariantTest, RelationalOperators) {
  EXPECT_TRUE(PhVariant(10) < PhVariant(20));
  EXPECT_FALSE(PhVariant(20) < PhVariant(10));
  EXPECT_TRUE(PhVariant(20) > PhVariant(10));
  EXPECT_TRUE(PhVariant(10) <= PhVariant(10));
  EXPECT_TRUE(PhVariant(10) >= PhVariant(10));
}

TEST(PhVariantTest, StatefulComparison) {
  PhVariant invalid, null(nullptr), valid(42);
  EXPECT_TRUE(invalid == PhVariant());
  EXPECT_FALSE(invalid == valid);
  EXPECT_FALSE(invalid == null);
  EXPECT_TRUE(null == nullptr);
  EXPECT_FALSE(null == valid);
  EXPECT_FALSE(invalid < valid);
  EXPECT_FALSE(null < valid);
}

TEST(PhVariantTest, DirtyFlagManagement) {
  PhVariant prop(42);
  EXPECT_FALSE(prop.isDirty());
  prop.markDirty();
  EXPECT_TRUE(prop.isDirty());
  prop.clearDirty();
  EXPECT_FALSE(prop.isDirty());
}

TEST(PhVariantTest, StreamOperator) {
  std::ostringstream oss;
  oss << PhVariant(42);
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
  PhVariant original(42);
  PhVariant copy(original);
  EXPECT_EQ(copy.getValue<int>(), 42);
  copy.setValue(100);
  EXPECT_EQ(original.getValue<int>(), 42);
}

TEST(PhVariantTest, MoveConstructor) {
  PhVariant original(std::string("Large String"));
  PhVariant moved(std::move(original));
  EXPECT_EQ(moved.getValue<std::string>(), "Large String");
}

TEST(PhVariantTest, CopyAssignment) {
  PhVariant original(42);
  PhVariant copy;
  copy = original;
  EXPECT_EQ(copy.getValue<int>(), 42);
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
  PhVariant result =
      (PhVariant(10) + PhVariant(20)) * PhVariant(30) / PhVariant(2);
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 450.0);
}

TEST(PhVariantTest, MixedTypeOperations) {
  PhVariant result = PhVariant(10) * PhVariant(2.5f) + PhVariant(1.5);
  EXPECT_TRUE(result.isDouble());
  EXPECT_DOUBLE_EQ(result.getValue<double>(), 26.5);
}

TEST(PhVariantTest, StringConcatenationChain) {
  PhVariant result =
      PhVariant("Hello") + PhVariant(" ") + PhVariant("World") + PhVariant("!");
  EXPECT_EQ(result.getValue<std::string>(), "Hello World!");
}

TEST(PhVariantTest, LargeNumberOfOperations) {
  PhVariant sum(0);
  for (int i = 1; i <= 100; ++i) {
    sum += i;
  }
  EXPECT_TRUE(sum.isDouble());
  EXPECT_EQ(sum.getValue<double>(), 5050.0);
}
