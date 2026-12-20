#include <core/PhObject.hpp>
#include <core/PhRef.hpp>
#include <input/PhInput.hpp>
#include <reflection/PhReflection.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// How a member is declared: it is named, its own class's or a base's, and only
// one of several overloads needs its signature.
namespace {

class RegisteredBase {
public:
  int amount() const { return _amount; }
  void setAmount(int amount) { _amount = amount; }
  int addTo(int other) const { return _amount + other; }
  int baseField = 3;

private:
  int _amount = 1;
};

class RegisteredHost : public PhObject, public RegisteredBase {
public:
  // Overloaded on purpose.
  std::string describe() const { return "nothing"; }
  std::string describe(int value) const { return std::to_string(value); }
  std::string describe(const std::string &value) { return value; }
  std::string describe(PhObject *value) const {
    return value ? "an object" : "no object";
  }
  template <typename T> std::string describe() const { return "a template"; }

  const std::string &label() const { return _label; }
  std::string &label() { return _label; }
  void setLabel(const std::string &label) { _label = label; }

  const std::array<float, 3> &weights() const { return _weights; }
  void setWeights(const std::array<float, 3> &weights) { _weights = weights; }

  int quiet() const noexcept { return 4; }
  static int twice(int value) { return value * 2; }
  static int twice(const std::string &value) {
    return static_cast<int>(value.size()) * 2;
  }

  std::array<int, 2> pair = {1, 2};
  const int fixed = 9;

  PhRef<PhObject> one;
  std::vector<std::shared_ptr<PhObject>> several;
  std::map<std::string, std::shared_ptr<PhObject>> named;
  PhObject *lent() const { return nullptr; }
  std::vector<PhObject *> lentList() const { return {}; }

private:
  std::string _label = "label";
  std::array<float, 3> _weights = {1.0f, 2.0f, 3.0f};
};

PhVariant listOf(std::vector<PhVariant> values) {
  return PhVariant(std::make_shared<std::vector<PhVariant>>(std::move(values)));
}

} // namespace

PH_REGISTRATION {
  PhType<RegisteredHost>("RegisteredHost")
      .base<PhObject>()
      .constructor<>()
      .property("amount", &RegisteredHost::amount, &RegisteredHost::setAmount)
      .property("baseField", &RegisteredHost::baseField)
      .property<const std::string &() const>("label", &RegisteredHost::label,
                                             &RegisteredHost::setLabel)
      .meta(PhMeta::Description, "What it is called")
      .property("weights", &RegisteredHost::weights,
                &RegisteredHost::setWeights)
      .property("pair", &RegisteredHost::pair)
      .readOnlyProperty("fixed", &RegisteredHost::fixed)
      .readOnlyProperty("shownField", &RegisteredHost::baseField)
      .readOnlyProperty("quiet", &RegisteredHost::quiet)
      .property("one", &RegisteredHost::one)
      .property("several", &RegisteredHost::several)
      .property("named", &RegisteredHost::named)
      .readOnlyProperty("lent", &RegisteredHost::lent)
      .readOnlyProperty("lentList", &RegisteredHost::lentList)
      .method("addTo", &RegisteredHost::addTo)
      .params({"other"})
      .method<std::string() const>("describe", &RegisteredHost::describe)
      .method<std::string(int) const>("describe", &RegisteredHost::describe)
      .params({"value"})
      .method<std::string(const std::string &)>("describe",
                                                &RegisteredHost::describe)
      .params({"value"})
      .method<std::string(PhObject *) const>("describe",
                                             &RegisteredHost::describe)
      .params({"value"})
      .staticMethod<int(int)>("twice", &RegisteredHost::twice)
      .params({"value"});
}

TEST(PhRegistrationTest, AMemberOfABaseIsDeclaredAsTheTypesOwn) {
  RegisteredHost host;
  host.setProperty("amount", PhVariant(5));
  EXPECT_EQ(host.amount(), 5);
  EXPECT_EQ(host.getProperty("amount").toInt32(), 5);
  host.setProperty("baseField", PhVariant(8));
  EXPECT_EQ(host.baseField, 8);
  EXPECT_EQ(host.invoke("addTo", {PhVariant(2)}).toInt32(), 7);
}

TEST(PhRegistrationTest, AnOverloadIsNamedByItsSignature) {
  RegisteredHost host;
  EXPECT_EQ(host.invoke("describe").toString(), "nothing");
  EXPECT_EQ(host.invoke("describe", {PhVariant(3)}).toString(), "3");
  EXPECT_EQ(
      host.invoke("describe", {PhVariant(std::string("text"))}).toString(),
      "text");
  // What is derived from the parameter's type fits it, as in C++.
  EXPECT_EQ(
      host.invoke("describe", {PhVariant(std::make_shared<RegisteredHost>())})
          .toString(),
      "an object");
  host.setProperty("label", PhVariant(std::string("named")));
  EXPECT_EQ(host.getProperty("label").toString(), "named");

  PhTypeInfo *type = PhTypeRegistry::getType<RegisteredHost>();
  EXPECT_EQ(type->findProperty("label")->meta(PhMeta::Description),
            "What it is called");
}

TEST(PhRegistrationTest, AMemberVariableCanBeReadOnly) {
  RegisteredHost host;
  EXPECT_EQ(host.getProperty("fixed").toInt32(), 9);
  EXPECT_EQ(host.getProperty("shownField").toInt32(), 3);
  EXPECT_EQ(host.getProperty("quiet").toInt32(), 4);
  PhTypeInfo *type = PhTypeRegistry::getType<RegisteredHost>();
  EXPECT_TRUE(type->findProperty("shownField")->isReadOnly());
}

TEST(PhRegistrationTest, AFixedArrayIsAListThatMayBeShorter) {
  RegisteredHost host;
  const auto held = host.getProperty("weights").getAs<std::vector<float>>();
  ASSERT_TRUE(held);
  EXPECT_EQ(*held, (std::vector<float>{1.0f, 2.0f, 3.0f}));

  host.setProperty("weights", listOf({4.0, 5.0}));
  EXPECT_EQ(host.weights(), (std::array<float, 3>{4.0f, 5.0f, 0.0f}));

  EXPECT_THROW(host.setProperty("weights", listOf({1.0, 2.0, 3.0, 4.0})),
               std::runtime_error);
  EXPECT_EQ(host.weights(), (std::array<float, 3>{4.0f, 5.0f, 0.0f}));

  host.setProperty("pair", listOf({7.0, 8.0}));
  EXPECT_EQ(host.pair, (std::array<int, 2>{7, 8}));
}

// Said by the type alone: saved by id and picked in the panel, where a pointer
// only lends what the owner holds.
TEST(PhRegistrationTest, AReferenceSaysWhatItRefersTo) {
  PhTypeInfo *type = PhTypeRegistry::getType<RegisteredHost>();
  PhTypeInfo *object = PhTypeRegistry::getType<PhObject>();
  EXPECT_EQ(type->findProperty("one")->refType(), object);
  EXPECT_EQ(type->findProperty("one")->elementRefType(), nullptr);
  EXPECT_EQ(type->findProperty("several")->refType(), nullptr);
  EXPECT_EQ(type->findProperty("several")->elementRefType(), object);
  EXPECT_EQ(type->findProperty("named")->elementRefType(), object);
  EXPECT_EQ(type->findProperty("lent")->refType(), nullptr);
  EXPECT_EQ(type->findProperty("lentList")->elementRefType(), nullptr);
  EXPECT_EQ(type->findProperty("pair")->elementRefType(), nullptr);
}

// A key carries the type of what it says, so another one does not compile.
template <typename Key, typename... Value>
concept Stated =
    requires(PhMetadataHolder &holder, const Key &key, const Value &...value) {
      holder.setMeta(key, value...);
    };
static_assert(Stated<PhMetaKey<double>, int>);
static_assert(!Stated<PhMetaKey<double>, const char *>);
static_assert(!Stated<PhMetaKey<double>>);
static_assert(Stated<PhMetaFlag>);
static_assert(!Stated<PhMetaFlag, bool>);

// A script states its hints by name, in whatever type it wrote them.
TEST(PhRegistrationTest, AHintOfAnotherTypeReadsAsNotStated) {
  PhMetadataHolder holder;
  holder.setMetadata(PhMeta::Max.name, 180);
  EXPECT_DOUBLE_EQ(holder.meta(PhMeta::Max), 180.0);
  holder.setMetadata(PhMeta::EditorVisible.name, std::string("never"));
  EXPECT_TRUE(holder.meta(PhMeta::EditorVisible));
  holder.setMetadata(PhMeta::Transient.name, false);
  EXPECT_FALSE(holder.meta(PhMeta::Transient));
}

// Whose a block is: the application's runs where it stands, a plugin's waits
// for the plugin to be let in and is taken back when it goes.
namespace {

struct OwnedPart {
  int size = 0;
};
struct OwnedWhole {
  OwnedPart part;
  int size = 0;
};
int owned() { return 1; }

void declarePart() {
  PhType<OwnedPart>("OwnedPart")
      .module("Owned.Parts")
      .property("size", &OwnedPart::size);
}
void declareWhole() {
  PhType<OwnedWhole>("OwnedWhole")
      .module("Owned")
      .property("part", &OwnedWhole::part)
      .property("size", &OwnedWhole::size);
  PhModule("Owned").function("owned", &owned).constant("ONE", 1);
  PhModule("Owned").type<OwnedPart>();
}

std::unique_ptr<PhRegistrationBlock> keep(const std::string &owner,
                                          PhRegistrationBlock::Function block) {
  PhRegistrationBlock::Scope scope(owner);
  return std::make_unique<PhRegistrationBlock>(block);
}

} // namespace

TEST(PhRegistrationTest, AnOwnersBlocksRunWhenItIsLetInAndGoWithIt) {
  const size_t before = PhTypeRegistry::typeCount();
  const auto block = keep("First", &declareWhole);
  EXPECT_EQ(PhTypeRegistry::findType("OwnedWhole"), nullptr);

  for (int round = 0; round < 2; ++round) {
    EXPECT_EQ(PhRegistrationBlock::run("First"), "");
    // Already in force.
    EXPECT_EQ(PhRegistrationBlock::run("First"), "");
    const PhTypeInfo *whole = PhTypeRegistry::findType("OwnedWhole");
    ASSERT_NE(whole, nullptr);
    EXPECT_EQ(whole->owner(), "First");
    EXPECT_EQ(whole->propertyCount(), 2u);
    EXPECT_EQ(PhTypeRegistry::findModule("Owned")->functions().size(), 1u);
    EXPECT_TRUE(PhRegistrationBlock::currentOwner().empty());

    PhRegistrationBlock::withdraw("First");
    EXPECT_EQ(PhTypeRegistry::typeCount(), before);
    EXPECT_EQ(PhTypeRegistry::findModule("Owned"), nullptr);
  }
}

// What one only reached, a type it names, is the one's that declares it, and
// what both put in a module leaves with each.
TEST(PhRegistrationTest, WhatTwoOwnersShareIsTheDeclaringOnes) {
  const auto whole = keep("First", &declareWhole);
  const auto part = keep("Second", &declarePart);
  EXPECT_EQ(PhRegistrationBlock::run("First"), "");
  EXPECT_EQ(PhTypeRegistry::getType<OwnedPart>()->owner(), "First");

  EXPECT_EQ(PhRegistrationBlock::run("Second"), "");
  EXPECT_EQ(PhTypeRegistry::getType<OwnedPart>()->owner(), "Second");
  ASSERT_NE(PhTypeRegistry::findModule("Owned.Parts"), nullptr);

  PhRegistrationBlock::withdraw("Second");
  EXPECT_EQ(PhTypeRegistry::getType<OwnedPart>(), nullptr);
  EXPECT_EQ(PhTypeRegistry::findModule("Owned.Parts"), nullptr);
  ASSERT_NE(PhTypeRegistry::findModule("Owned"), nullptr);
  EXPECT_TRUE(PhTypeRegistry::findModule("Owned")->submodules().empty());

  PhRegistrationBlock::withdraw("First");
  EXPECT_EQ(PhTypeRegistry::findModule("Owned"), nullptr);
}

// A type is one owner's: the second to declare it is let in with nothing.
TEST(PhRegistrationTest, WhatAnotherAlreadyDeclaredIsRefused) {
  const size_t before = PhTypeRegistry::typeCount();
  const auto first = keep("First", &declarePart);
  ASSERT_EQ(PhRegistrationBlock::run("First"), "");
  const size_t declared = PhTypeRegistry::typeCount();

  // The same C++ type, under any name. What came before it goes again.
  const auto second = keep("Second", [] {
    declareWhole();
    PhType<OwnedPart>("AnotherPart").property("more", &OwnedPart::size);
  });
  EXPECT_EQ(PhRegistrationBlock::run("Second"),
            "it registers AnotherPart, which First already has");
  EXPECT_TRUE(PhRegistrationBlock::currentOwner().empty());
  EXPECT_EQ(PhTypeRegistry::typeCount(), declared);
  EXPECT_EQ(PhTypeRegistry::findModule("Owned")->functions().size(), 0u);
  EXPECT_EQ(PhTypeRegistry::getType<OwnedPart>()->propertyCount(), 1u);

  // Another C++ type under a name that is taken: a file could mean either.
  const auto third = keep("Third", [] { PhType<OwnedWhole>("OwnedPart"); });
  EXPECT_EQ(PhRegistrationBlock::run("Third"),
            "it registers OwnedPart, which First already has");
  // The engine's own, and an enum.
  const auto fourth = keep("Fourth", [] { PhType<PhObject>("Object"); });
  EXPECT_EQ(PhRegistrationBlock::run("Fourth"),
            "it registers Object, which the engine already has");
  const auto fifth = keep("Fifth", [] { PhEnum<PhKey>("Key"); });
  EXPECT_EQ(PhRegistrationBlock::run("Fifth"),
            "it registers Key, which the engine already has");
  EXPECT_EQ(PhTypeRegistry::typeCount(), declared);

  // Free again once the first has gone.
  PhRegistrationBlock::withdraw("First");
  EXPECT_EQ(PhRegistrationBlock::run("Third"), "");
  PhRegistrationBlock::withdraw("Third");
  EXPECT_EQ(PhTypeRegistry::typeCount(), before);
}

// The library was really unmapped, or another build of the plugin came.
TEST(PhRegistrationTest, ABlockThatIsGoneIsNotRun) {
  keep("First", &declareWhole).reset();
  EXPECT_EQ(PhRegistrationBlock::run("First"), "");
  EXPECT_EQ(PhTypeRegistry::findType("OwnedWhole"), nullptr);

  const auto former = keep("First", &declareWhole);
  const auto latter = keep("First", &declarePart);
  EXPECT_EQ(PhRegistrationBlock::run("First"), "");
  EXPECT_EQ(PhTypeRegistry::findType("OwnedWhole"), nullptr);
  EXPECT_NE(PhTypeRegistry::findType("OwnedPart"), nullptr);
  PhRegistrationBlock::withdraw("First");
}
