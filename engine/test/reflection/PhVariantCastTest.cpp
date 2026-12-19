#include <core/PhObject.hpp>
#include <core/PhRef.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhVariantCast.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

enum class CastMode : uint8_t { Off, On, Auto };

class CastTarget : public PhObject {};
class CastDerived : public CastTarget {};
class CastOther : public PhObject {};

// Not a PhObject: what a shared_ptr property may hold.
struct CastValue {
  int amount = 0;
};
struct CastBigValue : CastValue {};

// Each property three times: through member functions, as a member variable and
// through lambdas. What a value means must not depend on which was written.
class CastHost : public PhObject {
public:
#define PH_CAST_MEMBER(Type, name, setter, initial)                            \
  Type name##Field = initial;                                                  \
  const Type &name() const { return name##Field; }                             \
  void setter(const Type &value) {                                             \
    name##Field = value;                                                       \
    ++writes;                                                                  \
  }
  PH_CAST_MEMBER(int, whole, setWhole, 7)
  PH_CAST_MEMBER(uint8_t, tiny, setTiny, 7)
  PH_CAST_MEMBER(uint64_t, huge, setHuge, 7)
  PH_CAST_MEMBER(float, real, setReal, 7.0f)
  PH_CAST_MEMBER(bool, flag, setFlag, true)
  PH_CAST_MEMBER(std::string, text, setText, "seven")
  PH_CAST_MEMBER(CastMode, mode, setMode, CastMode::Auto)
  PH_CAST_MEMBER(PhVector2f, point, setPoint, PhVector2f(7.0f, 7.0f))
  PH_CAST_MEMBER(std::vector<int>, list, setList, {7})
  using Map = std::map<std::string, float>;
  PH_CAST_MEMBER(Map, map, setMap, {})
  PH_CAST_MEMBER(PhRef<CastTarget>, target, setTarget, {})
  PH_CAST_MEMBER(std::shared_ptr<CastValue>, held, setHeld, {})
#undef PH_CAST_MEMBER

  int writes = 0;

  double sum(const std::vector<double> &values) const {
    double total = 0.0;
    for (const double value : values)
      total += value;
    return total;
  }
  std::string nameOf(CastTarget *object) const {
    return object ? object->name() : "nothing";
  }
  std::string nameOfReference(const CastTarget &object) const {
    return object.name();
  }
  int modeNumber(CastMode value) const { return static_cast<int>(value); }
};

using Loose = std::map<std::string, PhVariant>;

PhVariant looseMap(Loose fields) {
  return PhVariant(std::make_shared<Loose>(std::move(fields)));
}
PhVariant looseList(std::vector<PhVariant> elements) {
  return PhVariant(
      std::make_shared<std::vector<PhVariant>>(std::move(elements)));
}

// Writes `value` through every way `name` was declared. All must agree; the
// answer is whether they took it.
bool write(CastHost &host, const std::string &name, const PhVariant &value) {
  auto *type = PhTypeRegistry::getType<CastHost>();
  const bool taken =
      type->findProperty(name)->trySetValue(&host, value).success;
  for (const char *declared : {"Field", "Lambda"}) {
    CastHost other;
    const PhPropertyResult result =
        type->findProperty(name + declared)->trySetValue(&other, value);
    EXPECT_EQ(result.success, taken)
        << name << declared << " given " << PhVariantCast::describe(value)
        << ": " << result.diagnostic;
  }
  return taken;
}

} // namespace

#define PH_CAST_PROPERTY(name, setter)                                         \
  .property(#name, &CastHost::name, &CastHost::setter)                         \
      .property(#name "Field", &CastHost::name##Field)                         \
      .property(                                                               \
          #name "Lambda", [](const CastHost &h) { return h.name(); },          \
          [](CastHost &h, const decltype(CastHost::name##Field) &v) {          \
            h.setter(v);                                                       \
          })

PH_REGISTRATION {
  PhType<CastTarget>("CastTarget").module("Test").base_class<PhObject>();
  PhType<CastDerived>("CastDerived").module("Test").base_class<CastTarget>();
  PhType<CastOther>("CastOther").module("Test").base_class<PhObject>();
  PhType<CastValue>("CastValue").module("Test");
  PhType<CastBigValue>("CastBigValue").module("Test").base_class<CastValue>();

  PhType<CastHost>("CastHost")
      .module("Test")
      .base_class<PhObject>()
      .begin_enum<CastMode>("CastMode")
      .value("Off", CastMode::Off)
      .value("On", CastMode::On)
      .value("Auto", CastMode::Auto)
      .end_enum()
      // clang-format off
      PH_CAST_PROPERTY(whole, setWhole)
      PH_CAST_PROPERTY(tiny, setTiny)
      PH_CAST_PROPERTY(huge, setHuge)
      PH_CAST_PROPERTY(real, setReal)
      PH_CAST_PROPERTY(flag, setFlag)
      PH_CAST_PROPERTY(text, setText)
      PH_CAST_PROPERTY(mode, setMode)
      PH_CAST_PROPERTY(point, setPoint)
      PH_CAST_PROPERTY(list, setList)
      PH_CAST_PROPERTY(map, setMap)
      PH_CAST_PROPERTY(target, setTarget)
      PH_CAST_PROPERTY(held, setHeld)
      // clang-format on
      .method("sum", &CastHost::sum)
      .method("nameOf", &CastHost::nameOf)
      .method("nameOfReference", &CastHost::nameOfReference)
      .method("modeNumber", &CastHost::modeNumber);
}

TEST(PhVariantCastTest, ANumberTakesWhatIsOne) {
  CastHost host;
  EXPECT_TRUE(write(host, "whole", PhVariant(12)));
  EXPECT_EQ(host.whole(), 12);
  EXPECT_TRUE(write(host, "whole", PhVariant(true)));
  EXPECT_EQ(host.whole(), 1);
  EXPECT_TRUE(write(host, "whole", PhVariant("-34")));
  EXPECT_EQ(host.whole(), -34);
  EXPECT_TRUE(write(host, "whole", PhVariant(3.7)));
  EXPECT_EQ(host.whole(), 3);
  EXPECT_TRUE(write(host, "whole", PhVariant(-3.7f)));
  EXPECT_EQ(host.whole(), -3);

  EXPECT_TRUE(write(host, "real", PhVariant(2)));
  EXPECT_FLOAT_EQ(host.real(), 2.0f);
  EXPECT_TRUE(write(host, "real", PhVariant("1.5")));
  EXPECT_FLOAT_EQ(host.real(), 1.5f);

  EXPECT_TRUE(write(host, "flag", PhVariant(0)));
  EXPECT_FALSE(host.flag());
}

// A write that cannot be honoured says so. Storing a zero instead reports
// success and loses what was there.
TEST(PhVariantCastTest, ARefusedWriteLeavesTheValueAlone) {
  CastHost host;
  const PhVariant refused[] = {
      PhVariant(),          PhVariant(nullptr),
      PhVariant("abc"),     PhVariant("12abc"),
      PhVariant(""),        PhVariant(std::make_shared<PhVector2f>(1.0f, 2.0f)),
      looseMap({{"x", 1}}),
  };
  for (const PhVariant &value : refused) {
    EXPECT_FALSE(write(host, "whole", value));
    EXPECT_FALSE(write(host, "huge", value));
    EXPECT_FALSE(write(host, "real", value));
    EXPECT_FALSE(write(host, "flag", value));
    EXPECT_FALSE(write(host, "mode", value));
    EXPECT_FALSE(write(host, "list", value));
  }
  EXPECT_FALSE(write(host, "text", PhVariant(12)));
  EXPECT_FALSE(write(host, "text", PhVariant()));
  EXPECT_FALSE(write(host, "point", PhVariant(12)));
  EXPECT_FALSE(write(host, "point", PhVariant("1, 2")));

  EXPECT_EQ(host.writes, 0);
  EXPECT_EQ(host.whole(), 7);
  EXPECT_EQ(host.text(), "seven");
  EXPECT_EQ(host.mode(), CastMode::Auto);
}

TEST(PhVariantCastTest, ANumberTheTypeCannotHoldIsRefused) {
  CastHost host;
  EXPECT_FALSE(write(host, "whole", PhVariant(int64_t{1} << 40)));
  EXPECT_FALSE(write(host, "whole", PhVariant(1e20)));
  EXPECT_FALSE(write(host, "whole", PhVariant(std::nan(""))));
  EXPECT_FALSE(write(host, "tiny", PhVariant(256)));
  EXPECT_FALSE(write(host, "tiny", PhVariant(-1)));
  EXPECT_FALSE(write(host, "huge", PhVariant(-1)));
  EXPECT_FALSE(write(host, "huge", PhVariant(0x1p64)));
  EXPECT_EQ(host.writes, 0);

  EXPECT_TRUE(write(host, "tiny", PhVariant(255)));
  EXPECT_EQ(host.tiny(), 255);
  constexpr uint64_t most = std::numeric_limits<uint64_t>::max();
  EXPECT_TRUE(write(host, "huge", PhVariant(most)));
  EXPECT_EQ(host.huge(), most);
}

TEST(PhVariantCastTest, AnEnumTakesANumberOrAName) {
  CastHost host;
  EXPECT_TRUE(write(host, "mode", PhVariant(1)));
  EXPECT_EQ(host.mode(), CastMode::On);
  EXPECT_TRUE(write(host, "mode", PhVariant("Auto")));
  EXPECT_EQ(host.mode(), CastMode::Auto);
  EXPECT_TRUE(write(host, "mode", PhVariant("off")));
  EXPECT_EQ(host.mode(), CastMode::Off);
  EXPECT_FALSE(write(host, "mode", PhVariant("Sideways")));
  EXPECT_FALSE(write(host, "mode", PhVariant(300)));
  EXPECT_EQ(host.mode(), CastMode::Off);
}

TEST(PhVariantCastTest, AValueTakesItselfOrItsFields) {
  CastHost host;
  PhVector2f lent(1.0f, 2.0f);
  EXPECT_TRUE(
      write(host, "point", PhVariant(std::make_shared<PhVector2f>(3.f, 4.f))));
  EXPECT_FLOAT_EQ(host.point().x(), 3.0f);
  EXPECT_TRUE(write(host, "point", PhVariant::fromReference(lent)));
  EXPECT_FLOAT_EQ(host.point().y(), 2.0f);
  EXPECT_TRUE(write(host, "point", looseMap({{"x", 5}, {"y", 6.5}})));
  EXPECT_FLOAT_EQ(host.point().x(), 5.0f);
  EXPECT_FLOAT_EQ(host.point().y(), 6.5f);

  EXPECT_FALSE(write(host, "point", looseMap({{"x", 1}, {"depth", 2}})));
  EXPECT_FALSE(write(host, "point", looseMap({{"x", "wide"}, {"y", 2}})));
  // ⚠️ A borrowed pointer to another type: read as a PhVector2f it is garbage.
  int unrelated = 0;
  EXPECT_FALSE(write(host, "point", PhVariant::fromReference(unrelated)));
  EXPECT_FLOAT_EQ(host.point().x(), 5.0f);
}

TEST(PhVariantCastTest, AContainerTakesLooseElementsThatAllConvert) {
  CastHost host;
  EXPECT_TRUE(write(host, "list", looseList({1, 2.0, "3"})));
  EXPECT_EQ(host.list(), (std::vector<int>{1, 2, 3}));
  EXPECT_FALSE(write(host, "list", looseList({1, "two"})));
  EXPECT_EQ(host.list(), (std::vector<int>{1, 2, 3}));

  EXPECT_TRUE(write(host, "map", looseMap({{"a", 1}, {"b", 2.5}})));
  EXPECT_EQ(host.map(), (CastHost::Map{{"a", 1.0f}, {"b", 2.5f}}));
  EXPECT_FALSE(write(host, "map", looseMap({{"a", PhVariant()}})));
  EXPECT_EQ(host.map().size(), 2u);
}

// A reference is cleared by nothing, not by something it cannot point at.
TEST(PhVariantCastTest, AReferenceIsClearedOnlyByNothing) {
  CastHost host;
  auto target = std::make_shared<CastDerived>();
  CastOther other;
  EXPECT_TRUE(write(host, "target", PhVariant(target)));
  EXPECT_EQ(host.target().get(), target.get());

  EXPECT_FALSE(write(host, "target", PhVariant(&other)));
  EXPECT_FALSE(write(host, "target", PhVariant("some id")));
  EXPECT_FALSE(write(host, "target", PhVariant(0)));
  EXPECT_EQ(host.target().get(), target.get());

  EXPECT_TRUE(write(host, "target", PhVariant(nullptr)));
  EXPECT_EQ(host.target().get(), nullptr);
  EXPECT_TRUE(write(host, "target", PhVariant(target.get())));
  EXPECT_EQ(host.target().get(), target.get());
  EXPECT_TRUE(write(host, "target", PhVariant()));
  EXPECT_EQ(host.target().get(), nullptr);
}

TEST(PhVariantCastTest, ASharedValueTakesADerivedOne) {
  CastHost host;
  auto big = std::make_shared<CastBigValue>();
  EXPECT_TRUE(write(host, "held", PhVariant(big)));
  EXPECT_EQ(host.held(), big);
  // Nothing would keep what is only lent.
  EXPECT_FALSE(write(host, "held", PhVariant(big.get())));
  EXPECT_EQ(host.held(), big);
}

TEST(PhVariantCastTest, AnArgumentIsConvertedLikeAProperty) {
  CastHost host;
  CastDerived object;
  object.setName("the object");
  auto *type = PhTypeRegistry::getType<CastHost>();
  const auto call = [&](const char *name, PhVariant argument) {
    return type->tryInvoke(name, &host, {std::move(argument)});
  };
  EXPECT_EQ(call("nameOf", PhVariant(&object)).value.toString(), "the object");
  EXPECT_EQ(call("nameOfReference", PhVariant(&object)).value.toString(),
            "the object");
  EXPECT_EQ(call("modeNumber", PhVariant(2)).value.toInteger(), 2);
  EXPECT_FALSE(call("modeNumber", PhVariant(300)).success);
  EXPECT_FALSE(call("nameOf", PhVariant("the object")).success);
  EXPECT_DOUBLE_EQ(
      call("sum", PhVariant(std::make_shared<std::vector<double>>(3, 1.5)))
          .value.toDouble(),
      4.5);
}

TEST(PhVariantCastTest, AnElementIsConvertedLikeAProperty) {
  auto *type = PhTypeRegistry::getType<std::vector<int>>();
  ASSERT_NE(type, nullptr);
  const PhContainerInfo &info = *type->containerInfo();
  std::vector<int> list;
  EXPECT_TRUE(info.pushBack(&list, PhVariant("5")));
  EXPECT_FALSE(info.pushBack(&list, PhVariant("five")));
  EXPECT_FALSE(info.setAt(&list, 0, PhVariant(nullptr)));
  EXPECT_FALSE(info.setAt(&list, 1, PhVariant(6)));
  EXPECT_EQ(list, (std::vector<int>{5}));

  auto *mapType = PhTypeRegistry::getType<CastHost::Map>();
  ASSERT_NE(mapType, nullptr);
  CastHost::Map map;
  EXPECT_TRUE(mapType->containerInfo()->setValue(&map, "a", PhVariant(2)));
  EXPECT_FALSE(mapType->containerInfo()->setValue(&map, "b", PhVariant("x")));
  EXPECT_EQ(map, (CastHost::Map{{"a", 2.0f}}));
}

// Named as reflection names them, not as the compiler does.
TEST(PhVariantCastTest, ARefusalNamesBothTypes) {
  CastHost host;
  auto *type = PhTypeRegistry::getType<CastHost>();
  const auto why = [&](const char *name, const PhVariant &value) {
    return type->findProperty(name)->trySetValue(&host, value).diagnostic;
  };
  EXPECT_EQ(why("whole", PhVariant(std::make_shared<PhVector2f>())),
            "Property 'whole' type mismatch: expected int, got Vector2f");
  EXPECT_EQ(why("real", PhVariant(nullptr)),
            "Property 'real' type mismatch: expected float, got null");
  EXPECT_EQ(
      why("map", looseList({1})),
      "Property 'map' type mismatch: expected a map of float, got a list");
  EXPECT_EQ(
      why("list", PhVariant("1, 2")),
      "Property 'list' type mismatch: expected a list of int, got string");
}
