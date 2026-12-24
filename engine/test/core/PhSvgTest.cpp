#include <codec/vector/PhSvg.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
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

// What of a file a layer shows, and what of it not.
struct Shown {
  std::shared_ptr<const PhVectorPicture> picture;
  std::string error;
  std::vector<std::string> leftOut;
};
Shown shown(const std::string &text) {
  const auto read = PhSvg::read(text);
  Shown result{nullptr, read.error, read.leftOut};
  if (read.document)
    result.picture =
        std::make_shared<const PhVectorPicture>(read.document->picture());
  result.leftOut.insert(result.leftOut.end(), read.notInPicture.begin(),
                        read.notInPicture.end());
  return result;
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
  const auto read = shown(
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
  const auto read =
      shown(svg("<style>.a{fill:#00f} #b{fill:lime} rect{fill:red}</style>"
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
      shown(svg("<defs><rect id='r' width='10' height='10'/>"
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
  const auto read = shown(svg("<g id='a'><rect width='9' height='9'/>"
                              "<use href='#b'/></g><g id='b'><use href='#a'/>"
                              "<use href='#a'/></g>"));
  EXPECT_TRUE(read.picture || !read.error.empty());
}

TEST(PhSvgTest, GradientsWithTheirStopsFromAnother) {
  const auto read =
      shown(svg("<defs><linearGradient id='stops'><stop offset='0' "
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
      shown(svg("<g opacity='.5'><rect width='50' height='50' fill='red' "
                "fill-opacity='.5'/></g>"));
  ASSERT_TRUE(read.picture) << read.error;
  expectColor(at(*read.picture, 20, 20), 1, 0, 0, 0.25f);
}

TEST(PhSvgTest, NothingReachesOverThePage) {
  const auto read =
      shown(svg("<circle cx='100' cy='50' r='40'/>"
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
  const auto read = shown(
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
      shown(svg("<path d='M50 50H150V80H50' stroke='red' fill='none'/>"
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
  const auto read = shown(svg("<text>Hi</text><image width='9' height='9'/>"
                              "<rect width='50' height='50'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  EXPECT_EQ(read.picture->shapes.size(), 1u);
  EXPECT_TRUE((std::ranges::count(read.leftOut, "text") > 0));
  EXPECT_TRUE((std::ranges::count(read.leftOut, "pictures") > 0));
}

// As Cairo writes an opacity, and icons with it.
TEST(PhSvgTest, AMaskThatFadesAllAlikeIsAnOpacity) {
  const auto read = shown(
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

  const auto other = shown(
      svg("<mask id='m'><rect width='50' height='100' fill='#fff'/></mask>"
          "<rect width='100' height='10' mask='url(#m)'/>"));
  EXPECT_TRUE(std::ranges::count(other.leftOut, "masks") > 0);
}

TEST(PhSvgTest, SaysWhyItCannotBeRead) {
  for (const char *text : {"", "no svg", "<svg><rect></svg>", "<html/>"}) {
    const auto read = shown(text);
    EXPECT_FALSE(read.picture) << text;
    EXPECT_FALSE(read.error.empty()) << text;
  }
}

TEST(PhSvgTest, IsCutOutByAClip) {
  const auto read = shown(svg(
      "<defs><rect id='r' width='30' height='30'/>"
      "<clipPath id='c'><use href='#r'/>"
      "<circle cx='70' cy='70' r='20'/></clipPath>"
      "<clipPath id='half' clipPathUnits='objectBoundingBox'>"
      "<rect width='.5' height='1'/></clipPath></defs>"
      "<g clip-path='url(#c)'><rect width='100' height='100' fill='red'/>"
      "<path d='M0 20H100' stroke='blue' stroke-width='4'/></g>"
      "<rect x='40' y='0' width='40' height='10' clip-path='url(#half)'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  EXPECT_TRUE(read.leftOut.empty());
  expectColor(at(*read.picture, 10, 10), 1, 0, 0);
  expectColor(at(*read.picture, 70, 70), 1, 0, 0);
  expectColor(at(*read.picture, 10, 20), 0, 0, 1);
  EXPECT_EQ(at(*read.picture, 50, 45).a, 0.0f);
  EXPECT_EQ(at(*read.picture, 40, 20).a, 0.0f);
  EXPECT_EQ(at(*read.picture, 50, 5).a, 1.0f);
  EXPECT_EQ(at(*read.picture, 70, 5).a, 0.0f);
  // The way of the line ends with it.
  const auto &ways = read.picture->shapes[1].ways;
  ASSERT_EQ(ways.size(), 1u);
  EXPECT_NEAR(ways[0].points.back().x(), 30.0f, 1e-3f);
}

TEST(PhSvgTest, OneThatIsCutByItselfComesToAnEnd) {
  std::string clips;
  for (int i = 0; i < 40; ++i) {
    const std::string next = "'url(#c" + std::to_string(i + 1) + ")'";
    clips += "<clipPath id='c" + std::to_string(i) + "'>";
    for (int k = 0; k < 10; ++k)
      clips += "<rect width='9' height='9' clip-path=" + next + "/>";
    clips += "</clipPath>";
  }
  const auto read = shown(svg("<clipPath id='a' clip-path='url(#a)'>"
                              "<rect width='9' height='9'/></clipPath>" +
                              clips +
                              "<rect width='50' height='50' "
                              "clip-path='url(#a)'/>"
                              "<rect width='50' height='50' "
                              "clip-path='url(#c0)'/>"));
  EXPECT_TRUE(read.picture || !read.error.empty());
}

TEST(PhSvgTest, KeepsWhatItIsMadeOf) {
  const auto read = PhSvg::read(
      svg("<filter id='f'><feGaussianBlur stdDeviation='3 1'/></filter>"
          "<mask id='m'><circle cx='50' cy='50' r='40' fill='#888'/></mask>"
          "<g id='all' opacity='.5' transform='translate(5 6)'>"
          "<circle id='sun' cx='50' cy='50' r='10' fill='red' "
          "filter='url(#f)'/>"
          "<path id='line' d='M0 0C10 0 10 10 20 10' mask='url(#m)' "
          "stroke='blue' stroke-width='2' stroke-dasharray='4 2'/></g>"));
  ASSERT_TRUE(read.document) << read.error;
  EXPECT_TRUE(read.leftOut.empty());
  EXPECT_EQ(read.notInPicture, (std::vector<std::string>{"blur", "masks"}));
  ASSERT_EQ(read.document->root.children.size(), 1u);
  const auto &group = read.document->root.children[0];
  EXPECT_EQ(group.name, "all");
  EXPECT_NEAR(group.opacity, 0.5f, 1e-3f);
  EXPECT_NEAR(group.transform[5], 6.0f, 1e-3f);
  ASSERT_EQ(group.children.size(), 2u);
  EXPECT_EQ(group.children[0].name, "sun");
  EXPECT_NEAR(group.children[0].blur.x(), 3.0f, 1e-3f);
  EXPECT_NEAR(group.children[0].blur.y(), 1.0f, 1e-3f);
  const auto &line = group.children[1];
  using Step = PhVectorPath::Step;
  EXPECT_EQ(line.path.steps, (std::vector<Step>{Step::Move, Step::Cubic}));
  EXPECT_EQ(line.pen.dashes, (std::vector<float>{4.0f, 2.0f}));
  ASSERT_TRUE(line.mask);
  EXPECT_FALSE(line.mask->byOpacity);
}

TEST(PhSvgTest, KeepsItsProportionsUnlessItSaysOtherwise) {
  const std::string inner = "<rect width='10' height='10' fill='red'/>";
  const auto kept =
      shown(svg(inner, "width='200' height='100' viewBox='0 0 10 10'"));
  ASSERT_TRUE(kept.picture) << kept.error;
  EXPECT_EQ(at(*kept.picture, 20, 50).a, 0.0f);
  EXPECT_EQ(at(*kept.picture, 60, 50).a, 1.0f);
  const auto stretched =
      shown(svg(inner, "width='200' height='100' viewBox='0 0 10 10' "
                       "preserveAspectRatio='none'"));
  ASSERT_TRUE(stretched.picture) << stretched.error;
  EXPECT_EQ(at(*stretched.picture, 5, 50).a, 1.0f);
  // As tall as its view has it.
  const auto wide = shown(svg(inner, "width='200' viewBox='0 0 10 5'"));
  ASSERT_TRUE(wide.picture) << wide.error;
  EXPECT_NEAR(wide.picture->size.y(), 100.0f, 1e-3f);
}

TEST(PhSvgTest, PathsWithoutSpacesAndWithArcs) {
  const auto read = shown(
      svg("<path d='M10 50a40 40 0 0180 0z' fill='red'/>"
          "<path d='M10,60h10v10h-10zm20,0 l10 0 0 10-10 0z' fill='blue'/>"
          "<path d='M60 60q10 0 10 10t10 10H60z' fill='lime'/>"
          "<path d='M5 90L15 90 15 95 oops 50 50' fill='#000'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  expectColor(at(*read.picture, 50, 12), 1, 0, 0);
  EXPECT_EQ(at(*read.picture, 50, 8).a, 0.0f);
  EXPECT_EQ(at(*read.picture, 50, 55).a, 0.0f);
  expectColor(at(*read.picture, 15, 65), 0, 0, 1);
  EXPECT_EQ(at(*read.picture, 25, 65).a, 0.0f);
  expectColor(at(*read.picture, 35, 65), 0, 0, 1);
  expectColor(at(*read.picture, 65, 75), 0, 1, 0);
  // Up to where it cannot be read.
  EXPECT_EQ(at(*read.picture, 14, 91).a, 1.0f);
}

TEST(PhSvgTest, ColoursHoweverTheyAreWritten) {
  const std::pair<const char *, PhColor> kColors[] = {
      {"#f80", {1.0f, 0.533f, 0.0f, 1.0f}},
      {"#ff880080", {1.0f, 0.533f, 0.0f, 0.502f}},
      {"rgb(255, 0, 51)", {1.0f, 0.0f, 0.2f, 1.0f}},
      {"rgb(100% 0% 20% / 50%)", {1.0f, 0.0f, 0.2f, 0.5f}},
      {"hsl(120, 100%, 25%)", {0.0f, 0.5f, 0.0f, 1.0f}},
      {"RebeccaPurple", {0.4f, 0.2f, 0.6f, 1.0f}},
      {"url(#none) blue", {0.0f, 0.0f, 1.0f, 1.0f}},
      // What is no colour changes nothing.
      {"nonsense", {0.0f, 0.0f, 0.0f, 1.0f}},
  };
  for (const auto &[text, color] : kColors) {
    const auto read = shown(svg("<rect width='100' height='100' fill='" +
                                std::string(text) + "'/>"));
    ASSERT_TRUE(read.picture) << text;
    SCOPED_TRACE(text);
    expectColor(at(*read.picture, 50, 50), color.r, color.g, color.b, color.a);
  }
}

TEST(PhSvgTest, ALineIsStretchedWithItsShape) {
  const auto read =
      shown(svg("<path transform='scale(-4 1)' d='M-10 10V90' stroke='red' "
                "stroke-width='4'/>"));
  ASSERT_TRUE(read.picture) << read.error;
  expectColor(at(*read.picture, 33, 50), 1, 0, 0);
  expectColor(at(*read.picture, 47, 50), 1, 0, 0);
  EXPECT_EQ(at(*read.picture, 50, 50).a, 0.0f);
  EXPECT_EQ(at(*read.picture, 40, 8).a, 0.0f);
}

// What has to be drawn as it is, and what shapes over one another show too.
TEST(PhSvgTest, KnowsWhetherShapesAreAllThereIs) {
  const std::string defs =
      "<filter id='f'><feGaussianBlur stdDeviation='3'/></filter>"
      "<mask id='m'><circle cx='50' cy='50' r='40' fill='#888'/></mask>"
      "<radialGradient id='r'><stop stop-color='red'/><stop offset='1' "
      "stop-color='blue'/></radialGradient>"
      "<radialGradient id='o' fx='.2'><stop stop-color='red'/><stop "
      "offset='1' stop-color='blue'/></radialGradient>";
  const auto isAll = [&](const std::string &inner) {
    const auto read = PhSvg::read(svg(defs + inner));
    EXPECT_TRUE(read.document) << read.error;
    return read.document && read.document->isAllInPicture();
  };
  const std::string one = "<rect width='50' height='50'/>";
  EXPECT_TRUE(isAll(one)) << "what is not used does not count";
  EXPECT_TRUE(isAll("<rect width='50' height='50' fill='url(#r)'/>"));
  EXPECT_TRUE(isAll("<g opacity='.5'>" + one + "</g>" + one));
  EXPECT_TRUE(isAll("<g>" + one + one + "</g>"));
  EXPECT_FALSE(isAll("<g opacity='.5'>" + one + one + "</g>"));
  EXPECT_FALSE(isAll("<rect width='50' height='50' stroke='red' "
                     "opacity='.5'/>"));
  EXPECT_FALSE(isAll("<rect width='50' height='50' fill='url(#o)'/>"));
  EXPECT_FALSE(isAll("<g filter='url(#f)'>" + one + "</g>"));
  EXPECT_FALSE(isAll("<g mask='url(#m)'>" + one + "</g>"));
}
