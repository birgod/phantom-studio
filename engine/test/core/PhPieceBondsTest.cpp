#include <core/PhBreakPattern.hpp>
#include <core/PhMeshRebuild.hpp>
#include <core/PhPieceBonds.hpp>
#include <core/PhPrimitiveMesh3d.hpp>

#include <chrono>
#include <cstdio>
#include <memory>
#include <numeric>
#include <vector>

#include <gtest/gtest.h>

// Which pieces touch, and which of them a blow parts.
namespace {

using Piece = PhPieceBonds::Piece;

Piece pieceOf(const std::shared_ptr<PhMesh3d> &mesh,
              const PhVector3f &at = {0.0f, 0.0f, 0.0f}) {
  Piece piece;
  const auto *index =
      reinterpret_cast<const uint32_t *>(mesh->indexData().data());
  for (uint32_t i = 0; i < mesh->indexCount(); ++i)
    piece.corners.push_back(mesh->vertices()[index[i]].position + at);
  return piece;
}

// 1 m cubes side by side along x, `gap` between them.
std::vector<Piece> row(int count, float gap = 0.0f) {
  const auto cube = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  std::vector<Piece> pieces;
  for (int i = 0; i < count; ++i)
    pieces.push_back(
        pieceOf(cube, {static_cast<float>(i) * (1.0f + gap), 0.0f, 0.0f}));
  return pieces;
}

std::vector<uint32_t> all(size_t count) {
  std::vector<uint32_t> pieces(count);
  std::iota(pieces.begin(), pieces.end(), 0u);
  return pieces;
}

} // namespace

TEST(PhPieceBonds, OnlyWhatTouchesIsBound) {
  const PhPieceBonds near(row(5), 0.01f);
  ASSERT_EQ(near.bonds().size(), 4u);
  for (uint32_t i = 0; i < 4; ++i)
    EXPECT_EQ(near.bonds()[i], (PhPieceBonds::Bond{i, i + 1}));
  EXPECT_EQ(PhPieceBonds(row(5, 0.005f), 0.01f).bonds().size(), 4u);
  EXPECT_EQ(PhPieceBonds(row(5, 0.02f), 0.01f).bonds().size(), 0u);

  // By an edge alone they do not.
  const auto cube = PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  const std::vector<Piece> corner{pieceOf(cube), pieceOf(cube, {1, 1, 0})};
  EXPECT_EQ(PhPieceBonds(corner, 0.01f).bonds().size(), 0u);
  // A small one on the side of a large one does.
  const std::vector<Piece> small{
      pieceOf(PhPrimitiveMesh3d::makeBoxGeometry(20, 1, 20)),
      pieceOf(PhPrimitiveMesh3d::makeBoxGeometry(0.1f, 0.1f, 0.1f),
              {3.3f, 0.55f, 1.7f})};
  EXPECT_EQ(PhPieceBonds(small, 0.01f).bonds().size(), 1u);
}

TEST(PhPieceBonds, ABlowIsFeltLessFartherOff) {
  const auto broken = [](float impulse, float spread) {
    PhPieceBonds bonds(row(9), 0.01f);
    const PhPieceBonds::Blow blow{4, impulse};
    bonds.strike({&blow, 1}, 10.0f, spread);
    return 8 - bonds.bonds().size();
  };
  EXPECT_EQ(broken(9.0f, 0.5f), 0u);
  EXPECT_EQ(broken(11.0f, 0.5f), 2u);
  EXPECT_EQ(broken(21.0f, 0.5f), 4u);
  EXPECT_EQ(broken(41.0f, 0.5f), 6u);
  EXPECT_EQ(broken(1000.0f, 0.0f), 2u);
  EXPECT_EQ(broken(11.0f, 1.0f), 8u);

  // Two on one piece are felt together.
  PhPieceBonds bonds(row(3), 0.01f);
  const PhPieceBonds::Blow blows[]{{0, 6.0f}, {0, 6.0f}};
  EXPECT_TRUE(bonds.strike(blows, 10.0f, 0.0f));
  const auto lumps = bonds.lumps(all(3));
  ASSERT_EQ(lumps.size(), 2u);
  EXPECT_EQ(lumps[0], (std::vector<uint32_t>{0}));
  EXPECT_EQ(lumps[1], (std::vector<uint32_t>{1, 2}));
}

TEST(PhPieceBonds, APieceKnowsItsMiddleAndHowFarItIs) {
  PhVector3f middle;
  const Piece piece = row(3)[2];
  EXPECT_NEAR(piece.volume(middle), 1.0f, 1e-5f);
  EXPECT_NEAR(middle.x(), 2.0f, 1e-5f);
  EXPECT_NEAR(piece.distance({4.5f, 0.0f, 0.0f}), 2.0f, 1e-5f);
  EXPECT_NEAR(piece.distance({2.0f, 0.4f, 0.0f}), 0.1f, 1e-5f);
  // Open, it is its box.
  EXPECT_NEAR(
      pieceOf(PhPrimitiveMesh3d::makePlaneGeometry(2, 2)).volume(middle), 0.0f,
      1e-5f);
}

// All that is broken still hangs together, however it was broken.
TEST(PhPieceBonds, WhatIsBrokenIsWhole) {
  const auto pane = PhPrimitiveMesh3d::makeBoxGeometry(2, 1.4f, 0.02f);
  for (const PhBreakKind kind :
       {PhBreakKind::Even, PhBreakKind::Impact, PhBreakKind::Glass,
        PhBreakKind::Wood, PhBreakKind::Bricks}) {
    SCOPED_TRACE(static_cast<int>(kind));
    PhBreakPattern pattern;
    pattern.kind = kind;
    pattern.count = 120;
    PhMeshRebuild::Break how;
    std::vector<Piece> pieces;
    for (const auto &mesh :
         PhMeshRebuild::fracture(pane, pattern.cellsOn(pane, 1000), how))
      pieces.push_back(pieceOf(mesh));
    ASSERT_GT(pieces.size(), 50u);
    const auto from = std::chrono::steady_clock::now();
    const PhPieceBonds bonds(pieces, 0.001f);
    std::printf("  %zu pieces, %zu bonds in %.2f ms\n", pieces.size(),
                bonds.bonds().size(),
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - from)
                    .count());
    EXPECT_EQ(bonds.lumps(all(pieces.size())).size(), 1u);
    EXPECT_LT(bonds.bonds().size(), pieces.size() * 5);
  }
}
