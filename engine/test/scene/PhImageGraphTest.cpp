#include <core/PhImage.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/image/PhImageConvertNode.hpp>
#include <graph/nodes/image/PhImageLoadNode.hpp>
#include <graph/nodes/image/PhImagePreviewNode.hpp>
#include <graph/nodes/image/PhImageResizeNode.hpp>
#include <graph/nodes/image/PhImageSaveNode.hpp>
#include <graph/nodes/image/PhImageToBase64Node.hpp>
#include <graph/nodes/image/PhImageToTextureNode.hpp>
#include <graph/nodes/image/PhTextureSourceNode.hpp>
#include <graph/nodes/image/PhVideoFrameNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <graph/nodes/time/PhTickNode.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/graph/PhGraphScene.hpp>

#include <filesystem>
#include <memory>

#include <gtest/gtest.h>

namespace {

// One file per test: ctest runs the tests side by side, and one removing a
// shared file pulled the image out from under another.
std::string writeTempImage(int w, int h) {
  PhImage img(w, h, PhPixelFormat::RGBA8);
  img.fill(12, 34, 56, 255);
  const std::string test =
      ::testing::UnitTest::GetInstance()->current_test_info()->name();
  const auto path = (std::filesystem::temp_directory_path() /
                     ("ph_image_graph_" + test + ".png"))
                        .string();
  EXPECT_TRUE(img.save(path.c_str()));
  return path;
}

} // namespace

TEST(PhImageGraphTest, LoadFlowsToPreview) {
  const std::string path = writeTempImage(7, 5);

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.graph().addNode(std::make_shared<PhImagePreviewNode>()));
  load->setPath(path);
  EXPECT_EQ(load->executionPolicy(), PhGraphExecutionPolicy::OnInputChanged);

  scene.graph().connect(load->getOutputs()[0], preview->getInputs()[0]);
  scene.graph().process();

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
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.graph().addNode(std::make_shared<PhImagePreviewNode>()));

  scene.graph().connect(load->getOutputs()[0], preview->getInputs()[0]);
  scene.graph().process();

  EXPECT_FALSE(preview->hasImage());
  EXPECT_EQ(load->getOutputs()[1]->value().toInt64(), 0);
}

TEST(PhImageGraphTest, LoadResizeConvertChain) {
  const std::string path = writeTempImage(16, 16);

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  auto *resize = static_cast<PhImageResizeNode *>(
      scene.graph().addNode(std::make_shared<PhImageResizeNode>()));
  auto *convert = static_cast<PhImageConvertNode *>(
      scene.graph().addNode(std::make_shared<PhImageConvertNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.graph().addNode(std::make_shared<PhImagePreviewNode>()));

  load->setPath(path);
  resize->setWidth(4);
  resize->setHeight(8);
  convert->setTargetFormat(PhPixelFormat::R8);

  scene.graph().connect(load->getOutputs()[0], resize->getInputs()[0]);
  scene.graph().connect(resize->getOutputs()[0], convert->getInputs()[0]);
  scene.graph().connect(convert->getOutputs()[0], preview->getInputs()[0]);
  scene.graph().process();

  ASSERT_TRUE(preview->hasImage());
  EXPECT_EQ(preview->imageWidth(), 4);
  EXPECT_EQ(preview->imageHeight(), 8);
  EXPECT_EQ(preview->image()->format(), PhPixelFormat::R8);

  std::filesystem::remove(path);
}

TEST(PhImageGraphTest, ImageTextureLivePush) {
  auto tex = std::make_shared<PhImageTextureResource>();
  EXPECT_FALSE(tex->isLive());

  auto img = std::make_shared<PhImage>(3, 2, PhPixelFormat::RGBA8);
  img->fill(1, 2, 3, 255);
  tex->pushImage(img);
  EXPECT_TRUE(tex->isLive());
  EXPECT_EQ(tex->getImage(), nullptr); // not swapped in until update()

  tex->update(); // owner-thread swap (+ GPU upload no-op without device)
  ASSERT_TRUE(tex->getImage());
  EXPECT_EQ(tex->getImage()->width(), 3);
  EXPECT_EQ(tex->getImage()->height(), 2);
}

TEST(PhImageGraphTest, LoadToTextureNodeBridges) {
  const std::string path = writeTempImage(9, 4);

  auto tex = std::make_shared<PhImageTextureResource>();

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  auto *toTex = static_cast<PhImageToTextureNode *>(
      scene.graph().addNode(std::make_shared<PhImageToTextureNode>()));
  load->setPath(path);
  toTex->setTexture(PhRef<PhTextureResource>(tex));

  scene.graph().connect(load->getOutputs()[0], toTex->getInputs()[0]);
  scene.graph().process();

  tex->update();
  ASSERT_TRUE(tex->getImage());
  EXPECT_EQ(tex->getImage()->width(), 9);
  EXPECT_EQ(tex->getImage()->height(), 4);

  std::filesystem::remove(path);
}

TEST(PhImageGraphTest, VideoFrameNodeNoPlayerIsSafe) {
  PhGraphScene scene;
  auto *video = static_cast<PhVideoFrameNode *>(
      scene.graph().addNode(std::make_shared<PhVideoFrameNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.graph().addNode(std::make_shared<PhImagePreviewNode>()));
  EXPECT_EQ(video->executionPolicy(), PhGraphExecutionPolicy::EveryFrame);
  scene.graph().connect(video->getOutputs()[0], preview->getInputs()[0]);
  scene.graph().process();

  EXPECT_FALSE(preview->hasImage());
  EXPECT_FALSE(video->getOutputs()[1]->value().toBool());   // playing
  EXPECT_EQ(video->getOutputs()[2]->value().toDouble(), 0); // position
}

TEST(PhImageGraphTest, ToBase64Encodes) {
  const std::string path = writeTempImage(8, 8);

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  auto *b64 = static_cast<PhImageToBase64Node *>(
      scene.graph().addNode(std::make_shared<PhImageToBase64Node>()));
  load->setPath(path);

  scene.graph().connect(load->getOutputs()[0], b64->getInputs()[0]);
  scene.graph().process();

  const std::string base64 = b64->getOutputs()[0]->value().toString();
  const std::string mediaType = b64->getOutputs()[1]->value().toString();
  const std::string dataUri = b64->getOutputs()[2]->value().toString();
  EXPECT_FALSE(base64.empty());
  EXPECT_EQ(mediaType, "image/png");
  EXPECT_EQ(dataUri.rfind("data:image/png;base64,", 0), 0u);

  std::filesystem::remove(path);
}

TEST(PhImageGraphTest, SaveWritesFileOnTrigger) {
  const std::string srcPath = writeTempImage(6, 4);
  const auto outPath =
      (std::filesystem::temp_directory_path() / "ph_image_save_out.png")
          .string();
  std::filesystem::remove(outPath);

  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  auto *trigger = static_cast<PhTickNode *>(
      scene.graph().addNode(std::make_shared<PhTickNode>()));
  auto *save = static_cast<PhImageSaveNode *>(
      scene.graph().addNode(std::make_shared<PhImageSaveNode>()));
  load->setPath(srcPath);
  save->setPath(outPath);

  ASSERT_TRUE(save->getInputs()[0]->isExec());
  ASSERT_TRUE(save->getInputs()[1]->isData());
  scene.graph().connect(trigger->getOutputs()[0], save->getInputs()[0]);
  scene.graph().connect(load->getOutputs()[0], save->getInputs()[1]);
  scene.start();
  scene.update(0.016);
  scene.stop();

  EXPECT_TRUE(save->getOutputs()[0]->value().toBool());
  ASSERT_GT(save->getOutputs().size(), 2u);
  EXPECT_TRUE(save->getOutputs()[1]->isExec());
  EXPECT_TRUE(save->getOutputs()[2]->isExec());
  EXPECT_EQ(save->getOutputs()[1]->value().toInteger(), 1);
  EXPECT_FALSE(save->getOutputs()[2]->value().isValid());
  EXPECT_TRUE(std::filesystem::exists(outPath));

  // The written file is a valid, reloadable image.
  PhImage reloaded(outPath.c_str());
  EXPECT_TRUE(reloaded.isValid());
  EXPECT_EQ(reloaded.width(), 6);

  std::filesystem::remove(srcPath);
  std::filesystem::remove(outPath);
}

TEST(PhImageGraphTest, SaveFailedExecPulsesOnMissingImage) {
  const auto outPath =
      (std::filesystem::temp_directory_path() / "ph_image_save_missing.png")
          .string();
  std::filesystem::remove(outPath);

  PhGraphScene scene;
  auto *trigger = static_cast<PhTickNode *>(
      scene.graph().addNode(std::make_shared<PhTickNode>()));
  auto *save = static_cast<PhImageSaveNode *>(
      scene.graph().addNode(std::make_shared<PhImageSaveNode>()));
  save->setPath(outPath);

  scene.graph().connect(trigger->getOutputs()[0], save->getInputs()[0]);
  scene.start();
  scene.update(0.016);
  scene.stop();

  EXPECT_FALSE(save->getOutputs()[0]->value().toBool());
  ASSERT_GT(save->getOutputs().size(), 2u);
  EXPECT_TRUE(save->getOutputs()[1]->isExec());
  EXPECT_TRUE(save->getOutputs()[2]->isExec());
  EXPECT_EQ(save->getOutputs()[1]->value().toInteger(), 0);
  EXPECT_EQ(save->getOutputs()[2]->value().toInteger(), 1);
  EXPECT_FALSE(std::filesystem::exists(outPath));

  std::filesystem::remove(outPath);
}

TEST(PhImageGraphTest, TextureSourceEmitsResourceImage) {
  auto tex = std::make_shared<PhImageTextureResource>();
  auto img = std::make_shared<PhImage>(11, 7, PhPixelFormat::RGBA8);
  img->fill(5, 6, 7, 255);
  tex->setImage(img);

  PhGraphScene scene;
  auto *source = static_cast<PhTextureSourceNode *>(
      scene.graph().addNode(std::make_shared<PhTextureSourceNode>()));
  auto *preview = static_cast<PhImagePreviewNode *>(
      scene.graph().addNode(std::make_shared<PhImagePreviewNode>()));
  source->setTexture(PhRef<PhTextureResource>(tex));
  EXPECT_EQ(source->executionPolicy(), PhGraphExecutionPolicy::EveryFrame);

  scene.graph().connect(source->getOutputs()[0], preview->getInputs()[0]);
  scene.graph().process();

  ASSERT_TRUE(preview->hasImage());
  EXPECT_EQ(preview->imageWidth(), 11);
  EXPECT_EQ(preview->imageHeight(), 7);
}

TEST(PhImageGraphTest, TextureSourceNoTextureIsSafe) {
  PhGraphScene scene;
  auto *source = static_cast<PhTextureSourceNode *>(
      scene.graph().addNode(std::make_shared<PhTextureSourceNode>()));
  scene.graph().process();
  EXPECT_EQ(source->getOutputs()[0]->value().getAs<PhImage>(), nullptr);
}

TEST(PhImageGraphTest, BadPathYieldsNoImage) {
  PhGraphScene scene;
  auto *load = static_cast<PhImageLoadNode *>(
      scene.graph().addNode(std::make_shared<PhImageLoadNode>()));
  load->setPath("/nonexistent/does-not-exist.png");
  scene.graph().process();

  EXPECT_EQ(load->getOutputs()[0]->value().getAs<PhImage>(), nullptr);
}
