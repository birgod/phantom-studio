// A layer to draw on: from a script's side, from a graph's, and by hand.

#include <graph/PhChannels.hpp>
#include <graph/PhListValue.hpp>
#include <graph/nodes/drawing/PhDrawingNodes.hpp>
#include <ml/PhTensor.hpp>
#include <render/PhDrawing.hpp>
#include <render/PhShape2d.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhDrawingLayerComponent.hpp>
#include <scene/graph/nodes/drawing/PhShowDrawingNode.hpp>
#include <scene/graph/nodes/scene/PhTouchNode.hpp>
#include "PhGraphAssetsTest.hpp"

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

using Phase = PhScenePointer::Phase;
using Mark = PhDrawing::Mark;

// Hears what a script on the layer would.
class Listener : public PhLayerComponent {
public:
  std::vector<std::string> told;
  PhLayerPointer last;
  std::function<void()> then;

  void onPointerDown(const PhLayerPointer &p) override { note("down", p); }
  void onPointerUp(const PhLayerPointer &p) override { note("up", p); }
  void onPointerMove(const PhLayerPointer &p) override { note("move", p); }
  void onPointerScroll(const PhLayerPointer &p) override { note("scroll", p); }

private:
  void note(const char *what, const PhLayerPointer &pointer) {
    told.emplace_back(what);
    last = pointer;
    if (then)
      then();
  }
};

class PhDrawingLayer : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    canvas = stage.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->setSize({400.0f, 300.0f});
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    layer = canvas->addChild(std::make_unique<PhLayer>("Drawing"));
    layer->setSize({200.0f, 100.0f});
    drawing = std::make_shared<PhDrawingLayerComponent>();
    layer->addComponent(drawing);
    stage.load();
    stage.start();
  }
  void TearDown() override {
    PhPointerRoutes::forgetScene(stage.id());
    PhGraphAssetsTest::TearDown();
  }
  size_t triangles() {
    stage.updateContent();
    return drawing->shape()->indexCount() / 3;
  }
  // 0..1 across the layer.
  void point(Phase phase, float u, float v, int pointer = 0) {
    PhScenePointer event;
    event.phase = phase;
    event.pointer = pointer;
    event.layerId = layer->id();
    event.uv = {u, v};
    event.scroll = {0.0f, 2.0f};
    stage.pointer(event);
  }
  void step() { graph.update(1.0 / 60.0); }
  static PhVariant channels(std::vector<double> values) {
    return PhVariant(std::make_shared<PhChannels>(
        PhChannels::numbered(values.size()), values));
  }
  static PhVariant tensor(std::vector<int64_t> shape,
                          std::vector<float> values) {
    return PhVariant(PhTensor::fromFloats(std::move(shape), values.data()));
  }
  // What a node made, all of its marks in a row.
  static std::vector<Mark> marksOf(PhGraphNode &node) {
    std::vector<Mark> marks;
    if (const auto made =
            node.findOutput("drawing")->value().getAs<PhDrawing>()) {
      PhDrawing copy = *made;
      for (const auto &part : copy.parts())
        marks.insert(marks.end(), part->begin(), part->end());
    }
    return marks;
  }

  PhSceneComposite stage;
  PhLayer *canvas = nullptr, *layer = nullptr;
  std::shared_ptr<PhDrawingLayerComponent> drawing;
  PhGraphScene graph;
};

} // namespace

// Every method by its name, with as little as it takes.
TEST_F(PhDrawingLayer, IsDrawnOnByAScript) {
  PhTypeInfo *type = PhTypeRegistry::findType("DrawingLayerComponent");
  ASSERT_NE(type, nullptr);
  const auto vec = [](float x, float y) {
    return PhVariant(std::make_shared<PhVector2f>(x, y));
  };
  const PhVariant red(std::make_shared<PhColor>(1.0f, 0.0f, 0.0f, 1.0f));
  const auto points = [&] {
    return PhVariant(std::make_shared<std::vector<PhVariant>>(
        std::vector<PhVariant>{vec(0, 0), vec(50, 0), vec(50, 50)}));
  };
  size_t expected = 0;
  const auto draw = [&](const char *name, std::vector<PhVariant> arguments) {
    type->invoke(name, drawing.get(), arguments);
    EXPECT_EQ(drawing->count(), ++expected) << name;
  };
  draw("line", {vec(0, 0), vec(10, 10), red});
  draw("lines", {points(), red});
  draw("lines", {points(), red, 2.0, true});
  draw("lines", {points(), red, 2.0, true, true});
  // 100 long: two pieces, and then the half of it that is one.
  type->invoke("lines", drawing.get(),
               {points(), red, 2.0, false, false, 30.0, 30.0});
  EXPECT_EQ(drawing->count(), expected += 2);
  draw("lines", {points(), red, 2.0, false, false, 30.0, 30.0, 0.0, 0.0, 0.5});
  draw("rect", {vec(0, 0), vec(10, 10), red});
  draw("circle", {vec(20, 20), 5.0, red});
  draw("ellipse", {vec(20, 20), vec(5, 8), red});
  draw("arc", {vec(20, 20), 5.0, 0.0, 90.0, red});
  draw("polygon", {points(), red});
  draw("text", {"Phantom", vec(20, 20), 12.0, red});
  type->invoke("place", drawing.get(), {vec(100, 50)});
  draw("rect", {vec(0, 0), vec(10, 10), red});
  EXPECT_GT(triangles(), 10u);
  EXPECT_EQ(drawing->status().severity, PhSeverity::Ok);

  type->invoke("clear", drawing.get(), {});
  EXPECT_EQ(drawing->count(), 0u);
  EXPECT_EQ(triangles(), 0u);
}

// What is added goes on the end; a layer of another size is drawn anew.
TEST_F(PhDrawingLayer, KeepsWhatIsDrawnUntilTheSceneStops) {
  const PhColor red(1.0f, 0.0f, 0.0f, 1.0f);
  drawing->rect({0, 0}, {10, 10}, red, 0, 0);
  EXPECT_EQ(triangles(), 2u);
  const auto revision = drawing->shape()->revision;
  EXPECT_EQ(triangles(), 2u);
  EXPECT_EQ(drawing->shape()->revision, revision) << "nothing new to upload";
  drawing->rect({20, 0}, {10, 10}, red, 0, 0);
  EXPECT_EQ(triangles(), 4u);
  EXPECT_NE(drawing->shape()->revision, revision);
  EXPECT_NEAR(drawing->shape()->vertices[6], 0.05f, 1e-5f); // 10 of 200
  layer->setSize({100.0f, 100.0f});
  EXPECT_EQ(triangles(), 4u);
  EXPECT_NEAR(drawing->shape()->vertices[6], 0.1f, 1e-5f);
  // In a size of its own it goes with the layer.
  drawing->setDrawingSize({1000.0f, 1000.0f});
  EXPECT_EQ(triangles(), 4u);
  EXPECT_NEAR(drawing->shape()->vertices[6], 0.01f, 1e-5f);
  stage.stop();
  EXPECT_EQ(drawing->count(), 0u);
}

TEST_F(PhDrawingLayer, LetsGoOfTheOldestWhenItIsFull) {
  for (int i = 0; i < 6; ++i) {
    auto many = std::make_shared<PhDrawing>();
    for (int k = 0; k < 50000; ++k)
      many->rect({10, 10}, {4, 4}, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    drawing->show(std::move(many), true);
  }
  stage.updateContent();
  EXPECT_LE(drawing->shape()->indexCount() / 3, PhDrawingShape::MostTriangles);
  EXPECT_EQ(drawing->count(), 250000u);
  EXPECT_EQ(drawing->status().severity, PhSeverity::Warning);
  drawing->clear();
  stage.updateContent();
  EXPECT_EQ(drawing->status().severity, PhSeverity::Ok);
}

TEST_F(PhDrawingLayer, AGraphPutsShapesOnShapes) {
  auto *shapes = add<PhDrawShapesNode>(graph);
  auto *line = add<PhDrawLineNode>(graph);
  auto *text = add<PhDrawTextNode>(graph);
  auto *show = add<PhShowDrawingNode>(graph);
  wire(graph, shapes, "drawing", line, "under");
  wire(graph, line, "drawing", text, "under");
  wire(graph, text, "drawing", show, "drawing");
  shapes->findInput("x")->setValue(channels({10, 20, 30}));
  shapes->findInput("y")->setValue(PhVariant(50.0));
  shapes->findInput("width")->setValue(channels({4, 8}));
  shapes->findInput("colors")->setValue(tensor({1, 3}, {1.0f, 0.5f, 0.0f}));
  line->findInput("points")->setValue(tensor({3, 2}, {0, 0, 10, 0, 10, 10}));
  text->setText("Hi");
  show->setTargetId(layer->id());
  graph.start();
  step();
  EXPECT_EQ(show->findOutput("error")->value().toString(), "");
  EXPECT_EQ(drawing->count(), 5u);
  const std::vector<Mark> marks = marksOf(*text);
  ASSERT_EQ(marks.size(), 5u);
  EXPECT_EQ(marks[1].at, PhVector2f(20.0f, 50.0f));
  EXPECT_EQ(marks[1].half, PhVector2f(4.0f, 4.0f)) << "as high as it is wide";
  EXPECT_NEAR(marks[2].color.g, 0.5f, 1e-6f);
  EXPECT_EQ(marks[2].half.x(), 2.0f) << "sizes go round again";
  EXPECT_EQ(marks[3].kind, Mark::Kind::Line);
  EXPECT_EQ(marks[4].kind, Mark::Kind::Text);

  // In place of the one before, and nothing once there is nothing.
  shapes->findInput("x")->setValue(channels({10}));
  step();
  EXPECT_EQ(drawing->count(), 3u);
  // A scene started again is given it again.
  stage.stop();
  stage.start();
  EXPECT_EQ(drawing->count(), 0u);
  step();
  EXPECT_EQ(drawing->count(), 3u);
  graph.stop();
  EXPECT_EQ(drawing->count(), 0u);

  show->setTargetId(canvas->id());
  graph.start();
  step();
  EXPECT_NE(show->findOutput("error")->value().toString(), "");
}

TEST_F(PhDrawingLayer, ReadsPlacesAsTheyCome) {
  auto *shapes = add<PhDrawShapesNode>(graph);
  graph.start();
  const auto count = [&](const char *pin, PhVariant value) {
    shapes->findInput(pin)->setValue(std::move(value));
    step();
    return marksOf(*shapes).size();
  };
  step();
  EXPECT_EQ(marksOf(*shapes).size(), 1u) << "with nothing connected";
  EXPECT_EQ(count("points", PhVariant(std::make_shared<PhVector3f>(5, 6, 7))),
            1u);
  EXPECT_EQ(marksOf(*shapes)[0].at, PhVector2f(5.0f, 6.0f));
  EXPECT_EQ(count("points", channels({1, 2, 3, 4, 5, 6})), 3u);
  EXPECT_EQ(marksOf(*shapes)[2].at, PhVector2f(5.0f, 6.0f));
  EXPECT_EQ(
      count("points",
            phListValue({PhVariant(std::make_shared<PhVector2f>(1.0f, 2.0f)),
                         PhVariant(std::make_shared<PhVector2f>(3.0f, 4.0f))})),
      2u);
  EXPECT_EQ(marksOf(*shapes)[1].at, PhVector2f(3.0f, 4.0f));
  EXPECT_EQ(shapes->status().severity, PhSeverity::Ok);
  EXPECT_EQ(count("points", tensor({2, 1}, {1, 2})), 1u);
  EXPECT_EQ(shapes->status().severity, PhSeverity::Warning);
  // An empty list is no shape, and not one at 0, 0.
  EXPECT_EQ(count("points", phListValue({})), 0u);

  for (const auto shape : {PhDrawnShape::Rectangle, PhDrawnShape::Polygon,
                           PhDrawnShape::Star, PhDrawnShape::Circle}) {
    shapes->setShape(shape);
    for (const float width : {0.0f, 2.0f}) {
      shapes->setLineWidth(width);
      EXPECT_EQ(count("points", channels({1.0, 2.0 + width})), 1u);
    }
  }
}

// The outlines of all that was found, say, in one list: whose each place is
// says a list beside it.
TEST_F(PhDrawingLayer, OneNodeDrawsManyLines) {
  auto *line = add<PhDrawLineNode>(graph);
  line->findInput("points")->setValue(
      tensor({6, 2}, {0, 0, 10, 0, 10, 10, 50, 50, 60, 50, 60, 60}));
  graph.start();
  step();
  ASSERT_EQ(marksOf(*line).size(), 1u);
  EXPECT_EQ(marksOf(*line)[0].points.size(), 6u);

  line->findInput("line")->setValue(tensor({6}, {4, 4, 4, 2, 2, 2}));
  line->setClosed(true);
  step();
  auto marks = marksOf(*line);
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks[0].points.size(), 4u) << "back at its first point";
  EXPECT_EQ(marks[0].points.back(), PhVector2f(0.0f, 0.0f));
  EXPECT_EQ(marks[1].points.front(), PhVector2f(50.0f, 50.0f));

  // By turns, as the places of things that are followed come.
  line->setClosed(false);
  line->findInput("line")->setValue(channels({1, 2, 1, 2, 1, 2}));
  // Two are for the lines, and six for the places.
  line->findInput("colors")->setValue(tensor({2, 3}, {1, 0, 0, 0, 1, 0}));
  line->findInput("widths")->setValue(channels({1, 2, 3, 4, 5, 6}));
  line->findInput("to")->setValue(channels({1.0, 0.5}));
  step();
  marks = marksOf(*line);
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks[0].points[1], PhVector2f(10.0f, 10.0f));
  EXPECT_EQ(marks[0].widths, (std::vector<float>{1.0f, 3.0f, 5.0f}));
  EXPECT_TRUE(marks[0].colors.empty());
  EXPECT_EQ(marks[1].color.g, 1.0f);
  EXPECT_LT(marks[1].widths.back(), 6.0f) << "it ends half way";
  EXPECT_EQ(line->status().severity, PhSeverity::Ok);

  line->setFilled(true);
  step();
  marks = marksOf(*line);
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks[1].kind, Mark::Kind::Shape);
  EXPECT_EQ(marks[1].points.size(), 3u);

  // It is not guessed whose the others are.
  line->findInput("line")->setValue(channels({1, 2}));
  step();
  EXPECT_TRUE(marksOf(*line).empty());
  EXPECT_EQ(line->status().severity, PhSeverity::Warning);
}

// Between what gives places and the node that draws them.
TEST_F(PhDrawingLayer, LinesAreReshapedOnTheWay) {
  auto *reshape = add<PhReshapeLineNode>(graph);
  auto *line = add<PhDrawLineNode>(graph);
  const auto numbersAt = [&](const char *pin) {
    const auto made = reshape->findOutput(pin)->value().getAs<PhTensor>();
    return made ? PhChannels::numbersOf(*made).value_or(std::vector<double>{})
                : std::vector<double>{};
  };
  const auto pass = [&] {
    step();
    line->findInput("points")->setValue(reshape->findOutput("points")->value());
    line->findInput("line")->setValue(reshape->findOutput("line")->value());
    line->process();
    return marksOf(*line);
  };
  graph.start();
  step();
  EXPECT_EQ(reshape->status().severity, PhSeverity::Warning);
  EXPECT_FALSE(reshape->findOutput("points")->value().getAs<PhTensor>());

  // Two by turns, one of them with a number that no float can hold.
  const double tracked = 16777217.0;
  reshape->findInput("points")->setValue(
      tensor({6, 2}, {0, 0, 0, 50, 10, 0, 10, 50, 20, 0, 20, 50}));
  reshape->findInput("line")->setValue(
      channels({tracked, 3, tracked, 3, tracked, 3}));
  // As they are, until something is asked for.
  auto marks = pass();
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks[0].points,
            (std::vector<PhVector2f>{{0, 0}, {10, 0}, {20, 0}}));
  EXPECT_EQ(numbersAt("line"),
            (std::vector<double>{tracked, tracked, tracked, 3.0, 3.0, 3.0}));
  EXPECT_EQ(numbersAt("lengths"), (std::vector<double>{20.0, 20.0}));
  EXPECT_EQ(reshape->status().severity, PhSeverity::Ok);

  reshape->setTolerance(1.0f);
  EXPECT_EQ(pass().at(0).points, (std::vector<PhVector2f>{{0, 0}, {20, 0}}));
  reshape->setSpacing(4.1f);
  marks = pass();
  EXPECT_EQ(marks.at(1).points,
            (std::vector<PhVector2f>{
                {0, 50}, {4, 50}, {8, 50}, {12, 50}, {16, 50}, {20, 50}}));
  reshape->setCount(3); // it goes before spacing
  EXPECT_EQ(pass().at(1).points.size(), 3u);
  EXPECT_EQ(numbersAt("turn"), std::vector<double>(6, 0.0));

  // Broken where a place is none, and closed only when it is whole.
  const float none = std::numeric_limits<float>::quiet_NaN();
  reshape->setCount(0);
  reshape->setSpacing(0.0f);
  reshape->setClosed(true);
  reshape->findInput("line")->setValue(PhVariant());
  reshape->findInput("points")->setValue(
      tensor({6, 2}, {none, 0, 0, 0, 30, 0, 0, none, 30, 40, 0, 40}));
  step();
  EXPECT_EQ(numbersAt("line").size(), 5u);
  EXPECT_TRUE(std::isnan(numbersAt("points").at(4)));
  EXPECT_EQ(numbersAt("lengths"), std::vector<double>{60.0});
  // The first place again at the end is not there twice.
  reshape->findInput("points")->setValue(
      tensor({5, 2}, {0, 0, 30, 0, 30, 40, 0, 40, 0, 0}));
  step();
  EXPECT_EQ(numbersAt("line").size(), 4u);
  EXPECT_EQ(numbersAt("lengths"), std::vector<double>{140.0});

  reshape->findInput("line")->setValue(channels({1, 2}));
  step();
  EXPECT_EQ(reshape->status().severity, PhSeverity::Warning);
  EXPECT_TRUE(numbersAt("points").empty());

  // Lines by the hundred, each of as many points as there can be.
  std::vector<double> each(200);
  for (size_t i = 0; i < each.size(); ++i)
    each[i] = static_cast<double>(i / 2);
  reshape->setClosed(false);
  reshape->setCount(100000);
  reshape->findInput("points")->setValue(PhVariant());
  reshape->findInput("x")->setValue(channels(each));
  reshape->findInput("line")->setValue(channels(each));
  step();
  EXPECT_EQ(reshape->status().severity, PhSeverity::Warning);
  EXPECT_EQ(numbersAt("line").size(), 1000000u);
}

TEST_F(PhDrawingLayer, PlotsNumbersInABox) {
  auto *plot = add<PhDrawPlotNode>(graph);
  plot->setPosition({10, 20});
  plot->setSize({300, 100});
  graph.start();
  plot->findInput("values")->setValue(channels({0, 1, 0.5, 2}));
  step();
  auto marks = marksOf(*plot);
  ASSERT_EQ(marks.size(), 1u);
  ASSERT_EQ(marks[0].points.size(), 4u);
  EXPECT_EQ(marks[0].points[0], PhVector2f(10, 120));
  EXPECT_EQ(marks[0].points[1], PhVector2f(110, 20));
  EXPECT_EQ(marks[0].points[2], PhVector2f(210, 70));
  EXPECT_EQ(marks[0].points[3], PhVector2f(310, 20)) << "no higher than it is";
  plot->setAutoRange(true);
  step();
  EXPECT_EQ(marksOf(*plot)[0].points[1].y(), 70.0f);
  plot->setAutoRange(false);

  // Below nothing bars and areas hang down.
  plot->setMinimum(-1.0);
  plot->setStyle(PhPlotStyle::Bars);
  plot->findInput("values")->setValue(channels({1, -1}));
  step();
  marks = marksOf(*plot);
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks[0].at.y(), 45.0f);
  EXPECT_EQ(marks[1].at.y(), 95.0f);
  plot->setStyle(PhPlotStyle::Area);
  step();
  marks = marksOf(*plot);
  ASSERT_EQ(marks.size(), 1u);
  ASSERT_EQ(marks[0].points.size(), 6u) << "through the ground in the middle";
  EXPECT_EQ(marks[0].points[2], PhVector2f(160, 70));

  // A gap, and one spike among very many.
  const double none = std::numeric_limits<double>::quiet_NaN();
  plot->setStyle(PhPlotStyle::Line);
  plot->findInput("values")->setValue(channels({0, 1, none, 1, 0}));
  step();
  EXPECT_EQ(marksOf(*plot).size(), 2u);
  std::vector<float> many(200000, 0.0f);
  many[123456] = 1.0f;
  plot->findInput("values")->setValue(tensor({200000}, many));
  step();
  marks = marksOf(*plot);
  ASSERT_EQ(marks.size(), 1u);
  EXPECT_LE(marks[0].points.size(), 600u);
  EXPECT_TRUE(std::ranges::any_of(marks[0].points, [](const PhVector2f &p) {
    return p.y() == 20.0f && std::abs(p.x() - 10.0f - 185.2f) < 1.0f;
  }));
}

TEST_F(PhDrawingLayer, WritesATextAtEachPlace) {
  auto *text = add<PhDrawTextNode>(graph);
  graph.start();
  text->findInput("x")->setValue(channels({0, 100}));
  text->findInput("texts")->setValue(
      phListValue({PhVariant("one"), PhVariant(2.5)}));
  step();
  const auto marks = marksOf(*text);
  ASSERT_EQ(marks.size(), 2u);
  EXPECT_EQ(marks[0].text, "one");
  EXPECT_EQ(marks[1].text, "2.5");
  // One that looks like a list is still what somebody typed.
  text->findInput("texts")->setValue(PhVariant("[1, 2]"));
  step();
  EXPECT_EQ(marksOf(*text)[0].text, "[1, 2]");
}

// Touch, Draw Stroke and a layer that keeps: a finger writes on it.
TEST_F(PhDrawingLayer, AFingerWritesOnIt) {
  auto *touch = add<PhTouchNode>(graph);
  auto *stroke = add<PhDrawStrokeNode>(graph);
  auto *show = add<PhShowDrawingNode>(graph);
  wire(graph, touch, "held", stroke, "down");
  wire(graph, touch, "position", stroke, "points");
  wire(graph, stroke, "drawing", show, "drawing");
  touch->setTargetId(layer->id());
  show->setTargetId(drawing->id());
  show->setKeep(true);
  drawing->setTakesPointer(true);
  graph.start();
  step();
  EXPECT_EQ(drawing->count(), 0u);
  point(Phase::Press, 0.25f, 0.5f);
  step();
  EXPECT_EQ(drawing->count(), 1u) << "a dot";
  step();
  EXPECT_EQ(drawing->count(), 1u) << "held still";
  point(Phase::Move, 0.5f, 0.5f);
  step();
  ASSERT_EQ(drawing->count(), 2u);
  const auto piece = marksOf(*stroke);
  ASSERT_EQ(piece.size(), 1u);
  EXPECT_EQ(piece[0].points,
            (std::vector<PhVector2f>{{50.0f, 50.0f}, {100.0f, 50.0f}}));
  point(Phase::Release, 0.5f, 0.5f);
  step();
  // Not from where it left off.
  point(Phase::Press, 0.1f, 0.1f);
  step();
  EXPECT_EQ(drawing->count(), 3u);
  // Cleared, the last piece does not come back.
  show->findInput("clear")->receivePulse();
  step();
  EXPECT_EQ(drawing->count(), 0u);
  step();
  EXPECT_EQ(drawing->count(), 0u);
  point(Phase::Move, 0.3f, 0.3f);
  step();
  EXPECT_EQ(drawing->count(), 1u);
}

// A scene that steps slower than the graph gets every piece all the same.
TEST_F(PhDrawingLayer, NoPieceIsLostOnTheWay) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto other = std::make_shared<PhSceneComposite>();
  auto *paper = other->rootLayer()->addChild(std::make_unique<PhLayer>("P"));
  auto on = std::make_shared<PhDrawingLayerComponent>();
  paper->addComponent(on);
  const std::string id = other->id();
  scenes.registerScene("Paper", other);
  ASSERT_TRUE(scenes.loadScene(id));
  ASSERT_TRUE(scenes.startScene(id));
  ASSERT_TRUE(eventually([&] { return other->isRunning(); }));
  auto *show = add<PhShowDrawingNode>(graph);
  show->setTargetId(paper->id());
  show->setKeep(true);
  graph.start();
  for (int i = 0; i < 200; ++i) {
    auto one = std::make_shared<PhDrawing>();
    one->rect({10, 10}, {4, 4}, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    show->findInput("drawing")->setValue(PhVariant(std::move(one)));
    step();
  }
  EXPECT_TRUE(eventually([&] { return on->count() == 200u; }));
  graph.stop();
  EXPECT_TRUE(eventually([&] { return on->count() == 0u; }));
  scenes.stopScene(id);
  scenes.unregisterScene(id);
}

TEST_F(PhDrawingLayer, AScriptOnTheLayerHearsThePointer) {
  auto listener = std::make_shared<Listener>();
  layer->addComponent(listener);
  drawing->setTakesPointer(true);
  point(Phase::Move, 0.5f, 0.5f);
  EXPECT_TRUE(listener->told.empty()) << "nothing is pressed";
  point(Phase::Press, 0.5f, 0.25f, 3);
  EXPECT_EQ(listener->last.at, PhVector2f(100.0f, 25.0f));
  EXPECT_EQ(listener->last.pointer, 3);
  point(Phase::Move, 2.0f, 0.5f, 3);
  EXPECT_EQ(listener->last.at.x(), 400.0f) << "also off the layer";
  point(Phase::Cancel, 0.0f, 0.0f, 3);
  point(Phase::Scroll, 0.5f, 0.5f);
  EXPECT_EQ(listener->last.scroll.y(), 2.0f);
  EXPECT_EQ(listener->told,
            (std::vector<std::string>{"down", "move", "up", "scroll"}));

  // It may stop the scene, or take the layer's components away.
  listener->then = [&] { stage.stop(); };
  point(Phase::Press, 0.5f, 0.5f);
  EXPECT_FALSE(stage.isRunning());
  listener->then = {};
  stage.start();
  point(Phase::Move, 0.5f, 0.5f);
  EXPECT_EQ(listener->told.back(), "down") << "that press is forgotten";
  listener->then = [&] { layer->removeComponent(drawing.get()); };
  point(Phase::Press, 0.5f, 0.5f);
  point(Phase::Release, 0.5f, 0.5f);
}

// Only when it asks for it: a drawing over a panel is in nobody's way.
TEST_F(PhDrawingLayer, APressGoesThroughUnlessItTakesIt) {
  const auto taken = [&] {
    stage.publishPointerRoutes();
    return PhPointerRoutes::resolve(stage.id(), canvas->id(), 200.0f, 150.0f)
        .has_value();
  };
  EXPECT_FALSE(taken());
  drawing->setTakesPointer(true);
  EXPECT_TRUE(taken());
}
