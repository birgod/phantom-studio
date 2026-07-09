#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAiTypes.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhVariant.hpp"
#include "PhVisionNode.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>

namespace {

// A vision provider that reports what image + prompt it received, so the node's
// multimodal request can be verified without a network call.
class MockVisionProvider : public PhAiProvider {
public:
  std::string name() const override { return "mockvision"; }
  Kind kind() const override { return Kind::Api; }
  bool supportsVision() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override {
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    std::string desc = "no-image";
    for (const auto &m : request.messages)
      if (!m.images.empty())
        desc = "saw " + m.images[0].mimeType + " bytes:" +
               std::to_string(m.images[0].base64.size()) + " prompt:" +
               m.content;
    r.message.content = desc;
    return r;
  }
};

// A text-only provider, to exercise the vision-unsupported error path.
class MockTextProvider : public PhAiProvider {
public:
  std::string name() const override { return "mocktext"; }
  Kind kind() const override { return Kind::Api; }
  PhAiResponse complete(const PhAiRequest &) override {
    PhAiResponse r;
    r.ok = true;
    r.message.content = "text";
    return r;
  }
};

PhAiServer *ensureAiServer() {
  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  return engine.getSubsystem<PhAiServer>();
}

template <typename Pred> bool driveUntil(PhVisionNode &node, Pred pred) {
  for (int i = 0; i < 200000; ++i) {
    node.process();
    if (pred())
      return true;
    std::this_thread::yield();
  }
  return false;
}

std::shared_ptr<PhImage> makeImage() {
  auto img = std::make_shared<PhImage>(4, 4, PhPixelFormat::RGBA8);
  img->fill(10, 20, 30, 255);
  return img;
}

} // namespace

TEST(PhVisionNode, SendsEncodedImageToProvider) {
  auto *server = ensureAiServer();
  server->registerProvider(std::make_shared<MockVisionProvider>());

  {
    PhVisionNode node;
    node.setProvider("mockvision");
    node.getInputs()[1]->setValue(PhVariant(std::string("what is this?")));
    node.getInputs()[2]->setValue(PhVariant(makeImage()));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string response;
    ASSERT_TRUE(driveUntil(node, [&] {
      response = node.getOutputs()[0]->value().toString();
      return !response.empty();
    }));

    EXPECT_NE(response.find("saw image/png"), std::string::npos);
    EXPECT_NE(response.find("prompt:what is this?"), std::string::npos);
    EXPECT_EQ(response.find("bytes:0"), std::string::npos); // real payload
  }

  PhEngine::getInstance().finalize();
}

TEST(PhVisionNode, ErrorsWhenProviderLacksVision) {
  auto *server = ensureAiServer();
  server->registerProvider(std::make_shared<MockTextProvider>());

  {
    PhVisionNode node;
    node.setProvider("mocktext");
    node.getInputs()[1]->setValue(PhVariant(std::string("hi")));
    node.getInputs()[2]->setValue(PhVariant(makeImage()));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string error;
    ASSERT_TRUE(driveUntil(node, [&] {
      error = node.getOutputs()[1]->value().toString();
      return !error.empty();
    }));
    EXPECT_NE(error.find("does not support vision"), std::string::npos);
  }

  PhEngine::getInstance().finalize();
}
