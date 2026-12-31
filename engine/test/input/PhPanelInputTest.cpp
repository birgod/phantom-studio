// Fingers and a keyboard at an output window that shows a panel: from SDL's
// events, through the window's canvas, to the controls on it. The window is on
// SDL's offscreen driver, so it is there on a machine with no screen as well;
// nothing can be presented there, so it is the output's that shows nothing.

#include <PhEngine.hpp>
#include <core/PhObjectMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/input/PhInputNodes.hpp>
#include <input/PhInputServer.hpp>
#include <input/PhTextInput.hpp>
#include <os/PhWindow.hpp>
#include <output/PhOutputServer.hpp>
#include <output/PhOutputTarget.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/output/PhOutputResource.hpp>
#include <resource/output/PhWindowOutputResource.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhButtonLayerComponents.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhFaderLayerComponents.hpp>
#include <scene/composite/components/PhPropertyPanelLayerComponent.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace {

constexpr const char *kScene = "scenes/touched.scene";
constexpr const char *kDevice = "devices/touched";

// SDL's number for the window there is.
uint32_t gWindow = 0;

class WindowTarget : public PhOutputTarget {
public:
  bool open() override {
    _window.create(800, 600, "Touched");
    return _window.isValid();
  }
  void close() override { _window.destroy(); }
  void present(PhOutputCompositor &,
               const std::vector<PhOutputFeed> &) override {}
  PhOutputTargetCaps caps() const override {
    PhOutputTargetCaps caps;
    caps.requiresMainThread = true;
    return caps;
  }
  uint32_t windowId() const override { return gWindow; }

private:
  PhWindow _window;
};

class WindowDevice : public PhOutputResource {
public:
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &) override {
    return std::make_unique<WindowTarget>();
  }
  PhVector2i defaultResolution() const override { return {800, 600}; }
};

// Writes down what it is told.
class Listening : public PhLayerComponent {
public:
  bool hovers = true;
  std::string pointers;
  std::string scripts; // what a script on the layer hears
  std::vector<PhTextInput> typed;
  std::shared_ptr<PhTextSession> session;

  bool takesPointer() const override { return true; }
  bool takesHover() const override { return hovers; }
  void onPointer(const PhLayerPointer &pointer) override {
    pointers += "mprsc"[static_cast<int>(pointer.phase)];
  }
  void onPointerDown(const PhLayerPointer &) override { scripts += "d"; }
  void onPointerUp(const PhLayerPointer &) override { scripts += "u"; }
  void onPointerMove(const PhLayerPointer &) override { scripts += "m"; }
  bool takesText() const override { return true; }
  void beginTyping(std::shared_ptr<PhTextSession> begun) override {
    session = std::move(begun);
  }
  void onTextInput(const PhTextInput &input) override {
    typed.push_back(input);
  }
  void endTyping(const std::shared_ptr<PhTextSession> &) override {
    session.reset();
  }
};

// A canvas of 400 x 300 on a window of 800 x 600: a pixel of it is two of the
// window's.
class PhPanelInput : public ::testing::Test {
protected:
  static bool _engineReady;

  PhSceneServer *_scenes = nullptr;
  PhOutputServer *_outputs = nullptr;
  PhInputServer *_input = nullptr;
  std::shared_ptr<PhSceneComposite> _scene;
  PhLayer *_canvas = nullptr;
  std::shared_ptr<WindowDevice> _device;
  uint64_t _output = 0;
  uint32_t _window = 0;

  PhSliderLayerComponent *_left = nullptr;
  PhSliderLayerComponent *_right = nullptr;
  PhTextFieldLayerComponent *_name = nullptr;
  PhTextFieldLayerComponent *_note = nullptr;

  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    _engineReady = PhEngine::instance().initialize(config);
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  template <typename T> T *add(float x, float y, float w, float h) {
    auto *layer = _canvas->addChild(std::make_unique<PhLayer>("Control"));
    layer->setSize({w, h});
    layer->setPosition({x + w * 0.5f - 200.0f, 150.0f - y - h * 0.5f});
    auto made = std::make_shared<T>();
    T *raw = made.get();
    layer->addComponent(std::move(made));
    return raw;
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    auto &engine = PhEngine::instance();
    _scenes = engine.findSubsystem<PhSceneServer>();
    _outputs = engine.findSubsystem<PhOutputServer>();
    _input = engine.findSubsystem<PhInputServer>();
    _scene = std::make_shared<PhSceneComposite>();
    _canvas = _scene->rootLayer()->addChild(std::make_unique<PhLayer>("C"));
    _canvas->setSize({400.0f, 300.0f});
    _canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    _left = add<PhSliderLayerComponent>(0, 0, 50, 200);
    _right = add<PhSliderLayerComponent>(100, 0, 50, 200);
    _name = add<PhTextFieldLayerComponent>(0, 210, 200, 40);
    _note = add<PhTextFieldLayerComponent>(0, 255, 200, 40);
    ASSERT_TRUE(_scenes->registerScene(kScene, _scene));
    ASSERT_TRUE(_scenes->loadScene(_scene->id()));
    ASSERT_TRUE(_scenes->startScene(_scene->id()));

    _device =
        engine.findSubsystem<PhResourceServer>()->create<WindowDevice>(kDevice);
    _output = _outputs->addOutput(_scene->id(), _canvas->id(), _device);
    ASSERT_NE(_output, 0u);
    // SDL counts its windows up from 1, along with a few other things. Until
    // the canvas has been drawn there is nothing on it to be found.
    for (int step = 0; step < 100 && _window == 0; ++step) {
      PhEngine::instance().update();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      for (gWindow = 1; gWindow < 2000 && _window == 0; ++gWindow)
        if (_outputs->locateWindowPoint(gWindow, 400.0f, 300.0f))
          _window = gWindow;
      gWindow = _window;
    }
    if (_window == 0)
      GTEST_SKIP() << "nothing is drawn here: there is no GPU";
    pump();
  }

  void TearDown() override {
    if (!_scene)
      return;
    if (_input)
      _input->stopText();
    _outputs->removeOutput(_output);
    _device.reset();
    PhEngine::instance().findSubsystem<PhResourceServer>()->destroy(kDevice);
    _scenes->unregisterScene(kScene);
    _scene.reset();
    PhEngine::instance().update();
  }

  // What was sent is taken in one step, done in the next, and drawn.
  static void pump() {
    for (int i = 0; i < 4; ++i)
      PhEngine::instance().update();
  }

  // At a pixel of the canvas.
  void finger(SDL_EventType type, SDL_FingerID id, float x, float y) {
    SDL_Event event{};
    event.type = type;
    event.tfinger.touchID = 7;
    event.tfinger.fingerID = id;
    event.tfinger.x = x / 400.0f;
    event.tfinger.y = y / 300.0f;
    event.tfinger.windowID = _window;
    _input->handleSdlEvent(event);
  }
  void tap(float x, float y) {
    finger(SDL_EVENT_FINGER_DOWN, 1, x, y);
    finger(SDL_EVENT_FINGER_UP, 1, x, y);
    pump();
  }
  void mouse(SDL_EventType type, float x, float y, SDL_MouseID which = 1) {
    SDL_Event event{};
    event.type = type;
    event.button.windowID = _window;
    event.button.which = which;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = x * 2.0f;
    event.button.y = y * 2.0f;
    _input->handleSdlEvent(event);
  }
  void key(SDL_Keycode code, SDL_Scancode scancode, SDL_Keymod mod = 0) {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.windowID = _window;
    event.key.key = code;
    event.key.scancode = scancode;
    event.key.mod = mod;
    _input->handleSdlEvent(event);
    event.type = SDL_EVENT_KEY_UP;
    _input->handleSdlEvent(event);
  }
  void enter() { key(SDLK_RETURN, SDL_SCANCODE_RETURN); }
  void type(const char *text) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.windowID = _window;
    event.text.text = text;
    _input->handleSdlEvent(event);
  }
  void compose(const char *text, int cursor = -1) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_EDITING;
    event.edit.windowID = _window;
    event.edit.text = text;
    event.edit.start = cursor;
    event.edit.length = -1;
    _input->handleSdlEvent(event);
  }
};

bool PhPanelInput::_engineReady = false;

} // namespace

// ── Fingers ─────────────────────────────────────────────────────────────────

TEST_F(PhPanelInput, TwoFingersMoveTwoFadersAtOnce) {
  finger(SDL_EVENT_FINGER_DOWN, 11, 25, 150);
  finger(SDL_EVENT_FINGER_DOWN, 12, 125, 50);
  pump();
  EXPECT_NEAR(_left->value(), 0.25, 1e-3);
  EXPECT_NEAR(_right->value(), 0.75, 1e-3);
  finger(SDL_EVENT_FINGER_MOTION, 11, 25, 100);
  finger(SDL_EVENT_FINGER_MOTION, 12, 125, 100);
  finger(SDL_EVENT_FINGER_MOTION, 11, 25, 50);
  pump();
  EXPECT_NEAR(_left->value(), 0.75, 1e-3);
  EXPECT_NEAR(_right->value(), 0.5, 1e-3);

  // The first is lifted, and the other goes on; the next one down takes the
  // number that is free, not the hold of one that is still there.
  finger(SDL_EVENT_FINGER_UP, 11, 25, 50);
  finger(SDL_EVENT_FINGER_MOTION, 12, 125, 150);
  finger(SDL_EVENT_FINGER_DOWN, 13, 25, 180);
  finger(SDL_EVENT_FINGER_MOTION, 13, 25, 160);
  pump();
  EXPECT_NEAR(_left->value(), 0.2, 1e-3);
  EXPECT_NEAR(_right->value(), 0.25, 1e-3);
  finger(SDL_EVENT_FINGER_UP, 12, 125, 150);
  finger(SDL_EVENT_FINGER_UP, 13, 25, 160);
  finger(SDL_EVENT_FINGER_MOTION, 12, 125, 20);
  pump();
  EXPECT_NEAR(_right->value(), 0.25, 1e-3) << "nothing holds it";
}

// A hand on the mouse and one on the screen: the button of the one is not the
// other's.
TEST_F(PhPanelInput, AMouseAndAFingerAreTwo) {
  mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 25, 150);
  finger(SDL_EVENT_FINGER_DOWN, 1, 125, 50);
  pump();
  EXPECT_NEAR(_left->value(), 0.25, 1e-3);
  EXPECT_NEAR(_right->value(), 0.75, 1e-3);
  finger(SDL_EVENT_FINGER_UP, 1, 125, 50);
  mouse(SDL_EVENT_MOUSE_BUTTON_UP, 25, 150);
  pump();
  finger(SDL_EVENT_FINGER_DOWN, 1, 125, 150);
  pump();
  EXPECT_NEAR(_right->value(), 0.25, 1e-3);
  finger(SDL_EVENT_FINGER_UP, 1, 125, 150);
  pump();
}

// SDL has the first finger work a mouse too: its press is heard once.
TEST_F(PhPanelInput, AFingerIsHeardOnce) {
  const uint64_t cursor = _input->pointerCursor();
  mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 25, 150, SDL_TOUCH_MOUSEID);
  finger(SDL_EVENT_FINGER_DOWN, 5, 25, 150);
  finger(SDL_EVENT_FINGER_DOWN, 5, 25, 150);
  finger(SDL_EVENT_FINGER_DOWN, 6, 125, 150);
  mouse(SDL_EVENT_MOUSE_BUTTON_UP, 25, 150, SDL_TOUCH_MOUSEID);
  finger(SDL_EVENT_FINGER_CANCELED, 5, 25, 150);
  finger(SDL_EVENT_FINGER_UP, 6, 125, 150);
  finger(SDL_EVENT_FINGER_UP, 6, 125, 150);
  const auto records = _input->pointerRecordsSince(cursor);
  ASSERT_EQ(records.size(), 4u);
  EXPECT_EQ(records[0].finger, 1);
  EXPECT_EQ(records[1].finger, 2);
  EXPECT_EQ(records[2].finger, 1);
  EXPECT_TRUE(records[2].canceled);
  EXPECT_EQ(records[3].finger, 2);
  EXPECT_FALSE(records[3].canceled);
  EXPECT_EQ(records[0].window, _window);
  EXPECT_NEAR(records[1].x, 125.0f, 0.01f);
  EXPECT_NEAR(records[1].y, 150.0f, 0.01f);
  pump();
}

// To a graph that knows of one pointer the first finger is it.
TEST_F(PhPanelInput, TheMouseNodeHearsTheFirstFingerOnly) {
  PhMouseNode node;
  node.setScope(PhInputScope::View);
  node.process();
  const auto output = [&](const char *name) {
    for (const auto &port : node.outputs())
      if (port->name() == name)
        return port->value();
    return PhVariant();
  };
  finger(SDL_EVENT_FINGER_DOWN, 1, 350, 40);
  finger(SDL_EVENT_FINGER_DOWN, 2, 300, 200);
  node.process();
  EXPECT_TRUE(output("down").toBool());
  EXPECT_NEAR(output("position").getAs<PhVector2f>()->x(), 350.0f, 0.01f);
  finger(SDL_EVENT_FINGER_UP, 2, 300, 200);
  node.process();
  EXPECT_TRUE(output("down").toBool());
  finger(SDL_EVENT_FINGER_UP, 1, 350, 40);
  node.process();
  EXPECT_FALSE(output("down").toBool());
  pump();
}

// The keyboard may go elsewhere while a finger is down; a window that goes
// takes its fingers with it.
TEST_F(PhPanelInput, AFingerOutlivesTheKeyboardButNotTheWindow) {
  finger(SDL_EVENT_FINGER_DOWN, 1, 25, 150);
  SDL_Event event{};
  event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  event.window.windowID = _window;
  _input->handleSdlEvent(event);
  finger(SDL_EVENT_FINGER_MOTION, 1, 25, 100);
  pump();
  EXPECT_NEAR(_left->value(), 0.5, 1e-3);
  event.type = SDL_EVENT_WINDOW_HIDDEN;
  _input->handleSdlEvent(event);
  finger(SDL_EVENT_FINGER_MOTION, 1, 25, 20);
  pump();
  EXPECT_NEAR(_left->value(), 0.5, 1e-3);
  finger(SDL_EVENT_FINGER_DOWN, 2, 25, 20);
  pump();
  EXPECT_NEAR(_left->value(), 0.9, 1e-3) << "and the fader is free again";
  finger(SDL_EVENT_FINGER_UP, 2, 25, 20);
  pump();
}

// Only what asked for it hears of a mouse that nobody presses, and that it
// left.
TEST_F(PhPanelInput, AMouseIsHeardOverWhatAskedForIt) {
  auto *one = add<Listening>(200, 0, 100, 100);
  auto *other = add<Listening>(300, 0, 100, 100);
  other->hovers = false;
  pump();
  const auto move = [&](float x, float y) {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = _window;
    event.motion.which = 1;
    event.motion.x = x * 2.0f;
    event.motion.y = y * 2.0f;
    _input->handleSdlEvent(event);
    pump();
  };
  move(250, 50);
  move(251, 50);
  EXPECT_EQ(one->pointers, "mm");
  move(350, 50); // to one that did not ask
  EXPECT_EQ(one->pointers, "mmc");
  move(250, 250); // over nothing
  move(250, 50);
  move(250, 250);
  EXPECT_EQ(one->pointers, "mmcmc");
  EXPECT_EQ(other->pointers, "");
  EXPECT_EQ(one->scripts, ""); // a script hears of what is pressed alone
  // Pressed, it is one's wherever it goes; let go elsewhere, it has left.
  one->pointers.clear();
  move(250, 50);
  mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 250, 50);
  move(350, 50);
  mouse(SDL_EVENT_MOUSE_BUTTON_UP, 350, 50);
  move(350, 51);
  EXPECT_EQ(one->pointers, "mpmrc");
  EXPECT_EQ(one->scripts, "dmu");
  mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 350, 50);
  mouse(SDL_EVENT_MOUSE_BUTTON_UP, 350, 50);
  pump();
  EXPECT_EQ(other->pointers, "pr");
  EXPECT_EQ(one->pointers, "mpmrc");
}

// ── Typing ──────────────────────────────────────────────────────────────────

TEST_F(PhPanelInput, APressedFieldTakesWhatIsTyped) {
  type("lost");
  pump();
  EXPECT_FALSE(_name->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);

  tap(100, 230);
  EXPECT_TRUE(_name->isTyping());
  EXPECT_EQ(_input->textWindow(), _window);
  type("Gala");
  type(" 24");
  pump();
  EXPECT_EQ(_name->value(), "") << "not before it is done";
  key(SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE);
  type("5");
  enter();
  pump();
  EXPECT_EQ(_name->value(), "Gala 25");
  EXPECT_FALSE(_name->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);

  // Again, with what is there; Escape leaves it.
  tap(190, 230);
  type("!");
  key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
  pump();
  EXPECT_EQ(_name->value(), "Gala 25");
  EXPECT_EQ(_input->textWindow(), 0u);
}

// It need not be a control; and keys that mean the same in a line of text are
// told apart.
TEST_F(PhPanelInput, AnyLayerCanTakeWhatIsTyped) {
  auto *page = add<Listening>(200, 0, 100, 100);
  pump();
  tap(250, 50);
  ASSERT_NE(page->session, nullptr);
  EXPECT_EQ(_input->textWindow(), _window);
  key(SDLK_UP, SDL_SCANCODE_UP);
  key(SDLK_DOWN, SDL_SCANCODE_DOWN);
  key(SDLK_HOME, SDL_SCANCODE_HOME);
  key(SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_LSHIFT);
  key(SDLK_TAB, SDL_SCANCODE_TAB, SDL_KMOD_LALT);
  type("a");
  pump();
  using Kind = PhTextInput::Kind;
  std::vector<Kind> kinds;
  for (const auto &input : page->typed)
    kinds.push_back(input.kind);
  EXPECT_EQ(kinds, (std::vector<Kind>{Kind::Up, Kind::Down, Kind::Start,
                                      Kind::Next, Kind::Insert}));
  EXPECT_TRUE(page->typed[3].select);
  page->session->end();
  pump();
  EXPECT_EQ(page->session, nullptr);
  EXPECT_EQ(_input->textWindow(), 0u);

  tap(100, 230);
  type("bc");
  key(SDLK_UP, SDL_SCANCODE_UP);
  type("a");
  key(SDLK_DOWN, SDL_SCANCODE_DOWN);
  key(SDLK_TAB, SDL_SCANCODE_TAB);
  type("d");
  enter();
  pump();
  EXPECT_EQ(_name->value(), "abcd");
}

// The input method shows what it makes of the keys, and settles it; the keys
// that work it are not the field's.
TEST_F(PhPanelInput, JapaneseIsComposedInTheField) {
  tap(100, 230);
  compose("ほんじつ");
  pump();
  EXPECT_EQ(_name->value(), "");
  compose("本日", 0);
  enter(); // some systems tell of the key that settles it as well
  type("本日");
  compose("");
  pump();
  EXPECT_TRUE(_name->isTyping());
  compose("の");
  type("の");
  compose("");
  type("公演");
  enter();
  pump();
  EXPECT_EQ(_name->value(), "本日の公演");

  // Something else is pressed before it is settled: what was seen is kept.
  tap(190, 275);
  compose("ばん");
  pump();
  tap(350, 40);
  EXPECT_FALSE(_note->isTyping());
  EXPECT_EQ(_note->value(), "ばん");
}

TEST_F(PhPanelInput, AnotherPressEndsItAndAControlDoesNot) {
  tap(100, 230);
  type("one");
  // Someone moves a fader meanwhile.
  finger(SDL_EVENT_FINGER_DOWN, 1, 25, 150);
  finger(SDL_EVENT_FINGER_MOTION, 1, 25, 100);
  finger(SDL_EVENT_FINGER_UP, 1, 25, 100);
  pump();
  EXPECT_NEAR(_left->value(), 0.5, 1e-3);
  EXPECT_TRUE(_name->isTyping());
  type(" two");
  // Typed, and the other field pressed, within one step.
  finger(SDL_EVENT_FINGER_DOWN, 1, 100, 275);
  finger(SDL_EVENT_FINGER_UP, 1, 100, 275);
  pump();
  EXPECT_EQ(_name->value(), "one two");
  EXPECT_FALSE(_name->isTyping());
  EXPECT_TRUE(_note->isTyping());
  EXPECT_EQ(_input->textWindow(), _window);
  type("three");
  mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 300, 100);
  mouse(SDL_EVENT_MOUSE_BUTTON_UP, 300, 100);
  pump();
  EXPECT_EQ(_note->value(), "three");
  EXPECT_EQ(_input->textWindow(), 0u);
}

TEST_F(PhPanelInput, ADragSelectsAndCtrlATakesAll) {
  _name->setValue("one two");
  pump();
  tap(3, 230); // before the first character
  type(">");
  finger(SDL_EVENT_FINGER_DOWN, 1, 3, 230);
  finger(SDL_EVENT_FINGER_MOTION, 1, 195, 230);
  finger(SDL_EVENT_FINGER_UP, 1, 195, 230);
  pump();
  type("all");
  pump();
#ifdef __APPLE__
  constexpr SDL_Keymod kCommand = SDL_KMOD_LGUI;
#else
  constexpr SDL_Keymod kCommand = SDL_KMOD_LCTRL;
#endif
  key(SDLK_LEFT, SDL_SCANCODE_LEFT, SDL_KMOD_LSHIFT);
  key(SDLK_C, SDL_SCANCODE_C, kCommand);
  pump();
  key(SDLK_END, SDL_SCANCODE_END);
  key(SDLK_V, SDL_SCANCODE_V, kCommand);
  pump();
  enter();
  pump();
  EXPECT_EQ(_name->value(), "alll");
  tap(100, 230);
  key(SDLK_A, SDL_SCANCODE_A, kCommand);
  key(SDLK_X, SDL_SCANCODE_X, kCommand);
  enter();
  pump();
  EXPECT_EQ(_name->value(), "");
}

// A key that writes is no cue; the same key is one again afterwards.
TEST_F(PhPanelInput, WhatIsTypedIsNoKeyOfAGraph) {
  const auto pressed = [&] {
    const uint64_t cursor = _input->keyCursor();
    key(SDLK_SPACE, SDL_SCANCODE_SPACE);
    return _input->keyRecordsSince(cursor).size();
  };
  EXPECT_EQ(pressed(), 2u);
  tap(100, 230);
  EXPECT_EQ(pressed(), 0u);
  enter();
  pump();
  EXPECT_EQ(pressed(), 2u);
}

// A row of a property panel is tapped to be typed in; one row after the other,
// with the keyboard the window gave it with the first.
TEST_F(PhPanelInput, ARowOfAPropertyPanelIsTypedIn) {
  auto *rows = add<PhPropertyPanelLayerComponent>(200, 0, 200, 200);
  rows->setTarget(_name->id());
  rows->setProperties({"textSize", "label", "value"});
  pump();
  const auto tapRow = [&](const char *name) {
    const PhRectf rect = rows->rowRect(name);
    tap(200.0f + rect.center().x(), rect.center().y());
  };
  // A number needs no keyboard, not even for as long as it is pressed.
  const PhRectf number = rows->rowRect("textSize");
  finger(SDL_EVENT_FINGER_DOWN, 1, 200.0f + number.center().x(),
         number.center().y());
  EXPECT_EQ(_input->textWindow(), 0u);
  finger(SDL_EVENT_FINGER_UP, 1, 200.0f + number.center().x(),
         number.center().y());
  pump();
  EXPECT_FALSE(rows->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
  tapRow("label");
  EXPECT_TRUE(rows->isTyping());
  EXPECT_EQ(_input->textWindow(), _window);
  type("Title");
  pump();
  tapRow("value");
  EXPECT_EQ(_name->label(), "Title");
  EXPECT_TRUE(rows->isTyping());
  EXPECT_EQ(_input->textWindow(), _window);
  compose("ほんじつ");
  type("本日");
  compose("");
  enter();
  pump();
  EXPECT_EQ(_name->value(), "本日");
  EXPECT_FALSE(rows->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
  // Something else in it is pressed: what was typed is kept.
  tapRow("label");
  type("!");
  tapRow("textSize");
  EXPECT_EQ(_name->label(), "Title!");
  EXPECT_FALSE(rows->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
  // Right after, and the row goes away while it is typed in.
  tapRow("value");
  EXPECT_TRUE(rows->isTyping());
  rows->setProperties({"textSize"});
  pump();
  EXPECT_FALSE(rows->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
}

// The window loses the keyboard, the field is switched off or hidden, or the
// scene stops: nothing is left typing.
TEST_F(PhPanelInput, NothingIsLeftTyping) {
  tap(100, 230);
  type("kept");
  pump();
  SDL_Event event{};
  event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  event.window.windowID = _window;
  _input->handleSdlEvent(event);
  pump();
  EXPECT_FALSE(_name->isTyping());
  EXPECT_EQ(_name->value(), "kept");

  tap(100, 230);
  _name->setEnabled(false);
  type("x");
  pump();
  EXPECT_FALSE(_name->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
  _name->setEnabled(true);
  pump();
  tap(100, 230);
  ASSERT_TRUE(_name->isTyping());
  _name->layer()->setActive(false);
  type("x");
  pump();
  EXPECT_FALSE(_name->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
  EXPECT_EQ(_name->value(), "kept");
  _name->layer()->setActive(true);
  pump();

  tap(100, 230);
  ASSERT_TRUE(_name->isTyping());
  _scenes->stopScene(_scene->id());
  pump();
  EXPECT_FALSE(_name->isTyping());
  EXPECT_EQ(_input->textWindow(), 0u);
}

// ── Where it is written ─────────────────────────────────────────────────────

TEST_F(PhPanelInput, TheCaretIsFoundOnTheWindow) {
  const auto at = _outputs->locateCanvasPoint(_window, _scene->id(),
                                              _canvas->id(), 100.0f, 230.0f);
  ASSERT_TRUE(at);
  EXPECT_NEAR(at->x(), 200.0f, 0.01f);
  EXPECT_NEAR(at->y(), 460.0f, 0.01f);
  EXPECT_FALSE(
      _outputs->locateCanvasPoint(_window, _scene->id(), "another", 0, 0));

  // The right half of the canvas on the left half of the window.
  PhOutputLayout layout;
  layout.dstW = 0.5f;
  _outputs->setOutputLayout(_output, layout);
  _outputs->setOutputCrop(_output, 0.5f, 0.0f, 0.5f, 1.0f);
  pump();
  const auto cut = _outputs->locateCanvasPoint(_window, _scene->id(),
                                               _canvas->id(), 300.0f, 60.0f);
  ASSERT_TRUE(cut);
  const auto back = _outputs->locateWindowPoint(_window, cut->x(), cut->y());
  ASSERT_TRUE(back);
  EXPECT_NEAR(back->x, 300.0f, 0.01f);
  EXPECT_NEAR(back->y, 60.0f, 0.01f);

  const auto route =
      PhPointerRoutes::resolve(_scene->id(), _canvas->id(), 100.0f, 230.0f);
  ASSERT_TRUE(route);
  EXPECT_TRUE(route->takesText);
  const PhVector2f corner = route->canvasPixel(1.0f, 0.0f);
  EXPECT_NEAR(corner.x(), 200.0f, 0.01f);
  EXPECT_NEAR(corner.y(), 210.0f, 0.01f);
}

// The field says where its caret is, across the layer: it moves on with what
// is typed and stays inside.
TEST_F(PhPanelInput, TheFieldTellsWhereItsCaretIs) {
  const auto session = std::make_shared<PhTextSession>();
  _name->beginTyping(session);
  pump();
  const float empty = session->told().caret.x();
  EXPECT_NEAR(empty, 10.0f / 200.0f, 1e-3f);
  PhTextInput input;
  input.text = "abc";
  _name->onTextInput(input);
  pump();
  const float after = session->told().caret.x();
  EXPECT_GT(after, empty);
  input.text = std::string(200, 'm');
  _name->onTextInput(input);
  pump();
  EXPECT_GT(session->told().caret.x(), after);
  EXPECT_LE(session->told().caret.x(), 1.0f);
  _name->endTyping(std::make_shared<PhTextSession>());
  EXPECT_TRUE(_name->isTyping()) << "another's end is not its own";
  _name->endTyping(session);
  EXPECT_TRUE(session->told().ended);
}

// An output of the machine's own with no display: it may open or not, and the
// show goes on either way.
TEST_F(PhPanelInput, AWindowThatShowsNowhereStopsNothing) {
  auto &engine = PhEngine::instance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  constexpr const char *kWall = "devices/wall";
  auto wall = resources->create<PhWindowOutputResource>(kWall);
  ASSERT_TRUE(wall);
  const uint64_t output =
      _outputs->addOutput(_scene->id(), _canvas->id(), wall);
  for (int step = 0; step < 20; ++step) {
    engine.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  EXPECT_TRUE(_outputs->locateWindowPoint(_window, 400.0f, 300.0f))
      << "the other is as it was";
  if (output != 0)
    _outputs->removeOutput(output);
  wall.reset();
  resources->destroy(kWall);
}

#ifdef __APPLE__
// Metal was opened with the Mac's own driver, which is gone again: what it
// listened to goes on being told.
TEST_F(PhPanelInput, TheMacsScreensMayChangeWithNoDisplay) {
  CFNotificationCenterPostNotification(
      CFNotificationCenterGetLocalCenter(),
      CFSTR("NSApplicationDidChangeScreenParametersNotification"), nullptr,
      nullptr, true);
  EXPECT_TRUE(_outputs->locateWindowPoint(_window, 400.0f, 300.0f));
}
#endif
