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

PH_REGISTRATION {
  PhType<ChainBase>("ChainBase")
      .constructor<>()
      .type_meta("chainKind", "base")
      .type_meta("chainOnlyOnBase", "yes")
      .type_meta("chainFlag", true);
  PhType<ChainMixin>("ChainMixin")
      .constructor<>()
      .type_meta("chainKind", "mixin");
  PhType<ChainMiddle>("ChainMiddle")
      .constructor<>()
      .base_class<ChainBase>()
      .type_meta("chainKind", "middle");
  PhType<ChainLeaf>("ChainLeaf")
      .constructor<>()
      .base_class<ChainMiddle>()
      .base_class<ChainMixin>();
  PhType<ChainUnrelated>("ChainUnrelated").constructor<>();
}

TEST(PhTypeChainTest, WalksSelfThenBasesNearestFirst) {
  std::vector<std::string> visited;
  PhTypeChain::walk("ChainLeaf", [&](PhTypeInfo *t) {
    visited.push_back(t->getName());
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
  // Declared on the type itself.
  EXPECT_EQ(PhTypeChain::metadataString("ChainMiddle", "chainKind"), "middle");
  // Leaf declares none: the nearest base that does wins over the grandparent.
  EXPECT_EQ(PhTypeChain::metadataString("ChainLeaf", "chainKind"), "middle");
  // Only the grandparent declares this one.
  EXPECT_EQ(PhTypeChain::metadataString("ChainLeaf", "chainOnlyOnBase"), "yes");
}

TEST(PhTypeChainTest, MetadataFallbacks) {
  EXPECT_EQ(PhTypeChain::metadataString("ChainLeaf", "missingKey", "fallback"),
            "fallback");
  EXPECT_EQ(PhTypeChain::metadataString("NoSuchType", "chainKind", "fallback"),
            "fallback");
  EXPECT_TRUE(PhTypeChain::metadataBool("ChainLeaf", "chainFlag", false));
  EXPECT_TRUE(PhTypeChain::metadataBool("ChainLeaf", "missingFlag", true));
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
