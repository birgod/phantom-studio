// Controls on a panel: what a pointer does to them, what is linked to them,
// what a graph hears of them, and the page that shows them in a browser.

#include <PhEngine.hpp>
#include <audio/dsp/PhAudioChain.hpp>
#include <audio/dsp/PhAudioNotes.hpp>
#include <device/sensor/PhSensorRecording.hpp>
#include <device/sensor/PhTrackedObjects.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhFontSystem.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhSignalChainBuilder.hpp>
#include <graph/nodes/device/PhObjectSensorNode.hpp>
#include <graph/nodes/music/PhNoteBridgeNodes.hpp>
#include <graph/nodes/signal/PhSignalOutputNode.hpp>
#include <input/PhInputServer.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpClient.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/control/PhCueGridResource.hpp>
#include <resource/control/PhTableResource.hpp>
#include <resource/device/PhSensorPlaybackResource.hpp>
#include <resource/network/PhWebPageResource.hpp>
#include <scene/PhControlBoard.hpp>
#include <scene/PhPanelFeed.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhButtonLayerComponents.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCuePadsLayerComponent.hpp>
#include <scene/composite/components/PhFaderLayerComponents.hpp>
#include <scene/composite/components/PhListLayerComponent.hpp>
#include <scene/composite/components/PhMenuLayerComponent.hpp>
#include <scene/composite/components/PhMeterLayerComponents.hpp>
#include <scene/composite/components/PhPatternLayerComponents.hpp>
#include <scene/composite/components/PhPropertyPanelLayerComponent.hpp>
#include <scene/composite/components/PhSolidColorLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/music/PhKeyboardNotesNode.hpp>
#include <scene/graph/nodes/network/PhCanvasPageNode.hpp>
#include <scene/graph/nodes/scene/PhCanvasTouchNode.hpp>
#include <scene/graph/nodes/scene/PhControlNode.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Phase = PhScenePointer::Phase;
using namespace std::chrono_literals;

// A canvas of 400 x 300 with controls on it, laid out from its top-left.
struct Panel {
  std::shared_ptr<PhSceneComposite> scene =
      std::make_shared<PhSceneComposite>();
  PhLayer *canvas =
      scene->rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));

  Panel() {
    canvas->setSize({400.0f, 300.0f});
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  }
  template <typename T> T *add(float x, float y, float w, float h) {
    auto *layer = canvas->addChild(std::make_unique<PhLayer>("Control"));
    layer->setSize({w, h});
    layer->setPosition({x + w * 0.5f - 200.0f, 150.0f - y - h * 0.5f});
    auto made = std::make_shared<T>();
    T *raw = made.get();
    layer->addComponent(std::move(made));
    return raw;
  }
  void play() {
    scene->load();
    scene->start();
    scene->updateContent();
  }
  // At a pixel of the canvas, as an output window has it taken here.
  bool point(Phase phase, float x, float y, int pointer = 0, int button = 0) {
    scene->publishPointerRoutes();
    if (phase == Phase::Press || phase == Phase::Scroll) {
      const auto route =
          PhPointerRoutes::resolve(scene->id(), canvas->id(), x, y);
      if (!route || route->layerId.empty())
        return false;
      routes[pointer] = *route;
    }
    const PhPointerRoute &route = routes.at(pointer);
    PhScenePointer event;
    event.phase = phase;
    event.pointer = pointer;
    event.button = button;
    event.layerId = route.layerId;
    event.uv = route.pictureUv(x, y);
    event.scroll = {0.0f, 1.0f};
    scene->pointer(event);
    return true;
  }
  std::map<int, PhPointerRoute> routes;

  ~Panel() { PhPointerRoutes::forgetScene(scene->id()); }
};

double valueOf(const PhVariant &value) { return value.toDouble(); }

} // namespace

// A cell, a row, a track and all of them are asked of whoever plays the grid.
TEST(PhControls, CuePadsAskForWhatIsPressed) {
  Panel panel;
  auto *pads = panel.add<PhCuePadsLayerComponent>(0, 0, 300, 200);
  auto grid = std::make_shared<PhCueGridResource>();
  PhCueLayout layout;
  layout.tracks = {{"Movie", {}}, {"Sound", {}}, {"Light", {}}};
  layout.rows.resize(2);
  grid->setLayout(layout);
  pads->setGrid(PhRef<PhCueGridResource>(grid));
  panel.play();
  const auto stage = grid->play();
  ASSERT_NE(stage, nullptr);
  ASSERT_TRUE(panel.point(Phase::Press, 290, 190));
  panel.point(Phase::Move, 100, 190);
  panel.point(Phase::Release, 100, 190);
  for (const auto &[x, y] :
       {std::pair{5.0f, 60.0f}, {290.0f, 5.0f}, {5.0f, 5.0f}}) {
    ASSERT_TRUE(panel.point(Phase::Press, x, y));
    panel.point(Phase::Release, x, y);
  }
  const auto asked = stage->take();
  ASSERT_EQ(asked.size(), 4u);
  using Ask = PhCueGridStage::Ask;
  EXPECT_EQ(asked[0].ask, Ask::Cell);
  EXPECT_EQ(asked[0].track, 2);
  EXPECT_EQ(asked[0].row, 1);
  EXPECT_EQ(asked[1].ask, Ask::Row);
  EXPECT_EQ(asked[1].row, 0);
  EXPECT_EQ(asked[2].ask, Ask::StopTrack);
  EXPECT_EQ(asked[2].track, 2);
  EXPECT_EQ(asked[3].ask, Ask::StopAll);
}

// A fader goes to where it is pressed and follows until it is let go, also off
// the layer; nothing moves it before a press or after.
TEST(PhControls, ASliderFollowsWhatPressedIt) {
  Panel panel;
  auto *slider = panel.add<PhSliderLayerComponent>(10, 0, 40, 200);
  slider->setMaximum(10.0);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 30, 150));
  EXPECT_NEAR(slider->value(), 2.5, 1e-4);
  panel.point(Phase::Move, 30, 50);
  EXPECT_NEAR(slider->value(), 7.5, 1e-4);
  panel.point(Phase::Move, 390, -80);
  EXPECT_DOUBLE_EQ(slider->value(), 10.0) << "off the end is the end";
  panel.point(Phase::Move, 30, 100);
  panel.point(Phase::Release, 30, 100);
  EXPECT_NEAR(slider->value(), 5.0, 1e-4);
  panel.point(Phase::Move, 30, 20);
  EXPECT_NEAR(slider->value(), 5.0, 1e-4) << "nothing holds it";
  EXPECT_FALSE(panel.point(Phase::Press, 200, 150)) << "beside it";

  // The second button is for other things.
  ASSERT_TRUE(panel.point(Phase::Press, 30, 20, 0, 2));
  EXPECT_NEAR(slider->value(), 5.0, 1e-4);

  // Lying down it goes by the other side.
  slider->layer()->setSize({200.0f, 40.0f});
  slider->layer()->setPosition({-90.0f, 130.0f}); // 10..210, 0..40
  ASSERT_TRUE(panel.point(Phase::Press, 60, 20));
  EXPECT_NEAR(slider->value(), 2.5, 1e-4);
  panel.point(Phase::Release, 60, 20);

  panel.scene->stop();
  panel.point(Phase::Press, 160, 20);
  EXPECT_NEAR(slider->value(), 2.5, 1e-4) << "only while it plays";
}

TEST(PhControls, StepsEndsAndADoubleClick) {
  Panel panel;
  auto *slider = panel.add<PhSliderLayerComponent>(0, 0, 40, 200);
  // The value before the ends it is between, as a file may have it.
  slider->setValue(80.0);
  EXPECT_DOUBLE_EQ(slider->value(), 1.0);
  slider->setMaximum(100.0);
  EXPECT_DOUBLE_EQ(slider->value(), 80.0);
  slider->setStep(25.0);
  EXPECT_DOUBLE_EQ(slider->value(), 75.0);
  slider->setInitial(50.0);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 20, 10));
  panel.point(Phase::Release, 20, 10);
  EXPECT_DOUBLE_EQ(slider->value(), 100.0);
  panel.point(Phase::Press, 20, 10);
  EXPECT_DOUBLE_EQ(slider->value(), 50.0);
  panel.point(Phase::Move, 20, 199);
  EXPECT_DOUBLE_EQ(slider->value(), 50.0) << "the second of two drags nothing";
  panel.point(Phase::Release, 20, 199);
  panel.point(Phase::Scroll, 20, 100);
  EXPECT_DOUBLE_EQ(slider->value(), 75.0) << "a notch is a step";

  // The other way round.
  slider->setStep(0.0);
  slider->setMinimum(100.0);
  slider->setMaximum(0.0);
  slider->setValue(NAN);
  std::this_thread::sleep_for(400ms); // no third click
  panel.point(Phase::Press, 20, 50);
  EXPECT_NEAR(slider->value(), 25.0, 1e-3);
}

// A knob is turned by how far one drags, not by where one takes hold of it.
TEST(PhControls, ADialAndANumberTurnWithTheDrag) {
  Panel panel;
  auto *dial = panel.add<PhDialLayerComponent>(0, 0, 100, 100);
  auto *number = panel.add<PhNumberLayerComponent>(200, 0, 100, 50);
  dial->setValue(0.5);
  number->setValue(0.25);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 10, 90));
  EXPECT_DOUBLE_EQ(dial->value(), 0.5);
  panel.point(Phase::Move, 10, 70);
  EXPECT_NEAR(dial->value(), 0.6, 1e-4);
  panel.point(Phase::Move, 10, 290);
  EXPECT_DOUBLE_EQ(dial->value(), 0.0);
  panel.point(Phase::Move, 10, 90);
  EXPECT_NEAR(dial->value(), 0.5, 1e-4) << "back where it was taken";
  // Another finger at the same time, on another.
  ASSERT_TRUE(panel.point(Phase::Press, 220, 20, 1));
  panel.point(Phase::Move, 240, 20, 1);
  EXPECT_NEAR(number->value(), 0.35, 1e-4);
  EXPECT_NEAR(dial->value(), 0.5, 1e-4);
  // And one more on what is held already does nothing to it.
  ASSERT_TRUE(panel.point(Phase::Press, 50, 50, 2));
  panel.point(Phase::Move, 50, 0, 2);
  EXPECT_NEAR(dial->value(), 0.5, 1e-4);
}

TEST(PhControls, ButtonsTogglesAndSelectors) {
  Panel panel;
  auto *button = panel.add<PhButtonLayerComponent>(0, 0, 100, 50);
  auto *toggle = panel.add<PhToggleLayerComponent>(0, 60, 100, 50);
  auto *selector = panel.add<PhSelectorLayerComponent>(200, 0, 150, 50);
  selector->setItems({"A", "B", "C"});
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 50, 25));
  EXPECT_TRUE(button->value());
  ASSERT_TRUE(panel.point(Phase::Press, 60, 25, 1));
  panel.point(Phase::Release, 50, 25);
  EXPECT_TRUE(button->value()) << "a finger is still on it";
  panel.point(Phase::Cancel, 0, 0, 1);
  EXPECT_FALSE(button->value());
  const auto heard = button->state()->reading();
  EXPECT_EQ(heard.presses, 1u);
  EXPECT_EQ(heard.releases, 1u);

  for (const bool on : {true, false}) {
    ASSERT_TRUE(panel.point(Phase::Press, 50, 85));
    panel.point(Phase::Release, 50, 85);
    EXPECT_EQ(toggle->value(), on);
  }

  ASSERT_TRUE(panel.point(Phase::Press, 340, 25));
  panel.point(Phase::Release, 340, 25);
  EXPECT_EQ(selector->value(), 2);
  EXPECT_EQ(selector->selected(), "C");
  selector->setItems({"A", "B"});
  EXPECT_EQ(selector->value(), 1);
  selector->setItems({});
  EXPECT_EQ(selector->value(), 0);

  // Held as the scene stops: nobody would let go of it.
  ASSERT_TRUE(panel.point(Phase::Press, 50, 25));
  panel.scene->stop();
  EXPECT_FALSE(button->value());
  EXPECT_FALSE(button->state()->reading().held);
}

// A press opens it over what is under it; another chooses, or closes it.
TEST(PhControls, AMenuOpensAndIsChosenFrom) {
  Panel panel;
  auto *menu = panel.add<PhMenuLayerComponent>(0, 0, 150, 40);
  auto *under = panel.add<PhToggleLayerComponent>(0, 45, 400, 200);
  menu->setItems({"A", "B", "C", "D"});
  menu->setTextSize(16.0f); // rows as high as the layer
  panel.play();
  const auto tap = [&](float x, float y) {
    const bool taken = panel.point(Phase::Press, x, y);
    if (taken)
      panel.point(Phase::Release, x, y);
    return taken;
  };
  // Closed it is as large as its layer, and a wheel does nothing to it.
  ASSERT_TRUE(panel.point(Phase::Scroll, 75, 20));
  EXPECT_FALSE(menu->isOpen());
  ASSERT_TRUE(tap(75, 20));
  EXPECT_TRUE(menu->isOpen());
  EXPECT_EQ(menu->value(), 0);
  // The list is under it, 3 on, and a row about as high as it: the third.
  ASSERT_TRUE(tap(75, 43 + 2.5f * 40));
  EXPECT_FALSE(menu->isOpen());
  EXPECT_EQ(menu->value(), 2);
  EXPECT_EQ(menu->selected(), "C");
  EXPECT_FALSE(under->value()) << "what it was over was not pressed";

  // Beside it, or on it again, it closes, and nothing is chosen or pressed.
  ASSERT_TRUE(tap(75, 20));
  ASSERT_TRUE(tap(380, 200));
  EXPECT_FALSE(menu->isOpen());
  EXPECT_FALSE(under->value());
  tap(75, 20);
  tap(75, 20);
  EXPECT_FALSE(menu->isOpen());
  EXPECT_EQ(menu->value(), 2);
  ASSERT_TRUE(tap(380, 200));
  EXPECT_TRUE(under->value()) << "closed, it is in nobody's way";

  // All in one go.
  panel.point(Phase::Press, 75, 20);
  panel.point(Phase::Move, 75, 43 + 1.5f * 40);
  panel.point(Phase::Release, 75, 43 + 1.5f * 40);
  EXPECT_FALSE(menu->isOpen());
  EXPECT_EQ(menu->value(), 1);

  // Fewer of them: the last there is. None: it does not open.
  menu->setItems({"A"});
  EXPECT_EQ(menu->value(), 0);
  tap(75, 20);
  EXPECT_TRUE(menu->isOpen());
  menu->setItems({});
  EXPECT_FALSE(menu->isOpen());
  tap(75, 20);
  EXPECT_FALSE(menu->isOpen());

  menu->setItems({"A", "B"});
  tap(75, 20);
  panel.scene->stop();
  EXPECT_FALSE(menu->isOpen()) << "nothing is left open";
}

// Near the bottom of the canvas it goes up; and more than there is room for go
// by under the finger.
TEST(PhControls, AMenusListKeepsToItsCanvas) {
  Panel panel;
  auto *menu = panel.add<PhMenuLayerComponent>(0, 260, 150, 40);
  std::vector<std::string> items;
  for (int i = 0; i < 20; ++i)
    items.push_back(std::to_string(i));
  menu->setItems(items);
  menu->setTextSize(16.0f);
  panel.play();
  panel.point(Phase::Press, 75, 280);
  panel.point(Phase::Release, 75, 280);
  // Six rows of 40 fit in the 257 above it, from 17.
  panel.point(Phase::Press, 75, 37);
  panel.point(Phase::Release, 75, 37);
  EXPECT_EQ(menu->value(), 0);

  panel.point(Phase::Press, 75, 280);
  panel.point(Phase::Release, 75, 280);
  panel.point(Phase::Press, 75, 230);
  panel.point(Phase::Move, 75, 110);
  panel.point(Phase::Release, 75, 110);
  EXPECT_TRUE(menu->isOpen()) << "that was a drag";
  panel.point(Phase::Scroll, 75, 100); // one back
  panel.point(Phase::Press, 75, 37);
  panel.point(Phase::Release, 75, 37);
  EXPECT_EQ(menu->value(), 2);

  // Opened again, what is chosen is in view.
  menu->setValue(19);
  panel.point(Phase::Press, 75, 280);
  panel.point(Phase::Release, 75, 280);
  panel.point(Phase::Press, 75, 240);
  panel.point(Phase::Release, 75, 240);
  EXPECT_EQ(menu->value(), 19);
}

TEST(PhControls, ARangeSliderIsTakenByAnEndOrByBoth) {
  Panel panel;
  auto *range = panel.add<PhRangeSliderLayerComponent>(0, 0, 200, 40);
  range->setMaximum(100.0);
  range->setInitial({0.0f, 100.0f});
  range->setValue({80.0f, 20.0f});
  EXPECT_EQ(range->value(), PhVector2f(20.0f, 80.0f));
  panel.play();
  const auto expect = [&](float low, float high) {
    EXPECT_NEAR(range->low(), low, 1e-3);
    EXPECT_NEAR(range->high(), high, 1e-3);
  };
  // Beside the lower end, that; it goes no further than the other.
  panel.point(Phase::Press, 20, 20);
  expect(10.0f, 80.0f);
  panel.point(Phase::Move, 80, 20);
  expect(40.0f, 80.0f);
  panel.point(Phase::Move, 190, 20);
  expect(80.0f, 80.0f);
  panel.point(Phase::Move, 40, 20);
  panel.point(Phase::Release, 40, 20);
  expect(20.0f, 80.0f);

  // Between them both, and they keep their distance at the end too.
  panel.point(Phase::Press, 100, 20);
  expect(20.0f, 80.0f);
  panel.point(Phase::Move, 120, 20);
  expect(30.0f, 90.0f);
  panel.point(Phase::Move, 390, 20);
  expect(40.0f, 100.0f);
  panel.point(Phase::Move, 100, 20);
  panel.point(Phase::Release, 100, 20);
  expect(20.0f, 80.0f);

  // Two fingers, an end each.
  panel.point(Phase::Press, 40, 20, 1);
  panel.point(Phase::Press, 160, 20, 2);
  panel.point(Phase::Move, 60, 20, 1);
  panel.point(Phase::Move, 120, 20, 2);
  expect(30.0f, 60.0f);
  panel.point(Phase::Release, 60, 20, 1);
  panel.point(Phase::Release, 120, 20, 2);

  // Both at one place come apart again, either way.
  range->setValue({50.0f, 50.0f});
  panel.point(Phase::Press, 140, 20, 3);
  expect(50.0f, 70.0f);
  panel.point(Phase::Release, 140, 20, 3);

  // Each by itself, as a link sets it.
  range->setLow(90.0);
  expect(70.0f, 70.0f);
  range->setHigh(95.0);
  expect(70.0f, 95.0f);
  range->setStep(10.0);
  expect(70.0f, 100.0f);
}

// Where a font with Japanese is installed a panel is in that, so that what is
// typed can be read.
TEST(PhControls, APanelsFontHasJapaneseWhereThereIsOne) {
  const auto families = PhFontSystem::listFamilies();
  if (std::ranges::none_of(families, [](const std::string &family) {
        return family == "ヒラギノ角ゴシック" || family == "Yu Gothic UI" ||
               family == "Noto Sans CJK JP";
      }))
    GTEST_SKIP() << "none on this machine";
  const auto face = PhPanelPainter::systemFace();
  ASSERT_TRUE(face);
  EXPECT_TRUE(face->hasGlyph(U'夜'));
  EXPECT_TRUE(face->hasGlyph(U'A'));
}

// One stroke over many: those between two moves are drawn too. And a table is
// drawn in place.
TEST(PhControls, AStrokeDrawsAcrossAMultiSlider) {
  Panel panel;
  auto *row = panel.add<PhMultiSliderLayerComponent>(0, 0, 200, 100);
  row->setCount(10);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 10, 100));
  panel.point(Phase::Move, 190, 10);
  const auto drawn = row->values();
  ASSERT_EQ(drawn.size(), 10u);
  EXPECT_NEAR(drawn[0], 0.0, 1e-3);
  EXPECT_NEAR(drawn[5], 0.5, 1e-3);
  EXPECT_NEAR(drawn[9], 0.9, 1e-3);
  panel.point(Phase::Release, 190, 10);

  auto table = std::make_shared<PhTableResource>();
  table->setTable("step, level\n1, 0\n2, 0\n3, 0\n4, 0\n");
  row->setTable(table);
  row->setColumn("level");
  EXPECT_EQ(row->values().size(), 4u);
  ASSERT_TRUE(panel.point(Phase::Press, 125, 25));
  EXPECT_NEAR(valueOf(table->value(2, "level")), 0.75, 1e-3);
  EXPECT_NEAR(valueOf(table->value(1, "level")), 0.0, 1e-3);
  EXPECT_NEAR(valueOf(table->value(2, "step")), 3.0, 1e-3);
  // Written from elsewhere, it is seen here.
  table->setValue(0, "level", PhVariant(1.0));
  const uint64_t before = row->lookRevision();
  panel.scene->updateContent();
  EXPECT_NE(row->lookRevision(), before);
  EXPECT_DOUBLE_EQ(row->values()[0], 1.0);
}

void expectNumbers(const std::vector<double> &are,
                   const std::vector<double> &wanted, const char *why = "") {
  ASSERT_EQ(are.size(), wanted.size()) << why;
  for (size_t i = 0; i < are.size(); ++i)
    EXPECT_NEAR(are[i], wanted[i], 1e-3) << why << " at " << i;
}

// Drawn where there is none, moved no further than the next, and gone when its
// ends meet or it is double-clicked.
TEST(PhControls, RangesAreDrawnMovedAndTakenAway) {
  Panel panel;
  auto *row = panel.add<PhRangesLayerComponent>(0, 0, 200, 40);
  panel.play();
  const auto drag = [&](float from, float to, int pointer = 0) {
    ASSERT_TRUE(panel.point(Phase::Press, from, 20, pointer));
    panel.point(Phase::Move, to, 20, pointer);
    panel.point(Phase::Release, to, 20, pointer);
  };
  drag(20, 80);
  expectNumbers(row->ranges(), {0.1, 0.4});
  drag(140, 140);
  expectNumbers(row->ranges(), {0.1, 0.4}, "a tap makes none");
  drag(180, 40);
  expectNumbers(row->ranges(), {0.1, 0.4, 0.4, 0.9}, "up to the one before");
  row->setRanges({0.7, 0.9, 0.4, 0.1});
  expectNumbers(row->ranges(), {0.1, 0.4, 0.7, 0.9}, "in order");
  drag(50, 90);
  expectNumbers(row->ranges(), {0.3, 0.6, 0.7, 0.9}, "all of it");
  drag(90, 190);
  expectNumbers(row->ranges(), {0.4, 0.7, 0.7, 0.9}, "as far as the next");
  drag(182, 200);
  expectNumbers(row->ranges(), {0.4, 0.7, 0.7, 1.0}, "one end");
  drag(82, 199);
  expectNumbers(row->ranges(), {0.7, 1.0}, "drawn together it is gone");

  // A second finger waits for the first.
  ASSERT_TRUE(panel.point(Phase::Press, 20, 20, 1));
  ASSERT_TRUE(panel.point(Phase::Press, 60, 20, 2));
  panel.point(Phase::Move, 100, 20, 2);
  panel.point(Phase::Move, 40, 20, 1);
  panel.point(Phase::Release, 100, 20, 2);
  panel.point(Phase::Release, 40, 20, 1);
  expectNumbers(row->ranges(), {0.1, 0.2, 0.7, 1.0});

  drag(170, 170);
  drag(170, 170);
  expectNumbers(row->ranges(), {0.1, 0.2}, "a double click");

  row->setMost(1);
  drag(100, 160);
  expectNumbers(row->ranges(), {0.1, 0.2}, "no more than that");
}

TEST(PhControls, RangesKeepToTheirStepsAndLieApart) {
  Panel panel;
  auto *row = panel.add<PhRangesLayerComponent>(0, 0, 200, 40);
  row->setMaximum(100.0);
  row->setStep(10.0);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 21, 20));
  panel.point(Phase::Move, 87, 20);
  panel.point(Phase::Release, 87, 20);
  expectNumbers(row->ranges(), {10, 40});
  row->setRanges({10, 40, 30, 60, 60, 80, NAN, 90, 5});
  expectNumbers(row->ranges(), {10, 60, 60, 80},
                "over each other they are one");
  row->setMaximum(50.0);
  expectNumbers(row->ranges(), {10, 50, 50, 50});
  row->setMaximum(100.0);
  expectNumbers(row->ranges(), {10, 60, 60, 80}, "nothing was lost");
}

// Near a point counts for it, and a Control node has each by its name.
TEST(PhControls, ABlendPadSaysHowNearEachPointIs) {
  Panel panel;
  auto *pad = panel.add<PhBlendPadLayerComponent>(0, 0, 200, 200);
  pad->setPoints(
      {"Warm = 0.25, 0.5, 0.5", "Cold = 0.75, 0.5, 0.5", "Far=1,1,.1"});
  panel.play();
  expectNumbers(pad->weights(), {0.5, 0.5, 0.0});

  PhGraphScene graph;
  auto *control = static_cast<PhControlNode *>(
      graph.graph().addNode(std::make_shared<PhControlNode>()));
  control->setTargetId(pad->layer()->id());
  graph.load();
  graph.start();
  ASSERT_TRUE(panel.point(Phase::Press, 50, 100));
  graph.update(0.01);
  const auto named = control->findOutput("value")->value().getAs<PhChannels>();
  ASSERT_TRUE(named);
  EXPECT_NEAR(named->value("Warm").value_or(-1), 1.0, 1e-3);
  EXPECT_NEAR(named->value("Cold").value_or(-1), 0.0, 1e-3);
  graph.stop();
  panel.point(Phase::Move, 75, 100);
  expectNumbers(pad->weights(), {0.75, 0.25, 0.0});
  panel.point(Phase::Release, 75, 100);

  pad->setPoints({"A = 0, 0, 0.5", "B = 0.5, 0, 0.5"});
  pad->setValue({0.1f, 0.0f});
  expectNumbers(pad->weights(), {0.8, 0.2});
  pad->setValue({0.8f, 0.0f});
  expectNumbers(pad->weights(), {0.0, 0.4});
  pad->setShared(true);
  expectNumbers(pad->weights(), {0.0, 1.0}, "together they are all of it");
  pad->setValue({0.0f, 1.0f});
  expectNumbers(pad->weights(), {0.0, 0.0}, "none is reached");

  // A point under the finger moves only when it may, and keeps its size.
  ASSERT_TRUE(panel.point(Phase::Press, 100, 196));
  panel.point(Phase::Move, 100, 100);
  panel.point(Phase::Release, 100, 100);
  EXPECT_EQ(pad->points()[1], "B = 0.5, 0, 0.5");
  EXPECT_NEAR(pad->value().y(), 0.5f, 1e-3);
  pad->setMovable(true);
  ASSERT_TRUE(panel.point(Phase::Press, 100, 196));
  panel.point(Phase::Move, 150, 100);
  panel.point(Phase::Release, 150, 100);
  EXPECT_EQ(pad->points()[1], "B = 0.75, 0.5, 0.5");
  EXPECT_NEAR(pad->value().x(), 0.5f, 1e-3) << "the hand stayed";
}

// What cannot be read of a line is as it is without it.
TEST(PhControls, ABlendPadReadsItsPointsAsFarAsItCan) {
  PhBlendPadLayerComponent pad;
  EXPECT_TRUE(pad.state()->reading().value.getAs<PhChannels>())
      << "before a hand came near it";
  pad.setPoints({"夜", "= 0.5, 0.5, 0.5", "x = 0.5 oops", "x"});
  expectNumbers(pad.weights(), {1.0, 1.0, 1.0, 1.0});
  const auto named = pad.state()->reading().value.getAs<PhChannels>();
  ASSERT_TRUE(named);
  EXPECT_EQ(*named->names(), (std::vector<std::string>{"夜", "2", "x", "x_2"}));
}

TEST(PhControls, AStrokeSwitchesTheCellsOfAMatrixAlike) {
  Panel panel;
  auto *grid = panel.add<PhMatrixLayerComponent>(0, 0, 200, 100);
  grid->setColumns(4);
  grid->setRows(2);
  panel.play();
  const auto drag = [&](float x, float y, float toX, float toY) {
    ASSERT_TRUE(panel.point(Phase::Press, x, y));
    panel.point(Phase::Move, toX, toY);
    panel.point(Phase::Release, toX, toY);
  };
  drag(75, 25, 75, 25);
  expectNumbers(grid->cells(), {0, 1, 0, 0, 0, 0, 0, 0});
  drag(25, 25, 175, 25);
  expectNumbers(grid->cells(), {1, 1, 1, 1, 0, 0, 0, 0}, "one that was on too");
  drag(125, 25, 175, 25);
  expectNumbers(grid->cells(), {1, 1, 0, 0, 0, 0, 0, 0}, "off all the way");
  grid->setColumns(3);
  expectNumbers(grid->cells(), {1, 1, 0, 0, 0, 0}, "each stays in its place");

  grid->setOnePerRow(true);
  grid->setColumns(4);
  grid->setCells({});
  drag(25, 25, 25, 25);
  drag(125, 25, 125, 25);
  drag(25, 75, 25, 75);
  expectNumbers(grid->cells(), {0, 0, 1, 0, 1, 0, 0, 0});
  grid->setOnePerColumn(true);
  drag(125, 75, 125, 75);
  expectNumbers(grid->cells(), {0, 0, 0, 0, 0, 0, 1, 0}, "nor two in a column");

  // Names are beside the cells and switch nothing.
  grid->setRowNames({"Kick", "Snare"});
  const auto before = grid->cells();
  drag(10, 25, 10, 25);
  expectNumbers(grid->cells(), before);
  drag(60, 25, 60, 25);
  EXPECT_DOUBLE_EQ(grid->cells()[0], 1.0) << "the first is after the names";
}

TEST(PhControls, ACellOfAMatrixTakesALevel) {
  Panel panel;
  auto *grid = panel.add<PhMatrixLayerComponent>(0, 0, 200, 200);
  grid->setColumns(2);
  grid->setRows(2);
  grid->setLevels(true);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 50, 150));
  panel.point(Phase::Move, 150, 125);
  expectNumbers(grid->cells(), {0, 0, 0.25, 0}, "the cell that was pressed");
  panel.point(Phase::Move, 150, -80);
  panel.point(Phase::Release, 150, -80);
  expectNumbers(grid->cells(), {0, 0, 1, 0});
  ASSERT_TRUE(panel.point(Phase::Press, 50, 150));
  expectNumbers(grid->cells(), {0, 0, 0, 0}, "a double click");
  panel.point(Phase::Release, 50, 150);
  grid->setCells({0.5, 2.0, -1.0, NAN, 1.0});
  expectNumbers(grid->cells(), {0.5, 1, 0, 0});
}

// Read back from a file, in whatever order that has them.
TEST(PhControls, PatternsAreKeptInAFile) {
  const auto copied = [](auto &from, auto &to) {
    PhReflectionArchive::load(
        &to, to.typeInfo(),
        PhArchive::parse(PhReflectionArchive::save(&from, from.typeInfo())
                             .dump(PhArchive::Format::JSON),
                         PhArchive::Format::JSON));
  };
  PhRangesLayerComponent ranges, rangesRead;
  ranges.setMost(40);
  ranges.setMaximum(127.0);
  ranges.setStep(1.0);
  std::vector<double> zones;
  for (int i = 0; i < 40; ++i)
    zones.insert(zones.end(), {i * 3.0, i * 3.0 + 2.0});
  ranges.setRanges(zones);
  copied(ranges, rangesRead);
  expectNumbers(rangesRead.ranges(), zones);

  PhBlendPadLayerComponent pad, padRead;
  pad.setPoints({"Warm = 0.1, 0.2, 0.3", "Cold = 0.4, 0.5, 0.6"});
  pad.setValue({0.2f, 0.3f});
  pad.setShared(true);
  copied(pad, padRead);
  EXPECT_EQ(padRead.points(), pad.points());
  expectNumbers(padRead.weights(), pad.weights());

  PhMatrixLayerComponent grid, gridRead;
  grid.setColumns(3);
  grid.setRows(12);
  std::vector<double> cells(36, 0.0);
  cells[4] = cells[35] = 1.0;
  grid.setCells(cells);
  grid.setOnePerRow(true);
  copied(grid, gridRead);
  EXPECT_EQ(gridRead.columns(), 3);
  expectNumbers(gridRead.cells(), cells);
}

TEST(PhControls, APadGivesBothItsNumbers) {
  Panel panel;
  auto *pad = panel.add<PhXyPadLayerComponent>(0, 0, 100, 100);
  pad->setMinimum({-1.0f, 0.0f});
  pad->setMaximum({1.0f, 10.0f});
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 75, 80));
  EXPECT_NEAR(pad->value().x(), 0.5f, 1e-4f);
  EXPECT_NEAR(pad->value().y(), 2.0f, 1e-3f);
}

// What is on top has it, and what is no control is not in the way.
TEST(PhControls, TheTopmostControlTakesThePointer) {
  Panel panel;
  auto *under = panel.add<PhToggleLayerComponent>(0, 0, 100, 100);
  auto *over = panel.add<PhToggleLayerComponent>(50, 0, 100, 100);
  panel.add<PhSolidColorLayerComponent>(0, 0, 400, 300);
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 75, 50));
  EXPECT_FALSE(under->value());
  EXPECT_TRUE(over->value());
  panel.point(Phase::Release, 75, 50);
  over->setEnabled(false);
  ASSERT_TRUE(panel.point(Phase::Press, 75, 50));
  EXPECT_TRUE(under->value());
  panel.point(Phase::Release, 75, 50);
  under->layer()->setActive(false);
  EXPECT_FALSE(panel.point(Phase::Press, 75, 50));
}

// In the editor's own view the point is a pixel of that, wherever it looks.
TEST(PhControls, TheEditorsViewReachesThem) {
  Panel panel;
  auto *toggle = panel.add<PhToggleLayerComponent>(0, 0, 100, 100);
  panel.scene->setViewportSize(800, 600);
  panel.scene->setViewZoom(2.0f);
  panel.play();
  PhScenePointer event;
  event.viewPixel = true;
  event.phase = Phase::Press;
  event.pixel = {50.0f, 50.0f}; // 25, 25 of the canvas
  panel.scene->pointer(event);
  EXPECT_TRUE(toggle->value());
  event.phase = Phase::Release;
  panel.scene->pointer(event);
  event.phase = Phase::Press;
  event.pixel = {250.0f, 250.0f};
  panel.scene->pointer(event);
  EXPECT_TRUE(toggle->value());
}

// A slider moves what is linked to it, with no graph between.
TEST(PhControls, WhatIsLinkedMovesWithIt) {
  Panel panel;
  auto *slider = panel.add<PhSliderLayerComponent>(0, 0, 40, 200);
  auto *lamp = panel.canvas->addChild(std::make_unique<PhLayer>("Lamp"));
  PhObjectExpressions::set(
      *lamp, "opacity",
      PhObjectExpressions::link("@[" + slider->id() + "].value"));
  panel.play();
  ASSERT_TRUE(panel.point(Phase::Press, 20, 150));
  panel.scene->update(1.0 / 60.0);
  EXPECT_NEAR(lamp->opacity(), 0.25f, 1e-3f);
  // And the slider with that.
  lamp->setOpacity(0.75f);
  panel.scene->update(1.0 / 60.0);
  panel.scene->update(1.0 / 60.0);
  EXPECT_NEAR(slider->value(), 0.75, 1e-3);
}

// A graph hears of a tap that began and ended between two of its steps, and
// not of what was done before it played.
TEST(PhControls, AGraphHearsOfAControl) {
  Panel panel;
  auto *button = panel.add<PhButtonLayerComponent>(0, 0, 100, 100);
  panel.play();
  panel.point(Phase::Press, 50, 50);
  panel.point(Phase::Release, 50, 50);

  PhGraphScene graph;
  auto *control = static_cast<PhControlNode *>(
      graph.graph().addNode(std::make_shared<PhControlNode>()));
  control->setTargetId(button->layer()->id());
  graph.load();
  graph.start();
  graph.update(0.01);
  const auto pulses = [&](const char *name) {
    return control->findOutput(name)->revision();
  };
  const auto pressed = pulses("pressed"), released = pulses("released"),
             changed = pulses("changed");
  graph.update(0.01);
  EXPECT_EQ(pulses("pressed"), pressed);
  panel.point(Phase::Press, 50, 50);
  panel.point(Phase::Release, 50, 50);
  graph.update(0.01);
  EXPECT_EQ(pulses("pressed"), pressed + 1);
  EXPECT_EQ(pulses("released"), released + 1);
  EXPECT_EQ(pulses("changed"), changed + 1);
  EXPECT_FALSE(control->findOutput("held")->value().toBool());
  graph.stop();
}

// Where each is, before anybody touched it; and that is no change.
TEST(PhControls, AGraphKnowsWhereAnUntouchedControlIs) {
  Panel panel;
  auto *slider = panel.add<PhSliderLayerComponent>(0, 0, 20, 20);
  slider->setMinimum(-2.0);
  slider->setMaximum(2.0);
  auto *toggle = panel.add<PhToggleLayerComponent>(20, 0, 20, 20);
  auto *button = panel.add<PhButtonLayerComponent>(40, 0, 20, 20);
  auto *selector = panel.add<PhSelectorLayerComponent>(60, 0, 20, 20);
  auto *menu = panel.add<PhMenuLayerComponent>(80, 0, 20, 20);
  auto *text = panel.add<PhTextFieldLayerComponent>(100, 0, 20, 20);
  auto *keys = panel.add<PhKeyboardLayerComponent>(120, 0, 20, 20);
  auto *range = panel.add<PhRangeSliderLayerComponent>(140, 0, 20, 20);
  auto *pad = panel.add<PhXyPadLayerComponent>(160, 0, 20, 20);
  auto *sliders = panel.add<PhMultiSliderLayerComponent>(180, 0, 20, 20);
  auto *meter = panel.add<PhMeterLayerComponent>(200, 0, 20, 20);
  auto *scope = panel.add<PhScopeLayerComponent>(220, 0, 20, 20);
  auto *list = panel.add<PhListLayerComponent>(240, 0, 20, 20);
  // As a file may have it: the values before the end they are under.
  sliders->setValues({0.5, 3.0});
  sliders->setMaximum(4.0);
  panel.play();

  PhGraphScene graph;
  auto *control = static_cast<PhControlNode *>(
      graph.graph().addNode(std::make_shared<PhControlNode>()));
  graph.load();
  graph.start();
  const auto of = [&](const PhLayerComponent *one) {
    control->setTargetId(one->layer()->id());
    graph.update(0.01);
    return control->findOutput("value")->value();
  };
  const auto changed = control->findOutput("changed")->revision();
  EXPECT_DOUBLE_EQ(of(slider).toDouble(), slider->value());
  EXPECT_TRUE(of(slider).isValid());
  for (const PhLayerComponent *one :
       std::initializer_list<const PhLayerComponent *>{toggle, button}) {
    ASSERT_TRUE(of(one).isValid());
    EXPECT_FALSE(of(one).toBool());
  }
  for (const PhLayerComponent *one :
       std::initializer_list<const PhLayerComponent *>{selector, menu, meter,
                                                       scope}) {
    ASSERT_TRUE(of(one).isValid());
    EXPECT_DOUBLE_EQ(of(one).toDouble(), 0.0);
  }
  ASSERT_TRUE(of(text).isValid());
  EXPECT_EQ(of(text).toString(), "");
  ASSERT_TRUE(of(keys).isValid());
  EXPECT_EQ(static_cast<int>(of(keys).toDouble()), keys->value());
  ASSERT_TRUE(of(list).isValid());
  EXPECT_EQ(static_cast<int>(of(list).toDouble()), list->value());
  const auto stretch = of(range).getAs<PhVector2f>();
  ASSERT_TRUE(stretch);
  EXPECT_EQ(*stretch, range->value());
  const auto spot = of(pad).getAs<PhVector2f>();
  ASSERT_TRUE(spot);
  EXPECT_EQ(*spot, pad->value());
  const auto row = of(sliders).getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(row);
  ASSERT_EQ(row->size(), 2u);
  EXPECT_DOUBLE_EQ((*row)[1].toDouble(), 3.0);
  EXPECT_EQ(control->findOutput("changed")->revision(), changed);

  // An end that is moved in over the values moves them.
  sliders->setMaximum(2.0);
  graph.update(0.01);
  const auto less =
      control->findOutput("value")->value().getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(less);
  EXPECT_DOUBLE_EQ((*less)[1].toDouble(), 2.0);
  EXPECT_EQ(control->findOutput("changed")->revision(), changed + 1);
  graph.stop();
}

// A finger along the keys plays each in turn, lower on them is harder, and the
// notes are in the sound without a step of the picture.
TEST(PhControls, AKeyboardPlaysNotes) {
  Panel panel;
  auto *keys = panel.add<PhKeyboardLayerComponent>(0, 0, 150, 100);
  keys->setOctaves(2); // C3 to C5: 15 white keys of 10 pixels
  panel.play();

  PhGraphContainer container;
  auto from = std::make_shared<PhKeyboardNotesNode>();
  from->setTargetId(keys->layer()->id());
  auto to = std::make_shared<PhNotesToTriggerNode>();
  auto *notes = from.get();
  container.addNode(from);
  container.addNode(to);
  ASSERT_NE(
      container.connect(from->findOutput("notes"), to->findInput("notes")),
      nullptr);
  EXPECT_NE(notes->processorSignature(), 0u);
  PhAudioProcessSetup setup;
  setup.sampleRate = 48000;
  auto built = phBuildSignalChain(container, setup);
  ASSERT_TRUE(built.chain) << built.error;

  const auto log = keys->state()->notes();
  uint64_t place = log->end();
  const auto next = [&] {
    PhAudioEvent event;
    int64_t frame = 0;
    EXPECT_TRUE(log->read(place, event, frame));
    return event;
  };
  ASSERT_TRUE(panel.point(Phase::Press, 5, 99));
  const PhAudioEvent first = next();
  EXPECT_EQ(first.type, PhAudioEventType::NoteOn);
  EXPECT_EQ(first.number, 48);
  EXPECT_NEAR(first.value, 1.0f, 0.02f);
  // Between C and D, high up: the black one. Then below it: the D.
  panel.point(Phase::Move, 10, 20);
  EXPECT_EQ(next().type, PhAudioEventType::NoteOff);
  const PhAudioEvent black = next();
  EXPECT_EQ(black.number, 49);
  EXPECT_LT(black.value, 0.7f);
  panel.point(Phase::Move, 12, 90);
  EXPECT_EQ(next().note, black.note);
  EXPECT_EQ(next().number, 50);
  panel.point(Phase::Move, 13, 95);
  EXPECT_EQ(place, log->end()) << "still on it";
  // Two fingers are two notes.
  ASSERT_TRUE(panel.point(Phase::Press, 45, 90, 1));
  EXPECT_EQ(next().number, 55);
  // All end with the scene.
  panel.scene->stop();
  EXPECT_EQ(next().type, PhAudioEventType::NoteOff);
  EXPECT_EQ(next().type, PhAudioEventType::NoteOff);
  EXPECT_EQ(place, log->end());
}

TEST(PhControls, AMeterAndAScopeFollowAValue) {
  Panel panel;
  auto *meter = panel.add<PhMeterLayerComponent>(0, 0, 20, 100);
  auto *scope = panel.add<PhScopeLayerComponent>(50, 0, 100, 100);
  meter->setMaximum(10.0);
  scope->setSeconds(1.0);
  panel.play();
  const uint64_t still = meter->lookRevision();
  panel.scene->updateContent();
  EXPECT_EQ(meter->lookRevision(), still) << "drawn again for nothing";
  meter->setValue(5.0);
  panel.scene->updateContent();
  EXPECT_EQ(meter->lookRevision(), still + 1);
  EXPECT_FALSE(meter->takesPointer());
  EXPECT_FALSE(panel.point(Phase::Press, 10, 50));

  for (int i = 0; i < 600; ++i) {
    scope->setValue(std::sin(i * 0.1));
    panel.scene->update(0.01);
  }
  panel.scene->updateContent();
  const PhPanelPainter::Item *line = nullptr;
  for (const auto &item : scope->look().items())
    if (item.points.size() > 2)
      line = &item;
  ASSERT_NE(line, nullptr);
  // A second of it and no more, from one side to the other.
  EXPECT_NEAR(static_cast<double>(line->points.size()), 101.0, 3.0);
  EXPECT_NEAR(line->points.front().x(), 0.0f, 1.0f);
  EXPECT_NEAR(line->points.back().x(), 100.0f, 0.5f);
}

// ── In a browser ────────────────────────────────────────────────────────────

namespace {

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

std::string at(const std::string &json, const std::string &path) {
  const auto value = phValueFromJson(json);
  const auto found = value ? phValueAt(*value, path) : std::nullopt;
  return found ? phValueText(*found) : "<none>";
}

class PhCanvasPage : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    slider = panel.add<PhSliderLayerComponent>(100, 0, 100, 200);
    text = panel.add<PhTextFieldLayerComponent>(0, 250, 200, 50);
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_TRUE(scenes->registerScene("control-page", panel.scene));
    page->setAddress("127.0.0.1");
    page->setPort(port);
    page->setPath("/panel");
    node = static_cast<PhCanvasPageNode *>(
        graph.graph().addNode(std::make_shared<PhCanvasPageNode>()));
    node->setPage(page);
    node->setCanvas(panel.canvas->id());
    node->setTitle("Lights <1>");
    panel.scene->load();
    panel.scene->start();
    graph.load();
    graph.start();
    page->enable();
    ASSERT_TRUE(playUntil([&] {
      return page->status().message.starts_with("Serving");
    })) << page->status().message;
  }
  void TearDown() override {
    graph.stop();
    while (page->isEnabled())
      page->disable();
    PhEngine::instance().findSubsystem<PhSceneServer>()->unregisterScene(
        "control-page");
  }

  void step() {
    graph.update(0.005);
    if (auto runtime = PhEngine::instance()
                           .findSubsystem<PhSceneServer>()
                           ->findRuntimeForSceneId(panel.scene->id()))
      runtime->runTaskSync([&](PhScene &scene) {
        scene.updateContent();
        scene.publishPointerRoutes();
      });
    PhEngine::instance().update();
  }
  bool playUntil(const std::function<bool()> &done,
                 std::chrono::milliseconds most = 20s) {
    const auto end = std::chrono::steady_clock::now() + most;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      step();
      std::this_thread::sleep_for(2ms);
    }
    return true;
  }
  template <typename F> auto meanwhile(F call) {
    auto answer = std::async(std::launch::async, std::move(call));
    EXPECT_TRUE(playUntil(
        [&] { return answer.wait_for(0s) == std::future_status::ready; }));
    return answer.get();
  }
  PhHttpClient client() const {
    PhHttpClient c("http://127.0.0.1:" + std::to_string(port));
    c.setReadTimeout(20);
    return c;
  }
  PhHttpClient::Response send(const std::string &body) {
    return meanwhile(
        [&] { return client().post("/panel", body, "application/json"); });
  }
  // As the page has it.
  std::string token() {
    const auto got = client().get("/panel");
    const std::string mark = "const token=\"";
    const size_t from = got.body.find(mark);
    if (from == std::string::npos)
      return {};
    const size_t begin = from + mark.size();
    return got.body.substr(begin, got.body.find('"', begin) - begin);
  }
  std::string body(const std::string &more) {
    return R"({"token":")" + known + R"(","session":"a",)" + more + "}";
  }

  Panel panel;
  PhSliderLayerComponent *slider = nullptr;
  PhTextFieldLayerComponent *text = nullptr;
  PhGraphScene graph;
  PhCanvasPageNode *node = nullptr;
  std::shared_ptr<PhWebPageResource> page =
      std::make_shared<PhWebPageResource>();
  uint16_t port = freeTcpPort();
  std::string known;
};

} // namespace

TEST_F(PhCanvasPage, ShowsTheControlsAndIsTouched) {
  const auto html = client().get("/panel");
  ASSERT_EQ(html.status, 200);
  EXPECT_NE(html.body.find("<title>Lights &lt;1&gt;</title>"),
            std::string::npos);
  known = token();
  ASSERT_EQ(known.size(), 32u);

  // Everything, to one that knows nothing.
  auto got = send(body(R"("since":0)"));
  ASSERT_EQ(got.status, 200) << got.body;
  EXPECT_EQ(at(got.body, "size[0]"), "400");
  EXPECT_EQ(at(got.body, "order[0]"), slider->layer()->id());
  EXPECT_EQ(at(got.body, "items[0].m[2]"), "100") << got.body;
  EXPECT_EQ(at(got.body, "items[0].w"), "100");
  EXPECT_EQ(at(got.body, "items[0].look[0].k"), "r");
  EXPECT_EQ(at(got.body, "items[1].x"), "true");
  const std::string version = at(got.body, "version");

  // Pressed a quarter of the way up, moved, and let go.
  const std::string layer = slider->layer()->id();
  const auto touch = [&](const std::string &phase, const std::string &y) {
    return send(body("\"events\":\"[[\\\"" + layer + "\\\",\\\"" + phase +
                     "\\\",0,0.5," + y + "]]\""));
  };
  EXPECT_EQ(touch("d", "0.75").status, 200);
  EXPECT_TRUE(
      playUntil([&] { return std::abs(slider->value() - 0.25) < 1e-3; }, 2s))
      << slider->value();
  // Only what changed, to one that knows the rest.
  got = send(body("\"since\":" + version));
  EXPECT_EQ(at(got.body, "items[0].id"), layer);
  EXPECT_EQ(at(got.body, "items[1].id"), "<none>");
  EXPECT_EQ(at(got.body, "order"), "<none>");
  touch("m", "0.1");
  EXPECT_TRUE(
      playUntil([&] { return std::abs(slider->value() - 0.9) < 1e-3; }, 2s));
  touch("u", "0.1");
  touch("m", "0.5");
  playUntil([] { return false; }, 50ms);
  EXPECT_NEAR(slider->value(), 0.9, 1e-3) << "let go of";

  EXPECT_EQ(send(body("\"layer\":\"" + text->layer()->id() +
                      "\",\"text\":\"夜の部\""))
                .status,
            200);
  EXPECT_TRUE(playUntil([&] { return text->value() == "夜の部"; }, 2s));
  // A slider takes no words, and a text field no finger.
  send(body("\"layer\":\"" + layer + "\",\"text\":\"1\""));
}

// A property panel says where its texts are, and what is typed in one goes to
// that property and no other.
TEST_F(PhCanvasPage, ATextOfAPropertyPanelIsTypedInItsPlace) {
  known = token();
  PhPropertyPanelLayerComponent *rows = nullptr;
  auto runtime = PhEngine::instance()
                     .findSubsystem<PhSceneServer>()
                     ->findRuntimeForSceneId(panel.scene->id());
  runtime->runTaskSync([&](PhScene &) {
    text->setLabel("Name");
    rows = panel.add<PhPropertyPanelLayerComponent>(200, 0, 200, 200);
    rows->setTarget(text->id());
    rows->setProperties({"textSize", "label", "value"});
  });
  std::string got;
  ASSERT_TRUE(playUntil(
      [&] {
        got = send(body(R"("since":0)")).body;
        return at(got, "items[2].f[1][4]") == "value";
      },
      5s))
      << got;
  EXPECT_EQ(at(got, "items[2].x"), "false") << "not all of it is a text";
  EXPECT_EQ(at(got, "items[2].f[0][4]"), "label");
  EXPECT_EQ(at(got, "items[2].f[0][5]"), "Name");
  EXPECT_EQ(at(got, "items[2].f[2]"), "<none>");
  const std::string layer = rows->layer()->id();
  const auto type = [&](const std::string &place, const std::string &what) {
    send(body("\"layer\":\"" + layer + "\",\"place\":\"" + place +
              "\",\"text\":\"" + what + "\""));
  };
  type("label", "名前");
  EXPECT_TRUE(playUntil([&] { return text->label() == "名前"; }, 2s));
  type("textSize", "40");
  type("nothing", "40");
  type("", "40");
  playUntil([] { return false; }, 50ms);
  EXPECT_FLOAT_EQ(text->textSize(), 0.0f);
  EXPECT_EQ(text->value(), "");
}

// Another site's page, or one of an earlier run, does not know the word; and
// nonsense is passed over.
TEST_F(PhCanvasPage, TakesNothingFromWhoDoesNotKnowTheToken) {
  known = "guess";
  const std::string layer = slider->layer()->id();
  const std::string press =
      "\"events\":\"[[\\\"" + layer + "\\\",\\\"d\\\",0,0.5,0.1]]\"";
  EXPECT_EQ(send(body(press)).status, 409);
  known = token();
  // Not as JSON, as another site could send it without asking.
  const auto plain = meanwhile(
      [&] { return client().post("/panel", body(press), "text/plain"); });
  EXPECT_EQ(plain.status, 409);
  for (const char *nonsense :
       {"\"events\":\"\"", "\"events\":\"[1,[],[2,3,4,5,6]]\"",
        "\"events\":\"[[\\\"none\\\",\\\"d\\\",0,0.5,0.1]]\"",
        "\"events\":\"[[\\\"none\\\",\\\"d\\\",99999999999,0.5,0.1]]\"",
        "\"events\":\"[[\\\"none\\\",\\\"m\\\",0,1e300,0.1]]\"",
        "\"layer\":\"none\",\"text\":\"x\"", "\"since\":-4", "\"x\":1"})
    EXPECT_EQ(send(body(nonsense)).status, 200) << nonsense;
  playUntil([] { return false; }, 50ms);
  EXPECT_DOUBLE_EQ(slider->value(), 0.0);
}

// With nothing new the answer waits for something to be.
TEST_F(PhCanvasPage, AnAnswerWaitsForNews) {
  known = token();
  const std::string version = at(send(body(R"("since":0)")).body, "version");
  auto waiting = std::async(std::launch::async, [&] {
    return client().post("/panel", body("\"since\":" + version),
                         "application/json");
  });
  playUntil([] { return false; }, 200ms);
  EXPECT_EQ(waiting.wait_for(0s), std::future_status::timeout);
  PhEngine::instance()
      .findSubsystem<PhSceneServer>()
      ->findRuntimeForSceneId(panel.scene->id())
      ->runTaskSync([&](PhScene &) { slider->setValue(0.5); });
  EXPECT_TRUE(playUntil(
      [&] { return waiting.wait_for(0s) == std::future_status::ready; }, 2s));
  EXPECT_EQ(at(waiting.get().body, "items[0].id"), slider->layer()->id());
}

// What a sensor follows touches the canvas as fingers do: where it is first
// seen it presses, then drags, and lets go when it is gone.
TEST_F(PhCanvasPage, WhatASensorFollowsTouchesTheControls) {
  auto *touch = static_cast<PhCanvasTouchNode *>(
      graph.graph().addNode(std::make_shared<PhCanvasTouchNode>()));
  touch->setCanvas(panel.canvas->id());
  touch->setAreaMin({0.0f, 3.0f}); // a wall 4 by 3 metres, y down it
  touch->setAreaMax({4.0f, 0.0f});
  graph.stop();
  graph.start();
  const auto see = [&](std::vector<std::pair<int, PhVector2f>> things) {
    auto frame = std::make_shared<PhObjectFrame>();
    for (const auto &[id, at] : things) {
      PhTrackedObject object;
      object.id = id;
      object.position = PhVector3f(at.x(), 0.0f, at.y());
      frame->objects.push_back(object);
    }
    touch->findInput("frame")->setValue(PhVariant(frame));
  };
  const auto becomes = [&](double value) {
    return playUntil([&] { return std::abs(slider->value() - value) < 1e-3; },
                     2s);
  };
  // The slider is at 100..200 x 0..200 of the canvas's 400 x 300 pixels.
  see({{1, {1.5f, 1.5f}}});
  EXPECT_TRUE(becomes(0.25)) << slider->value();
  EXPECT_DOUBLE_EQ(touch->findOutput("held")->value().toDouble(), 1.0);
  see({{1, {3.5f, 2.8f}}});
  EXPECT_TRUE(becomes(0.9)) << "held wherever it goes: " << slider->value();
  // Another, that was first beside it, does nothing by coming over it.
  see({{1, {3.5f, 2.8f}}, {2, {3.5f, 1.0f}}});
  playUntil([] { return false; }, 50ms);
  see({{1, {3.5f, 2.8f}}, {2, {1.5f, 1.0f}}});
  playUntil([] { return false; }, 50ms);
  EXPECT_NEAR(slider->value(), 0.9, 1e-3);
  EXPECT_DOUBLE_EQ(touch->findOutput("touches")->value().toDouble(), 2.0);
  EXPECT_DOUBLE_EQ(touch->findOutput("held")->value().toDouble(), 1.0);
  // Let go of, and taken by one that comes anew.
  see({});
  playUntil([] { return false; }, 50ms);
  EXPECT_DOUBLE_EQ(touch->findOutput("touches")->value().toDouble(), 0.0);
  EXPECT_NEAR(slider->value(), 0.9, 1e-3);
  see({{3, {1.5f, 2.0f}}});
  EXPECT_TRUE(becomes(0.5)) << slider->value();
}

// A finger that was recorded and is never lifted in the take: it moves the
// slider the same way each time round, letting go of it in between.
TEST_F(PhCanvasPage, ARecordedFingerMovesAControlOverAndOver) {
  const auto file = PhFilePath::userRoot() / "slider.mcap";
  {
    PhObjectSensor touches("Touches");
    PhSensorRecordingWriter writer;
    std::string error;
    ASSERT_TRUE(writer.open(file, "", "", error)) << error;
    writer.record(touches);
    // Down the wall and up again, then away from the slider: 0.8 seconds.
    int step = 0;
    for (const auto &[x, y] :
         {std::pair{1.5f, 1.5f}, {1.5f, 2.8f}, {3.5f, 2.8f}}) {
      PhObjectFrame frame;
      frame.stamp.hostTimeNs = 1'000'000'000 + int64_t{step++} * 400'000'000;
      PhTrackedObject finger;
      finger.id = 1;
      finger.position = PhVector3f(x, 0.0f, y);
      frame.objects = {finger};
      touches.publish(std::move(frame));
      writer.record(touches);
    }
  }
  auto playback = std::make_shared<PhSensorPlaybackResource>();
  playback->setPath(PhFilePath::toUtf8(file));
  auto *sensor = static_cast<PhObjectSensorNode *>(
      graph.graph().addNode(std::make_shared<PhObjectSensorNode>()));
  sensor->setDevice(PhRef<PhSensorSourceResource>(playback));
  auto *touch = static_cast<PhCanvasTouchNode *>(
      graph.graph().addNode(std::make_shared<PhCanvasTouchNode>()));
  touch->setCanvas(panel.canvas->id());
  touch->setAreaMin({0.0f, 3.0f});
  touch->setAreaMax({4.0f, 0.0f});
  ASSERT_TRUE(graph.graph().connect(sensor->findOutput("frame"),
                                    touch->findInput("frame")));
  graph.stop();
  graph.start();
  playback->enable();
  const auto becomes = [&](double value) {
    return playUntil([&] { return std::abs(slider->value() - value) < 1e-3; },
                     3s);
  };
  for (int round = 0; round < 3; ++round) {
    // One that was dragged back from beside the slider would hold on to it as
    // well: that it was let go of is told by its id.
    EXPECT_TRUE(becomes(0.25)) << round << ": " << slider->value();
    EXPECT_NEAR(sensor->findOutput("id")->value().toDouble(),
                round * 1'000'000 + 1, 0.5);
    EXPECT_DOUBLE_EQ(touch->findOutput("held")->value().toDouble(), 1.0);
    EXPECT_TRUE(becomes(0.9)) << round << ": " << slider->value();
  }
  playback->disable();
}
