#include "ai/PhAgentSession.hpp"

#include "PhEngine.hpp"
#include "ai/PhAgentAttachment.hpp"
#include "ai/PhAgentSessionStore.hpp"
#include "ai/PhAgentTranscript.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "ai/PhChatModel.hpp"
#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "codec/PhCodecs.hpp"
#include "command/PhCommand.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "PhTestProviders.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

PhAgentEvent event(PhAgentEvent::Type type, std::string text = {}) {
  PhAgentEvent e;
  e.type = type;
  e.text = std::move(text);
  return e;
}

PhAgentEvent toolEvent(PhAgentEvent::Type type, std::string id,
                       std::string name) {
  PhAgentEvent e = event(type);
  e.toolId = std::move(id);
  e.toolName = std::move(name);
  return e;
}

// Calls mock_edit once, then answers with the last user message it saw.
class EchoProvider : public PhAiProvider {
public:
  std::string providerName = "echo";
  int calls = 0;
  std::string lastUser;
  std::string lastModel;
  size_t lastHistorySize = 0;

  std::string name() const override { return providerName; }
  bool supportsTools() const override { return true; }

  PhAiResponse complete(const PhAiRequest &request) override {
    ++calls;
    lastModel = request.model;
    lastHistorySize = request.messages.size();
    bool answeredTool = false;
    for (const auto &m : request.messages) {
      if (m.role == PhAiRole::User)
        lastUser = m.content;
      answeredTool = m.role == PhAiRole::Tool;
    }
    PhAiResponse r;
    r.ok = true;
    r.completionTokens = 3;
    r.promptTokens = 50;
    r.message.role = PhAiRole::Assistant;
    if (!answeredTool && lastUser.starts_with("edit")) {
      r.message.toolCalls = PhArchive::array(
          {PhArchive::object({{"id", "c1"},
                              {"name", "mock_edit"},
                              {"arguments", PhArchive::object()}})});
    } else {
      r.message.content = "re: " + lastUser;
    }
    return r;
  }
};

struct Fixture {
  PhTestProviders providers;
  PhAiServer ai;
  PhMcpServer mcp;
  std::shared_ptr<EchoProvider> provider = std::make_shared<EchoProvider>();

  Fixture() {
    providers.add(provider);
    mcp.catalog().add(
        {"mock_edit", "", PhArchive::object({{"type", "object"}}),
         [](const PhArchive &) { return PhArchive::object({{"ok", true}}); }});
  }

  std::unique_ptr<PhAgentSession> session() {
    auto s = std::make_unique<PhAgentSession>();
    s->setServers(&ai, &mcp);
    return s;
  }
};

} // namespace

TEST(PhAgentTranscript, DeltasBuildOneMessageUntilSomethingElseHappens) {
  PhAgentTranscript t;
  EXPECT_EQ(t.apply(event(PhAgentEvent::Type::AssistantDelta, "He")), 0);
  EXPECT_EQ(t.apply(event(PhAgentEvent::Type::AssistantDelta, "llo")), 0);
  EXPECT_EQ(t.apply(toolEvent(PhAgentEvent::Type::ToolCall, "a", "x")), 1);
  EXPECT_EQ(t.apply(event(PhAgentEvent::Type::AssistantDelta, "Bye")), 2);
  ASSERT_EQ(t.entries().size(), 3u);
  EXPECT_EQ(t.entries()[0].text, "Hello");
  EXPECT_EQ(t.entries()[2].text, "Bye");
}

TEST(PhAgentTranscript, AResultFinishesTheCallItAnswers) {
  PhAgentTranscript t;
  t.apply(toolEvent(PhAgentEvent::Type::ToolCall, "a", "same"));
  t.apply(toolEvent(PhAgentEvent::Type::ToolCall, "b", "same"));

  PhAgentEvent result = toolEvent(PhAgentEvent::Type::ToolResult, "a", "same");
  result.toolError = true;
  EXPECT_EQ(t.apply(result), 0); // by id, not the latest of that name

  EXPECT_EQ(t.entries()[0].toolStatus, PhAgentEntry::ToolStatus::Failed);
  EXPECT_EQ(t.entries()[1].toolStatus, PhAgentEntry::ToolStatus::Running);

  // A turn that ends leaves nothing running.
  EXPECT_EQ(t.endTurn(), std::vector<size_t>{1});
  EXPECT_EQ(t.entries()[1].toolStatus, PhAgentEntry::ToolStatus::Failed);
}

TEST(PhAgentTranscript, RoundTripsThroughJson) {
  PhAgentTranscript t;
  t.addUser("hi", PhArchive::array(
                      {PhArchive::object({{"id", "n1"}, {"name", "Cube"}})}));
  PhAgentEvent call =
      toolEvent(PhAgentEvent::Type::ToolCall, "a", "object_set");
  call.toolArgs = PhArchive::object({{"object", "n1"}});
  t.apply(call);
  PhAgentEvent result = toolEvent(PhAgentEvent::Type::ToolResult, "a", "");
  result.toolResult = true;
  t.apply(result);
  PhAgentEvent usage = event(PhAgentEvent::Type::Usage);
  usage.contextTokens = 1200;
  usage.outputTokens = 40;
  t.apply(usage);

  const PhAgentTranscript back =
      PhAgentTranscript::fromJson(PhArchive::fromJson(t.toJson().toJson()));
  ASSERT_EQ(back.entries().size(), 2u);
  EXPECT_EQ(back.entries()[0].context[0]["name"], "Cube");
  EXPECT_EQ(back.entries()[1].toolArgs["object"], "n1");
  EXPECT_EQ(back.entries()[1].toolStatus, PhAgentEntry::ToolStatus::Succeeded);
  EXPECT_EQ(back.contextTokens(), 1200);
  EXPECT_EQ(back.outputTokens(), 40);
}

TEST(PhAgentSession, TitlesItselfFromTheFirstMessage) {
  Fixture f;
  auto session = f.session();
  session->send("rename the cube\nand move it", nullptr, nullptr);
  session->send("second", nullptr, nullptr);
  EXPECT_EQ(session->title(), "rename the cube");

  auto longOne = f.session();
  longOne->send(std::string(70, 'a'), nullptr, nullptr);
  EXPECT_EQ(longOne->title(), std::string(60, 'a') + "…");

  // Never cuts a character in half.
  auto wide = f.session();
  wide->send(std::string(59, 'a') + "あいう", nullptr, nullptr);
  EXPECT_EQ(wide->title(), std::string(59, 'a') + "…");
}

TEST(PhAgentSession, ReportsEveryEntryAndTellsTheAgentTheContext) {
  Fixture f;
  auto session = f.session();
  std::vector<std::pair<size_t, PhAgentEntry::Kind>> seen;
  const PhArchive context = PhArchive::array({PhArchive::object(
      {{"id", "n1"}, {"name", "Cube"}, {"type", "Node3d"}, {"scene", "s1"}})});
  session->send("what is this?", context,
                [&](size_t index, const PhAgentEntry &entry) {
                  seen.emplace_back(index, entry.kind);
                });

  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[0], std::make_pair(size_t{0}, PhAgentEntry::Kind::User));
  EXPECT_EQ(seen[1], std::make_pair(size_t{1}, PhAgentEntry::Kind::Assistant));
  // The transcript shows what was typed; the agent also reads the selection.
  EXPECT_EQ(session->transcript().entries()[0].text, "what is this?");
  EXPECT_NE(f.provider->lastUser.find("id=n1"), std::string::npos);
  EXPECT_NE(f.provider->lastUser.find("scene=s1"), std::string::npos);
}

TEST(PhAgentSession, AsksBeforeEditingAndSaysWhatWasRejected) {
  Fixture f;
  auto session = f.session();
  PhAgentToolUse asked;
  session->setApprovalCallback([&](const PhAgentToolUse &use) {
    asked = use;
    return false;
  });
  session->send("edit it", nullptr, nullptr);

  EXPECT_EQ(asked.id, "c1");
  EXPECT_EQ(asked.name, "mock_edit");
  const auto entries = session->transcript().entries();
  ASSERT_GE(entries.size(), 2u);
  EXPECT_EQ(entries[1].kind, PhAgentEntry::Kind::Tool);
  EXPECT_EQ(entries[1].toolStatus, PhAgentEntry::ToolStatus::Failed);
}

TEST(PhAgentSession, ResumesAfterSaveAndLoad) {
  Fixture f;
  const auto dir = std::filesystem::temp_directory_path() /
                   ("ph-agent-sessions-" + std::to_string(::getpid()));
  std::filesystem::remove_all(dir);
  PhAgentSessionStore store(dir);

  auto session = f.session();
  session->send("first", nullptr, nullptr);
  ASSERT_TRUE(store.save(*session));

  const auto listed = store.list();
  ASSERT_EQ(listed.size(), 1u);
  EXPECT_EQ(listed[0].id, session->id());
  EXPECT_EQ(listed[0].title, "first");

  auto loaded = store.load(session->id());
  ASSERT_TRUE(loaded);
  loaded->setServers(&f.ai, &f.mcp);
  EXPECT_TRUE(loaded->remembersHistory());
  EXPECT_EQ(loaded->transcript().entries().size(), 2u);

  loaded->send("second", nullptr, nullptr);
  // user, assistant, user: the provider saw the first exchange again.
  EXPECT_EQ(f.provider->lastHistorySize, 4u); // + system prompt

  EXPECT_TRUE(store.remove(session->id()));
  EXPECT_TRUE(store.list().empty());
  EXPECT_FALSE(store.load("../escape"));
  std::filesystem::remove_all(dir);
}

// The agent goes with its provider's plugin; the conversation does not.
TEST(PhAgentSession, GoesOnAfterItsAgentIsReleased) {
  Fixture f;
  auto session = f.session();
  session->send("first", nullptr, nullptr);
  session->releaseAgent();
  EXPECT_TRUE(session->remembersHistory());
  session->send("second", nullptr, nullptr);
  EXPECT_EQ(f.provider->lastHistorySize, 4u);            // + system prompt
  EXPECT_EQ(session->transcript().entries().size(), 4u); // no notice
}

// Closing the project ends the turn and waits for its thread, which is the one
// a tool runs on.
TEST(PhAgentSession, ATurnDoesNotOpenAProject) {
  class OpeningProvider : public EchoProvider {
  public:
    PhAiResponse complete(const PhAiRequest &request) override {
      if (request.messages.back().role == PhAiRole::Tool)
        return EchoProvider::complete(request);
      PhAiResponse r;
      r.ok = true;
      r.message.role = PhAiRole::Assistant;
      r.message.toolCalls = PhArchive::array({PhArchive::object(
          {{"id", "c1"},
           {"name", "object_call"},
           {"arguments",
            PhArchive::object({{"subsystem", "Engine"},
                               {"method", "closeProject"},
                               {"args", PhArchive::array({"Discard"})}})}})});
      return r;
    }
  };
  Fixture f;
  auto provider = std::make_shared<OpeningProvider>();
  provider->providerName = "opening";
  f.providers.add(provider);
  bool ran = false;
  f.mcp.catalog().add({"object_call", "",
                       PhArchive::object({{"type", "object"}}),
                       [&](const PhArchive &) {
                         ran = true;
                         return PhArchive();
                       }});
  auto session = f.session();
  session->setProvider("opening");
  session->send("close it", nullptr, nullptr);
  EXPECT_FALSE(ran);
  bool refused = false;
  for (const auto &entry : session->transcript().entries())
    refused |= entry.toolStatus == PhAgentEntry::ToolStatus::Failed;
  EXPECT_TRUE(refused);
}

TEST(PhAgentSession, SwitchingProviderSaysTheContextIsGone) {
  Fixture f;
  auto other = std::make_shared<EchoProvider>();
  other->providerName = "other";
  f.providers.add(other);

  auto session = f.session();
  session->send("hello", nullptr, nullptr);
  session->setProvider("other");
  EXPECT_FALSE(session->remembersHistory());
  session->send("again", nullptr, nullptr);

  const auto entries = session->transcript().entries();
  ASSERT_EQ(entries.size(), 5u);
  EXPECT_EQ(entries[3].kind, PhAgentEntry::Kind::Notice);
  EXPECT_EQ(other->lastHistorySize, 2u); // system + "again" only
}

// A provider that is an agent of its own brings its backend; the session runs
// it as it would the engine's loop, and hands it its environment.
TEST(PhAgentSession, RunsTheAgentTheProviderCreates) {
  class OwnAgent : public PhAgentBackend {
  public:
    std::string *model;
    explicit OwnAgent(std::string *model) : model(model) {}
    void setChatModel(std::shared_ptr<PhChatModel> m) override {
      *model = m->model();
    }
    bool *replaces = nullptr;
    void setSystemPrompt(const std::string &) override {}
    void setReplacesBuiltInAgent(bool value) override { *replaces = value; }
    void setApprovalCallback(ApprovalCallback) override {}
    void setTools(PhAgentTools) override {}
    void runTurn(const PhAgentTurn &turn,
                 const EventCallback &callback) override {
      callback(
          event(PhAgentEvent::Type::AssistantText, "own: " + turn.message));
      callback(event(PhAgentEvent::Type::Done));
    }
    void cancel() override {}
    void reset() override {}
    PhArchive saveState() const override {
      return PhArchive::object({{"turns", 1}});
    }
    void restoreState(const PhArchive &) override {}
  };
  class AgentProvider : public PhAiProvider {
  public:
    PhAgentEnvironment seen;
    std::string model;
    bool replaces = true;
    std::string name() const override { return "own"; }
    PhAiResponse complete(const PhAiRequest &) override { return {}; }
    std::unique_ptr<PhAgentBackend>
    createAgent(const PhAgentEnvironment &environment) override {
      seen = environment;
      auto agent = std::make_unique<OwnAgent>(&model);
      agent->replaces = &replaces;
      return agent;
    }
  };

  Fixture f;
  auto provider = std::make_shared<AgentProvider>();
  f.providers.add(provider);
  auto session = f.session();
  session->setProvider("own");
  session->setModel("big");
  session->setWorkingDirectory("/project");
  session->send("hi", nullptr, nullptr);

  const auto entries = session->transcript().entries();
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[1].text, "own: hi");
  EXPECT_EQ(f.provider->calls, 0); // the engine's loop never ran
  EXPECT_EQ(provider->model, "big");
  EXPECT_FALSE(provider->replaces); // the panel adds to a CLI's own prompt
  EXPECT_EQ(provider->seen.mcp, &f.mcp);
  EXPECT_EQ(provider->seen.workingDirectory, "/project");
  EXPECT_TRUE(session->remembersHistory());
}

// A model that cannot run as an agent here says so, by name.
TEST(PhAgentSession, SaysWhenTheModelCannotRunAnAgent) {
  class NoAgent : public PhChatModel {
  public:
    std::string name() const override { return "none"; }
    std::string displayName() const override { return "None"; }
    std::string model() const override { return {}; }
    PhAiResponse complete(const PhAiRequest &,
                          const PhAiProvider::TokenCallback &) override {
      return {};
    }
    std::unique_ptr<PhAgentBackend>
    createAgent(const PhAgentEnvironment &) override {
      return nullptr;
    }
  };
  Fixture f;
  auto session = f.session();
  session->setChatModel(std::make_shared<NoAgent>());
  session->send("hi", nullptr, nullptr);

  const auto entries = session->transcript().entries();
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[1].kind, PhAgentEntry::Kind::Error);
  EXPECT_NE(entries[1].text.find("None"), std::string::npos);
}

// Given a model, it runs on that rather than on the provider it names.
TEST(PhAgentSession, RunsOnTheModelItIsGiven) {
  Fixture f;
  auto other = std::make_shared<EchoProvider>();
  other->providerName = "given";
  auto session = f.session();
  session->setChatModel(phChatModel(other, {"given-model"}));
  session->send("hi", nullptr, nullptr);
  EXPECT_EQ(other->calls, 1);
  EXPECT_EQ(f.provider->calls, 0);
  EXPECT_EQ(other->lastModel, "given-model");
}

TEST(PhAgentSession, CancelFromAnotherThreadEndsTheTurnAsInterrupted) {
  Fixture f;
  auto session = f.session();
  session->setApprovalCallback([&](const PhAgentToolUse &) {
    std::thread([&] { session->cancel(); }).join();
    return false;
  });
  session->send("edit it", nullptr, nullptr);

  const auto entries = session->transcript().entries();
  ASSERT_FALSE(entries.empty());
  EXPECT_EQ(entries.back().kind, PhAgentEntry::Kind::Notice);
  EXPECT_EQ(entries.back().text, "Interrupted");
  EXPECT_FALSE(session->busy());
  EXPECT_EQ(f.provider->calls, 1);
}

namespace {
std::filesystem::path writeFile(const std::string &name,
                                const std::string &bytes) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::ofstream(path, std::ios::binary) << bytes;
  return path;
}
} // namespace

TEST(PhAgentAttachment, ReadsPicturesAndTextAndRefusesTheRest) {
  std::string error;
  const auto text = writeFile("ph-attachment.txt", "hello\nthere");
  auto attachment = PhAgentAttachment::fromFile(text.string(), error);
  ASSERT_TRUE(attachment) << error;
  EXPECT_EQ(attachment->kind, PhAgentAttachment::Kind::Text);
  EXPECT_EQ(attachment->name, "ph-attachment.txt");
  EXPECT_EQ(attachment->text, "hello\nthere");
  EXPECT_EQ(attachment->describe().value("kind", std::string()), "text");

  // The text goes into the message; a picture does not (it travels as one).
  PhAgentAttachment image;
  image.kind = PhAgentAttachment::Kind::Image;
  image.name = "shot.png";
  const std::string rendered = phAgentAttachmentsAsText({*attachment, image});
  EXPECT_NE(rendered.find("hello"), std::string::npos);
  EXPECT_EQ(rendered.find("shot.png"), std::string::npos);

  // A real picture: encoded here, read back as an image.
  PhImage picture(4, 4, PhPixelFormat::RGBA8);
  std::memset(picture.data(), 0x40, picture.totalBytes());
  PhByteArray png;
  ASSERT_TRUE(PhEncodeImage(picture, "png", png));
  const auto imagePath = writeFile(
      "ph-attachment.png",
      std::string(reinterpret_cast<const char *>(png.data()), png.size()));
  auto shot = PhAgentAttachment::fromFile(imagePath.string(), error);
  ASSERT_TRUE(shot) << error;
  EXPECT_EQ(shot->kind, PhAgentAttachment::Kind::Image);
  EXPECT_EQ(shot->mimeType, "image/png");
  EXPECT_FALSE(shot->base64.empty());
  EXPECT_GT(shot->bytes, 0u);

  // A PDF is not pasted in as text: it goes as a document for the model to
  // read.
  const auto pdf = writeFile("ph-attachment.pdf", "%PDF-1.4\n...\n%%EOF");
  auto document = PhAgentAttachment::fromFile(pdf.string(), error);
  ASSERT_TRUE(document) << error;
  EXPECT_EQ(document->kind, PhAgentAttachment::Kind::Document);
  EXPECT_EQ(document->mimeType, "application/pdf");
  EXPECT_FALSE(document->base64.empty());
  EXPECT_EQ(phAgentAttachmentsAsText({*document}), "");

  const auto binary = writeFile("ph-attachment.bin", std::string("\0\1\2", 3));
  EXPECT_FALSE(PhAgentAttachment::fromFile(binary.string(), error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(PhAgentAttachment::fromFile("/nonexistent/file", error));

  // An asset is named, not read.
  const auto asset = PhAgentAttachment::fromAsset("abc#mesh:0", "Cube");
  EXPECT_NE(phAgentAttachmentsAsText({asset}).find("abc#mesh:0"),
            std::string::npos);
}

// What is attached goes to the provider with the message, and the transcript
// keeps a note of it without the bytes.
TEST(PhAgentSession, CarriesAttachmentsAndRemembersThem) {
  Fixture f;
  auto session = f.session();
  PhAgentAttachment image;
  image.kind = PhAgentAttachment::Kind::Image;
  image.name = "shot.png";
  image.mimeType = "image/png";
  image.base64 = "iVBORw0";
  image.bytes = 7;

  session->send("what is this?", nullptr, {image}, nullptr);

  const auto entries = session->transcript().entries();
  ASSERT_FALSE(entries.empty());
  ASSERT_TRUE(entries[0].attachments.isArray());
  EXPECT_EQ(entries[0].attachments[0]["name"], "shot.png");
  EXPECT_FALSE(entries[0].attachments[0].has("base64"));

  const auto reloaded = PhAgentTranscript::fromJson(
      PhArchive::fromJson(session->transcript().toJson().toJson()));
  EXPECT_EQ(reloaded.entries()[0].attachments[0]["name"], "shot.png");
}

// A provider that cannot read a PDF must not be handed one silently.
TEST(PhAgentSession, SaysWhenAProviderCannotReadAnAttachedFile) {
  Fixture f;
  auto session = f.session();
  PhAgentAttachment pdf;
  pdf.kind = PhAgentAttachment::Kind::Document;
  pdf.name = "plan.pdf";
  pdf.mimeType = "application/pdf";
  pdf.base64 = "JVBERi0=";

  ASSERT_FALSE(f.provider->supportsDocuments());
  session->send("what does this say?", nullptr, {pdf}, nullptr);

  const auto entries = session->transcript().entries();
  ASSERT_GE(entries.size(), 2u);
  EXPECT_EQ(entries[1].kind, PhAgentEntry::Kind::Notice);
  EXPECT_NE(entries[1].text.find("cannot read"), std::string::npos);
  // The chip still says what was attached; only the sending was refused.
  EXPECT_EQ(entries[0].attachments[0]["name"], "plan.pdf");
}

TEST(PhAgentSession, SendsTheFileWhenTheProviderReadsThem) {
  class ReadsDocuments : public EchoProvider {
  public:
    std::vector<PhAiDocument> documents;
    bool supportsDocuments() const override { return true; }
    PhAiResponse complete(const PhAiRequest &request) override {
      for (const auto &m : request.messages)
        if (m.role == PhAiRole::User && !m.documents.empty())
          documents = m.documents;
      return EchoProvider::complete(request);
    }
  };
  PhTestProviders providers;
  PhAiServer ai;
  PhMcpServer mcp;
  auto provider = std::make_shared<ReadsDocuments>();
  providers.add(provider);

  PhAgentSession session;
  session.setServers(&ai, &mcp);
  PhAgentAttachment pdf;
  pdf.kind = PhAgentAttachment::Kind::Document;
  pdf.name = "plan.pdf";
  pdf.mimeType = "application/pdf";
  pdf.base64 = "JVBERi0=";
  session.send("read it", nullptr, {pdf}, nullptr);

  ASSERT_EQ(provider->documents.size(), 1u);
  EXPECT_EQ(provider->documents[0].name, "plan.pdf");
  EXPECT_EQ(provider->documents[0].base64, "JVBERi0=");
  for (const auto &entry : session.transcript().entries())
    EXPECT_NE(entry.kind, PhAgentEntry::Kind::Notice);
}

namespace {
// A command that counts as an edit, so a turn has something to undo.
class Scribble : public PhCommand {
public:
  explicit Scribble(int *value) : _value(value) {}
  void execute() override { ++*_value; }
  void undo() override { --*_value; }
  std::string name() const override { return "Scribble"; }

private:
  int *_value;
};

// Calls a tool twice in one turn, then answers.
class EditsTwiceProvider : public EchoProvider {
public:
  int calls = 0;
  PhAiResponse complete(const PhAiRequest &request) override {
    ++calls;
    PhAiResponse r;
    r.ok = true;
    r.message.role = PhAiRole::Assistant;
    if (calls == 1) {
      r.message.toolCalls = PhArchive::array(
          {PhArchive::object({{"id", "a"},
                              {"name", "mock_edit"},
                              {"arguments", PhArchive::object()}}),
           PhArchive::object({{"id", "b"},
                              {"name", "mock_edit"},
                              {"arguments", PhArchive::object()}})});
    } else {
      r.message.content = "done";
    }
    return r;
  }
};
} // namespace

// Whatever the agent did to get there, one turn is one step to take back.
TEST(PhAgentSession, OneTurnIsOneUndoStep) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhCommandServer>())
    engine.registerSubsystem(std::make_unique<PhCommandServer>());
  auto *commands = engine.findSubsystem<PhCommandServer>();
  ASSERT_NE(commands, nullptr);
  commands->clear();

  PhTestProviders providers;
  PhAiServer ai;
  PhMcpServer mcp;
  auto provider = std::make_shared<EditsTwiceProvider>();
  providers.add(provider);
  int edits = 0;
  mcp.catalog().add({"mock_edit", "", PhArchive::object({{"type", "object"}}),
                     [&](const PhArchive &) {
                       commands->execute(std::make_unique<Scribble>(&edits));
                       return PhArchive::object({{"ok", true}});
                     }});

  PhAgentSession session;
  session.setServers(&ai, &mcp);
  const size_t before = commands->cursorPosition();
  session.send("make two edits", nullptr, nullptr);

  EXPECT_EQ(edits, 2);
  EXPECT_EQ(commands->cursorPosition(), before + 1); // one step, not two
  EXPECT_EQ(commands->historyNames().back(), "Agent: make two edits");

  commands->undo();
  EXPECT_EQ(edits, 0); // the whole turn came back
  EXPECT_EQ(commands->cursorPosition(), before);

  // A turn that changes nothing leaves no step behind.
  session.send("just look", nullptr, nullptr);
  EXPECT_EQ(commands->cursorPosition(), before);
  commands->clear();
}
