#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeHandlerRegistry.hpp>
#include <reflection/PhTypeInfo.hpp>

#include <string>

#include <gtest/gtest.h>

// Base <- Middle <- Leaf, plus a Mixin that Leaf also inherits, so the
// nearest-first ordering is observable under multiple inheritance.
class ChainBase {
public:
  virtual ~ChainBase() = default;
};
class ChainMixin {
public:
  virtual ~ChainMixin() = default;
};
class ChainMiddle : public ChainBase {};
class ChainLeaf : public ChainMiddle, public ChainMixin {};
class ChainNamed : public ChainBase {};
class ChainUnrelated {
public:
  virtual ~ChainUnrelated() = default;
};

inline constexpr PhMetaKey<std::string> kKind{"chainKind", "none"};
inline constexpr PhMetaKey<std::string> kOnBase{"chainOnlyOnBase"};
inline constexpr PhMetaFlag kFlag{"chainFlag"};
inline constexpr PhMetaKey<bool> kOnByDefault{"chainOnByDefault", true};

PH_REGISTRATION {
  PhType<ChainBase>("ChainBase")
      .constructor<>()
      .typeMeta(kKind, "base")
      .typeMeta(kOnBase, "yes")
      .typeMeta(kFlag);
  PhType<ChainMixin>("ChainMixin").constructor<>().typeMeta(kKind, "mixin");
  PhType<ChainMiddle>("ChainMiddle")
      .constructor<>()
      .base<ChainBase>()
      .typeMeta(kKind, "middle");
  PhType<ChainLeaf>("ChainLeaf")
      .constructor<>()
      .base<ChainMiddle>()
      .base<ChainMixin>();
  PhType<ChainNamed>("ChainNamed")
      .constructor<>()
      .base<ChainBase>()
      .typeMeta(PhMeta::OfferedByName);
  PhType<ChainUnrelated>("ChainUnrelated").constructor<>();
}

namespace {
PhTypeInfo *typeOf(std::string_view name) {
  return PhTypeRegistry::findType(name);
}
std::vector<std::string> lineageOf(std::string_view name) {
  std::vector<std::string> names;
  for (const PhTypeInfo *each : typeOf(name)->lineage())
    names.push_back(each->name());
  return names;
}
} // namespace

TEST(PhTypeLineageTest, ATypeThenItsBasesNearestFirst) {
  // Both direct bases precede the grandparent.
  EXPECT_EQ(lineageOf("ChainLeaf"),
            (std::vector<std::string>{"ChainLeaf", "ChainMiddle", "ChainMixin",
                                      "ChainBase"}));
  EXPECT_EQ(lineageOf("ChainBase"), std::vector<std::string>{"ChainBase"});
}

// The mixin is not at the start of a leaf: a pointer left where it was would
// read the other base's object.
TEST(PhTypeLineageTest, CastingMovesThePointerToTheBase) {
  ChainLeaf leaf;
  const PhTypeInfo *type = typeOf("ChainLeaf");
  EXPECT_EQ(type->castTo(&leaf, type), &leaf);
  EXPECT_EQ(type->castTo(&leaf, typeOf("ChainMixin")),
            static_cast<ChainMixin *>(&leaf));
  EXPECT_NE(type->castTo(&leaf, typeOf("ChainMixin")),
            static_cast<void *>(&leaf));
  EXPECT_EQ(type->castTo(&leaf, typeOf("ChainBase")),
            static_cast<ChainBase *>(&leaf));
  EXPECT_EQ(type->castTo(&leaf, typeOf("ChainUnrelated")), nullptr);
  EXPECT_EQ(type->castTo(&leaf, nullptr), nullptr);
  EXPECT_EQ(type->castTo(nullptr, typeOf("ChainBase")), nullptr);
}

TEST(PhTypeLineageTest, AnObjectIsOfferedForItsBasesUnlessOnlyByName) {
  const PhTypeInfo *leaf = typeOf("ChainLeaf");
  EXPECT_TRUE(leaf->isOfferedFor(leaf));
  EXPECT_TRUE(leaf->isOfferedFor(typeOf("ChainBase")));
  EXPECT_FALSE(typeOf("ChainBase")->isOfferedFor(leaf));
  EXPECT_FALSE(leaf->isOfferedFor(nullptr));

  const PhTypeInfo *named = typeOf("ChainNamed");
  EXPECT_TRUE(named->isOfferedFor(named));
  EXPECT_FALSE(named->isOfferedFor(typeOf("ChainBase")));
}

// Both ends of the link go with the type: a base that still listed it would
// hand out a dead pointer.
TEST(PhTypeLineageTest, AForgottenTypeLeavesNeitherEndOfTheLink) {
  struct Gone : ChainMiddle {};
  PhTypeInfo *middle = typeOf("ChainMiddle");
  const auto below = [&] { return PhTypeRegistry::getAllDerivedTypes(middle); };
  const auto before = below();

  PhRegistrationBlock::Scope scope("Going");
  const PhRegistrationBlock registration(
      [] { PhType<Gone>("ChainGone").constructor<>().base<ChainMiddle>(); });
  ASSERT_EQ(PhRegistrationBlock::run("Going"), "");
  EXPECT_EQ(below().size(), before.size() + 1);
  EXPECT_TRUE(PhTypeRegistry::isDerivedFrom("ChainGone", "ChainBase"));

  PhRegistrationBlock::withdraw("Going");
  EXPECT_EQ(below(), before);
  EXPECT_FALSE(PhTypeRegistry::isDerivedFrom("ChainGone", "ChainBase"));
}

TEST(PhTypeLineageTest, MetadataComesFromNearestDeclaringType) {
  const PhTypeInfo *middle = PhTypeRegistry::findType("ChainMiddle");
  const PhTypeInfo *leaf = PhTypeRegistry::findType("ChainLeaf");
  // Declared on the type itself.
  EXPECT_EQ(middle->inheritedMeta(kKind), "middle");
  // Leaf declares none: the nearest base that does wins over the grandparent.
  EXPECT_EQ(leaf->inheritedMeta(kKind), "middle");
  // Only the grandparent declares these.
  EXPECT_EQ(leaf->inheritedMeta(kOnBase), "yes");
  EXPECT_TRUE(leaf->inheritedMeta(kFlag));
  // And the type alone says none of it.
  EXPECT_EQ(leaf->meta(kOnBase), "");
  EXPECT_FALSE(leaf->meta(kFlag));
}

TEST(PhTypeLineageTest, AKeySaysWhatItIsWhenNothingDoes) {
  const PhTypeInfo *unrelated = PhTypeRegistry::findType("ChainUnrelated");
  EXPECT_EQ(unrelated->inheritedMeta(kKind), "none");
  EXPECT_TRUE(unrelated->inheritedMeta(kOnByDefault));
  EXPECT_FALSE(unrelated->inheritedMeta(kFlag));
}

TEST(PhTypeLineageTest, DerivesFrom) {
  EXPECT_TRUE(PhTypeRegistry::isDerivedFrom("ChainLeaf", "ChainBase"));
  EXPECT_TRUE(PhTypeRegistry::isDerivedFrom("ChainLeaf", "ChainMixin"));
  // A type counts as deriving from itself.
  EXPECT_TRUE(PhTypeRegistry::isDerivedFrom("ChainBase", "ChainBase"));
  EXPECT_FALSE(PhTypeRegistry::isDerivedFrom("ChainUnrelated", "ChainBase"));
  EXPECT_FALSE(PhTypeRegistry::isDerivedFrom("NoSuchType", "ChainBase"));
  EXPECT_FALSE(PhTypeRegistry::isDerivedFrom("NoSuchType", "NoSuchType"));
  EXPECT_FALSE(typeOf("ChainLeaf")->isDerivedFrom(nullptr));
}

TEST(PhTypeHandlerRegistryTest, BaseBindingCoversSubclasses) {
  PhTypeHandlerRegistry<std::string> registry;
  registry.bind("ChainBase", "fromBase");

  ASSERT_NE(registry.find("ChainLeaf"), nullptr);
  EXPECT_EQ(*registry.find("ChainLeaf"), "fromBase");
  EXPECT_EQ(registry.find("ChainUnrelated"), nullptr);
  EXPECT_EQ(registry.find("NoSuchType"), nullptr);
  EXPECT_EQ(registry.find(""), nullptr);
}

TEST(PhTypeHandlerRegistryTest, NearestBindingWinsRegardlessOfOrder) {
  PhTypeHandlerRegistry<std::string> late;
  late.bind("ChainBase", "fromBase");
  late.bind("ChainMiddle", "fromMiddle");

  PhTypeHandlerRegistry<std::string> early;
  early.bind("ChainMiddle", "fromMiddle");
  early.bind("ChainBase", "fromBase");

  ASSERT_NE(late.find("ChainLeaf"), nullptr);
  ASSERT_NE(early.find("ChainLeaf"), nullptr);
  EXPECT_EQ(*late.find("ChainLeaf"), "fromMiddle");
  EXPECT_EQ(*early.find("ChainLeaf"), "fromMiddle");
}

TEST(PhTypeHandlerRegistryTest, ExactBindingWinsOverBase) {
  PhTypeHandlerRegistry<std::string> registry;
  registry.bind("ChainBase", "fromBase");
  registry.bind("ChainLeaf", "fromLeaf");
  ASSERT_NE(registry.find("ChainLeaf"), nullptr);
  EXPECT_EQ(*registry.find("ChainLeaf"), "fromLeaf");
}

TEST(PhTypeHandlerRegistryTest, UnbindAndClear) {
  PhTypeHandlerRegistry<std::string> registry;
  registry.bind("ChainMiddle", "fromMiddle");
  EXPECT_NE(registry.find("ChainLeaf"), nullptr);

  registry.unbind("ChainMiddle");
  EXPECT_EQ(registry.find("ChainLeaf"), nullptr);

  registry.bind("ChainBase", "fromBase");
  EXPECT_FALSE(registry.empty());
  registry.clear();
  EXPECT_TRUE(registry.empty());
}

TEST(PhTypeHandlerRegistryTest, BindsUnreflectedNamesExactly) {
  PhTypeHandlerRegistry<std::string> registry;
  registry.bind("notAReflectedType", "value");
  ASSERT_NE(registry.find("notAReflectedType"), nullptr);
  EXPECT_EQ(*registry.find("notAReflectedType"), "value");
}
