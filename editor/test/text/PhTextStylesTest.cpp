#include "text/PhTextStyles.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include "property/PhPropertyModel.hpp"
#include "text/PhTextStylesDialog.hpp"
#include "text/PhVectorPainter.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhVectorDocument.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>

#include <QApplication>
#include <QImage>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using Text = PhTextLayerComponent;
using Outline = PhTextOutlineLayerComponent;
using Glow = PhGlowLayerComponent;
using PhTextStyles::Style;

const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);

const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f), kBlue(0.0f, 0.0f, 1.0f, 1.0f);

const Style &presetOf(const std::string &name) {
  for (const auto &preset : PhTextStyles::presets())
    if (preset.name == name)
      return preset.style;
  throw std::runtime_error("no preset " + name);
}

class PhTextStylesTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    top = fs::temp_directory_path() / "PhTextStylesTest";
    std::error_code none;
    fs::remove_all(top, none);
    fs::create_directories(top, none);
    userBefore = PhFilePath::userRoot();
    trashBefore = PhFilePath::trashRoot();
    PhFilePath::setUserRoot(top / "user");
    PhFilePath::setTrashRoot(top / "trash");
    commands = PhEngine::instance().findSubsystem<PhCommandServer>();
    ASSERT_TRUE(commands);
    commands->clear();
    scene = std::make_shared<PhSceneComposite>();
    layer = textLayer("One", 50);
  }
  void TearDown() override {
    commands->clear();
    PhFilePath::setUserRoot(userBefore);
    PhFilePath::setTrashRoot(trashBefore);
    std::error_code none;
    fs::remove_all(top, none);
  }

  PhLayer *textLayer(const char *name, int fontSize) {
    auto *made = scene->createLayer(name);
    auto text = std::make_shared<Text>();
    text->setText("Hello");
    text->setFontSize(fontSize);
    made->addComponent(text);
    made->addComponent(std::make_shared<PhRendererLayerComponent>());
    return made;
  }
  static Text &textOf(PhLayer *on) { return *on->getComponent<Text>(); }
  static std::vector<std::string> typesOf(PhLayer *on) {
    std::vector<std::string> types;
    for (const PhComponent *component : on->nodeComponents())
      types.push_back(component->typeInfo()->name());
    return types;
  }

  fs::path top, userBefore, trashBefore;
  PhCommandServer *commands = nullptr;
  std::shared_ptr<PhSceneComposite> scene;
  PhLayer *layer = nullptr;
};

} // namespace

TEST_F(PhTextStylesTest, GoesWithTheSizeOfTheText) {
  ASSERT_TRUE(PhTextStyles::use(commands, *layer, presetOf("Pop")));
  Text &text = textOf(layer);
  EXPECT_EQ(text.text(), "Hello");
  EXPECT_EQ(text.fontSize(), 50);
  EXPECT_NEAR(text.outlineWidth(), 4.5f, 1e-4f);
  EXPECT_TRUE(text.outlineBehind());
  const auto outlines = layer->getComponents<Outline>();
  ASSERT_EQ(outlines.size(), 2u);
  EXPECT_NEAR(outlines[0]->lineWidth(), 4.5f, 1e-4f);
  EXPECT_EQ(outlines[1]->style(), Outline::Style::Shadow);
  EXPECT_NEAR(outlines[1]->offset().x(), 2.5f, 1e-4f);
  EXPECT_NEAR(outlines[1]->offset().y(), -3.0f, 1e-4f);
  // Beside the text, before what was after it.
  EXPECT_EQ(typesOf(layer),
            (std::vector<std::string>{
                "TextLayerComponent", "TextOutlineLayerComponent",
                "TextOutlineLayerComponent", "RendererLayerComponent"}));
  commands->undo();
  EXPECT_FALSE(commands->canUndo());
  EXPECT_EQ(layer->nodeComponents().size(), 2u);
  EXPECT_EQ(text.outlineWidth(), 0.0f);
  EXPECT_EQ(text.color(), Text().color());
  commands->redo();
  EXPECT_EQ(layer->getComponents<Outline>().size(), 2u);
}

// What is left of one that was there before is nothing.
TEST_F(PhTextStylesTest, TakesThePlaceOfAnother) {
  ASSERT_TRUE(PhTextStyles::use(commands, *layer, presetOf("Pop")));
  auto *first = layer->getComponents<Outline>()[0];
  first->setEnabled(false);
  ASSERT_TRUE(PhTextStyles::use(commands, *layer, presetOf("Gold")));
  auto outlines = layer->getComponents<Outline>();
  ASSERT_EQ(outlines.size(), 1u);
  EXPECT_EQ(outlines[0], first) << "what has keys keeps them";
  EXPECT_TRUE(first->isEnabled());
  EXPECT_EQ(first->style(), Outline::Style::Extrusion);
  EXPECT_EQ(textOf(layer).gradientOver(), Text::GradientOver::Letters);

  ASSERT_TRUE(PhTextStyles::use(commands, *layer, presetOf("Neon Pink")));
  ASSERT_TRUE(layer->getComponent<Glow>());
  EXPECT_NEAR(layer->getComponent<Glow>()->radius(), 0.225f, 1e-4f);
  EXPECT_TRUE(layer->getComponents<Outline>().empty());
  ASSERT_TRUE(PhTextStyles::use(commands, *layer, presetOf("Plain")));
  EXPECT_FALSE(layer->getComponent<Glow>());
  EXPECT_EQ(textOf(layer).outlineWidth(), 0.0f);
  EXPECT_EQ(textOf(layer).fill(), Text::Fill::Solid);
  EXPECT_EQ(PhTextStyles::of(*layer)->text, presetOf("Plain").text);
  for (int i = 0; i < 4; ++i)
    commands->undo();
  EXPECT_EQ(layer->nodeComponents().size(), 2u);
}

TEST_F(PhTextStylesTest, LeavesWhatIsLocked) {
  ASSERT_TRUE(PhTextStyles::use(nullptr, *layer, presetOf("Pop")));
  auto outlines = layer->getComponents<Outline>();
  ASSERT_EQ(outlines.size(), 2u);
  outlines[0]->setLocked(true);
  const float width = outlines[0]->lineWidth();
  ASSERT_TRUE(PhTextStyles::use(nullptr, *layer, presetOf("Plain")));
  outlines = layer->getComponents<Outline>();
  ASSERT_EQ(outlines.size(), 1u);
  EXPECT_EQ(outlines[0]->lineWidth(), width);
  textOf(layer).setLocked(true);
  EXPECT_FALSE(PhTextStyles::use(nullptr, *layer, presetOf("Gold")));
  EXPECT_EQ(textOf(layer).fill(), Text::Fill::Solid);
  auto *empty = scene->createLayer("Empty");
  EXPECT_FALSE(PhTextStyles::use(nullptr, *empty, presetOf("Gold")));
  EXPECT_FALSE(PhTextStyles::of(*empty));
}

// On another text it looks as it did on the one it was made on.
TEST_F(PhTextStylesTest, IsKeptInAFile) {
  for (const auto &preset : PhTextStyles::presets()) {
    ASSERT_TRUE(PhTextStyles::use(nullptr, *layer, preset.style));
    std::string error;
    const auto made = PhTextStyles::of(*layer);
    ASSERT_TRUE(made);
    const std::string id = PhTextStyles::save(*made, "Mine: 1", error);
    ASSERT_FALSE(id.empty()) << error;
    EXPECT_TRUE(PhTextStyles::has("Mine: 1"));
    const auto read = PhTextStyles::read(id);
    ASSERT_TRUE(read);
    PhLayer *other = textLayer("Other", 100);
    ASSERT_TRUE(PhTextStyles::use(nullptr, *other, *read));
    const auto again = PhTextStyles::of(*other);
    ASSERT_EQ(again->outlines.size(), preset.style.outlines.size());
    EXPECT_NEAR(textOf(other).outlineWidth(),
                textOf(layer).outlineWidth() * 2.0f, 1e-3f);
    EXPECT_EQ(textOf(other).fillGradient().stops().size(),
              textOf(layer).fillGradient().stops().size());
    EXPECT_EQ(textOf(other).color(), textOf(layer).color()) << preset.name;
    EXPECT_EQ(again->glow.isNull(), preset.style.glow.isNull());
  }
  const auto all = PhTextStyles::all();
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].name, "Mine: 1");
  EXPECT_TRUE(PhTextStyles::remove(all[0].id));
  EXPECT_TRUE(PhTextStyles::all().empty());
  std::error_code none;
  EXPECT_FALSE(fs::is_empty(top / "trash", none));

  // What is none of these is not read, nor anything elsewhere.
  std::string error;
  EXPECT_TRUE(PhTextStyles::save({}, "  ", error).empty());
  EXPECT_FALSE(error.empty());
  const fs::path folder = top / "user" / "textstyles";
  std::ofstream(folder / "bad.textstyle") << "fontSize = 10.0\n[text]\na = 1\n";
  std::ofstream(folder / "zero.textstyle")
      << "fontSize = 0.0\n[text]\n__type = \"TextLayerComponent\"\n";
  for (const char *name : {"bad.textstyle", "zero.textstyle"})
    EXPECT_FALSE(PhTextStyles::read(PhFilePath::toUtf8(folder / name)));
  std::ofstream(top / "elsewhere.textstyle") << "[text]\n";
  EXPECT_FALSE(
      PhTextStyles::read(PhFilePath::toUtf8(top / "elsewhere.textstyle")));
}

TEST_F(PhTextStylesTest, AreAllThere) {
  std::set<std::string> names;
  for (const auto &preset : PhTextStyles::presets()) {
    EXPECT_TRUE(names.insert(preset.name).second);
    EXPECT_TRUE(preset.style.text.isObject());
    EXPECT_EQ(preset.style.fontSize, 100.0f);
  }
  EXPECT_GE(names.size(), 12u);
}

TEST_F(PhTextStylesTest, AreShownOnTheLettersOfTheText) {
  Text &text = textOf(layer);
  const auto sampled = [&](const char *written) {
    text.setText(written);
    return PhTextStyles::sampleOf(*layer).text;
  };
  EXPECT_EQ(sampled("Hello you"), "Hell");
  EXPECT_EQ(sampled("  Hi you"), "Hi");
  EXPECT_EQ(sampled("文字ごとに\n色を"), "文字ごと");
  EXPECT_EQ(sampled(" "), "");
  text.setReadsRuby(true);
  EXPECT_EQ(sampled("漢字《かんじ》を"), "漢字を");

  const PhTextStyles::Sample sample{{}, "HI"};
  if (PhTextStyles::drawing(sample, presetOf("Plain")).root.children.empty())
    GTEST_SKIP() << "no font available on host";
  const QImage plain =
      PhTextStyles::picture(sample, presetOf("Plain"), {160, 90});
  ASSERT_EQ(plain.size(), QSize(160, 90));
  const auto seen = [](const QImage &image) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y)
      for (int x = 0; x < image.width(); ++x)
        count += image.pixelColor(x, y).alpha() > 8 ? 1 : 0;
    return count;
  };
  EXPECT_GT(seen(plain), 200);
  // More of it where there is something around the letters, and light.
  EXPECT_GT(seen(PhTextStyles::picture(sample, presetOf("Pop"), {160, 90})),
            seen(plain) * 3 / 2);
  EXPECT_GT(
      seen(PhTextStyles::picture(sample, presetOf("Neon Blue"), {160, 90})),
      seen(plain) * 2);
  EXPECT_EQ(seen(PhTextStyles::picture(sample, {}, {160, 90})), 0);
}

// Each kind of gradient is where a drawing has it.
TEST_F(PhTextStylesTest, GradientsArePaintedWhereTheyAre) {
  using Paint = PhVectorDocument::Paint;
  for (const auto kind :
       {Paint::Kind::Linear, Paint::Kind::Radial, Paint::Kind::Angular})
    for (const float offset : {0.0f, 0.25f}) {
      if (kind == Paint::Kind::Radial && offset > 0.0f)
        continue;
      PhVectorDocument document;
      document.size = {100.0f, 100.0f};
      PhVectorDocument::Node node;
      node.path = PhVectorPath::rect(0.0f, 0.0f, 50.0f, 50.0f);
      node.transform = {2.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f};
      Paint paint;
      paint.kind = kind;
      paint.offset = offset;
      paint.spread = Paint::Spread::Repeat;
      paint.stops = {{0.0f, kRed}, {1.0f, kBlue}};
      paint.toGradient = {0.02f, 0.01f, -0.01f, 0.03f, -0.3f, -0.4f};
      node.fill = paint;
      document.root.children.push_back(node);
      QImage image(100, 100, QImage::Format_ARGB32_Premultiplied);
      image.fill(Qt::transparent);
      {
        QPainter painter(&image);
        phPaint(painter, document);
      }
      int off = 0, count = 0;
      for (int y = 2; y < 100; y += 7)
        for (int x = 2; x < 100; x += 7) {
          const PhColor is =
              paint.colorAt({(static_cast<float>(x) + 0.5f) / 2.0f,
                             (static_cast<float>(y) + 0.5f) / 2.0f});
          const QColor drawn = image.pixelColor(x, y);
          ++count;
          off += std::abs(drawn.redF() - is.r) > 0.05f ||
                         std::abs(drawn.blueF() - is.b) > 0.05f
                     ? 1
                     : 0;
        }
      // But for where it starts anew.
      EXPECT_LT(off, count / 20)
          << static_cast<int>(kind) << " moved on by " << offset;
    }
}

TEST_F(PhTextStylesTest, TheDialogHasThemAndKeepsOneMore) {
  ASSERT_TRUE(PhTextStyles::use(nullptr, *layer, presetOf("Sunset")));
  textOf(layer).setFontSize(100);
  const auto now = PhTextStyles::of(*layer);
  ASSERT_TRUE(now);
  PhTextStylesDialog dialog(PhTextStyles::sampleOf(*layer), *now);
  auto *list = dialog.findChild<QListWidget *>();
  auto *name = dialog.findChild<QLineEdit *>();
  ASSERT_TRUE(list && name);
  const int count = list->count();
  ASSERT_EQ(count, static_cast<int>(PhTextStyles::presets().size()));
  ASSERT_TRUE(list->currentItem());
  EXPECT_EQ(list->currentItem()->text(), "Sunset") << "as it is now";
  const auto button = [&](const char *text) -> QPushButton * {
    for (auto *each : dialog.findChildren<QPushButton *>())
      if (each->text() == text)
        return each;
    return nullptr;
  };
  ASSERT_TRUE(button("Save") && button("Delete") && button("Use"));
  EXPECT_FALSE(button("Save")->isEnabled());
  EXPECT_FALSE(button("Delete")->isEnabled());
  name->setText("Evening");
  button("Save")->click();
  ASSERT_EQ(list->count(), count + 1);
  EXPECT_EQ(list->currentItem()->text(), "Evening");
  EXPECT_TRUE(name->text().isEmpty());
  ASSERT_TRUE(dialog.style());
  EXPECT_EQ(dialog.style()->text, now->text);
  name->setText("evening");
  name->setText("Evening");
  EXPECT_TRUE(button("Replace"));
  name->clear();
  button("Delete")->click();
  EXPECT_EQ(list->count(), count);
  EXPECT_TRUE(PhTextStyles::all().empty());
  list->setCurrentRow(0);
  button("Use")->click();
  EXPECT_EQ(dialog.result(), QDialog::Accepted);
  EXPECT_EQ(dialog.style()->text, PhTextStyles::presets()[0].style.text);
}

// One that looks like none of them has none chosen, also where the list has the
// focus, and its first one is the current one by that.
TEST_F(PhTextStylesTest, NothingIsChosenUntilSomethingIs) {
  textOf(layer).setColor(PhColor(0.1f, 0.7f, 0.3f, 1.0f));
  PhTextStylesDialog dialog(PhTextStyles::sampleOf(*layer),
                            *PhTextStyles::of(*layer));
  auto *list = dialog.findChild<QListWidget *>();
  ASSERT_TRUE(list);
  QPushButton *use = nullptr;
  for (auto *each : dialog.findChildren<QPushButton *>())
    if (each->text() == "Use")
      use = each;
  ASSERT_TRUE(use);
  list->setCurrentRow(0, QItemSelectionModel::NoUpdate);
  EXPECT_FALSE(dialog.style());
  EXPECT_FALSE(use->isEnabled());
  list->item(3)->setSelected(true);
  ASSERT_TRUE(dialog.style());
  EXPECT_EQ(dialog.style()->text, PhTextStyles::presets()[3].style.text);
  EXPECT_TRUE(use->isEnabled());
}

// All that is selected, in one step.
TEST_F(PhTextStylesTest, GoesOnEveryTextThatIsSelected) {
  PhLayer *two = textLayer("Two", 100);
  PhLayer *bare = scene->createLayer("Bare");
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_TRUE(scenes->registerScene("text-styles", scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_TRUE(runtime);
  {
    PhPropertyModel model;
    model.setCommandServer(commands);
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{bare->id(), two->id(), layer->id()},
                   PhSelectOp::Replace);
    model.setSelection(selection.current());
    model.useTextStyle(0, presetOf("Pop"));
    runtime->flush();
    EXPECT_NEAR(textOf(layer).outlineWidth(), 4.5f, 1e-4f);
    EXPECT_NEAR(textOf(two).outlineWidth(), 9.0f, 1e-4f);
    EXPECT_TRUE(bare->nodeComponents().empty());
    commands->undo();
    runtime->flush();
    EXPECT_EQ(textOf(layer).outlineWidth(), 0.0f);
    EXPECT_EQ(textOf(two).outlineWidth(), 0.0f);
    EXPECT_FALSE(commands->canUndo());
  }
  scenes->unregisterScene("text-styles");
}

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}