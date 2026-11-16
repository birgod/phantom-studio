#include "common/PhDragItem.hpp"

#include "PhEditor.hpp"
#include "PhEngine.hpp"

#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

// A drag carries one item or a selection's several; targets that make things
// take them all, and a slot that holds one value takes the first.

TEST(PhDragItemTest, OneItemIsWrittenAsItself) {
  const PhDragItem asset =
      PhDragItem::asset("assets/model.glb#mesh:0", "Mesh3dResource");
  EXPECT_EQ(asset.path, "assets/model.glb");
  EXPECT_EQ(asset.fragment, "mesh:0");

  const QString text = PhDragItem::describe(std::span(&asset, 1));
  EXPECT_FALSE(text.contains("items")) << "a lone item has no list around it";
  const PhDragItem back = PhDragItem::parse(text);
  EXPECT_EQ(back.path, asset.path);
  EXPECT_EQ(back.fragment, asset.fragment);
  EXPECT_EQ(back.typeName, asset.typeName);
}

TEST(PhDragItemTest, ASelectionComesBackInItsOrder) {
  const std::vector<PhDragItem> items{
      PhDragItem::asset("assets/b.png", "ImageTextureResource"),
      PhDragItem::asset("assets/a.png", "ImageTextureResource")};
  const QString text = PhDragItem::describe(items);

  const auto back = PhDragItem::parseAll(text);
  ASSERT_EQ(back.size(), 2u);
  EXPECT_EQ(back[0].path, "assets/b.png");
  EXPECT_EQ(back[1].path, "assets/a.png");
  EXPECT_EQ(PhDragItem::parse(text).path, "assets/b.png")
      << "a slot takes the first";
}

TEST(PhDragItemTest, WhatCannotBeReadIsLeftOut) {
  EXPECT_TRUE(PhDragItem::parseAll("not json").empty());
  EXPECT_FALSE(PhDragItem::parse("").isValid());
  const auto back = PhDragItem::parseAll(
      R"({"items":[{"kind":"asset","path":""},{"kind":"asset","path":"x"}]})");
  ASSERT_EQ(back.size(), 1u);
  EXPECT_EQ(back[0].path, "x");
}
