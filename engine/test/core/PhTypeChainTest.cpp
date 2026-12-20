#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeHandlerRegistry.hpp>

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
      .type_meta(kKind, "base")
      .type_meta(kOnBase, "yes")
      .type_meta(kFlag);
  PhType<ChainMixin>("ChainMixin").constructor<>().type_meta(kKind, "mixin");
  PhType<ChainMiddle>("ChainMiddle")
      .constructor<>()
      .base_class<ChainBase>()
      .type_meta(kKind, "middle");
  PhType<ChainLeaf>("ChainLeaf")
      .constructor<>()
      .base_class<ChainMiddle>()
      .base_class<ChainMixin>();
  PhType<ChainUnrelated>("ChainUnrelated").constructor<>();
}

TEST(PhTypeChainTest, WalksSelfThenBasesNearestFirst) {
  std::vector<std::string> visited;
  PhTypeChain::walk("ChainLeaf", [&](PhTypeInfo *t) {
    visited.push_back(t->name());
    return false;
  });
  ASSERT_EQ(visited.size(), 4u);
  EXPECT_EQ(visited[0], "ChainLeaf");
  // Both direct bases precede the grandparent.
  EXPECT_TRUE(visited[1] == "ChainMiddle" || visited[1] == "ChainMixin");
  EXPECT_TRUE(visited[2] == "ChainMiddle" || visited[2] == "ChainMixin");
  EXPECT_NE(visited[1], visited[2]);
  EXPECT_EQ(visited[3], "ChainBase");
}

TEST(PhTypeChainTest, WalkStopsWhenVisitorReturnsTrue) {
  int count = 0;
  PhTypeChain::walk("ChainLeaf", [&](PhTypeInfo *) {
    ++count;
    return true;
  });
  EXPECT_EQ(count, 1);
}

TEST(PhTypeChainTest, WalkToleratesUnknownType) {
  int count = 0;
  PhTypeChain::walk("NoSuchType", [&](PhTypeInfo *) {
    ++count;
    return false;
  });
  EXPECT_EQ(count, 0);
}

TEST(PhTypeChainTest, MetadataComesFromNearestDeclaringType) {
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

TEST(PhTypeChainTest, AKeySaysWhatItIsWhenNothingDoes) {
  const PhTypeInfo *unrelated = PhTypeRegistry::findType("ChainUnrelated");
  EXPECT_EQ(unrelated->inheritedMeta(kKind), "none");
  EXPECT_TRUE(unrelated->inheritedMeta(kOnByDefault));
  EXPECT_FALSE(unrelated->inheritedMeta(kFlag));
}

TEST(PhTypeChainTest, DerivesFrom) {
  EXPECT_TRUE(PhTypeChain::derivesFrom("ChainLeaf", "ChainBase"));
  EXPECT_TRUE(PhTypeChain::derivesFrom("ChainLeaf", "ChainMixin"));
  // A type counts as deriving from itself.
  EXPECT_TRUE(PhTypeChain::derivesFrom("ChainBase", "ChainBase"));
  EXPECT_FALSE(PhTypeChain::derivesFrom("ChainUnrelated", "ChainBase"));
  EXPECT_FALSE(PhTypeChain::derivesFrom("NoSuchType", "ChainBase"));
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
  EXPECT_TRUE(registry.isBound("ChainMiddle"));
  EXPECT_FALSE(registry.isBound("ChainLeaf"));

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
