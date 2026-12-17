#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhAiTypes.hpp"
#include "ai/PhEmbedder.hpp"
#include "core/PhTensor.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/ai/PhAddKnowledgeNode.hpp"
#include "graph/nodes/ai/PhEmbedNode.hpp"
#include "graph/nodes/ai/PhEmbedderNode.hpp"
#include "graph/nodes/ai/PhRetrieveNode.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/ai/PhKnowledgeBaseResource.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "PhTestDirectories.hpp"
#include "PhTestProviders.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

// Deterministic keyword embedder: one dimension per keyword.
class MockEmbedProvider : public PhAiProvider {
public:
  std::string name() const override { return "mockembed"; }
  bool supportsEmbedding() const override { return true; }
  PhAiResponse complete(const PhAiRequest &) override { return {}; }
  std::vector<float> embed(const std::string &text) override {
    static const char *kw[] = {"cat", "dog", "car"};
    std::vector<float> v(3, 0.0f);
    for (size_t i = 0; i < 3; ++i)
      if (text.find(kw[i]) != std::string::npos)
        v[i] = 1.0f;
    return v;
  }
};

// The same embeddings, as a plugin's embedding node gives them.
class MockEmbedderNode : public PhEmbedderNode {
public:
  std::shared_ptr<PhEmbedder> embedder(std::string &) const override {
    return phEmbedder(std::make_shared<MockEmbedProvider>());
  }
};

// A node in a graph, with an embedder wired into its `embedder` (or not).
template <typename Node> struct Wired {
  PhGraphScene scene;
  Node *node = nullptr;

  explicit Wired(bool withEmbedder = true) {
    auto made = std::make_shared<Node>();
    node = made.get();
    scene.graph().addNode(made);
    if (!withEmbedder)
      return;
    auto embedder = std::make_shared<MockEmbedderNode>();
    scene.graph().addNode(embedder);
    scene.graph().connectByPortNames(embedder.get(), "embedder", node,
                                     "embedder");
  }
};

PhAiServer *ensureAiServer() {
  auto &engine = PhEngine::getInstance();
  if (!engine.findSubsystem<PhAiServer>())
    engine.registerSubsystem(std::make_unique<PhAiServer>());
  return engine.findSubsystem<PhAiServer>();
}

// Drive an async node until a port satisfies the predicate (or give up).
template <typename Node, typename Pred> bool driveUntil(Node &node, Pred pred) {
  for (int i = 0; i < 200000; ++i) {
    node.process();
    if (pred())
      return true;
    std::this_thread::yield();
  }
  return false;
}

} // namespace

TEST(PhEmbedNode, EmitsEmbeddingTensor) {
  {
    Wired<PhEmbedNode> graph;
    PhEmbedNode &node = *graph.node;
    ASSERT_GT(node.getInputs().size(), 1u);
    node.getInputs()[1]->setValue(PhVariant(std::string("a cat")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::shared_ptr<PhTensor> tensor;
    ASSERT_TRUE(driveUntil(node, [&] {
      tensor = node.getOutputs()[0]->value().getAs<PhTensor>();
      return tensor != nullptr;
    }));

    ASSERT_TRUE(tensor->isValid());
    EXPECT_EQ(tensor->rank(), 1u);
    EXPECT_EQ(tensor->dim(0), 3);
    ASSERT_NE(tensor->floatData(), nullptr);
    EXPECT_FLOAT_EQ(tensor->floatData()[0], 1.0f); // "cat" dimension set
    EXPECT_FLOAT_EQ(tensor->floatData()[1], 0.0f);
  }

  PhEngine::getInstance().finalize();
}

TEST(PhEmbedNode, ErrorsWithoutAnEmbedder) {
  {
    Wired<PhEmbedNode> graph(false);
    PhEmbedNode &node = *graph.node;
    node.getInputs()[1]->setValue(PhVariant(std::string("hi")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string error;
    ASSERT_TRUE(driveUntil(node, [&] {
      error = node.getOutputs()[1]->value().toString();
      return !error.empty();
    }));
    EXPECT_NE(error.find("no embedder"), std::string::npos) << error;
  }

  PhEngine::getInstance().finalize();
}

TEST(PhRetrieveNode, RetrievesNearestDocument) {
  {
    Wired<PhRetrieveNode> graph;
    PhRetrieveNode &node = *graph.node;
    node.setDocuments("The cat sat\nThe dog ran\nThe car drove");
    node.setTopK(1);
    ASSERT_GT(node.getInputs().size(), 1u);
    node.getInputs()[1]->setValue(PhVariant(std::string("where is the cat")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string context;
    ASSERT_TRUE(driveUntil(node, [&] {
      context = node.findOutput("context")->value().toString();
      return !context.empty();
    }));

    EXPECT_EQ(context, "The cat sat"); // top-1 nearest by keyword
    EXPECT_EQ(node.findOutput("count")->value().toInteger(), 1);
  }

  PhEngine::getInstance().finalize();
}

TEST(PhRetrieveNode, JoinsTopKDocuments) {
  {
    Wired<PhRetrieveNode> graph;
    PhRetrieveNode &node = *graph.node;
    node.setDocuments("The cat sat\nThe cat and dog\nThe car drove");
    node.setTopK(2);
    node.getInputs()[1]->setValue(PhVariant(std::string("cat")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    int count = 0;
    ASSERT_TRUE(driveUntil(node, [&] {
      count = static_cast<int>(node.findOutput("count")->value().toInteger());
      return !node.findOutput("context")->value().toString().empty();
    }));

    EXPECT_EQ(count, 2); // two documents joined
    const std::string context = node.findOutput("context")->value().toString();
    EXPECT_NE(context.find('\n'), std::string::npos); // newline-joined
    EXPECT_NE(context.find("cat"), std::string::npos);
  }

  PhEngine::getInstance().finalize();
}

TEST(PhRetrieveNode, RetrievesFromKnowledgeBaseResource) {
  auto *server = ensureAiServer();
  PhTestProviders::server().add(std::make_shared<MockEmbedProvider>());

  // A persisted knowledge base supplies the corpus; inline documents are unset.
  auto kb = std::make_shared<PhKnowledgeBaseResource>();
  ASSERT_TRUE(kb->addDocument("c", "The cat sat"));
  ASSERT_TRUE(kb->addDocument("d", "The dog ran"));

  {
    PhRetrieveNode node;
    node.setKnowledgeBase(kb);
    node.setTopK(1);
    node.getInputs()[1]->setValue(PhVariant(std::string("where is the cat")));
    node.getInputs()[0]->setValue(PhVariant(std::string("go")));

    std::string context;
    ASSERT_TRUE(driveUntil(node, [&] {
      context = node.findOutput("context")->value().toString();
      return !context.empty();
    }));

    EXPECT_EQ(context, "The cat sat"); // from the referenced resource
    EXPECT_EQ(node.findOutput("count")->value().toInteger(), 1);
    // Each with where it came from, for a citation.
    const PhVariant matches = node.findOutput("matches")->value();
    EXPECT_EQ(phValueText(phValueAt(matches, "[0].source").value()), "c");
    EXPECT_EQ(phValueText(phValueAt(matches, "[0].text").value()),
              "The cat sat");
    EXPECT_GT(phValueAt(matches, "[0].score")->toReal(), 0.5);
  }

  PhEngine::getInstance().finalize();
}

// A workflow adds what it is given, a file read as a document under its path.
TEST(PhAddKnowledgeNode, AddsTextAndFiles) {
  ensureAiServer();
  PhTestProviders::server().add(std::make_shared<MockEmbedProvider>());
  auto kb = std::make_shared<PhKnowledgeBaseResource>();
  const auto file = phTestFile("add-knowledge.html");
  std::ofstream(file) << "<html><body><h1>Cars</h1><p>the car drove</p>"
                         "</body></html>";
  {
    PhAddKnowledgeNode node;
    node.setKnowledgeBase(kb);
    node.findInput("text")->setValue(PhVariant(std::string("the dog ran")));
    node.findInput("source")->setValue(PhVariant(std::string("note:1")));
    node.findInput("trigger")->setValue(PhVariant(std::string("go")));
    ASSERT_TRUE(driveUntil(node, [&] {
      return node.findOutput("count")->value().toInteger() == 1;
    })) << node.findOutput("error")->value().toString();

    node.findInput("text")->setValue(PhVariant());
    node.findInput("source")->setValue(PhVariant());
    node.findInput("file")->setValue(PhVariant(PhFilePath::toUtf8(file)));
    node.findInput("trigger")->setValue(PhVariant(std::string("again")));
    ASSERT_TRUE(driveUntil(node, [&] { return kb->documentCount() == 2; }))
        << node.findOutput("error")->value().toString();
  }
  const auto car = kb->retrieve("car", 1);
  ASSERT_EQ(car.size(), 1u);
  EXPECT_NE(car[0].id.find("add-knowledge.html#"), std::string::npos)
      << car[0].id;
  EXPECT_NE(car[0].text.find("the car drove"), std::string::npos);
  std::filesystem::remove(file);
  PhEngine::getInstance().finalize();
}
