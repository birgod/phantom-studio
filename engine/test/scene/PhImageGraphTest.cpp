#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhImage.hpp>
#include <PhImageConvertNode.hpp>
#include <PhImageLoadNode.hpp>
#include <PhImagePreviewNode.hpp>
#include <PhImageResizeNode.hpp>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>

namespace {

std::string writeTempImage(int w, int h) {
  PhImage img(w, h, PhPixelFormat::RGBA8);
  img.fill(12, 34, 56, 255);
  const auto path =
      (std::filesystem::temp_directory_path() / "ph_image_graph_test.png")
          .string();
  EXPECT_TRUE(img.save(path.c_str()));
  return path;
}

} // namespace

TEST(PhImageGraphTest, LoadFlowsToPreview) {
  const std::string path = writeTempImage(7, 5);

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.addNode(std::make_shared<PhImageLoadNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.addNode(std::make_shared<PhImagePreviewNode>()));
  load->setPath(path);

  scene.connect(load->getOutputs()[0], preview->getInputs()[0]);
  scene.process();

  ASSERT_TRUE(preview->hasImage());
  EXPECT_EQ(preview->imageWidth(), 7);
  EXPECT_EQ(preview->imageHeight(), 5);

  // width/height number outputs carry the geometry too.
  EXPECT_EQ(load->getOutputs()[1]->value().toInt64(), 7);
  EXPECT_EQ(load->getOutputs()[2]->value().toInt64(), 5);

  std::filesystem::remove(path);
}

TEST(PhImageGraphTest, EmptyPathYieldsNoImage) {
  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.addNode(std::make_shared<PhImageLoadNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.addNode(std::make_shared<PhImagePreviewNode>()));

  scene.connect(load->getOutputs()[0], preview->getInputs()[0]);
  scene.process();

  EXPECT_FALSE(preview->hasImage());
  EXPECT_EQ(load->getOutputs()[1]->value().toInt64(), 0);
}

TEST(PhImageGraphTest, LoadResizeConvertChain) {
  const std::string path = writeTempImage(16, 16);

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.addNode(std::make_shared<PhImageLoadNode>()));
  auto *resize = static_cast<PhImageResizeNode *>(
      scene.addNode(std::make_shared<PhImageResizeNode>()));
  auto *convert = static_cast<PhImageConvertNode *>(
      scene.addNode(std::make_shared<PhImageConvertNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.addNode(std::make_shared<PhImagePreviewNode>()));

  load->setPath(path);
  resize->setWidth(4);
  resize->setHeight(8);
  convert->setTargetFormat(PhPixelFormat::R8);

  scene.connect(load->getOutputs()[0], resize->getInputs()[0]);
  scene.connect(resize->getOutputs()[0], convert->getInputs()[0]);
  scene.connect(convert->getOutputs()[0], preview->getInputs()[0]);
  scene.process();

  ASSERT_TRUE(preview->hasImage());
  EXPECT_EQ(preview->imageWidth(), 4);
  EXPECT_EQ(preview->imageHeight(), 8);
  EXPECT_EQ(preview->image()->format(), PhPixelFormat::R8);

  std::filesystem::remove(path);
}

TEST(PhImageGraphTest, BadPathYieldsNoImage) {
  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.addNode(std::make_shared<PhImageLoadNode>()));
  load->setPath("/nonexistent/does-not-exist.png");
  scene.process();

  EXPECT_EQ(load->getOutputs()[0]->value().getAs<PhImage>(), nullptr);
}
