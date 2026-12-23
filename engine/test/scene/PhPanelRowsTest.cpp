// Controls made of rows: a List, whose rows are a table's, and a Property
// Panel, whose rows are the properties of an object -- what a pointer and a
// keyboard do to them, and how they follow what they show.

#include <PhEngine.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <input/PhTextInput.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/control/PhTableResource.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhButtonLayerComponents.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhFaderLayerComponents.hpp>
#include <scene/composite/components/PhLayoutLayerComponent.hpp>
#include <scene/composite/components/PhListLayerComponent.hpp>
#include <scene/composite/components/PhPropertyPanelLayerComponent.hpp>
#include <scene/composite/components/PhSolidColorLayerComponent.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Phase = PhScenePointer::Phase;
using Names = std::vector<std::string>;

// A canvas of 400 x 300 with controls on it, laid out from its top-left.
struct Panel {
  std::shared_ptr<PhSceneComposite> scene =
      std::make_shared<PhSceneComposite>();
  PhLayer *canvas =
      scene->rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  std::map<int, PhPointerRoute> routes;

  Panel() {
    canvas->setSize({400.0f, 300.0f});
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  }
  ~Panel() { PhPointerRoutes::forgetScene(scene->id()); }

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
  // At a pixel of the canvas.
  void point(Phase phase, float x, float y, int pointer = 0,
             float scroll = 1.0f) {
    if (phase == Phase::Press || phase == Phase::Scroll) {
      scene->publishPointerRoutes();
      const auto route =
          PhPointerRoutes::resolve(scene->id(), canvas->id(), x, y);
      ASSERT_TRUE(route && !route->layerId.empty()) << x << ", " << y;
      routes[pointer] = *route;
    }
    const PhPointerRoute &route = routes.at(pointer);
    PhScenePointer event;
    event.phase = phase;
    event.pointer = pointer;
    event.layerId = route.layerId;
    event.uv = route.pictureUv(x, y);
    event.scroll = {0.0f, scroll};
    scene->pointer(event);
    scene->updateContent();
  }
  void tap(float x, float y) {
    point(Phase::Press, x, y);
    point(Phase::Release, x, y);
  }
  void drag(float x0, float y0, float x1, float y1) {
    point(Phase::Press, x0, y0);
    for (int i = 1; i <= 10; ++i) {
      const float at = static_cast<float>(i) / 10.0f;
      point(Phase::Move, x0 + (x1 - x0) * at, y0 + (y1 - y0) * at);
    }
    point(Phase::Release, x1, y1);
  }
};

// The texts of a look, but for those that are cut off altogether.
Names wordsOn(const PhControlLayerComponent &control) {
  Names words;
  for (const auto &item : control.look().items())
    if (item.kind == PhPanelPainter::Item::Kind::Text &&
        (!item.clip || item.clip->intersects(item.rect)))
      words.push_back(item.text);
  return words;
}
bool says(const PhControlLayerComponent &control, const std::string &word) {
  return std::ranges::count(wordsOn(control), word) > 0;
}

std::shared_ptr<PhTableResource> tableOf(const std::string &text) {
  auto table = std::make_shared<PhTableResource>();
  table->setTable(text);
  return table;
}

int countOf(PhObject &object, const std::string &property,
            const std::function<void()> &during) {
  int told = 0;
  const auto id =
      object.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
        told += event.propertyPath == property ? 1 : 0;
      });
  during();
  object.propertyChanged().disconnect(id);
  return told;
}

} // namespace

// ── What is cut off ─────────────────────────────────────────────────────────

TEST(PhPanelPainterClip, NothingIsLeftOutsideOfIt) {
  PhPanelPainter painter;
  const PhColor red{1.0f, 0.0f, 0.0f, 1.0f};
  painter.clipTo({10.0f, 10.0f, 20.0f, 20.0f});
  painter.rect({0.0f, 0.0f, 100.0f, 15.0f}, red);
  painter.disc({30.0f, 30.0f}, 8.0f, red);
  painter.rect({50.0f, 50.0f, 10.0f, 10.0f}, red);
  painter.clipNoMore();
  painter.rect({200.0f, 0.0f, 10.0f, 10.0f}, red);
  ASSERT_EQ(painter.batches().size(), 1u);
  const auto &shape = painter.batches()[0].shape;
  double inside = 0.0, free = 0.0;
  for (size_t i = 0; i + 2 < shape.indices.size(); i += 3) {
    std::array<PhVector2f, 3> p;
    for (size_t k = 0; k < 3; ++k)
      p[k] = {shape.vertices[shape.indices[i + k] * 2],
              shape.vertices[shape.indices[i + k] * 2 + 1]};
    const double area =
        std::abs((p[1].x() - p[0].x()) * (p[2].y() - p[0].y()) -
                 (p[2].x() - p[0].x()) * (p[1].y() - p[0].y())) *
        0.5;
    if (p[0].x() >= 199.0f) {
      free += area;
      continue;
    }
    inside += area;
    for (const PhVector2f &each : p) {
      EXPECT_GE(each.x(), 10.0f - 1e-3f);
      EXPECT_GE(each.y(), 10.0f - 1e-3f);
      EXPECT_LE(each.x(), 30.0f + 1e-3f);
      EXPECT_LE(each.y(), 30.0f + 1e-3f);
    }
  }
  // 20 x 5 of the first, a quarter of the disc, and none of the third.
  EXPECT_NEAR(inside, 100.0 + 3.14159 * 64.0 / 4.0, 1.0);
  EXPECT_NEAR(free, 100.0, 1e-3);
  // A browser is told the same.
  const std::string json = painter.json();
  EXPECT_NE(json.find("\"q\":[10.0,10.0,20.0,20.0]"), std::string::npos)
      << json;
}

// ── A list ──────────────────────────────────────────────────────────────────

// Rows of 30 pixels from the fifth on.
TEST(PhListControl, ATapChoosesARowAndADragScrolls) {
  Panel panel;
  auto *list = panel.add<PhListLayerComponent>(0, 0, 200, 128);
  Names items;
  for (int i = 0; i < 20; ++i)
    items.push_back("Cue " + std::to_string(i));
  list->setItems(items);
  list->setRowHeight(30.0f);
  panel.play();
  EXPECT_EQ(list->value(), -1);
  EXPECT_EQ(list->selected(), "");
  EXPECT_TRUE(says(*list, "Cue 3"));
  EXPECT_FALSE(says(*list, "Cue 4")) << "drawn, and nobody sees it";

  panel.point(Phase::Press, 50, 4 + 45);
  EXPECT_EQ(list->value(), -1) << "it may still become a drag";
  panel.point(Phase::Move, 52, 4 + 47);
  panel.point(Phase::Release, 52, 4 + 47);
  EXPECT_EQ(list->value(), 1);
  EXPECT_EQ(list->selected(), "Cue 1");

  panel.drag(50, 100, 50, 40);
  EXPECT_FLOAT_EQ(list->scrolled(), 60.0f);
  EXPECT_EQ(list->value(), 1) << "a drag chooses nothing";
  EXPECT_FALSE(says(*list, "Cue 1"));
  EXPECT_TRUE(says(*list, "Cue 5"));
  panel.tap(50, 4 + 15);
  EXPECT_EQ(list->value(), 2);

  // The wheel, and no further than there is.
  panel.point(Phase::Scroll, 50, 50, 0, -100.0f);
  EXPECT_FLOAT_EQ(list->scrolled(), 20.0f * 30.0f - 120.0f);
  panel.point(Phase::Scroll, 50, 50, 0, 100.0f);
  EXPECT_FLOAT_EQ(list->scrolled(), 0.0f);

  panel.point(Phase::Press, 50, 4 + 105);
  panel.point(Phase::Cancel, 50, 4 + 105);
  EXPECT_EQ(list->value(), 2) << "called off";
}

TEST(PhListControl, ItShowsATableAndFollowsIt) {
  Panel panel;
  auto *list = panel.add<PhListLayerComponent>(0, 0, 300, 200);
  const auto table = tableOf("name, seconds, note\nOpening, 12.5, warm\n"
                             "Solo, 90, cold\n");
  list->setTable(PhRef<PhTableResource>(table));
  list->setColumns({"name", "seconds", "nothing"});
  list->setRowHeight(30.0f);
  panel.play();
  EXPECT_EQ(wordsOn(*list),
            (Names{"name", "seconds", "Opening", "12.5", "Solo", "90"}));
  // Under the names.
  panel.tap(50, 30 + 45);
  EXPECT_EQ(list->value(), 1);
  EXPECT_EQ(list->selected(), "Solo");
  panel.tap(50, 15);
  EXPECT_EQ(list->value(), 1) << "the names are no row";
  panel.tap(50, 30 + 105);
  EXPECT_EQ(list->value(), 1) << "nor is what is under the last";

  const uint64_t still = list->lookRevision();
  panel.scene->updateContent();
  EXPECT_EQ(list->lookRevision(), still) << "drawn again for nothing";

  EXPECT_EQ(countOf(*list, "selected",
                    [&] {
                      table->setValue(1, "name", PhVariant("Duet"));
                      table->addRow(PhVariant(std::string("x")));
                      panel.scene->updateContent();
                    }),
            1);
  EXPECT_EQ(list->selected(), "Duet");
  table->clear();
  panel.scene->updateContent();
  EXPECT_EQ(list->value(), 1) << "kept for when there are rows again";
  EXPECT_EQ(list->selected(), "");
  list->setHeader(false);
  list->setColumns({});
  panel.scene->updateContent();
  EXPECT_TRUE(wordsOn(*list).empty());
}

TEST(PhListControl, WhatIsChosenElsewhereComesIntoView) {
  Panel panel;
  auto *list = panel.add<PhListLayerComponent>(0, 0, 200, 128);
  list->setItems(Names(100, "x"));
  list->setRowHeight(30.0f);
  list->setValue(50);
  panel.play();
  EXPECT_FLOAT_EQ(list->scrolled(), 51.0f * 30.0f - 120.0f);
  list->setValue(49);
  panel.scene->updateContent();
  EXPECT_FLOAT_EQ(list->scrolled(), 51.0f * 30.0f - 120.0f)
      << "it is seen already";
  list->setValue(2);
  panel.scene->updateContent();
  EXPECT_FLOAT_EQ(list->scrolled(), 60.0f);
  list->setValue(5000);
  panel.scene->updateContent();
  EXPECT_EQ(list->selected(), "");
  list->setValue(-7);
  EXPECT_EQ(list->value(), -1);
  // Fewer rows than it was scrolled over.
  list->setItems({"a", "b"});
  panel.scene->updateContent();
  EXPECT_FLOAT_EQ(list->scrolled(), 0.0f);
}

// ── The properties of an object ─────────────────────────────────────────────

namespace {

struct Properties : Panel {
  PhPropertyPanelLayerComponent *rows =
      add<PhPropertyPanelLayerComponent>(0, 0, 300, 300);

  // The middle of a row's value, or as far along it.
  PhVector2f at(const std::string &property, float along = 0.5f) const {
    const PhRectf rect = rows->rowRect(property);
    EXPECT_GT(rect.width(), 0.0f) << property;
    return {rect.x() + rect.width() * along, rect.center().y()};
  }
  void tapOn(const std::string &property, float along = 0.5f) {
    const PhVector2f where = at(property, along);
    tap(where.x(), where.y());
  }
  void watch(const PhObject &object, Names names = {}) {
    rows->setTarget(object.id());
    rows->setProperties(names);
  }
};

} // namespace

TEST(PhPropertyPanel, EachKindOfValueHasWhatFitsIt) {
  Properties panel;
  auto *layout = panel.add<PhLayoutLayerComponent>(300, 0, 100, 100);
  layout->setSpacing({4.0f, 8.0f});
  panel.watch(*layout);
  panel.play();
  // The number of columns is a grid's, and where the room goes that is left is
  // only asked when it is not filled.
  Names rows = panel.rows->rows();
  EXPECT_EQ(Names(rows.begin(), rows.begin() + 5),
            (Names{"direction", "fill", "align", "spacing", "padding"}));
  EXPECT_TRUE(says(*panel.rows, "Spacing"));
  EXPECT_TRUE(says(*panel.rows, "4.0"));

  EXPECT_TRUE(says(*panel.rows, "Layout")) << "it has no name of its own";

  // A switch, a choice whose words are beside each other.
  panel.tapOn("fill");
  EXPECT_FALSE(layout->fill());
  panel.tapOn("direction", 0.9f);
  EXPECT_EQ(layout->direction(), PhLayoutDirection::Grid);
  rows = panel.rows->rows();
  EXPECT_EQ(
      Names(rows.begin(), rows.begin() + 6),
      (Names{"direction", "columns", "fill", "align", "pack", "spacing"}));

  // One of too many words for that goes on to the next, and back.
  EXPECT_EQ(layout->pack(), PhLayoutPack::Start);
  panel.tapOn("pack", 0.9f);
  EXPECT_EQ(layout->pack(), PhLayoutPack::Center);
  panel.tapOn("pack", 0.1f);
  panel.tapOn("pack", 0.1f);
  EXPECT_EQ(layout->pack(), PhLayoutPack::SpaceBetween);

  // A number with no ends goes with the drag, each part by itself. It is moved
  // along the row: across the rows it scrolls.
  panel.rows->layer()->setSize({300.0f, 280.0f});
  panel.rows->setProperties({"spacing", "columns"});
  panel.scene->updateContent();
  const PhVector2f second = panel.at("spacing", 0.75f);
  panel.drag(second.x(), second.y(), second.x() + 46.0f, second.y());
  EXPECT_FLOAT_EQ(layout->spacing().x(), 4.0f);
  EXPECT_NEAR(layout->spacing().y(), 28.0f, 1.01f);
  const PhVector2f columns = panel.at("columns");
  panel.drag(columns.x(), columns.y(), columns.x() - 90.0f, columns.y());
  EXPECT_EQ(layout->columns(), 0) << "no less than its least";
}

TEST(PhPropertyPanel, ASliderAndAColourAreMovedAndFollow) {
  Properties panel;
  auto *lamp = panel.add<PhSolidColorLayerComponent>(300, 0, 100, 100);
  PhLayer *layer = lamp->layer();
  panel.watch(*layer, {"opacity"});
  panel.play();
  panel.tapOn("opacity", 0.25f);
  EXPECT_NEAR(layer->opacity(), 0.25f, 1e-3f);
  const PhVector2f from = panel.at("opacity", 0.25f);
  const PhVector2f to = panel.at("opacity", 0.75f);
  panel.drag(from.x(), from.y(), to.x(), to.y() + 60.0f);
  EXPECT_NEAR(layer->opacity(), 0.75f, 1e-3f);
  layer->setOpacity(0.5f);
  panel.scene->updateContent();
  EXPECT_TRUE(says(*panel.rows, "0.5"));

  lamp->setColor({0.2f, 0.4f, 0.6f, 1.0f});
  panel.watch(*lamp, {"color"});
  panel.scene->updateContent();
  // The red, right after the patch that shows it, and the blue with another
  // finger, both in one step.
  const PhRectf row = panel.rows->rowRect("color");
  const float y = row.center().y();
  const float first = row.x() + row.height() + 4.0f;
  const float each = (row.x() + row.width() - first + 4.0f) / 4.0f;
  panel.tap(first + (each - 4.0f) * 0.5f, y);
  panel.tap(first + each * 2.0f + (each - 4.0f) * 0.25f, y);
  EXPECT_NEAR(lamp->color().r, 0.5f, 1e-2f);
  EXPECT_NEAR(lamp->color().g, 0.4f, 1e-4f);
  EXPECT_NEAR(lamp->color().b, 0.25f, 1e-2f);
}

TEST(PhPropertyPanel, WhatSomethingElseDecidesIsOnlyRead) {
  Properties panel;
  auto *slider = panel.add<PhSliderLayerComponent>(300, 0, 50, 100);
  auto *toggle = panel.add<PhToggleLayerComponent>(300, 100, 50, 50);
  toggle->setValue(true);
  ASSERT_EQ(PhObjectExpressions::whyNot(*slider, "value"), "");
  PhObjectExpressions::set(*slider, "value", "0.5 + 0");
  panel.watch(*slider, {"value", "maximum", "nothing", "font"});
  panel.play();
  panel.scene->update(0.01);
  panel.scene->updateContent();
  EXPECT_NEAR(slider->value(), 0.5, 1e-9);
  EXPECT_EQ(panel.rows->rows(), (Names{"value", "maximum", "nothing", "font"}));
  panel.tapOn("value", 0.9f);
  panel.tapOn("nothing");
  panel.tapOn("font");
  EXPECT_NEAR(slider->value(), 0.5, 1e-9);

  // Placed by a layout: its size is not a hand's to set.
  panel.canvas->addComponent(std::make_shared<PhLayoutLayerComponent>());
  panel.watch(*toggle->layer(), {"size", "opacity"});
  panel.scene->updateContent();
  panel.scene->updateContent();
  ASSERT_TRUE(toggle->layer()->isPlaced());
  const PhVector2f own = toggle->layer()->ownSize();
  const PhVector2f size = panel.at("size", 0.2f);
  panel.rows->onPointer(
      {.phase = Phase::Press, .at = size, .size = panel.rows->layer()->size()});
  panel.rows->onPointer({.phase = Phase::Move,
                         .at = {size.x() + 60.0f, size.y()},
                         .size = panel.rows->layer()->size()});
  panel.rows->onPointer({.phase = Phase::Release,
                         .at = {size.x() + 60.0f, size.y()},
                         .size = panel.rows->layer()->size()});
  EXPECT_EQ(toggle->layer()->ownSize(), own);
}

TEST(PhPropertyPanel, ManyRowsScrollAndTheirNamesAreTheHandle) {
  Properties panel;
  auto *slider = panel.add<PhSliderLayerComponent>(300, 0, 50, 100);
  panel.watch(*slider);
  panel.rows->setRowHeight(60.0f);
  panel.play();
  ASSERT_GT(panel.rows->rows().size(), 6u);
  const float before = panel.rows->rowRect("value").y();
  panel.drag(20, 250, 20, 130);
  EXPECT_FLOAT_EQ(panel.rows->rowRect("value").y(), before - 120.0f);
  // Down a slider, which leaves it as it is.
  slider->setValue(0.5);
  panel.point(Phase::Scroll, 20, 100, 0, 100.0f);
  const PhVector2f value = panel.at("value", 0.9f);
  panel.drag(value.x(), value.y(), value.x(), value.y() - 50.0f);
  EXPECT_DOUBLE_EQ(slider->value(), 0.5);
  EXPECT_FLOAT_EQ(panel.rows->rowRect("value").y(), before - 50.0f);
  // Its one text is out of sight, and still the only place for one.
  panel.point(Phase::Scroll, 20, 100, 0, -100.0f);
  ASSERT_EQ(panel.rows->textPlaces().size(), 1u);
  EXPECT_EQ(panel.rows->textPlaces()[0].name, "label");
  EXPECT_TRUE(panel.rows->textPlaces()[0].rect.isEmpty());
  // Another object begins at the top; none is nothing.
  panel.rows->setTarget("nobody");
  panel.scene->updateContent();
  EXPECT_TRUE(panel.rows->rows().empty());
  EXPECT_TRUE(says(*panel.rows, "The object is not there"));
}

// The keyboard comes with the press, and is given back unless a text was
// pressed.
TEST(PhPropertyPanel, ATextIsTypedInItsRow) {
  Properties panel;
  auto *button = panel.add<PhButtonLayerComponent>(300, 0, 100, 50);
  auto *other = panel.add<PhTextFieldLayerComponent>(300, 60, 100, 50);
  other->setLabel("Two");
  button->setLabel("Go");
  panel.watch(*button, {"label", "textSize"});
  panel.play();
  ASSERT_TRUE(panel.rows->takesText());
  const auto press = [&](const std::string &property) {
    auto session = std::make_shared<PhTextSession>();
    panel.rows->beginTyping(session);
    panel.tapOn(property, 0.95f);
    return session;
  };
  const auto type = [&](PhTextInput::Kind kind, const std::string &text = {}) {
    PhTextInput input;
    input.kind = kind;
    input.text = text;
    panel.rows->onTextInput(input);
    panel.scene->updateContent();
  };
  using Kind = PhTextInput::Kind;
  auto session = press("textSize");
  EXPECT_TRUE(session->told().ended);
  EXPECT_FALSE(panel.rows->isTyping());

  session = press("label");
  EXPECT_TRUE(panel.rows->isTyping());
  EXPECT_FALSE(session->told().ended);
  type(Kind::Insert, "!");
  type(Kind::Compose, "ばん");
  EXPECT_TRUE(says(*panel.rows, "Go!ばん"));
  EXPECT_EQ(button->label(), "Go");
  const PhRectf row = panel.rows->rowRect("label");
  EXPECT_GT(session->told().caret.x(), row.x() / 300.0f);
  EXPECT_LT(session->told().caret.y(), (row.y() + row.height()) / 300.0f);
  type(Kind::Accept);
  EXPECT_TRUE(panel.rows->isTyping()) << "the input method's key";
  type(Kind::Compose);
  type(Kind::Insert, "晩");
  type(Kind::Accept);
  EXPECT_EQ(button->label(), "Go!晩");
  EXPECT_TRUE(session->told().ended);

  session = press("label");
  type(Kind::Insert, "x");
  type(Kind::Cancel);
  EXPECT_EQ(button->label(), "Go!晩");
  EXPECT_TRUE(session->told().ended);

  // Something else in it is pressed: what was typed is kept. The keyboard is
  // the same one, as the window has it.
  session = press("label");
  type(Kind::Insert, "?");
  panel.tapOn("textSize");
  EXPECT_EQ(button->label(), "Go!晩?");
  EXPECT_TRUE(session->told().ended);

  // Another object is shown, or none: it is the last one's.
  session = press("label");
  type(Kind::Insert, "1");
  panel.rows->setTarget(other->id());
  panel.scene->updateContent();
  EXPECT_EQ(button->label(), "Go!晩?1");
  EXPECT_EQ(other->label(), "Two");
  EXPECT_TRUE(session->told().ended);
}

// ── Of another scene ────────────────────────────────────────────────────────

namespace {

class PhPropertyPanelAcross : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }
};

} // namespace

TEST_F(PhPropertyPanelAcross, AnObjectOfAnotherSceneIsMovedAndFollowed) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  Properties panel;
  Panel show;
  auto *picture = show.add<PhButtonLayerComponent>(0, 0, 100, 100);
  picture->setLabel("Curtain");
  PhLayer *layer = picture->layer();
  auto *columns = show.add<PhLayoutLayerComponent>(100, 0, 100, 100);
  ASSERT_TRUE(scenes->registerScene("rows-panel", panel.scene));
  ASSERT_TRUE(scenes->registerScene("rows-show", show.scene));
  scenes->loadScene(show.scene->id());
  scenes->startScene(show.scene->id());
  scenes->loadScene(panel.scene->id());
  panel.watch(*layer, {"opacity", "active"});
  scenes->startScene(panel.scene->id());

  const auto mine = scenes->findRuntimeForSceneId(panel.scene->id());
  auto theirs = scenes->findRuntimeForSceneId(show.scene->id());
  ASSERT_TRUE(mine && theirs);
  const auto here = [&](const std::function<void()> &work) {
    mine->runTaskSync([&](PhScene &) { work(); });
  };
  const auto until = [&](const std::function<bool()> &done) {
    for (int i = 0; i < 400; ++i) {
      PhEngine::instance().update();
      bool is = false;
      here([&] {
        panel.scene->updateContent();
        is = done();
      });
      if (is)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  };
  const auto opacity = [&] {
    float now = 0.0f;
    theirs->runTaskSync([&](PhScene &) { now = layer->opacity(); });
    return now;
  };
  ASSERT_TRUE(until([&] { return panel.rows->rows().size() == 2; }));

  here([&] {
    panel.tapOn("opacity", 0.25f);
    // Shown as it was set, also before the other scene has it.
    EXPECT_TRUE(says(*panel.rows, "0.25"));
  });
  EXPECT_TRUE(until([&] { return true; }));
  for (int i = 0; i < 200 && std::abs(opacity() - 0.25f) > 1e-3f; ++i) {
    PhEngine::instance().update();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_NEAR(opacity(), 0.25f, 1e-3f);

  theirs->runTaskSync([&](PhScene &) { layer->setOpacity(0.625f); });
  EXPECT_TRUE(until([&] { return says(*panel.rows, "0.625"); }));

  // A choice of a component there, and a press right after the panel was given
  // another object, which is on nothing yet.
  here([&] {
    panel.watch(*columns, {"direction"});
    const PhVector2f where{panel.rows->layer()->size().x() - 20.0f, 60.0f};
    for (const Phase phase : {Phase::Press, Phase::Release})
      panel.rows->onPointer(
          {.phase = phase, .at = where, .size = panel.rows->layer()->size()});
  });
  ASSERT_TRUE(until([&] { return panel.rows->rows() == Names{"direction"}; }));
  here([&] { panel.tapOn("direction", 0.9f); });
  EXPECT_TRUE(until([&] {
    PhLayoutDirection now{};
    theirs->runTaskSync([&](PhScene &) { now = columns->direction(); });
    return now == PhLayoutDirection::Grid;
  }));
  here([&] { panel.watch(*layer, {"opacity", "active"}); });
  ASSERT_TRUE(until([&] { return panel.rows->rows().size() == 2; }));

  // Its scene is closed, and opened again.
  theirs.reset();
  scenes->unregisterScene("rows-show");
  EXPECT_TRUE(until([&] { return panel.rows->rows().empty(); }));
  ASSERT_TRUE(scenes->registerScene("rows-show", show.scene));
  EXPECT_TRUE(until([&] { return panel.rows->rows().size() == 2; }));
  scenes->unregisterScene("rows-show");
  scenes->unregisterScene("rows-panel");
}
