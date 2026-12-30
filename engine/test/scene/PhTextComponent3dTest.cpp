#include <core/PhMeshExtrude.hpp>
#include <font/PhFontFace.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/font/PhFileFontResource.hpp>
#include <resource/font/PhFontSetResource.hpp>
#include <resource/font/PhSystemFontResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhTextComponent3d.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <tuple>

#include <gtest/gtest.h>

// A text as a solid beside a mesh component: what is drawn is the letters,
// where the settings say, and it goes on through the modifiers after it.
namespace {

class PhTextComponent3dTest : public ::testing::Test {
protected:
  void SetUp() override {
    if (!PhPanelPainter::systemFace())
      GTEST_SKIP() << "no font on this machine";
    node = scene.rootNode()->createChild("Text");
    node->createNodeComponent("TextComponent3d");
    text = node->getComponent<PhTextComponent3d>();
    mesh = node->getComponent<PhMeshComponent3d>();
    renderer = node->getComponent<PhMeshRendererComponent3d>();
    ASSERT_TRUE(text);
    ASSERT_TRUE(mesh && renderer) << "it brings what draws it";
  }
  std::shared_ptr<PhMesh3d> drawn() {
    scene.advanceContent(now += 0.1);
    PhMesh3dResource *resource = mesh->drawnMesh();
    return resource ? resource->mesh() : nullptr;
  }

  PhScene3d scene;
  double now = 0.0;
  PhNode3d *node = nullptr;
  PhTextComponent3d *text = nullptr;
  PhMeshComponent3d *mesh = nullptr;
  PhMeshRendererComponent3d *renderer = nullptr;
};

} // namespace

TEST_F(PhTextComponent3dTest, StandsInTheMiddleAsThickAsAsked) {
  const auto made = drawn();
  ASSERT_TRUE(made && made->isValid());
  EXPECT_EQ(text->status().severity, PhSeverity::Ok);
  const PhAABB bounds = made->localBounds();
  EXPECT_NEAR(bounds.max.z(), 0.05f, 1e-5f);
  EXPECT_NEAR(bounds.min.z(), -0.05f, 1e-5f);
  // About as wide to either side, and a line about as high as its size.
  EXPECT_NEAR(bounds.min.x(), -bounds.max.x(), 0.05f);
  EXPECT_LT(bounds.max.y() - bounds.min.y(), 0.5f);
  EXPECT_GT(bounds.max.y() - bounds.min.y(), 0.25f);
  EXPECT_LT(std::abs(bounds.max.y() + bounds.min.y()), 0.15f);
  EXPECT_EQ(drawn(), made) << "nothing changed";

  text->setDepth(0.4f);
  text->setSize(1.0f);
  const PhAABB larger = drawn()->localBounds();
  EXPECT_NEAR(larger.max.z(), 0.2f, 1e-5f);
  EXPECT_NEAR(larger.max.x(), bounds.max.x() * 2.0f, 0.005f);
}

TEST_F(PhTextComponent3dTest, SaysWhichSideIsAtTheNode) {
  text->setText("Wide line\nI");
  text->setAlign(PhTextAlign::Left);
  const PhAABB left = drawn()->localBounds();
  EXPECT_NEAR(left.min.x(), 0.0f, 0.06f);
  EXPECT_GT(left.max.x(), 1.0f);
  text->setAlign(PhTextAlign::Right);
  const PhAABB right = drawn()->localBounds();
  EXPECT_NEAR(right.max.x(), 0.0f, 0.06f);
  EXPECT_LT(right.min.x(), -1.0f);
  text->setLineSpacing(3.0f);
  const PhAABB apart = drawn()->localBounds();
  EXPECT_GT(apart.max.y() - apart.min.y(),
            (right.max.y() - right.min.y()) * 1.8f);
}

TEST_F(PhTextComponent3dTest, TheSidesHaveAMaterialOfTheirOwnWhereThereIsOne) {
  renderer->setMaterialAt(0, std::make_shared<PhUnlitMaterial3dResource>());
  const auto one = drawn();
  ASSERT_EQ(one->subMeshes().size(), 1u);
  EXPECT_EQ(one->subMeshes()[0].indexCount, one->indexCount());

  renderer->setMaterialAt(1, std::make_shared<PhUnlitMaterial3dResource>());
  const auto two = drawn();
  ASSERT_EQ(two->subMeshes().size(), 2u);
  EXPECT_EQ(two->subMeshes()[1].materialSlotIndex, 1u);
  EXPECT_EQ(two->subMeshes()[0].indexCount + two->subMeshes()[1].indexCount,
            two->indexCount());
  // A picture covers the faces of the whole text once.
  const auto vertices = two->vertices();
  const auto *indices =
      reinterpret_cast<const uint32_t *>(two->indexData().data());
  float least = 1.0f, most = 0.0f;
  for (uint32_t i = 0; i < two->subMeshes()[0].indexCount; ++i) {
    const auto &vertex = vertices[indices[i]];
    EXPECT_NEAR(std::abs(vertex.normal.z()), 1.0f, 1e-5f);
    least = std::min({least, vertex.texCoord.x(), vertex.texCoord.y()});
    most = std::max({most, vertex.texCoord.x(), vertex.texCoord.y()});
  }
  EXPECT_GE(least, -0.05f);
  EXPECT_LE(most, 1.05f);
  EXPECT_GT(most, 0.9f);
  // With no depth there are none.
  text->setDepth(0.0f);
  EXPECT_EQ(drawn()->subMeshes().size(), 1u);
}

TEST_F(PhTextComponent3dTest, GoesOnThroughTheModifiersAfterIt) {
  text->setText("Twisted");
  const float before = drawn()->localBounds().max.z();
  auto deform = std::make_shared<PhMeshDeformComponent3d>();
  deform->setAxis(PhMeshDeformAxis::X);
  deform->setAngle(180.0f);
  node->addComponent(deform);
  EXPECT_GT(drawn()->localBounds().max.z(), before * 1.5f);
  text->setText("Another");
  const auto next = drawn();
  EXPECT_EQ(drawn(), next);
}

TEST_F(PhTextComponent3dTest, IsSavedAsItIsSet) {
  text->setText("二行の\ntext");
  text->setSize(0.7f);
  text->setDepth(0.3f);
  text->setBevel(0.02f);
  text->setBevelSteps(5);
  text->setAlign(PhTextAlign::Right);
  text->setLineSpacing(1.5f);
  text->setJustified(true);
  text->setClosesUpPunctuation(true);
  text->setHangsPunctuation(true);
  text->setReadsRuby(true);
  const auto saved = PhReflectionArchive::save(text, text->typeInfo());
  PhTextComponent3d other;
  PhReflectionArchive::load(&other, other.typeInfo(), saved);
  EXPECT_EQ(other.text(), text->text());
  EXPECT_EQ(other.size(), 0.7f);
  EXPECT_EQ(other.depth(), 0.3f);
  EXPECT_EQ(other.bevel(), 0.02f);
  EXPECT_EQ(other.bevelSteps(), 5);
  EXPECT_EQ(other.align(), PhTextAlign::Right);
  EXPECT_EQ(other.lineSpacing(), 1.5f);
  EXPECT_TRUE(other.isJustified());
  EXPECT_TRUE(other.closesUpPunctuation());
  EXPECT_TRUE(other.hangsPunctuation());
  EXPECT_TRUE(other.readsRuby());
}

TEST_F(PhTextComponent3dTest, SaysWhatIsWrong) {
  text->setText("  \n ");
  const auto nothing = drawn();
  EXPECT_FALSE(nothing && nothing->isValid());
  EXPECT_EQ(text->status().severity, PhSeverity::Info);
  // A letter nobody has: the last private one.
  text->setText("A\xf4\x8f\xbf\xbd");
  drawn();
  EXPECT_EQ(text->status().severity, PhSeverity::Warning);
  text->setText("A");
  EXPECT_TRUE(drawn()->isValid());
  EXPECT_EQ(text->status().severity, PhSeverity::Ok);

  auto broken = std::make_shared<PhFileFontResource>();
  broken->setSourcePath("/nowhere/none.ttf");
  text->setFont(PhRef<PhFontResource>(broken));
  const auto unread = drawn();
  EXPECT_FALSE(unread && unread->isValid());
  EXPECT_EQ(text->status().severity, PhSeverity::Error);
  text->setFont({});
  EXPECT_TRUE(drawn()->isValid());
}

// Every letter there is on a keyboard and a few with many strokes, thin ones
// next to thick ones, with more taken off than some have.
TEST_F(PhTextComponent3dTest, GoesOnInTheNextLineAndDown) {
  text->setText("one two three");
  const PhAABB one = drawn()->localBounds();
  const float wide = one.max.x() - one.min.x(),
              high = one.max.y() - one.min.y();
  text->setWrapLength(wide * 0.7f);
  const PhAABB two = drawn()->localBounds();
  EXPECT_LE(two.max.x() - two.min.x(), wide * 0.7f);
  EXPECT_GT(two.max.y() - two.min.y(), high * 1.5f);
  // At its phrases, of which these are none.
  text->setWrapsAtPhrases(true);
  EXPECT_FLOAT_EQ(drawn()->localBounds().max.x(), two.max.x());
  text->setWrapsAtPhrases(false);
  text->setWrapLength(0.0f);

  text->setVertical(true);
  text->setAlign(PhTextAlign::Left);
  const PhAABB down = drawn()->localBounds();
  EXPECT_NEAR(down.max.y() - down.min.y(), wide, wide * 0.02f);
  EXPECT_NEAR(down.max.x(), -down.min.x(), 0.1f);
  EXPECT_LE(down.max.y(), 0.02f) << "it begins at the node";
  text->setAlign(PhTextAlign::Right);
  EXPECT_GE(drawn()->localBounds().min.y(), -0.02f) << "and ends there";
}

TEST_F(PhTextComponent3dTest, HasJustifiedLinesAndRuby) {
  text->setText("HH HH HH HH HH");
  text->setAlign(PhTextAlign::Left);
  const PhAABB one = drawn()->localBounds();
  const float length = (one.max.x() - one.min.x()) * 0.72f;
  text->setWrapLength(length);
  EXPECT_LT(drawn()->localBounds().max.x(), length * 0.95f);
  text->setJustified(true);
  EXPECT_NEAR(drawn()->localBounds().max.x(), length, length * 0.03f);
  text->setWrapLength(0.0f);

  text->setText("HH H");
  const PhAABB bare = drawn()->localBounds();
  text->setText("|HH\u300Axx\u300B H");
  text->setReadsRuby(true);
  const PhAABB over = drawn()->localBounds();
  EXPECT_NEAR(over.max.x() - over.min.x(), bare.max.x() - bare.min.x(), 1e-3f);
  EXPECT_GT(over.max.y() - over.min.y(), (bare.max.y() - bare.min.y()) * 1.2f);
  const auto letters = PhMeshModifierComponent3d::piecesOn(*node);
  ASSERT_TRUE(letters);
  EXPECT_EQ(letters->places.size(), 5u);
  EXPECT_EQ(letters->shapes.size(), 2u);
}

TEST_F(PhTextComponent3dTest, EveryLetterIsClosed) {
  const auto face = PhPanelPainter::systemFace();
  std::vector<char32_t> letters;
  for (char32_t c = U'!'; c <= U'~'; ++c)
    letters.push_back(c);
  for (const char32_t c : U"あいうおかきぐけごさしすせそぱばゃをんアヴ夜空鬱驫"
                          U"龍響演舞台光影音楽劇場鷹讃壽亀§ßøåçñÆŒ€@&※")
    if (c && face->hasGlyph(c))
      letters.push_back(c);
  for (const float bevel : {0.0f, 0.01f, 0.04f, 0.2f})
    for (const char32_t letter : letters) {
      PhMeshExtrude::Settings settings;
      settings.depth = 0.5f;
      settings.bevel = bevel;
      settings.bevelSteps = bevel > 0.03f ? 1 : 3;
      settings.tolerance = 0.0005f;
      const auto solid =
          PhMeshExtrude::extrude(face->glyphContours(letter), settings);
      ASSERT_FALSE(solid.faces.empty()) << uint32_t(letter);
      using Point = std::tuple<long, long, long>;
      std::map<std::pair<Point, Point>, int> edges;
      int open = 0, over = 0;
      for (const auto *lot : {&solid.faces, &solid.sides})
        for (size_t i = 0; i < lot->size(); i += 3) {
          const PhMesh3d::Vertex *corner[3];
          Point at[3];
          for (int k = 0; k < 3; ++k) {
            corner[k] = &solid.vertices[(*lot)[i + k]];
            const PhVector3f &p = corner[k]->position;
            at[k] = {std::lround(p.x() * 1e6), std::lround(p.y() * 1e6),
                     std::lround(p.z() * 1e6)};
          }
          for (int k = 0; k < 3; ++k)
            if (at[k] != at[(k + 1) % 3]) {
              ++edges[{at[k], at[(k + 1) % 3]}];
              --edges[{at[(k + 1) % 3], at[k]}];
            }
          const PhVector3f normal =
              (corner[1]->position - corner[0]->position)
                  .cross(corner[2]->position - corner[0]->position);
          over += normal.norm() > 1e-9f &&
                  normal.dot(corner[0]->normal + corner[1]->normal +
                             corner[2]->normal) <= 0.0f;
        }
      for (const auto &[edge, count] : edges)
        open += count != 0;
      EXPECT_EQ(open, 0) << "U+" << std::hex << uint32_t(letter) << " bevel "
                         << bevel;
      EXPECT_EQ(over, 0) << "U+" << std::hex << uint32_t(letter) << " bevel "
                         << bevel;
    }
}

TEST_F(PhTextComponent3dTest, ItsLettersOneByOneAreTheWholeOfIt) {
  text->setText("abba c\nab");
  const auto whole = drawn();
  ASSERT_TRUE(whole);
  const auto letters = PhMeshModifierComponent3d::piecesOn(*node);
  ASSERT_TRUE(letters);
  // Each once, and nothing for the space and the new line.
  ASSERT_EQ(letters->shapes.size(), 3u);
  EXPECT_EQ(letters->shapeOf, (std::vector<uint32_t>{0, 1, 1, 0, 2, 0, 1}));
  ASSERT_EQ(letters->places.size(), 7u);
  PhAABB bounds;
  uint32_t indices = 0;
  for (size_t i = 0; i < letters->places.size(); ++i) {
    const auto mesh = letters->shapes[letters->shapeOf[i]]->mesh();
    ASSERT_TRUE(mesh);
    const PhAABB box = mesh->localBounds();
    // About its own middle.
    EXPECT_LT((box.min + box.max).norm(), 1e-5f) << i;
    bounds.expand(box.min + letters->places[i]);
    bounds.expand(box.max + letters->places[i]);
    indices += mesh->indexCount();
  }
  const PhAABB expected = whole->localBounds();
  EXPECT_LT((bounds.min - expected.min).norm(), 1e-5f);
  EXPECT_LT((bounds.max - expected.max).norm(), 1e-5f);
  EXPECT_EQ(indices, whole->indexCount());

  EXPECT_EQ(PhMeshModifierComponent3d::piecesOn(*node), letters)
      << "nothing changed";
  // One more of those there are is another text of the same letters.
  text->setText("abba c\naba");
  const auto more = PhMeshModifierComponent3d::piecesOn(*node);
  ASSERT_TRUE(more);
  EXPECT_EQ(more->places.size(), 8u);
  EXPECT_EQ(more->shapes, letters->shapes);
  text->setSize(1.0f);
  EXPECT_NE(PhMeshModifierComponent3d::piecesOn(*node)->shapes[0],
            letters->shapes[0]);
  text->setText(" \n ");
  EXPECT_FALSE(PhMeshModifierComponent3d::piecesOn(*node));
}

TEST_F(PhTextComponent3dTest, FollowsTheFontSetItIsIn) {
  const auto fontOf = [](const char *family) {
    auto font = std::make_shared<PhSystemFontResource>();
    font->setFamily(family);
    font->load();
    return PhRef<PhFontResource>(font);
  };
  const auto latin = fontOf("Arial"), japanese = fontOf("Meiryo");
  if (!latin->isFaceReady() || !japanese->isFaceReady() ||
      latin->face()->hasGlyph(U'あ') || !japanese->face()->hasGlyph(U'あ'))
    GTEST_SKIP() << "none of the fonts this goes by on this computer";
  const auto set = std::make_shared<PhFontSetResource>();
  set->setFont(latin);
  set->setFallbackFont(japanese);
  text->setText("あ");
  text->setFont(PhRef<PhFontResource>(set));
  const auto heightOf = [this] {
    const PhAABB bounds = drawn()->localBounds();
    return bounds.max.y() - bounds.min.y();
  };
  const float height = heightOf();
  EXPECT_GT(height, 0.0f);
  const auto before = drawn();
  EXPECT_EQ(drawn(), before) << "nothing changed";
  set->setFallbackSize(0.5f);
  EXPECT_NEAR(heightOf(), height * 0.5f, height * 0.02f);
}
