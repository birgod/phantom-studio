#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <input/PhTextInput.hpp>
#include <render/PhPanelPainter.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhButtonLayerComponents.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhFaderLayerComponents.hpp>
#include <scene/composite/components/PhListLayerComponent.hpp>
#include <scene/composite/components/PhMenuLayerComponent.hpp>
#include <scene/composite/components/PhMeterLayerComponents.hpp>
#include <scene/composite/components/PhPatternLayerComponents.hpp>

#include <cmath>
#include <fstream>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// Controls as they are drawn on a canvas.
namespace {

class PhPanelRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhPanelRender::_engineReady = false;

struct Panel {
  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhCanvasLayerComponent *surface = nullptr;
  float width;
  float height;

  Panel(float width, float height) : width(width), height(height) {
    canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->setSize({width, height});
    auto component = std::make_shared<PhCanvasLayerComponent>();
    component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    surface = component.get();
    canvas->addComponent(std::move(component));
  }

  // With its top-left at (x, y) of the canvas, y down.
  template <typename T>
  T *add(float x, float y, float w, float h, const std::string &label = {}) {
    auto *layer = canvas->addChild(std::make_unique<PhLayer>(label));
    layer->setSize({w, h});
    layer->setPosition(
        {x + w * 0.5f - width * 0.5f, height * 0.5f - y - h * 0.5f});
    auto made = std::make_shared<T>();
    T *raw = made.get();
    raw->setLabel(label);
    layer->addComponent(std::move(made));
    return raw;
  }

  bool readBack(PhImage &out) {
    scene.load(); // once: its content is brought up to date from then on
    scene.updateContent();
    scene.beginRenderEpoch();
    int w = 0, h = 0;
    auto texture = surface->renderToTexture(w, h);
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!texture || !gs || !gs->device())
      return false;
    auto cb = gs->device()->acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    out.resize(w, h, PhImage::Format::RGBA8);
    if (!texture->download(*cb, out.data()))
      return false;
    cb->submit(/*waitForIdle=*/true);
    return true;
  }
};

} // namespace

// Filled from the bottom up to where the value is, and drawn again when that
// moves.
TEST_F(PhPanelRender, ASliderIsFilledUpToItsValue) {
  Panel panel(100.0f, 200.0f);
  auto *slider = panel.add<PhSliderLayerComponent>(20.0f, 0.0f, 60.0f, 200.0f);
  slider->setBackground({0.0f, 0.0f, 1.0f, 1.0f});
  slider->setColor({1.0f, 0.0f, 0.0f, 1.0f});
  slider->setTextColor({0.0f, 0.0f, 0.0f, 0.0f});
  slider->setValue(0.25);
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_GT(image.getPixel(50, 180).r, 0.6f);
  EXPECT_LT(image.getPixel(50, 100).r, 0.1f);
  EXPECT_GT(image.getPixel(50, 100).b, 0.9f);
  EXPECT_LT(image.getPixel(5, 180).r, 0.1f) << "off the layer";

  slider->setValue(0.75);
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_GT(image.getPixel(50, 100).r, 0.6f);
  EXPECT_LT(image.getPixel(50, 20).r, 0.1f);
}

// Corners are round, and a layer seen through is.
TEST_F(PhPanelRender, AButtonHasRoundCornersAndItsLayersOpacity) {
  Panel panel(100.0f, 100.0f);
  auto *button = panel.add<PhButtonLayerComponent>(0.0f, 0.0f, 100.0f, 100.0f);
  button->setBackground({0.0f, 1.0f, 0.0f, 1.0f});
  button->layer()->setOpacity(0.5f);
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_NEAR(image.getPixel(50, 50).g, 0.5f, 0.02f);
  EXPECT_LT(image.getPixel(0, 0).g, 0.05f);
}

// The words are the right way up: an L has its foot at the bottom.
TEST_F(PhPanelRender, ALabelIsTheRightWayUp) {
  Panel panel(100.0f, 100.0f);
  auto *button =
      panel.add<PhButtonLayerComponent>(0.0f, 0.0f, 100.0f, 100.0f, "L");
  button->setBackground({0.0f, 0.0f, 0.0f, 1.0f});
  button->setColor({0.0f, 0.0f, 0.0f, 1.0f});
  button->setTextColor({1.0f, 1.0f, 1.0f, 1.0f});
  button->setTextSize(90.0f);
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  if (!button->look().face())
    GTEST_SKIP() << "no font on this machine";
  int top = 0, bottom = 0;
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 100; ++x)
      (y < 50 ? top : bottom) += image.getPixel(x, y).r > 0.5f ? 1 : 0;
  EXPECT_GT(top, 50);
  EXPECT_GT(bottom, top * 5 / 4);
}

// Open, a menu's list is over what was made after it, and gone when it closes.
TEST_F(PhPanelRender, AnOpenMenuIsOverWhatIsOnTopOfIt) {
  Panel panel(200.0f, 200.0f);
  auto *menu = panel.add<PhMenuLayerComponent>(0.0f, 0.0f, 200.0f, 40.0f);
  menu->setItems({"", "", ""});
  menu->setBackground({0.0f, 0.0f, 1.0f, 0.2f});
  menu->setColor({1.0f, 0.0f, 0.0f, 1.0f});
  auto *button = panel.add<PhButtonLayerComponent>(0.0f, 40.0f, 200.0f, 160.0f);
  button->setBackground({0.0f, 1.0f, 0.0f, 1.0f});
  panel.scene.load();
  panel.scene.start();
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_GT(image.getPixel(100, 100).g, 0.9f);

  PhScenePointer event;
  event.layerId = menu->layer()->id();
  event.uv = {0.5f, 0.5f};
  event.phase = PhScenePointer::Phase::Press;
  panel.scene.pointer(event);
  event.phase = PhScenePointer::Phase::Release;
  panel.scene.pointer(event);
  ASSERT_TRUE(menu->isOpen());
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_GT(image.getPixel(100, 100).b, 0.9f);
  EXPECT_LT(image.getPixel(100, 100).g, 0.1f) << "nothing shows through";
  EXPECT_GT(image.getPixel(100, 190).g, 0.9f) << "after the third";

  panel.scene.stop();
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_GT(image.getPixel(100, 100).g, 0.9f);
}

// A row that is scrolled half out is cut there, not drawn over the edge.
TEST_F(PhPanelRender, ARowIsCutWhereTheListEnds) {
  Panel panel(100.0f, 100.0f);
  auto *list = panel.add<PhListLayerComponent>(0.0f, 20.0f, 100.0f, 58.0f);
  list->setItems({"", "", "", ""});
  list->setRowHeight(40.0f);
  list->setBackground({0.0f, 0.0f, 1.0f, 1.0f});
  list->setColor({1.0f, 0.0f, 0.0f, 1.0f});
  list->setTextColor({0.0f, 0.0f, 1.0f, 1.0f});
  list->setValue(0);
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_GT(image.getPixel(50, 26).r, 0.9f);
  EXPECT_GT(image.getPixel(50, 60).r, 0.9f);
  EXPECT_LT(image.getPixel(50, 68).r, 0.1f);
  // Ten pixels down: its first ten are above the room there is.
  list->onPointer({.phase = PhScenePointer::Phase::Scroll,
                   .size = {100.0f, 58.0f},
                   .scroll = {0.0f, -1.0f / 6.0f}});
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_NEAR(list->scrolled(), 10.0f, 1e-3f);
  EXPECT_LT(image.getPixel(50, 16).r, 0.1f) << "above the list";
  EXPECT_LT(image.getPixel(50, 22).r, 0.1f) << "its edge";
  EXPECT_GT(image.getPixel(50, 26).r, 0.9f);
  EXPECT_GT(image.getPixel(50, 50).r, 0.9f);
  EXPECT_LT(image.getPixel(50, 58).r, 0.1f);
}

// The first row is the upper one, and a level fills its cell from the bottom.
TEST_F(PhPanelRender, AMatrixShowsItsCellsWhereTheyAre) {
  Panel panel(200.0f, 200.0f);
  auto *grid = panel.add<PhMatrixLayerComponent>(0.0f, 0.0f, 200.0f, 200.0f);
  grid->setColumns(2);
  grid->setRows(2);
  grid->setBackground({0.0f, 0.0f, 1.0f, 1.0f});
  grid->setTextColor({0.0f, 0.0f, 1.0f, 1.0f});
  grid->setColor({1.0f, 0.0f, 0.0f, 1.0f});
  grid->setCells({0.0, 1.0, 0.5, 0.0});
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  EXPECT_LT(image.getPixel(50, 50).r, 0.1f);
  EXPECT_GT(image.getPixel(150, 50).r, 0.9f);
  EXPECT_LT(image.getPixel(50, 125).r, 0.1f);
  EXPECT_GT(image.getPixel(50, 175).r, 0.9f);
  EXPECT_LT(image.getPixel(150, 150).r, 0.1f);
}

// For looking at: every control there is, on one panel.
TEST_F(PhPanelRender, DISABLED_DumpAPanel) {
  Panel panel(1000.0f, 1200.0f);
  auto *zones = panel.add<PhRangesLayerComponent>(20, 920, 620, 50, "Zones");
  zones->setMaximum(127.0);
  zones->setStep(1.0);
  zones->setRanges({0, 40, 41, 72, 90, 96, 100, 127});
  auto *looks = panel.add<PhBlendPadLayerComponent>(20, 980, 260, 210, "Looks");
  looks->setPoints(
      {"Warm = 0.3, 0.35, 0.4", "夜 = 0.7, 0.4, 0.45", "Fog = 0.5, 0.8, 0.3"});
  looks->setValue({0.45f, 0.5f});
  auto *patch = panel.add<PhMatrixLayerComponent>(300, 980, 340, 210);
  patch->setRowNames({"Mic", "Synth", "Drums", "映像"});
  patch->setColumnNames({"1", "2", "3", "4", "5", "6", "Sub", "Rec"});
  patch->setLevels(true);
  std::vector<double> sends(32, 0.0);
  for (size_t i = 0; i < sends.size(); i += 3)
    sends[i] = static_cast<double>(i) / 30.0;
  patch->setCells(sends);
  auto *beat = panel.add<PhMatrixLayerComponent>(660, 920, 320, 270);
  beat->setColumns(16);
  beat->setRows(12);
  std::vector<double> hits(192, 0.0);
  for (size_t i = 0; i < hits.size(); i += 7)
    hits[i] = 1.0;
  beat->setCells(hits);
  panel.add<PhSliderLayerComponent>(20, 20, 60, 260, "Bass")->setValue(0.35);
  panel.add<PhSliderLayerComponent>(90, 20, 60, 260, "Mid")->setValue(0.8);
  auto *cut = panel.add<PhSliderLayerComponent>(20, 300, 300, 50, "Cutoff");
  cut->setMaximum(12000.0);
  cut->setValue(4400.0);
  panel.add<PhDialLayerComponent>(170, 20, 120, 140, "Drive")->setValue(0.62);
  panel.add<PhDialLayerComponent>(170, 160, 120, 120)->setValue(0.0);
  auto *tempo = panel.add<PhNumberLayerComponent>(310, 20, 160, 50, "BPM");
  tempo->setMaximum(300.0);
  tempo->setStep(0.1);
  tempo->setValue(128.0);
  panel.add<PhButtonLayerComponent>(310, 80, 160, 60, "GO");
  panel.add<PhToggleLayerComponent>(310, 150, 160, 50, "Strobe")
      ->setValue(true);
  panel.add<PhToggleLayerComponent>(310, 210, 160, 50, "Fog");
  auto *look = panel.add<PhSelectorLayerComponent>(340, 300, 300, 50);
  look->setItems({"Warm", "Cold", "夜", "Off"});
  look->setValue(2);
  panel.add<PhXyPadLayerComponent>(490, 20, 240, 240, "Position")
      ->setValue({0.3f, 0.7f});
  auto *steps =
      panel.add<PhMultiSliderLayerComponent>(750, 20, 230, 120, "Steps");
  std::vector<double> wave;
  for (int i = 0; i < 16; ++i)
    wave.push_back(0.5 + 0.45 * std::sin(i * 0.6));
  steps->setValues(wave);
  auto *around = panel.add<PhMultiSliderLayerComponent>(750, 150, 230, 110);
  for (double &v : wave)
    v = v * 2.0 - 1.0;
  around->setMinimum(-1.0);
  around->setValues(wave);
  panel.add<PhTextFieldLayerComponent>(660, 300, 320, 50, "Name of the show")
      ->setValue("本日の公演");
  // Being typed, Japanese in the middle of it; and one with some selected.
  auto *typed = panel.add<PhTextFieldLayerComponent>(20, 560, 460, 60);
  typed->setValue("本日の、19:00");
  auto *marked = panel.add<PhTextFieldLayerComponent>(520, 560, 460, 60);
  marked->setValue("Doors open at six");
  panel.add<PhKeyboardLayerComponent>(20, 370, 620, 160);
  panel.add<PhMeterLayerComponent>(660, 370, 40, 160, "In")->setValue(0.7);
  panel.add<PhMeterLayerComponent>(710, 510, 270, 20)->setValue(0.4);
  auto *scope = panel.add<PhScopeLayerComponent>(710, 370, 270, 130, "LFO");
  panel.add<PhRangeSliderLayerComponent>(20, 640, 300, 50, "Range")
      ->setValue({0.3f, 0.6f});
  auto *scene = panel.add<PhMenuLayerComponent>(340, 640, 300, 50, "Scene");
  scene->setItems({"Opening", "夜の部", "Interlude", "Finale", "Encore"});
  scene->setValue(1);
  panel.scene.load();
  panel.scene.start();
  for (int i = 0; i < 300; ++i) {
    scope->setValue(std::sin(i * 0.05));
    panel.scene.update(1.0 / 60.0);
  }
  typed->beginTyping(std::make_shared<PhTextSession>());
  marked->beginTyping(std::make_shared<PhTextSession>());
  PhTextInput input;
  input.kind = PhTextInput::Kind::Left;
  for (int i = 0; i < 6; ++i)
    typed->onTextInput(input);
  input.word = input.select = true;
  for (int i = 0; i < 2; ++i)
    marked->onTextInput(input);
  input.kind = PhTextInput::Kind::Compose;
  input.text = "こうえん";
  typed->onTextInput(input);
  PhScenePointer event;
  event.layerId = scene->layer()->id();
  event.uv = {0.5f, 0.5f};
  for (const auto phase :
       {PhScenePointer::Phase::Press, PhScenePointer::Phase::Release}) {
    event.phase = phase;
    panel.scene.pointer(event);
  }
  PhImage image;
  ASSERT_TRUE(panel.readBack(image));
  // As a PPM, which most viewers open.
  std::ofstream out("panel.ppm", std::ios::binary);
  out << "P6 " << image.width() << ' ' << image.height() << " 255\n";
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const PhColor c = image.getPixel(x, y);
      for (const float v : {c.r, c.g, c.b})
        out.put(static_cast<char>(std::lround(v * 255.0f)));
    }
  EXPECT_TRUE(out.good());
}
