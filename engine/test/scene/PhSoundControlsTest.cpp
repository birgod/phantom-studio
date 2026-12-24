// Controls on a panel one looks at a sound with, and the one a colour is chosen
// with: what a finger does to them and what they say.

#include <PhEngine.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhAudioSource.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <scene/PhControlBoard.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhColorPickerLayerComponent.hpp>
#include <scene/composite/components/PhMeterLayerComponents.hpp>
#include <scene/composite/components/PhWaveformLayerComponent.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Phase = PhScenePointer::Phase;
using Item = PhPanelPainter::Item;
using namespace std::chrono_literals;

// One control on a layer of its own.
template <typename T> struct On {
  PhSceneComposite scene;
  T *control = nullptr;
  PhVector2f size;

  explicit On(const PhVector2f &size) : size(size) {
    auto *canvas =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
    auto *layer = canvas->addChild(std::make_unique<PhLayer>("Control"));
    layer->setSize(size);
    auto made = std::make_shared<T>();
    control = made.get();
    layer->addComponent(std::move(made));
  }
  T *operator->() { return control; }
  void play() {
    scene.load();
    scene.start();
    scene.updateContent();
  }
  void point(Phase phase, float x, float y, int pointer = 0,
             const PhVector2f &scroll = {0.0f, 0.0f}) {
    control->onPointer({.phase = phase,
                        .pointer = pointer,
                        .at = {x, y},
                        .size = size,
                        .scroll = scroll});
  }
  void at(Phase phase, const PhRectf &rect, float x, float y, int pointer = 0) {
    point(phase, rect.x() + x * rect.width(), rect.y() + y * rect.height(),
          pointer);
  }
  uint64_t changes() const { return control->state()->reading().changes; }
};

void near(const PhColor &a, const PhColor &b, float most = 0.01f) {
  EXPECT_NEAR(a.r, b.r, most);
  EXPECT_NEAR(a.g, b.g, most);
  EXPECT_NEAR(a.b, b.b, most);
  EXPECT_NEAR(a.a, b.a, most);
}

} // namespace

// ── A colour ────────────────────────────────────────────────────────────────

TEST(PhColorPicker, GivesTheColorOfThePlaceThatIsTouched) {
  On<PhColorPickerLayerComponent> picker({260.0f, 240.0f});
  picker.play();
  const auto where = picker->places(picker.size);
  ASSERT_TRUE(where.beside);
  EXPECT_EQ(where.opacity.width(), 0.0f);
  picker.at(Phase::Press, where.hue, 0.5f, 2.0f / 3.0f);
  near(picker->value(), PhColor::White);
  // A second finger, while the first stays on the hue.
  picker.at(Phase::Press, where.square, 1.0f - 1e-4f, 0.0f, 1);
  near(picker->value(), PhColor::Blue);
  picker.at(Phase::Move, where.square, 0.5f, 0.5f, 1);
  near(picker->value(), PhColor(0.25f, 0.25f, 0.5f, 1.0f));
  picker.at(Phase::Move, where.hue, 3.0f, 1.0f / 3.0f);
  near(picker->value(), PhColor(0.25f, 0.5f, 0.25f, 1.0f));
  // Down to black and back: it is still green.
  picker.at(Phase::Move, where.square, 0.5f, 9.0f, 1);
  near(picker->value(), PhColor::Black);
  picker.at(Phase::Move, where.square, 5.0f, -1.0f, 1);
  near(picker->value(), PhColor::Green);
  picker.at(Phase::Release, where.square, 0.0f, 0.0f, 1);
  picker.at(Phase::Move, where.square, 0.0f, 0.0f, 1);
  near(picker->value(), PhColor::Green);
  const auto told = picker->state()->reading().value.template getAs<PhColor>();
  ASSERT_TRUE(told);
  EXPECT_EQ(*told, picker->value());
}

TEST(PhColorPicker, KeepsWhatItIsSetToUntilItIsMoved) {
  On<PhColorPickerLayerComponent> picker({100.0f, 300.0f});
  picker->setValue(PhColor(2.0f, 0.5f, 0.25f, 0.5f));
  picker->setInitial(PhColor(0.0f, 1.0f, 1.0f, 1.0f));
  picker.play();
  const uint64_t before = picker.changes();
  EXPECT_EQ(picker->value(), PhColor(2.0f, 0.5f, 0.25f, 0.5f));
  auto where = picker->places(picker.size);
  EXPECT_FALSE(where.beside);
  // Another hue; it is seen through as before.
  picker.at(Phase::Press, where.hue, 0.5f, 0.5f);
  picker.at(Phase::Release, where.hue, 0.5f, 0.5f);
  EXPECT_FLOAT_EQ(picker->value().a, 0.5f);
  EXPECT_LT(picker->value().r, picker->value().g);
  EXPECT_EQ(picker.changes(), before + 1);

  picker->setOpacity(true);
  where = picker->places(picker.size);
  std::this_thread::sleep_for(400ms); // no double click with the last
  picker.at(Phase::Press, where.opacity, 0.25f, 0.5f);
  picker.at(Phase::Release, where.opacity, 0.25f, 0.5f);
  EXPECT_NEAR(picker->value().a, 0.25f, 1e-3f);
  for (int i = 0; i < 2; ++i) {
    picker.at(Phase::Press, where.words, 0.5f, 0.5f);
    picker.at(Phase::Release, where.words, 0.5f, 0.5f);
  }
  near(picker->value(), PhColor(0.0f, 1.0f, 1.0f, 1.0f));

  // A grey that comes from elsewhere leaves the hue where it was.
  picker->setValue(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  picker.at(Phase::Press, where.square, 1.0f - 1e-4f, 0.0f);
  near(picker->value(), PhColor(0.0f, 1.0f, 1.0f, 1.0f));

  // However small, everything stays on the layer.
  for (const PhVector2f &size :
       {PhVector2f{8.0f, 8.0f}, PhVector2f{60.0f, 9.0f},
        PhVector2f{5.0f, 90.0f}}) {
    const auto small = picker->places(size);
    for (const PhRectf &rect : {small.square, small.hue, small.opacity})
      EXPECT_GT(rect.width() * rect.height(), 0.0f);
  }
}

// ── A clip ──────────────────────────────────────────────────────────────────

namespace {

// `seconds` of nothing with a click of `level` at `at`, on the second of two
// channels.
std::shared_ptr<PhAudioClipResource> click(double seconds, double at,
                                           float level, int rate = 8000) {
  std::vector<float> samples(static_cast<size_t>(seconds * rate) * 2, 0.0f);
  samples[static_cast<size_t>(at * rate) * 2 + 1] = level;
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setClip(std::make_shared<PhAudioClip>(
      std::make_shared<const std::vector<float>>(std::move(samples)), 2, rate));
  return clip;
}

// Where the wave is highest, across the layer, and how high up.
PhVector2f highest(const PhControlLayerComponent &control) {
  PhVector2f found{-1.0f, 1.0e9f};
  for (const Item &item : control.look().items())
    if (item.kind == Item::Kind::Line && item.points.size() > 2)
      for (const PhVector2f &point : item.points)
        if (point.y() < found.y())
          found = point;
  return found;
}

} // namespace

TEST(PhWaveform, ShowsAClickWhereItIs) {
  On<PhWaveformLayerComponent> wave({400.0f, 100.0f});
  wave->setClip(click(10.0, 7.5, 0.5f));
  wave.play();
  ASSERT_TRUE(wave->isReady());
  EXPECT_EQ(wave->marked(), PhVector2f(0.0f, 10.0f));
  EXPECT_NEAR(highest(*wave.control).x(), 300.0f, 2.0f);
  EXPECT_NEAR(highest(*wave.control).y(), 50.0f - 0.5f * 47.0f, 0.5f);
  // Nearer, until each sample is one.
  for (int i = 0; i < 60; ++i)
    wave.point(Phase::Scroll, 300.0f, 50.0f, 0, {0.0f, 1.0f});
  wave.scene.updateContent();
  EXPECT_NEAR(wave->viewEnd() - wave->viewStart(), 32.0 / 8000.0, 1e-6);
  EXPECT_NEAR(highest(*wave.control).x(), 300.0f, 14.0f);
  for (int i = 0; i < 61; ++i)
    wave.point(Phase::Scroll, 10.0f, 50.0f, 0, {0.0f, -1.0f});
  EXPECT_EQ(wave->viewStart(), 0.0);
  EXPECT_EQ(wave->viewEnd(), 0.0) << "all of it, also of another clip";
}

TEST(PhWaveform, AStrokeMarksAStretch) {
  On<PhWaveformLayerComponent> wave({400.0f, 100.0f});
  wave->setClip(click(10.0, 7.5, 0.5f));
  wave.play();
  EXPECT_EQ(wave.changes(), 0u);
  wave.point(Phase::Press, 100.0f, 50.0f);
  wave.point(Phase::Move, 102.0f, 50.0f);
  wave.point(Phase::Release, 102.0f, 50.0f);
  EXPECT_EQ(wave->end(), 0.0) << "a tap marks nothing";

  std::this_thread::sleep_for(400ms); // no double click with it
  wave.point(Phase::Press, 240.0f, 50.0f);
  wave.point(Phase::Move, 80.0f, 50.0f);
  wave.point(Phase::Release, 80.0f, 50.0f);
  EXPECT_NEAR(wave->start(), 2.0, 1e-4);
  EXPECT_NEAR(wave->end(), 6.0, 1e-4);
  EXPECT_EQ(wave.changes(), 1u) << "both ends are one change";
  const auto told = wave->state()->reading().value.template getAs<PhVector2f>();
  ASSERT_TRUE(told);
  EXPECT_NEAR(told->x(), 2.0f, 1e-4f);
  EXPECT_NEAR(told->y(), 6.0f, 1e-4f);

  // By its end, and over the other one.
  wave.point(Phase::Press, 245.0f, 50.0f);
  wave.point(Phase::Move, 320.0f, 50.0f);
  EXPECT_NEAR(wave->start(), 2.0, 1e-4);
  EXPECT_NEAR(wave->end(), 8.0, 1e-4);
  wave.point(Phase::Move, 40.0f, 50.0f);
  EXPECT_NEAR(wave->start(), 1.0, 1e-4);
  EXPECT_NEAR(wave->end(), 2.0, 1e-4);
  wave.point(Phase::Release, 40.0f, 50.0f);

  std::this_thread::sleep_for(400ms);
  for (int i = 0; i < 2; ++i) {
    wave.point(Phase::Press, 200.0f, 50.0f);
    wave.point(Phase::Release, 200.0f, 50.0f);
  }
  EXPECT_EQ(wave->start(), 0.0);
  EXPECT_EQ(wave->end(), 0.0);
}

// A long one is gone through on another thread, and another clip meanwhile is
// the one that is shown.
TEST(PhWaveform, ALongClipIsThereAMomentLater) {
  On<PhWaveformLayerComponent> wave({400.0f, 100.0f});
  wave->setClip(click(300.0, 30.0, 1.0f));
  wave.play();
  EXPECT_EQ(wave->marked(), PhVector2f(0.0f, 300.0f));
  EXPECT_TRUE(wave->isReady() || wave->hasLiveContent());
  wave->setClip(click(300.0, 150.0, 1.0f));
  const auto end = std::chrono::steady_clock::now() + 20s;
  do {
    wave.scene.updateContent();
    ASSERT_LT(std::chrono::steady_clock::now(), end);
  } while (!wave->isReady());
  EXPECT_FALSE(wave->hasLiveContent());
  EXPECT_NEAR(highest(*wave.control).x(), 200.0f, 2.0f);
  wave->setClip(nullptr);
  wave.scene.updateContent();
  EXPECT_FALSE(wave->isReady());
  EXPECT_EQ(highest(*wave.control).x(), -1.0f);
  wave.point(Phase::Press, 10.0f, 10.0f);
  wave.point(Phase::Move, 100.0f, 10.0f);
  EXPECT_EQ(wave->end(), 0.0);
}

// ── A bus ───────────────────────────────────────────────────────────────────

namespace {

class SineSource : public PhAudioSource {
public:
  SineSource(double hertz, float level) : _hertz(hertz), _level(level) {}
  int read(float *output, int frames, int channels) override {
    for (int f = 0; f < frames; ++f, ++_frame)
      for (int c = 0; c < channels; ++c)
        output[f * channels + c] =
            _level *
            static_cast<float>(std::sin(2.0 * std::numbers::pi * _hertz *
                                        static_cast<double>(_frame) / rate));
    return frames;
  }
  double rate = 48000.0;

private:
  double _hertz;
  float _level;
  int64_t _frame = 0;
};

class PhSpectrumControl : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }
  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->outputDevice());
    ASSERT_NE(device, nullptr);
  }
  PhAudioServer *server = nullptr;
  PhNullAudioDevice *device = nullptr;
};

size_t loudest(const std::vector<double> &levels) {
  return static_cast<size_t>(std::ranges::max_element(levels) - levels.begin());
}

} // namespace

TEST_F(PhSpectrumControl, ShowsHowHighAndHowLoudASineIs) {
  On<PhSpectrumLayerComponent> seen({600.0f, 200.0f});
  seen->setBands(60);
  seen.play(); // it listens from here on
  // In the middle of a band: 20 Hz to 20 kHz are three times ten times as high.
  constexpr size_t band = 33;
  SineSource sine(20.0 * std::pow(1000.0, 33.5 / 60.0), 0.5f);
  sine.rate = server->sampleRate();
  server->addSource(&sine);
  for (int i = 0; i < 10; ++i) {
    device->pump(2048);
    seen.scene.updateContent();
  }
  server->removeSource(&sine);
  const std::vector<double> levels = seen->levels();
  ASSERT_EQ(levels.size(), 60u);
  EXPECT_EQ(loudest(levels), band);
  EXPECT_NEAR(levels[band], -6.0, 0.7);
  EXPECT_LT(levels[band + 6], -60.0);
  EXPECT_LT(levels[band - 6], -60.0);

  // A finger reads what is there.
  const auto words = [&] {
    std::string text;
    for (const Item &item : seen->look().items())
      if (item.align == PhTextAlign::Right)
        text = item.text;
    return text;
  };
  EXPECT_EQ(words(), "");
  seen.point(Phase::Press, 335.0f, 50.0f);
  seen.scene.updateContent();
  EXPECT_TRUE(words().starts_with("946 Hz")) << words();
  seen.point(Phase::Release, 0.0f, 0.0f);
  seen.scene.updateContent();
  EXPECT_EQ(words(), "");

  // It falls once there is nothing, and is not drawn again when it is down.
  const auto end = std::chrono::steady_clock::now() + 20s;
  while (seen->levels()[band] > -90.0) {
    device->pump(2048);
    seen.scene.updateContent();
    std::this_thread::sleep_for(5ms);
    ASSERT_LT(std::chrono::steady_clock::now(), end);
  }
  device->pump(2048);
  seen.scene.updateContent();
  const uint64_t still = seen->lookRevision();
  device->pump(2048);
  seen.scene.updateContent();
  EXPECT_EQ(seen->lookRevision(), still);
}

// The scope hears a bus by the same means, and both let it go.
TEST_F(PhSpectrumControl, FollowsTheBusItIsSetTo) {
  server->setBusLayout({{.name = "Desk", .channels = 1, .toMaster = false}});
  SineSource low(100.0, 1.0f), high(5000.0, 1.0f);
  low.rate = high.rate = server->sampleRate();
  server->addSource(&low);
  server->addSource(&high, "Desk");
  {
    On<PhSpectrumLayerComponent> seen({600.0f, 200.0f});
    On<PhScopeLayerComponent> scope({600.0f, 200.0f});
    scope->setBus("Desk");
    scope->setSeconds(0.01);
    seen.play();
    scope.play();
    const auto hear = [&] {
      for (int i = 0; i < 10; ++i) {
        device->pump(2048);
        seen.scene.updateContent();
        scope.scene.updateContent();
      }
    };
    hear();
    const size_t master = loudest(seen->levels());
    EXPECT_GT(highest(*scope.control).x(), 0.0f);
    seen->setBus("Desk");
    // What was loud before goes down.
    const auto end = std::chrono::steady_clock::now() + 20s;
    while (loudest(seen->levels()) == master) {
      hear();
      ASSERT_LT(std::chrono::steady_clock::now(), end);
    }
    EXPECT_GT(loudest(seen->levels()), master + 20);
    seen->setBus("");
    seen.scene.updateContent();
    EXPECT_FALSE(seen->hasLiveContent());
  }
  server->removeSource(&low);
  server->removeSource(&high);
  server->setBusLayout({});
}
