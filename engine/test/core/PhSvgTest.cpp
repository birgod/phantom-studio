#include <codec/vector/PhSvg.hpp>
#include <core/PhImage.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include <gtest/gtest.h>

// SVG as drawing programs and icon sets write it, by what is where in the
// picture it is read to.
namespace {

std::string svg(const std::string &inner,
                const std::string &attributes = "viewBox=\"0 0 100 100\"") {
  return "<svg xmlns=\"http://www.w3.org/2000/svg\" "
         "xmlns:xlink=\"http://www.w3.org/1999/xlink\" " +
         attributes + ">" + inner + "</svg>";
}

// Of the topmost shape at a place; no opacity where there is none.
PhColor at(const PhVectorPicture &picture, float x, float y) {
  PhColor color(0.0f, 0.0f, 0.0f, 0.0f);
  for (const auto &shape : picture.shapes)
    if (PhOutlines::Inside(shape.outlines).contains({x, y}))
      color = shape.paint.colorAt({x, y});
  return color;
}

void expectColor(const PhColor &color, float r, float g, float b,
                 float a = 1.0f) {
  EXPECT_NEAR(color.r, r, 0.01f);
  EXPECT_NEAR(color.g, g, 0.01f);
  EXPECT_NEAR(color.b, b, 0.01f);
  EXPECT_NEAR(color.a, a, 0.01f);
}

} // namespace

TEST(PhSvgTest, ShapesAndLinesInTheirColours) {
  const auto read = PhSvg::read(
      svg("<rect x='10' y='10' width='30' height='30' fill='#f00'/>"
          "<circle cx='70' cy='30' r='15' fill='lime'/>"
          "<path d='M10 80H90' stroke='blue' stroke-width='10' fill='none'/>",
          "width='200' height='100' viewBox='0 0 200 100'"));
  ASSERT_TRUE(read.picture) << read.error;
  EXPECT_TRUE(read.leftOut.empty());
  EXPECT_NEAR(read.picture->size.x(), 200.0f, 1e-3f);
  EXPECT_NEAR(read.picture->size.y(), 100.0f, 1e-3f);
  expectColor(at(*read.picture, 25, 25), 1, 0, 0);
  expectColor(at(*read.picture, 70, 30), 0, 1, 0);
  expectColor(at(*read.picture, 50, 83), 0, 0, 1);
  expectColor(at(*read.picture, 50, 50), 0, 0, 0, 0);
  EXPECT_EQ(at(*read.picture, 50, 86).a, 0.0f);
}

TEST(PhSvgTest, StylesFromASheetAndFromWhatIsAround) {
  const auto read = PhSvg::read(
      svg("<style>.a{fill:#00f} #b{fill:lime} rect{fill:red}</style>"
          "<rect width='10' height='10'/>"
          "<rect class='a' x='20' width='10' height='10'/>"
          "<rect class='a' id='b' x='40' width='10' height='10'/>"
          "<g style='color:#f0f' fill='currentColor'>"
          "<circle cx='65' cy='5' r='5'/></g>"));
  ASSERT_TRUE(read.picture) << read.error;
  expectColor(at(*read.picture, 5, 5), 1, 0, 0);
  expectColor(at(*read.picture, 25, 5), 0, 0, 1);
  expectColor(at(*read.picture, 45, 5), 0, 1, 0);
  expectColor(at(*read.picture, 65, 5), 1, 0, 1);
}

TEST(PhSvgTest, WhatIsUsedAgainIsThereAgain) {
  const auto read =
      PhSvg::read(svg("<defs><rect id='r' width='10' height='10'/>"
                      "<symbol id='s' viewBox='0 0 1 1'>"
                      "<rect width='1' height='1'/></symbol></defs>"
                      "<use xlink:href='#r' x='20' y='30' fill='red'/>"
                      "<use href='#s' x='50' y='50' width='40' height='40' "
                      "fill='blue'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  EXPECT_EQ(at(*read.picture, 5, 5).a, 0.0f);
  expectColor(at(*read.picture, 25, 35), 1, 0, 0);
  expectColor(at(*read.picture, 85, 85), 0, 0, 1);
}

TEST(PhSvgTest, OneThatUsesItselfComesToAnEnd) {
  const auto read =
      PhSvg::read(svg("<g id='a'><rect width='9' height='9'/>"
                      "<use href='#b'/></g><g id='b'><use href='#a'/>"
                      "<use href='#a'/></g>"));
  EXPECT_TRUE(read.picture || !read.error.empty());
}

TEST(PhSvgTest, GradientsWithTheirStopsFromAnother) {
  const auto read =
      PhSvg::read(svg("<defs><linearGradient id='stops'><stop offset='0' "
                      "stop-color='red'/><stop offset='1' stop-color='blue'/>"
                      "</linearGradient><linearGradient id='g' href='#stops' "
                      "gradientUnits='userSpaceOnUse' x1='0' x2='100'/>"
                      "<radialGradient id='o' xlink:href='#stops'/></defs>"
                      "<rect width='100' height='40' fill='url(#g)'/>"
                      "<rect y='50' width='50' height='50' fill='url(#o)'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  expectColor(at(*read.picture, 25, 20), 0.75f, 0, 0.25f);
  expectColor(at(*read.picture, 25, 75), 1, 0, 0);
  EXPECT_GT(at(*read.picture, 48, 75).b, 0.8f);
}

TEST(PhSvgTest, OpacityOfAllThatIsAround) {
  const auto read =
      PhSvg::read(svg("<g opacity='.5'><rect width='50' height='50' fill='red' "
                      "fill-opacity='.5'/></g>"));
  ASSERT_TRUE(read.picture) << read.error;
  expectColor(at(*read.picture, 20, 20), 1, 0, 0, 0.25f);
}

TEST(PhSvgTest, NothingReachesOverThePage) {
  const auto read =
      PhSvg::read(svg("<circle cx='100' cy='50' r='40'/>"
                      "<rect x='-500' y='90' width='2000' height='5'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  for (const auto &shape : read.picture->shapes)
    for (const auto &outline : shape.outlines)
      for (const PhVector2f &point : outline) {
        ASSERT_GE(point.x(), -0.01f);
        ASSERT_LE(point.x(), 100.01f);
      }
}

TEST(PhSvgTest, KeepsTheWaysThatLinesWereDrawn) {
  const auto read = PhSvg::read(
      svg("<path d='M10 10H90V40' stroke='red' stroke-width='6' fill='none'/>"
          "<path d='M20 50H80V70H20Z' stroke='red' fill='blue'/>"
          "<path d='M0 90H60' stroke='red' stroke-dasharray='10 20'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  const auto &shapes = read.picture->shapes;
  ASSERT_EQ(shapes.size(), 4u);
  ASSERT_EQ(shapes[0].ways.size(), 1u);
  EXPECT_FALSE(shapes[0].edged);
  EXPECT_FALSE(shapes[0].ways[0].closed);
  ASSERT_EQ(shapes[0].ways[0].points.size(), 3u);
  EXPECT_NEAR(shapes[0].ways[0].points[1].x(), 90.0f, 1e-3f);
  EXPECT_NEAR(shapes[0].ways[0].points[1].y(), 10.0f, 1e-3f);
  // Filled, and then the line around it.
  EXPECT_TRUE(shapes[1].edged);
  EXPECT_TRUE(shapes[1].ways.empty());
  ASSERT_EQ(shapes[2].ways.size(), 1u);
  EXPECT_TRUE(shapes[2].ways[0].closed);
  EXPECT_EQ(shapes[2].ways[0].points.size(), 4u);
  EXPECT_EQ(shapes[3].ways.size(), 2u);
}

TEST(PhSvgTest, AWayEndsWhereThePageDoes) {
  const auto read =
      PhSvg::read(svg("<path d='M50 50H150V80H50' stroke='red' fill='none'/>"
                      "<path d='M50 20H150V-20H50Z' stroke='red' fill='none'/>"
                      "<path d='M150 0V90' stroke='red' fill='none'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  const auto &shapes = read.picture->shapes;
  ASSERT_EQ(shapes.size(), 2u);
  // It goes out and comes back in.
  ASSERT_EQ(shapes[0].ways.size(), 2u);
  EXPECT_NEAR(shapes[0].ways[0].points.back().x(), 100.0f, 1e-3f);
  EXPECT_NEAR(shapes[0].ways[1].points.front().x(), 100.0f, 1e-3f);
  EXPECT_NEAR(shapes[0].ways[1].points.back().x(), 50.0f, 1e-3f);
  // And one that goes round is in one piece where it was begun.
  ASSERT_EQ(shapes[1].ways.size(), 1u);
  EXPECT_FALSE(shapes[1].ways[0].closed);
  EXPECT_EQ(shapes[1].ways[0].points.size(), 3u);
}

TEST(PhSvgTest, SaysWhatIsLeftOut) {
  const auto read =
      PhSvg::read(svg("<text>Hi</text><image width='9' height='9'/>"
                      "<rect width='50' height='50'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  EXPECT_EQ(read.picture->shapes.size(), 1u);
  EXPECT_TRUE((std::ranges::count(read.leftOut, "text") > 0));
  EXPECT_TRUE((std::ranges::count(read.leftOut, "pictures") > 0));
}

// As Cairo writes an opacity, and icons with it.
TEST(PhSvgTest, AMaskThatFadesAllAlikeIsAnOpacity) {
  const auto read = PhSvg::read(
      svg("<defs><filter id='alpha'/><mask id='m'><g filter='url(#alpha)'>"
          "<rect width='100' height='100' style='fill:#000;"
          "fill-opacity:.25'/></g></mask>"
          "<mask id='short'><g filter='url(#alpha)'>"
          "<path d='M0 0h100v100H0z' fill-opacity='.5'/></g></mask>"
          "<mask id='white'><rect width='100%' height='100%' fill='#fff'/>"
          "</mask></defs>"
          "<g mask='url(#m)'><rect width='10' height='10'/></g>"
          "<rect x='20' width='10' height='10' mask='url(#short)'/>"
          "<rect x='40' width='10' height='10' mask='url(#white)'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  EXPECT_TRUE(read.leftOut.empty());
  EXPECT_NEAR(at(*read.picture, 5, 5).a, 0.25f, 0.01f);
  EXPECT_NEAR(at(*read.picture, 25, 5).a, 0.5f, 0.01f);
  EXPECT_NEAR(at(*read.picture, 45, 5).a, 1.0f, 0.01f);

  const auto other = PhSvg::read(
      svg("<mask id='m'><rect width='50' height='100' fill='#fff'/></mask>"
          "<rect width='100' height='10' mask='url(#m)'/>"));
  EXPECT_TRUE(std::ranges::count(other.leftOut, "masks") > 0);
}

TEST(PhSvgTest, SaysWhyItCannotBeRead) {
  for (const char *text : {"", "no svg", "<svg><rect></svg>", "<html/>"}) {
    const auto read = PhSvg::read(text);
    EXPECT_FALSE(read.picture) << text;
    EXPECT_FALSE(read.error.empty()) << text;
    EXPECT_FALSE(PhSvg::image(text, 64)) << text;
  }
}

TEST(PhSvgTest, AThumbnailKeepsItsSides) {
  const auto image =
      PhSvg::image(svg("<rect width='200' height='100' fill='red'/>",
                       "viewBox='0 0 200 100'"),
                   64);
  ASSERT_TRUE(image);
  EXPECT_EQ(image->width(), 64);
  EXPECT_EQ(image->height(), 32);
  EXPECT_NEAR(image->getPixel(30, 15).r, 1.0f, 0.01f);
}
