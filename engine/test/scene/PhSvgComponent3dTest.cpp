#include <core/PhMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhSvgComponent3d.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>

#include <gtest/gtest.h>

// An SVG file as a resource, and as a solid beside a mesh component.
namespace {

namespace fs = std::filesystem;

class PhSvgComponent3dTest : public ::testing::Test {
protected:
  void SetUp() override {
    folder = fs::temp_directory_path() /
             (std::string("PhSvgComponent3dTest_") +
              ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::create_directories(folder);
    write("<rect width='100' height='50' fill='red'/>"
          "<rect x='150' width='50' height='100' fill='#808080'/>");
    picture = std::make_shared<PhSvgResource>();
    picture->loadSource((folder / "a.svg").string());

    node = scene.rootNode()->createChild("Svg");
    node->createNodeComponent("SvgComponent3d");
    svg = node->getComponent<PhSvgComponent3d>();
    mesh = node->getComponent<PhMeshComponent3d>();
    renderer = node->getComponent<PhMeshRendererComponent3d>();
    ASSERT_TRUE(svg);
    ASSERT_TRUE(mesh && renderer) << "it brings what draws it";
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder, ignored);
  }
  void write(const std::string &inner) {
    std::ofstream(folder / "a.svg")
        << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 200 100'>"
        << inner << "</svg>";
  }
  std::shared_ptr<PhMesh3d> drawn() {
    scene.advanceContent(now += 0.1);
    PhMesh3dResource *resource = mesh->drawnMesh();
    auto made = resource ? resource->mesh() : nullptr;
    return made && made->isValid() ? made : nullptr;
  }
  // Of the faces, at the leftmost and the rightmost point.
  static std::pair<PhColor, PhColor> ends(const PhMesh3d &mesh) {
    const auto *vertices =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh.vertexData().data());
    const PhMesh3d::Vertex *left = vertices, *right = vertices;
    for (uint32_t i = 0; i < mesh.vertexCount(); ++i) {
      if (vertices[i].position.x() < left->position.x())
        left = vertices + i;
      if (vertices[i].position.x() > right->position.x())
        right = vertices + i;
    }
    return {left->color, right->color};
  }

  fs::path folder;
  std::shared_ptr<PhSvgResource> picture;
  PhScene3d scene;
  double now = 0.0;
  PhNode3d *node = nullptr;
  PhSvgComponent3d *svg = nullptr;
  PhMeshComponent3d *mesh = nullptr;
  PhMeshRendererComponent3d *renderer = nullptr;
};

} // namespace

TEST_F(PhSvgComponent3dTest, TheResourceSaysWhatItIs) {
  EXPECT_FALSE(picture->drawing()) << "not read before it is wanted";
  picture->load();
  ASSERT_TRUE(picture->drawing());
  EXPECT_EQ(picture->status().severity, PhSeverity::Ok);
  EXPECT_NEAR(picture->size().x(), 200.0f, 1e-3f);
  EXPECT_EQ(picture->shapeCount(), 2);
  EXPECT_GT(picture->contentBytes(), 0u);
  EXPECT_TRUE(picture->canReleaseContent());

  // Changed on disk.
  const auto before = picture->drawing();
  write("<rect width='1' height='1'/><text>Hi</text>");
  picture->reload();
  ASSERT_TRUE(picture->drawing());
  EXPECT_EQ(before->picture.shapes.size(), 2u) << "one taken stays";
  EXPECT_EQ(picture->shapeCount(), 1);
  EXPECT_EQ(picture->status().severity, PhSeverity::Warning);
  EXPECT_NE(picture->status().message.find("text"), std::string::npos);

  // All of it is shown somewhere, but not everywhere.
  write("<mask id='m'><rect width='9' height='9' fill='white'/></mask>"
        "<rect width='50' height='50' mask='url(#m)'/>");
  picture->reload();
  EXPECT_EQ(picture->status().severity, PhSeverity::Ok);
  EXPECT_NE(picture->status().message.find("masks"), std::string::npos);
  svg->setPicture(PhRef<PhSvgResource>(picture));
  EXPECT_TRUE(drawn());
  EXPECT_EQ(svg->status().severity, PhSeverity::Warning);
  EXPECT_NE(svg->status().message.find("masks"), std::string::npos);

  write("<rect");
  picture->reload();
  EXPECT_FALSE(picture->drawing());
  EXPECT_EQ(picture->status().severity, PhSeverity::Error);
}

TEST_F(PhSvgComponent3dTest, AMissingFileIsSaid) {
  PhSvgResource missing;
  missing.loadSource((folder / "none.svg").string());
  EXPECT_NO_THROW(missing.load());
  EXPECT_FALSE(missing.drawing());
  EXPECT_EQ(missing.status().severity, PhSeverity::Error);
}

TEST_F(PhSvgComponent3dTest, StandsInTheMiddleAsLargeAsAsked) {
  EXPECT_FALSE(drawn());
  EXPECT_EQ(svg->status().severity, PhSeverity::Info);
  picture->load();
  svg->setPicture(PhRef<PhSvgResource>(picture));
  svg->setSize(2.0f);
  svg->setBevel(0.0f);
  const auto made = drawn();
  ASSERT_TRUE(made && made->isValid());
  EXPECT_EQ(svg->status().severity, PhSeverity::Ok);
  const PhAABB bounds = made->localBounds();
  EXPECT_NEAR(bounds.min.x(), -1.0f, 1e-4f);
  EXPECT_NEAR(bounds.max.x(), 1.0f, 1e-4f);
  EXPECT_NEAR(bounds.min.y(), -0.5f, 1e-4f);
  EXPECT_NEAR(bounds.max.y(), 0.5f, 1e-4f);
  EXPECT_NEAR(bounds.max.z() - bounds.min.z(), 0.1f, 1e-5f);
  EXPECT_EQ(drawn(), made) << "nothing changed";
  // The upper left of the drawing is at the left, and up.
  const auto [left, right] = ends(*made);
  EXPECT_NEAR(left.r, 1.0f, 1e-3f);
  EXPECT_NEAR(left.g, 0.0f, 1e-3f);
}

TEST_F(PhSvgComponent3dTest, ItsColoursAreAsItsMaterialReadsThem) {
  picture->load();
  svg->setPicture(PhRef<PhSvgResource>(picture));
  const float signal = 128.0f / 255.0f;
  renderer->setMaterialAt(0, std::make_shared<PhPbrMaterial3dResource>());
  EXPECT_NEAR(ends(*drawn()).second.r, std::pow(signal, 2.2f), 0.01f);
  renderer->setMaterialAt(0, std::make_shared<PhUnlitMaterial3dResource>());
  EXPECT_NEAR(ends(*drawn()).second.r, signal, 0.01f);
  svg->setColored(false);
  EXPECT_NEAR(ends(*drawn()).second.r, 1.0f, 1e-3f);
}

TEST_F(PhSvgComponent3dTest, ItsSidesHaveTheSecondMaterial) {
  picture->load();
  svg->setPicture(PhRef<PhSvgResource>(picture));
  renderer->setMaterialAt(0, std::make_shared<PhPbrMaterial3dResource>());
  EXPECT_EQ(drawn()->subMeshes().size(), 1u);
  renderer->setMaterialAt(1, std::make_shared<PhPbrMaterial3dResource>());
  EXPECT_EQ(drawn()->subMeshes().size(), 2u);
}

TEST_F(PhSvgComponent3dTest, FollowsItsFile) {
  picture->load();
  svg->setPicture(PhRef<PhSvgResource>(picture));
  const auto before = drawn();
  write("<rect width='200' height='100'/>");
  picture->reload();
  const auto after = drawn();
  ASSERT_TRUE(before && after);
  EXPECT_NE(after, before);
  svg->setPicture({});
  EXPECT_FALSE(drawn());
}
