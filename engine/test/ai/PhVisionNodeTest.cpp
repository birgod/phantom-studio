#include "graph/nodes/ai/PhVisionNode.hpp"

#include "ai/PhAiProvider.hpp"
#include "ai/PhAiTypes.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/ai/PhChatModelNode.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A vision provider that reports what image + prompt it received, so the node's
// multimodal request can be verified without a network call.
class MockVisionProvider : public PhAiProvider {
public:
  std::string name() const override { return "mockvision"; }
  bool supportsVision() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override {
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    std::string desc = "no-image";
    for (const auto &m : request.messages)
      if (!m.images.empty())
        desc = "saw " + m.images[0].mimeType +
               " bytes:" + std::to_string(m.images[0].base64.size()) +
               " prompt:" + m.content;
    r.message.content = desc;
    return r;
  }
};

// A text-only provider, to exercise the vision-unsupported error path.
class MockTextProvider : public PhAiProvider {
public:
  std::string name() const override { return "mocktext"; }
  PhAiResponse complete(const PhAiRequest &) override {
    PhAiResponse r;
    r.ok = true;
    r.message.content = "text";
    return r;
  }
};

// A provider's model, as a plugin's model node gives it.
template <typename Provider> class MockModelNode : public PhChatModelNode {
public:
  std::shared_ptr<PhChatModel> chatModel(std::string &) const override {
    return phChatModel(std::make_shared<Provider>(), {});
  }
};

// A Vision node in a graph, with a model of `Provider` wired into it.
template <typename Provider> struct Wired {
  PhGraphScene scene;
  PhVisionNode *node = nullptr;

  Wired() {
    auto made = std::make_shared<PhVisionNode>();
    node = made.get();
    scene.graph().addNode(made);
    auto model = std::make_shared<MockModelNode<Provider>>();
    scene.graph().addNode(model);
    scene.graph().connectByPortNames(model.get(), "model", node, "model");
  }
};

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

TEST(PhVisionNode, SendsEncodedImageToTheModel) {
  {
    Wired<MockVisionProvider> graph;
    PhVisionNode &node = *graph.node;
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
}

TEST(PhVisionNode, ErrorsWhenTheModelDoesNotSee) {
  {
    Wired<MockTextProvider> graph;
    PhVisionNode &node = *graph.node;
    node.getInputs()[1]->setValue(PhVariant(std::string("hi")));
    node.getInputs()[2]->setValue(PhVariant(makeImage()));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string error;
    ASSERT_TRUE(driveUntil(node, [&] {
      error = node.getOutputs()[1]->value().toString();
      return !error.empty();
    }));
    EXPECT_NE(error.find("does not see images"), std::string::npos) << error;
  }
}

// A camera's frame is RGBA8 and JPEG has no alpha: it is sent as its RGB, not
// refused.
TEST(PhVisionNode, SendsACameraFrameAsJpeg) {
  Wired<MockVisionProvider> graph;
  PhVisionNode &node = *graph.node;
  node.setFormat(PhVisionNode::Format::Jpeg);
  node.getInputs()[1]->setValue(PhVariant(std::string("what is this?")));
  node.getInputs()[2]->setValue(PhVariant(makeImage()));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));

  std::string response, error;
  ASSERT_TRUE(driveUntil(node, [&] {
    response = node.getOutputs()[0]->value().toString();
    error = node.getOutputs()[1]->value().toString();
    return !response.empty() || !error.empty();
  }));
  EXPECT_TRUE(error.empty()) << error;
  EXPECT_NE(response.find("saw image/jpeg"), std::string::npos) << response;
}
