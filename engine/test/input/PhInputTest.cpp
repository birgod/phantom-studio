#include <PhEngine.hpp>
#include <core/PhObjectMeta.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/input/PhInputNodes.hpp>
#include <input/PhGlobalInput.hpp>
#include <input/PhInput.hpp>
#include <input/PhInputServer.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhOutputCompositor.hpp>
#include <resource/device/PhGamepadResource.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#ifdef __APPLE__
#import <AppKit/AppKit.h>
#endif

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

namespace {

using Action = PhKeyRecord::Action;
using Scope = PhInputScope;

// The engine's input server, as nodes and gamepad assets find it. Registered
// once for the process; each test starts from what the last one left (a fresh
// cursor is all a node needs).
PhInputServer &server() {
  static PhInputServer *instance = [] {
    auto owned = std::make_unique<PhInputServer>();
    PhInputServer *raw = owned.get();
    PhEngine::instance().registerSubsystem(std::move(owned));
    return raw;
  }();
  return *instance;
}

// Registered before any test runs: a node that steps before the server exists
// has nothing to read, and would start counting from the wrong place.
const bool kServerRegistered = (server(), true);

// Fires are counted by revision: trigger() numbers pulses with one counter
// for all of a node's outputs, so the value is not a count.
uint64_t pulses(PhGraphNode &node, const char *name) {
  PhGraphPort *port = node.findOutput(name);
  EXPECT_NE(port, nullptr) << name;
  return port ? port->revision() : 0;
}

PhGraphPort *output(PhGraphNode &node, const char *name) {
  PhGraphPort *port = node.findOutput(name);
  EXPECT_NE(port, nullptr) << name;
  return port;
}

// A graph that plays, with an Idle in it that waits for 3 s.
struct PhScopedIdleGraph {
  PhGraph graph;
  PhIdleNode *node =
      dynamic_cast<PhIdleNode *>(graph.addNode(std::make_shared<PhIdleNode>()));

  PhScopedIdleGraph() {
    node->setIdleSeconds(3.0);
    graph.startNode();
  }
  ~PhScopedIdleGraph() { graph.stopNode(); }

  void step(double seconds) { graph.updateNode(seconds); }
  uint64_t fired(const char *name) { return pulses(*node, name); }
};

std::array<float, kPhGamepadAxisCount> axes(float lx = 0, float ly = 0,
                                            float rx = 0, float ry = 0,
                                            float lt = 0, float rt = 0) {
  return {lx, ly, rx, ry, lt, rt};
}

} // namespace

// ── Keys ─────────────────────────────────────────────────────────────────────

TEST(PhKey, ValuesAreSdlScancodes) {
  // So an SDL scancode converts by a cast.
  EXPECT_EQ(static_cast<int>(PhKey::A), SDL_SCANCODE_A);
  EXPECT_EQ(static_cast<int>(PhKey::Digit0), SDL_SCANCODE_0);
  EXPECT_EQ(static_cast<int>(PhKey::Enter), SDL_SCANCODE_RETURN);
  EXPECT_EQ(static_cast<int>(PhKey::NumpadEnter), SDL_SCANCODE_KP_ENTER);
  EXPECT_EQ(static_cast<int>(PhKey::ArrowUp), SDL_SCANCODE_UP);
  EXPECT_EQ(static_cast<int>(PhKey::MetaLeft), SDL_SCANCODE_LGUI);
  EXPECT_EQ(static_cast<int>(PhKey::IntlYen), SDL_SCANCODE_INTERNATIONAL3);
  EXPECT_EQ(static_cast<int>(PhKey::NonConvert), SDL_SCANCODE_INTERNATIONAL5);
  EXPECT_EQ(static_cast<int>(PhKey::MediaPlayPause),
            SDL_SCANCODE_MEDIA_PLAY_PAUSE);
  EXPECT_LT(static_cast<size_t>(PhKey::MediaPlayPause), kPhKeyCount);
}

TEST(PhKey, NamesGoBothWays) {
  EXPECT_EQ(phKeyName(PhKey::Space), "Space");
  EXPECT_EQ(phKeyName(PhKey::ArrowLeft), "ArrowLeft");
  EXPECT_EQ(phKeyName(PhKey::None), "");
  EXPECT_EQ(phKeyFromName("space"), PhKey::Space);
  EXPECT_EQ(phKeyFromName("Numpad7"), PhKey::Numpad7);
  EXPECT_EQ(phKeyFromName("nope"), PhKey::None);

  // The enum the property panel and scripts see is the same table.
  PhTypeInfo *type = PhTypeRegistry::findType("Key");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->qualifiedName(), "Input.Key");
}

TEST(PhKey, EachPlatformsCodesMeanTheSameKeys) {
  // The A key, the up arrow and the Japanese keys, on each platform.
  EXPECT_EQ(phKeyFromEvdev(30), PhKey::A);
  EXPECT_EQ(phKeyFromEvdev(103), PhKey::ArrowUp);
  EXPECT_EQ(phKeyFromEvdev(124), PhKey::IntlYen);
  EXPECT_EQ(phKeyFromEvdev(92), PhKey::Convert);
  EXPECT_EQ(phKeyFromWindowsScanCode(0x1E), PhKey::A);
  EXPECT_EQ(phKeyFromWindowsScanCode(0x148), PhKey::ArrowUp);
  // Extended or not is what tells the two Enters apart.
  EXPECT_EQ(phKeyFromWindowsScanCode(0x1C), PhKey::Enter);
  EXPECT_EQ(phKeyFromWindowsScanCode(0x11C), PhKey::NumpadEnter);
  EXPECT_EQ(phKeyFromMacKeyCode(0x00), PhKey::A);
  EXPECT_EQ(phKeyFromMacKeyCode(0x7E), PhKey::ArrowUp);
  EXPECT_EQ(phKeyFromMacKeyCode(0x68), PhKey::Lang1);
  EXPECT_EQ(phKeyFromEvdev(9999), PhKey::None);
}

TEST(PhKey, RawInputTellsNumLockFromPause) {
  EXPECT_EQ(phKeyFromRawInput(0x1E, false, false, 'A'), PhKey::A);
  EXPECT_EQ(phKeyFromRawInput(0x48, true, false, 0x26), PhKey::ArrowUp);
  EXPECT_EQ(phKeyFromRawInput(0x45, false, false, 0x90), PhKey::NumLock);
  // Pause comes as two reports, and is one key.
  EXPECT_EQ(phKeyFromRawInput(0x1D, false, true, 0x13), PhKey::Pause);
  EXPECT_EQ(phKeyFromRawInput(0x45, false, false, 0xFF), PhKey::None);
  // The key message's form has them the other way round.
  EXPECT_EQ(phKeyFromWindowsScanCode(0x45), PhKey::Pause);
  EXPECT_EQ(phKeyFromWindowsScanCode(0x145), PhKey::NumLock);
  // With Ctrl and with Alt these two change their codes.
  EXPECT_EQ(phKeyFromRawInput(0x46, true, false, 0x03), PhKey::Pause);
  EXPECT_EQ(phKeyFromRawInput(0x54, false, false, 0x2C), PhKey::PrintScreen);
  // The Shift a keyboard makes up around an arrow key is nobody's.
  EXPECT_EQ(phKeyFromRawInput(0x2A, true, false, 0xFF), PhKey::None);
}

TEST(PhInputServer, AKeyAtAViewIsAlsoAtTheApplication) {
  PhInputServer input;
  input.submitKey(Scope::View, PhKey::W, Action::Press);
  EXPECT_TRUE(input.isKeyDown(PhKey::W, Scope::View));
  EXPECT_TRUE(input.isKeyDown(PhKey::W, Scope::Application));
  // Without global input, System is the application.
  EXPECT_TRUE(input.isKeyDown(PhKey::W, Scope::System));

  input.submitKey(Scope::Application, PhKey::Q, Action::Press);
  EXPECT_FALSE(input.isKeyDown(PhKey::Q, Scope::View));
  EXPECT_TRUE(input.isKeyDown(PhKey::Q, Scope::Application));
}

TEST(PhInputServer, ARecordReachesOnlyTheScopesItChanged) {
  PhInputServer input;
  input.submitKey(Scope::Application, PhKey::A, Action::Press);
  // Already down at the application: the view press changes only the view.
  input.submitKey(Scope::View, PhKey::A, Action::Press);
  const auto records = input.keyRecordsSince(0);
  ASSERT_EQ(records.size(), 2u);
  EXPECT_EQ(records[0].scopes, phInputScopeBit(Scope::Application) |
                                   phInputScopeBit(Scope::System));
  EXPECT_EQ(records[1].scopes, phInputScopeBit(Scope::View));
  EXPECT_EQ(records[1].action, Action::Press);

  // A release that arrives after the view let go clears the view too.
  input.submitKey(Scope::Application, PhKey::A, Action::Release);
  EXPECT_FALSE(input.isKeyDown(PhKey::A, Scope::View));
  EXPECT_FALSE(input.isKeyDown(PhKey::A, Scope::Application));
  const auto release = input.keyRecordsSince(2);
  ASSERT_EQ(release.size(), 1u);
  EXPECT_EQ(release[0].scopes, phInputScopeBit(Scope::View) |
                                   phInputScopeBit(Scope::Application) |
                                   phInputScopeBit(Scope::System));

  // Nothing is down: a stray release records nothing.
  input.submitKey(Scope::View, PhKey::A, Action::Release);
  EXPECT_EQ(input.keyCursor(), 3u);
}

TEST(PhInputServer, LosingSightOfTheKeyboardLetsEveryKeyGo) {
  PhInputServer input;
  input.submitKey(Scope::View, PhKey::Space, Action::Press);
  input.submitKey(Scope::Application, PhKey::ShiftLeft, Action::Press);
  input.releaseKeys(Scope::View);
  EXPECT_FALSE(input.isKeyDown(PhKey::Space, Scope::View));
  // Still held where the application sees it.
  EXPECT_TRUE(input.isKeyDown(PhKey::Space, Scope::Application));
  input.releaseKeys(Scope::Application);
  EXPECT_TRUE(input.getKeysDown(Scope::Application).empty());
  EXPECT_TRUE(input.getKeysDown(Scope::System).empty());
}

TEST(PhInputServer, KeysOnTheEnginesWindowsAreAtAView) {
  PhInputServer input;
  SDL_Event event{};
  event.type = SDL_EVENT_KEY_DOWN;
  event.key.scancode = SDL_SCANCODE_RETURN;
  input.handleSdlEvent(event);
  EXPECT_TRUE(input.isKeyDown(PhKey::Enter, Scope::View));
  event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  input.handleSdlEvent(event);
  EXPECT_FALSE(input.isKeyDown(PhKey::Enter, Scope::View));
}

TEST(PhIdleNode, ItFiresOnceNobodyTouchesAnythingAndAsSomebodyDoes) {
  PhScopedIdleGraph idle;
  idle.step(1.0);
  idle.step(1.0);
  EXPECT_EQ(idle.fired("idle"), 0u);
  server().submitKey(Scope::Application, PhKey::Space, Action::Press);
  server().submitKey(Scope::Application, PhKey::Space, Action::Release);
  idle.step(1.0); // and it begins anew
  idle.step(1.0);
  idle.step(1.0);
  EXPECT_EQ(idle.fired("idle"), 0u);
  idle.step(1.0);
  idle.step(1.0);
  EXPECT_EQ(idle.fired("idle"), 1u) << "once, however long it lasts";
  EXPECT_TRUE(idle.node->findOutput("isIdle")->value().toBool());

  server().submitPointer(Scope::Application, {.dx = 1.0f});
  idle.step(1.0);
  EXPECT_EQ(idle.fired("active"), 1u);
  EXPECT_FALSE(idle.node->findOutput("isIdle")->value().toBool());
}

TEST(PhIdleNode, WhatElseShowsThatSomebodyIsThereGoesIntoReset) {
  PhScopedIdleGraph idle;
  auto *sensor = idle.graph.createNode("ManualTriggerNode");
  ASSERT_TRUE(idle.graph.connect(sensor->outputs().front(),
                                 idle.node->findInput("reset")));
  for (int i = 0; i < 4; ++i)
    idle.step(1.0);
  ASSERT_EQ(idle.fired("idle"), 1u);
  sensor->trigger(sensor->outputs().front()->name());
  idle.step(1.0);
  EXPECT_EQ(idle.fired("active"), 1u);
}

// The machine slept, or the step was held up: nobody was away for it.
TEST(PhIdleNode, AStepThatTookLongIsNotTimeAway) {
  PhScopedIdleGraph idle;
  idle.step(1.0);
  idle.step(3600.0);
  EXPECT_EQ(idle.fired("idle"), 0u);
}

TEST(PhKeyboardNode, ATapBetweenTwoStepsFiresBothEdges) {
  PhKeyboardNode node;
  node.setKey(PhKey::Space);
  node.process(); // starts here
  const uint64_t pressed = pulses(node, "pressed");
  const uint64_t released = pulses(node, "released");

  server().submitKey(Scope::Application, PhKey::Space, Action::Press);
  server().submitKey(Scope::Application, PhKey::Space, Action::Release);
  node.process();
  EXPECT_EQ(pulses(node, "pressed"), pressed + 1);
  EXPECT_EQ(pulses(node, "released"), released + 1);
  EXPECT_FALSE(output(node, "down")->value().toBool());
  EXPECT_EQ(output(node, "key")->value().toString(), "Space");

  server().submitKey(Scope::Application, PhKey::Space, Action::Press);
  node.process();
  EXPECT_TRUE(output(node, "down")->value().toBool());
  node.process(); // held: no second pulse
  EXPECT_EQ(pulses(node, "pressed"), pressed + 2);
  server().submitKey(Scope::Application, PhKey::Space, Action::Release);
  node.process();
}

TEST(PhKeyboardNode, OtherKeysAndOtherScopesAreNotItsKey) {
  PhKeyboardNode view;
  view.setKey(PhKey::Enter);
  view.setScope(Scope::View);
  PhKeyboardNode any; // None: every key
  view.process();
  any.process();
  const uint64_t viewPressed = pulses(view, "pressed");
  const uint64_t anyPressed = pulses(any, "pressed");

  // Typed at the application, not at a view.
  server().submitKey(Scope::Application, PhKey::Enter, Action::Press);
  server().submitKey(Scope::Application, PhKey::Enter, Action::Release);
  server().submitKey(Scope::View, PhKey::Tab, Action::Press);
  server().submitKey(Scope::View, PhKey::Tab, Action::Release);
  view.process();
  any.process();
  EXPECT_EQ(pulses(view, "pressed"), viewPressed);
  EXPECT_EQ(pulses(any, "pressed"), anyPressed + 1);
  EXPECT_EQ(output(any, "key")->value().toString(), "Tab");
}

TEST(PhKeyboardNode, AKeyPressedBeforeItStartedIsHeldButNotNews) {
  server().submitKey(Scope::Application, PhKey::F5, Action::Press);
  PhKeyboardNode node;
  node.setKey(PhKey::F5);
  const uint64_t pressed = pulses(node, "pressed");
  node.process();
  EXPECT_TRUE(output(node, "down")->value().toBool());
  EXPECT_EQ(pulses(node, "pressed"), pressed);
  server().submitKey(Scope::Application, PhKey::F5, Action::Release);
}

// ── Pointer ──────────────────────────────────────────────────────────────────

TEST(PhMouseNode, AddsUpTheMovesOfAStep) {
  PhMouseNode node;
  node.process();
  const uint64_t pressed = pulses(node, "pressed");
  for (int i = 0; i < 3; ++i) {
    PhPointerRecord move;
    move.kind = PhPointerRecord::Kind::Move;
    move.dx = 2.0f;
    move.dy = -1.0f;
    move.hasPosition = true;
    move.x = 10.0f + i;
    move.y = 20.0f;
    server().submitPointer(Scope::Application, move);
  }
  PhPointerRecord press;
  press.kind = PhPointerRecord::Kind::Press;
  server().submitPointer(Scope::Application, press);
  node.process();
  auto delta = output(node, "delta")->value().getAs<PhVector2f>();
  ASSERT_TRUE(delta);
  EXPECT_FLOAT_EQ(delta->x(), 6.0f);
  EXPECT_FLOAT_EQ(delta->y(), -3.0f);
  EXPECT_FLOAT_EQ(output(node, "position")->value().getAs<PhVector2f>()->x(),
                  12.0f);
  EXPECT_TRUE(output(node, "down")->value().toBool());
  EXPECT_EQ(pulses(node, "pressed"), pressed + 1);

  node.process(); // still: no movement this step
  EXPECT_FLOAT_EQ(output(node, "delta")->value().getAs<PhVector2f>()->x(), 0);
  server().releasePointer(Scope::Application);
  node.process();
  EXPECT_FALSE(output(node, "down")->value().toBool());
}

TEST(PhOutputCompositor, SaysWhereALayerLandsSoAClickCanBeTracedBack) {
  // A 16:9 canvas on a square window: letterboxed, centred.
  PhOutputFeed layer;
  auto placed = PhOutputCompositor::placement(layer, 1920, 1080, 1000, 1000);
  ASSERT_TRUE(placed);
  EXPECT_FLOAT_EQ(placed->x, 0.0f);
  EXPECT_FLOAT_EQ(placed->w, 1000.0f);
  EXPECT_FLOAT_EQ(placed->h, 562.0f);
  EXPECT_FLOAT_EQ(placed->y, 219.0f);

  // The right half of the canvas in the left half of the window.
  layer.srcX = 0.5f;
  layer.srcW = 0.5f;
  layer.dstW = 0.5f;
  placed = PhOutputCompositor::placement(layer, 1920, 1080, 1000, 1000);
  ASSERT_TRUE(placed);
  EXPECT_FLOAT_EQ(placed->w, 500.0f);
  EXPECT_FLOAT_EQ(placed->x, 0.0f);
}

TEST(PhMouseNode, AViewsPixelsAreNotTheDesktops) {
  PhMouseNode app; // Application
  PhMouseNode view;
  view.setScope(Scope::View);
  app.process();
  view.process();
  const uint64_t pressed = pulses(app, "pressed");

  PhPointerRecord desktop;
  desktop.kind = PhPointerRecord::Kind::Move;
  desktop.hasPosition = true;
  desktop.x = 900.0f;
  desktop.y = 500.0f;
  server().submitPointer(Scope::Application, desktop);
  PhPointerRecord click;
  click.kind = PhPointerRecord::Kind::Press;
  click.hasPosition = true;
  click.x = 30.0f;
  click.y = 40.0f;
  server().submitPointer(Scope::View, click, "scene");
  app.process();
  view.process();
  // The press reaches the application; where it was, in view pixels, does not.
  EXPECT_EQ(pulses(app, "pressed"), pressed + 1);
  EXPECT_FLOAT_EQ(output(app, "position")->value().getAs<PhVector2f>()->x(),
                  900.0f);
  EXPECT_FLOAT_EQ(output(view, "position")->value().getAs<PhVector2f>()->x(),
                  30.0f);
  EXPECT_EQ(output(view, "surface")->value().toString(), "scene");
  server().releasePointer(Scope::Application);
}

// ── Gamepads ─────────────────────────────────────────────────────────────────

// Out of range with a stick held: no disconnection for many seconds yet, so the
// reports stopping is what lets the stick go.
TEST(PhInputServer, APadThatGoesQuietIsTakenAsAtRest) {
  PhInputServer input;
  std::vector<PhGamepadEvent> heard;
  input.addGamepadListener(
      [&](const PhGamepadEvent &event) { heard.push_back(event); });
  const uint32_t pad = input.connectVirtualGamepad("Pad");
  input.submitVirtualGamepad(pad, axes(1.0f), 0);
  input.update();

  // Saying nothing is not silence until it has reported its motion.
  std::this_thread::sleep_for(std::chrono::milliseconds(600));
  input.update();
  EXPECT_FLOAT_EQ(input.getGamepadAxis(pad, PhGamepadAxis::LeftX), 1.0f);

  input.submitVirtualGamepadMotion(pad, PhVector3f::Zero(), PhVector3f::Zero());
  input.update();
  heard.clear();
  input.update();
  EXPECT_TRUE(heard.empty());
  std::this_thread::sleep_for(std::chrono::milliseconds(600));
  input.update();
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_EQ(heard[0].kind, PhGamepadEvent::Kind::State);
  EXPECT_FLOAT_EQ(heard[0].axes[0], 0.0f);
  EXPECT_FLOAT_EQ(input.getGamepadAxis(pad, PhGamepadAxis::LeftX), 0.0f);

  // Told once; and heard from again, the stick is where it was.
  heard.clear();
  input.update();
  EXPECT_TRUE(heard.empty());
  input.submitVirtualGamepadMotion(pad, PhVector3f::Zero(), PhVector3f::Zero());
  input.update();
  ASSERT_GE(heard.size(), 1u);
  EXPECT_EQ(heard.back().kind, PhGamepadEvent::Kind::State);
  EXPECT_FLOAT_EQ(heard.back().axes[0], 1.0f);
  EXPECT_FLOAT_EQ(input.getGamepadAxis(pad, PhGamepadAxis::LeftX), 1.0f);
}

TEST(PhInputServer, AVirtualPadReachesListenersAsAnSdlOneWould) {
  PhInputServer input;
  std::vector<PhGamepadEvent> heard;
  input.addGamepadListener(
      [&](const PhGamepadEvent &event) { heard.push_back(event); });
  const uint32_t pad = input.connectVirtualGamepad("Test Pad");
  input.update();
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_EQ(heard[0].kind, PhGamepadEvent::Kind::Connected);
  ASSERT_EQ(input.gamepads().size(), 1u);
  EXPECT_EQ(input.gamepads()[0].name, "Test Pad");

  // Pressed and released within one batch: both edges are told.
  const uint64_t south = phGamepadBit(PhGamepadButton::South);
  input.submitVirtualGamepad(pad, axes(0.5f), south);
  input.submitVirtualGamepad(pad, axes(0.5f), 0);
  heard.clear();
  input.update();
  ASSERT_GE(heard.size(), 2u);
  EXPECT_TRUE(heard[heard.size() - 2].buttons & south);
  EXPECT_FALSE(heard.back().buttons & south);
  EXPECT_FLOAT_EQ(input.getGamepadAxis(pad, PhGamepadAxis::LeftX), 0.5f);

  input.disconnectVirtualGamepad(pad);
  heard.clear();
  input.update();
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_EQ(heard[0].kind, PhGamepadEvent::Kind::Disconnected);
  EXPECT_TRUE(input.gamepads().empty());
}

TEST(PhInputServer, ATriggerIsAButtonPastHalfWayWithSomeSlack) {
  PhInputServer input;
  const uint32_t pad = input.connectVirtualGamepad("Pad");
  auto down = [&] {
    return input.isGamepadButtonDown(pad, PhGamepadButton::LeftTrigger);
  };
  input.submitVirtualGamepad(pad, axes(0, 0, 0, 0, 0.45f), 0);
  input.update();
  EXPECT_FALSE(down());
  input.submitVirtualGamepad(pad, axes(0, 0, 0, 0, 0.55f), 0);
  input.update();
  EXPECT_TRUE(down());
  // Resting just under half way does not let go.
  input.submitVirtualGamepad(pad, axes(0, 0, 0, 0, 0.45f), 0);
  input.update();
  EXPECT_TRUE(down());
  input.submitVirtualGamepad(pad, axes(0, 0, 0, 0, 0.3f), 0);
  input.update();
  EXPECT_FALSE(down());
}

TEST(PhInputServer, ALateListenerHearsOfThePadsAlreadyThere) {
  PhInputServer input;
  const uint32_t pad = input.connectVirtualGamepad("Early");
  input.submitVirtualGamepad(pad, axes(0, 1.0f), 0);
  input.update();
  std::vector<PhGamepadEvent> heard;
  input.addGamepadListener(
      [&](const PhGamepadEvent &event) { heard.push_back(event); });
  input.update();
  ASSERT_EQ(heard.size(), 1u);
  EXPECT_EQ(heard[0].kind, PhGamepadEvent::Kind::Connected);
  EXPECT_FLOAT_EQ(heard[0].axes[1], 1.0f);
}

TEST(PhGamepadResource, PicksThePadByNameAndOrder) {
  auto &input = server();
  const uint32_t a = input.connectVirtualGamepad("Alpha Pad");
  const uint32_t b = input.connectVirtualGamepad("Beta Pad");
  const uint32_t c = input.connectVirtualGamepad("Alpha Pad");

  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("alpha");
  pad->setIndex(1);
  pad->enable();
  input.update();
  EXPECT_EQ(pad->connectedName(), "Alpha Pad");
  EXPECT_TRUE(pad->isStreaming());

  // The second Alpha is c: only it moves this asset.
  auto sensor = pad->find<PhGamepadSensor>();
  ASSERT_TRUE(sensor);
  const uint64_t before = sensor->frameCount();
  input.submitVirtualGamepad(a, axes(1.0f), 0);
  input.submitVirtualGamepad(b, axes(1.0f), 0);
  input.update();
  EXPECT_EQ(sensor->frameCount(), before);
  input.submitVirtualGamepad(c, axes(1.0f), 0);
  input.update();
  EXPECT_GT(sensor->frameCount(), before);

  // It goes away: the asset says so, at rest.
  input.disconnectVirtualGamepad(c);
  input.update();
  EXPECT_FALSE(pad->isStreaming());
  EXPECT_EQ(pad->connectedName(), "");
  ASSERT_TRUE(sensor->latest());
  EXPECT_FALSE(sensor->latest()->connected);
  EXPECT_FLOAT_EQ(sensor->latest()->axis(PhGamepadAxis::LeftX), 0.0f);

  pad->disable();
  input.disconnectVirtualGamepad(a);
  input.disconnectVirtualGamepad(b);
  input.update();
}

TEST(PhGamepadResource, AStickDoesNotJumpOutOfItsDeadZone) {
  auto &input = server();
  const uint32_t id = input.connectVirtualGamepad("Dead Zone Pad");
  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("Dead Zone");
  pad->setStickDeadZone(0.2f);
  pad->enable();
  input.update();
  auto sensor = pad->find<PhGamepadSensor>();

  input.submitVirtualGamepad(id, axes(0.15f), 0); // drift at rest
  input.update();
  EXPECT_FLOAT_EQ(sensor->latest()->axis(PhGamepadAxis::LeftX), 0.0f);
  input.submitVirtualGamepad(id, axes(0.6f), 0); // half way past the zone
  input.update();
  EXPECT_NEAR(sensor->latest()->axis(PhGamepadAxis::LeftX), 0.5f, 1e-5f);
  input.submitVirtualGamepad(id, axes(1.0f), 0);
  input.update();
  EXPECT_FLOAT_EQ(sensor->latest()->axis(PhGamepadAxis::LeftX), 1.0f);

  pad->disable();
  input.disconnectVirtualGamepad(id);
  input.update();
}

// What a script polls (a robot's teleop): the latest sticks and buttons, at
// rest once the pad is gone.
TEST(PhGamepadResource, AScriptReadsTheLatestReading) {
  auto &input = server();
  const uint32_t id = input.connectVirtualGamepad("Script Pad");
  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("Script Pad");
  pad->setStickDeadZone(0.0f);
  pad->enable();
  input.update();
  EXPECT_TRUE(pad->isConnected());

  input.submitVirtualGamepad(id, axes(0.5f, -0.25f),
                             phGamepadBit(PhGamepadButton::South) |
                                 phGamepadBit(PhGamepadButton::LeftShoulder));
  input.update();
  EXPECT_NEAR(pad->getAxis(PhGamepadAxis::LeftX), 0.5f, 1e-5f);
  EXPECT_NEAR(pad->getAxis(PhGamepadAxis::LeftY), -0.25f, 1e-5f);
  EXPECT_TRUE(pad->isButtonDown(PhGamepadButton::South));
  EXPECT_TRUE(pad->isButtonDown(PhGamepadButton::LeftShoulder));
  EXPECT_FALSE(pad->isButtonDown(PhGamepadButton::East));

  input.disconnectVirtualGamepad(id);
  input.update();
  EXPECT_FALSE(pad->isConnected());
  EXPECT_FLOAT_EQ(pad->getAxis(PhGamepadAxis::LeftX), 0.0f);
  EXPECT_FALSE(pad->isButtonDown(PhGamepadButton::South));
  pad->disable();
}

// A virtual pad fed the way a script or an MCP client can: axes as a list,
// buttons as bits.
TEST(PhGamepadResource, AVirtualPadTakesAReadingAsAListAndBits) {
  auto &input = server();
  const uint32_t id = input.connectVirtualGamepad("List Pad");
  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("List Pad");
  pad->setStickDeadZone(0.0f);
  pad->enable();
  input.update();
  input.submitVirtualGamepadReading(id, {0.0f, 0.75f, -0.5f},
                                    phGamepadBit(PhGamepadButton::North));
  input.update();
  EXPECT_NEAR(pad->getAxis(PhGamepadAxis::LeftY), 0.75f, 1e-5f);
  EXPECT_NEAR(pad->getAxis(PhGamepadAxis::RightX), -0.5f, 1e-5f);
  EXPECT_FLOAT_EQ(pad->getAxis(PhGamepadAxis::RightTrigger), 0.0f);
  EXPECT_TRUE(pad->isButtonDown(PhGamepadButton::North));
  pad->disable();
  input.disconnectVirtualGamepad(id);
  input.update();
}

TEST(PhGamepadButtonNode, APressShorterThanAStepStillFires) {
  auto &input = server();
  const uint32_t id = input.connectVirtualGamepad("Button Pad");
  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("Button Pad");

  PhGamepadButtonNode node;
  node.setDevice(std::static_pointer_cast<PhSensorSourceResource>(pad));
  node.setButton(PhGamepadButton::East);
  node.loadNode(); // the graph's use of the device keeps it listening
  input.update();
  node.process();
  const uint64_t pressed = pulses(node, "pressed");
  const uint64_t released = pulses(node, "released");

  const uint64_t east = phGamepadBit(PhGamepadButton::East);
  input.submitVirtualGamepad(id, axes(), east);
  input.submitVirtualGamepad(id, axes(), 0);
  input.update();
  node.process();
  EXPECT_EQ(pulses(node, "pressed"), pressed + 1);
  EXPECT_EQ(pulses(node, "released"), released + 1);
  EXPECT_FALSE(output(node, "down")->value().toBool());

  input.submitVirtualGamepad(id, axes(), east);
  input.update();
  node.process();
  EXPECT_TRUE(output(node, "down")->value().toBool());
  EXPECT_DOUBLE_EQ(output(node, "value")->value().toReal(), 1.0);

  node.unloadNode();
  input.disconnectVirtualGamepad(id);
  input.update();
}

TEST(PhGamepadNode, PutsTheSticksAndTheDpadOut) {
  auto &input = server();
  const uint32_t id = input.connectVirtualGamepad("Stick Pad");
  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("Stick Pad");
  pad->setStickDeadZone(0.0f);
  pad->setTriggerDeadZone(0.0f);
  PhGamepadNode node;
  node.setDevice(std::static_pointer_cast<PhSensorSourceResource>(pad));
  node.loadNode();
  input.update();
  input.submitVirtualGamepad(id, axes(0.25f, 0.5f, -1.0f, 0.0f, 0.0f, 0.75f),
                             phGamepadBit(PhGamepadButton::DpadUp) |
                                 phGamepadBit(PhGamepadButton::DpadLeft));
  input.update();
  node.process();
  auto left = output(node, "leftStick")->value().getAs<PhVector2f>();
  ASSERT_TRUE(left);
  EXPECT_FLOAT_EQ(left->x(), 0.25f);
  EXPECT_FLOAT_EQ(left->y(), 0.5f);
  EXPECT_FLOAT_EQ(output(node, "rightStick")->value().getAs<PhVector2f>()->x(),
                  -1.0f);
  EXPECT_NEAR(output(node, "rightTrigger")->value().toReal(), 0.75, 1e-6);
  auto dpad = output(node, "dpad")->value().getAs<PhVector2f>();
  EXPECT_FLOAT_EQ(dpad->x(), -1.0f);
  EXPECT_FLOAT_EQ(dpad->y(), 1.0f);
  EXPECT_TRUE(output(node, "connected")->value().toBool());
  node.unloadNode();
  input.disconnectVirtualGamepad(id);
  input.update();
}

TEST(PhGamepadResource, MotionReachesTheImuSensor) {
  auto &input = server();
  const uint32_t id = input.connectVirtualGamepad("Motion Pad");
  auto pad = std::make_shared<PhGamepadResource>();
  pad->setController("Motion Pad");
  pad->enable();
  input.update();
  input.submitVirtualGamepadMotion(id, PhVector3f(0.0f, 9.8f, 0.0f),
                                   PhVector3f(0.1f, 0.0f, 0.0f));
  input.update();
  auto imu = pad->find<PhImuSensor>();
  ASSERT_TRUE(imu);
  ASSERT_TRUE(imu->latest());
  EXPECT_FLOAT_EQ(imu->latest()->accel.y(), 9.8f);
  pad->disable();
  input.disconnectVirtualGamepad(id);
  input.update();
}

// ── Global input ─────────────────────────────────────────────────────────────

TEST(PhInputSettings, OnlyThePersonAtTheMachineCanTurnItOn) {
  PhTypeInfo *type = PhTypeRegistry::findType("InputSettings");
  ASSERT_NE(type, nullptr);
  for (const char *name : {"globalInput", "grabDevices"}) {
    PhPropertyInfo *property = type->findProperty(name);
    ASSERT_NE(property, nullptr) << name;
    EXPECT_TRUE(property->meta(PhMeta::LocalOnly)) << name;
  }
}

#ifdef __linux__
// Reads the real /dev/input. Skipped where this user may not.
TEST(PhGlobalInput, ReadsTheKeyboardsOfThisMachine) {
  PhInputServer input;
  auto backend = PhGlobalInput::create(input);
  ASSERT_TRUE(backend);
  std::string whyNot;
  if (!backend->start(whyNot))
    GTEST_SKIP() << whyNot;
  EXPECT_FALSE(backend->deviceNames().empty());
  backend->stop();
}
#endif

#ifdef _WIN32
namespace {

bool waitFor(const std::function<bool()> &done) {
  for (int i = 0; i < 200 && !done(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return done();
}

// F24, which no keyboard has and no program minds.
bool sendF24(bool down) {
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = VK_F24;
  input.ki.wScan = 0x76;
  input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
  return SendInput(1, &input, sizeof input) == 1;
}

// Whether what is sent arrives at all: not on a locked machine, nor in a
// service's session.
bool canSendInput() {
  const bool arrived = sendF24(true) && waitFor([] {
                         return (GetAsyncKeyState(VK_F24) & 0x8000) != 0;
                       });
  sendF24(false);
  return arrived;
}

} // namespace

// This process has no window in front, so what arrives was heard from behind.
TEST(PhGlobalInput, HearsAKeyWithAnotherApplicationInFront) {
  if (!canSendInput())
    GTEST_SKIP() << "nothing can be typed in this session";
  PhInputServer input;
  auto backend = PhGlobalInput::create(input);
  ASSERT_TRUE(backend);
  std::string whyNot;
  ASSERT_TRUE(backend->start(whyNot)) << whyNot;

  ASSERT_TRUE(sendF24(true));
  EXPECT_TRUE(
      waitFor([&] { return input.isKeyDown(PhKey::F24, Scope::System); }));
  EXPECT_FALSE(input.isKeyDown(PhKey::F24, Scope::Application));
  ASSERT_TRUE(sendF24(false));
  EXPECT_TRUE(
      waitFor([&] { return !input.isKeyDown(PhKey::F24, Scope::System); }));

  // Another desktop in front (the lock screen) hears the release instead.
  ASSERT_TRUE(sendF24(true));
  EXPECT_TRUE(
      waitFor([&] { return input.isKeyDown(PhKey::F24, Scope::System); }));
  NotifyWinEvent(EVENT_SYSTEM_DESKTOPSWITCH, GetDesktopWindow(), OBJID_WINDOW,
                 CHILDID_SELF);
  EXPECT_TRUE(
      waitFor([&] { return !input.isKeyDown(PhKey::F24, Scope::System); }));
  sendF24(false);

  // Stopped with a key down: it does not stay down, and no more is heard.
  ASSERT_TRUE(sendF24(true));
  EXPECT_TRUE(
      waitFor([&] { return input.isKeyDown(PhKey::F24, Scope::System); }));
  backend->stop();
  EXPECT_FALSE(input.isKeyDown(PhKey::F24, Scope::System));
  sendF24(false);
  const uint64_t cursor = input.keyCursor();
  sendF24(true);
  sendF24(false);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(input.keyCursor(), cursor);

  // And it starts again.
  ASSERT_TRUE(backend->start(whyNot)) << whyNot;
}

// Moves the real pointer and clicks with it, on a window of its own: run with
// --gtest_also_run_disabled_tests, and the mouse left alone.
TEST(PhGlobalInput, DISABLED_HearsTheMouse) {
  if (!canSendInput())
    GTEST_SKIP() << "nothing can be sent in this session";
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  PhInputServer input;
  auto backend = PhGlobalInput::create(input);
  std::string whyNot;
  ASSERT_TRUE(backend->start(whyNot)) << whyNot;
  for (const auto &name : backend->deviceNames())
    std::printf("device '%s'\n", name.c_str());

  POINT start;
  ASSERT_TRUE(GetCursorPos(&start));
  HWND shield = CreateWindowExW(
      WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
      WS_POPUP | WS_VISIBLE | SS_NOTIFY, start.x - 60, start.y - 60, 120, 120,
      nullptr, nullptr, nullptr, nullptr);
  ASSERT_NE(shield, nullptr);
  const auto pump = [] {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
      DispatchMessageW(&message);
  };
  const auto send = [&](DWORD flags, LONG dx, LONG dy, DWORD data) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi = {dx, dy, data, flags, 0, 0};
    EXPECT_EQ(SendInput(1, &event, sizeof event), 1u);
    for (int i = 0; i < 10; ++i) {
      pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };

  uint64_t cursor = input.pointerCursor();
  send(MOUSEEVENTF_MOVE, 7, -3, 0);
  auto records = input.pointerRecordsSince(cursor);
  ASSERT_FALSE(records.empty());
  EXPECT_FLOAT_EQ(records.front().dx, 7.0f);
  EXPECT_FLOAT_EQ(records.front().dy, -3.0f);
  // Where it came to rest, as Application input would say it.
  POINT now;
  ASSERT_TRUE(GetCursorPos(&now));
  MONITORINFO monitor{};
  monitor.cbSize = sizeof monitor;
  GetMonitorInfoW(MonitorFromPoint(now, MONITOR_DEFAULTTONEAREST), &monitor);
  const float scale = static_cast<float>(GetDpiForWindow(shield)) / 96.0f;
  EXPECT_TRUE(records.back().hasPosition);
  EXPECT_NEAR(records.back().x,
              monitor.rcMonitor.left + (now.x - monitor.rcMonitor.left) / scale,
              0.01f);
  EXPECT_NEAR(records.back().y,
              monitor.rcMonitor.top + (now.y - monitor.rcMonitor.top) / scale,
              0.01f);
  std::printf("scale %.2f, pointer at %ld,%ld -> %.2f,%.2f in %zu records\n",
              scale, now.x, now.y, records.back().x, records.back().y,
              records.size());

  const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
  const struct {
    DWORD down, up, data;
    PhMouseButton button;
  } buttons[] = {
      {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP, 0,
       swapped ? PhMouseButton::Right : PhMouseButton::Left},
      {MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP, 0,
       swapped ? PhMouseButton::Left : PhMouseButton::Right},
      {MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0, PhMouseButton::Middle},
      {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1, PhMouseButton::Back},
      {MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2, PhMouseButton::Forward},
  };
  for (const auto &[down, up, data, button] : buttons) {
    send(down, 0, 0, data);
    EXPECT_TRUE(input.isMouseButtonDown(button, Scope::System));
    EXPECT_FALSE(input.isMouseButtonDown(button, Scope::Application));
    send(up, 0, 0, data);
    EXPECT_FALSE(input.isMouseButtonDown(button, Scope::System));
  }

  cursor = input.pointerCursor();
  send(MOUSEEVENTF_WHEEL, 0, 0, static_cast<DWORD>(-2 * WHEEL_DELTA));
  send(MOUSEEVENTF_HWHEEL, 0, 0, WHEEL_DELTA);
  records = input.pointerRecordsSince(cursor);
  ASSERT_EQ(records.size(), 2u);
  EXPECT_FLOAT_EQ(records[0].dy, -2.0f);
  EXPECT_FLOAT_EQ(records[1].dx, 1.0f);

  SetCursorPos(start.x, start.y);
  DestroyWindow(shield);
}
#endif

#ifdef __APPLE__
namespace {

bool waitFor(const std::function<bool()> &done) {
  for (int i = 0; i < 200 && !done(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  return done();
}

// Checked without asking: a test opens no question of the system's.
bool mayHearAndSend() {
  return CGPreflightListenEventAccess() && CGPreflightPostEventAccess();
}

void send(CGEventRef event, CGEventTapLocation where = kCGHIDEventTap) {
  CGEventPost(where, event);
  CFRelease(event);
}

// F20, which hardly a keyboard has and no program minds.
constexpr CGKeyCode kF20 = 0x5A;
void sendF20(bool down) {
  send(CGEventCreateKeyboardEvent(nullptr, kF20, down));
}

} // namespace

// This process has no window in front, so what arrives was heard from behind.
TEST(PhGlobalInput, HearsAKeyWithAnotherApplicationInFront) {
  if (!mayHearAndSend())
    GTEST_SKIP() << "this program may not hear or send input";
  PhInputServer input;
  auto backend = PhGlobalInput::create(input);
  ASSERT_TRUE(backend);
  std::string whyNot;
  ASSERT_TRUE(backend->start(whyNot)) << whyNot;

  sendF20(true);
  EXPECT_TRUE(
      waitFor([&] { return input.isKeyDown(PhKey::F20, Scope::System); }));
  EXPECT_FALSE(input.isKeyDown(PhKey::F20, Scope::Application));
  // For as long as it is held, whatever the backend checks meanwhile.
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  EXPECT_TRUE(input.isKeyDown(PhKey::F20, Scope::System));
  sendF20(false);
  EXPECT_TRUE(
      waitFor([&] { return !input.isKeyDown(PhKey::F20, Scope::System); }));

  // Each side of a modifier is a key of its own.
  constexpr CGKeyCode kShiftRight = 0x3C;
  send(CGEventCreateKeyboardEvent(nullptr, kShiftRight, true));
  EXPECT_TRUE(waitFor(
      [&] { return input.isKeyDown(PhKey::ShiftRight, Scope::System); }));
  EXPECT_FALSE(input.isKeyDown(PhKey::ShiftLeft, Scope::System));
  send(CGEventCreateKeyboardEvent(nullptr, kShiftRight, false));
  EXPECT_TRUE(waitFor(
      [&] { return !input.isKeyDown(PhKey::ShiftRight, Scope::System); }));

  // Stopped with a key down: it does not stay down, and no more is heard.
  sendF20(true);
  EXPECT_TRUE(
      waitFor([&] { return input.isKeyDown(PhKey::F20, Scope::System); }));
  backend->stop();
  EXPECT_FALSE(input.isKeyDown(PhKey::F20, Scope::System));
  sendF20(false);
  const uint64_t cursor = input.keyCursor();
  sendF20(true);
  sendF20(false);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(input.keyCursor(), cursor);

  // And it starts again.
  ASSERT_TRUE(backend->start(whyNot)) << whyNot;
}

TEST(PhGlobalInput, StopsRightAfterItStarts) {
  if (!mayHearAndSend())
    GTEST_SKIP() << "this program may not hear or send input";
  PhInputServer input;
  auto backend = PhGlobalInput::create(input);
  std::string whyNot;
  for (int i = 0; i < 20; ++i) {
    ASSERT_TRUE(backend->start(whyNot)) << whyNot;
    backend->stop();
  }
}

// Moves the real pointer and clicks with it, on a window of its own: run with
// --gtest_also_run_disabled_tests, and the mouse left alone.
TEST(PhGlobalInput, DISABLED_HearsTheMouse) {
  if (!mayHearAndSend())
    GTEST_SKIP() << "this program may not hear or send input";
  CGEventRef now = CGEventCreate(nullptr);
  const CGPoint start = CGEventGetLocation(now);
  CFRelease(now);

  // Under the pointer, to take the clicks. AppKit counts up from the bottom of
  // the main screen.
  [NSApplication sharedApplication];
  const CGFloat top = NSMaxY(NSScreen.screens.firstObject.frame);
  NSPanel *shield = [[NSPanel alloc]
      initWithContentRect:NSMakeRect(start.x - 60, top - start.y - 60, 120, 120)
                styleMask:NSWindowStyleMaskBorderless |
                          NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  shield.releasedWhenClosed = NO;
  shield.hidesOnDeactivate = NO;
  shield.level = NSScreenSaverWindowLevel;
  [shield orderFrontRegardless];
  const auto turn = [] {
    for (int i = 0; i < 10; ++i) {
      while (NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                 untilDate:nil
                                                    inMode:NSDefaultRunLoopMode
                                                   dequeue:YES])
        [NSApp sendEvent:event];
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  turn();
  ASSERT_EQ([NSWindow windowNumberAtPoint:NSMakePoint(start.x, top - start.y)
                belowWindowWithWindowNumber:0],
            shield.windowNumber);

  PhInputServer input;
  auto backend = PhGlobalInput::create(input);
  std::string whyNot;
  ASSERT_TRUE(backend->start(whyNot)) << whyNot;

  const auto mouse = [&](CGEventType type, CGPoint at, int button) {
    return CGEventCreateMouseEvent(nullptr, type, at,
                                   static_cast<CGMouseButton>(button));
  };
  const auto moveTo = [&](CGPoint at) {
    const uint64_t cursor = input.pointerCursor();
    send(mouse(kCGEventMouseMoved, at, 0));
    turn();
    return input.pointerRecordsSince(cursor);
  };
  ASSERT_FALSE(moveTo(start).empty());
  // It says only where it went: how far is worked out.
  auto records = moveTo(CGPointMake(start.x + 7, start.y - 3));
  ASSERT_FALSE(records.empty());
  EXPECT_FLOAT_EQ(records.back().dx, 7.0f);
  EXPECT_FLOAT_EQ(records.back().dy, -3.0f);
  EXPECT_TRUE(records.back().hasPosition);
  EXPECT_NEAR(records.back().x, start.x + 7, 0.51);
  EXPECT_NEAR(records.back().y, start.y - 3, 0.51);
  // Against an edge it still moves, as the device says.
  {
    const uint64_t cursor = input.pointerCursor();
    CGEventRef event =
        mouse(kCGEventMouseMoved, CGPointMake(start.x + 7, start.y - 3), 0);
    CGEventSetIntegerValueField(event, kCGMouseEventDeltaX, -5);
    send(event);
    turn();
    records = input.pointerRecordsSince(cursor);
    ASSERT_FALSE(records.empty());
    EXPECT_FLOAT_EQ(records.back().dx, -5.0f);
  }
  moveTo(start);

  const struct {
    CGEventType down, up;
    PhMouseButton button;
  } buttons[] = {
      {kCGEventLeftMouseDown, kCGEventLeftMouseUp, PhMouseButton::Left},
      {kCGEventRightMouseDown, kCGEventRightMouseUp, PhMouseButton::Right},
      {kCGEventOtherMouseDown, kCGEventOtherMouseUp, PhMouseButton::Middle},
      {kCGEventOtherMouseDown, kCGEventOtherMouseUp, PhMouseButton::Back},
      {kCGEventOtherMouseDown, kCGEventOtherMouseUp, PhMouseButton::Forward},
  };
  for (const auto &[down, up, button] : buttons) {
    send(mouse(down, start, static_cast<int>(button)));
    turn();
    EXPECT_TRUE(input.isMouseButtonDown(button, Scope::System))
        << static_cast<int>(button);
    EXPECT_FALSE(input.isMouseButtonDown(button, Scope::Application));
    send(mouse(up, start, static_cast<int>(button)));
    turn();
    EXPECT_FALSE(input.isMouseButtonDown(button, Scope::System))
        << static_cast<int>(button);
  }

  // A wheel's step down and one to the right, and a trackpad's 30 points up.
  const uint64_t cursor = input.pointerCursor();
  send(CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 1, -2));
  send(
      CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 2, 0, -1));
  send(CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitPixel, 1, 30));
  turn();
  records = input.pointerRecordsSince(cursor);
  std::erase_if(records, [](const PhPointerRecord &record) {
    return record.kind != PhPointerRecord::Kind::Wheel;
  });
  ASSERT_EQ(records.size(), 3u);
  EXPECT_FLOAT_EQ(records[0].dy, -1.0f);
  EXPECT_FLOAT_EQ(records[1].dx, 1.0f);
  EXPECT_FLOAT_EQ(records[2].dy, 0.5f);

  [shield close];
}
#endif

// A real pad, read through the same path the engine uses: run with
// --gtest_also_run_disabled_tests while one is plugged in.
TEST(PhInputServer, DISABLED_ReadsAConnectedPad) {
  // The engine's: it opens SDL's gamepads, reading in the background too.
  ASSERT_TRUE(PhEngine::instance().initialize());
  auto &input = *PhEngine::instance().findSubsystem<PhInputServer>();
  input.update();
  const auto pads = input.gamepads();
  if (pads.empty())
    GTEST_SKIP() << "no gamepad connected";
  const auto &pad = pads.front();
  std::printf("pad '%s' type=%s motion=%d rumble=%d light=%d\n",
              pad.name.c_str(), pad.type.c_str(), pad.hasMotion, pad.hasRumble,
              pad.hasLight);

  PhVector3f accel(0.0f, 0.0f, 0.0f);
  int motionEvents = 0;
  input.addGamepadListener([&](const PhGamepadEvent &event) {
    if (event.kind == PhGamepadEvent::Kind::Motion && event.hasAccel) {
      accel = event.accel;
      ++motionEvents;
    }
  });
  input.wantGamepadMotion(pad.id, true);
  input.setGamepadRumble(pad.id, 0.3f, 0.3f);
  for (int i = 0; i < 500; ++i) {
    input.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  input.setGamepadRumble(pad.id, 0.0f, 0.0f);
  input.update();
  std::printf("motion events=%d accel=(%.2f %.2f %.2f) |a|=%.2f\n",
              motionEvents, accel.x(), accel.y(), accel.z(), accel.norm());
  std::printf("left stick=(%.3f %.3f)\n",
              input.getGamepadAxis(pad.id, PhGamepadAxis::LeftX),
              input.getGamepadAxis(pad.id, PhGamepadAxis::LeftY));
  if (pad.hasMotion) {
    EXPECT_GT(motionEvents, 0);
    EXPECT_NEAR(accel.norm(), 9.8f, 1.5f); // gravity, the pad at rest
  }
  PhEngine::instance().finalize();
}
