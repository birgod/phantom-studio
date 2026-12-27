#pragma once

#include "ai/PhAgentBackend.hpp"
#include "ai/PhAgentTranscript.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class PhAiServer;
class PhChatModel;
class PhMcpServer;

// A conversation a person can leave and come back to: the transcript, the
// model it talks to, and what that model needs to pick it up again. The
// model is a provider and model by name (the agent panel's choice), or one
// given as it is (an Agent node's wired model). The backend is created on
// first use and replaced when the provider changes.
// Headless-capable; the editor panel and PhAgentNode both drive one.
class PH_API PhAgentSession {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Called on the send() thread for every entry that appears or changes.
  using EntryCallback =
      std::function<void(size_t index, const PhAgentEntry &entry)>;

  // What the editor's agent is told: who it is, and engineToolsGuide(true).
  static std::string defaultSystemPrompt();
  // How the engine's tools are found and used -- for a prompt of one's own
  // that gives an agent them. `edits`: how to change things, too.
  static std::string engineToolsGuide(bool edits);

  explicit PhAgentSession(std::string id = {}); // empty = a fresh id
  ~PhAgentSession();

  PhAgentSession(const PhAgentSession &) = delete;
  PhAgentSession &operator=(const PhAgentSession &) = delete;

  const std::string &id() const;
  std::string title() const;
  void setTitle(const std::string &title);
  std::string provider() const; // empty = the default provider
  void setProvider(const std::string &provider);
  std::string model() const;
  void setModel(const std::string &model);
  // Runs on this model rather than the provider and model named; null goes
  // back to the names. Applied on the next turn.
  void setChatModel(std::shared_ptr<PhChatModel> model);
  int64_t createdAt() const; // unix milliseconds
  int64_t updatedAt() const;

  void setSystemPrompt(const std::string &prompt);
  // The agent is someone else, not a CLI's own assistant (see
  // PhAgentBackend::setReplacesBuiltInAgent). Off by default.
  void setReplacesBuiltInAgent(bool replaces);
  void setMaxIterations(int iterations);
  // Pictures the conversation holds on to (PhAgentEnvironment::keptImages).
  // Both apply when the backend is created.
  void setKeptImages(int count);
  void setApprovalCallback(PhAgentBackend::ApprovalCallback callback);
  // What the agent can call (default: the catalog). Applied on the next turn.
  void setTools(PhAgentTools tools);
  // Null (default) uses the engine's subsystems.
  void setServers(PhAiServer *ai, PhMcpServer *mcp);
  void setWorkingDirectory(const std::string &directory);

  PhAgentTranscript transcript() const;
  bool busy() const;
  // False when earlier messages are on screen but not in the agent's context:
  // a provider that keeps none, or a switch to another provider.
  bool remembersHistory() const;

  // Blocking; call on a worker thread. `context` is what the editor attaches
  // ([{ id, name, type, scene }]); it is shown as chips and told to the agent.
  // `attachments` are the files, images and assets put in with the message.
  void send(const std::string &text, const PhArchive &context,
            const std::vector<PhAgentAttachment> &attachments,
            const EntryCallback &callback);
  void send(const std::string &text, const PhArchive &context,
            const EntryCallback &callback) {
    send(text, context, {}, callback);
  }
  // Any thread. Returns at once; send() returns shortly after, and must have
  // returned before the session is destroyed.
  void cancel();
  // Lets go of the agent it runs, which is its provider's code: before that
  // provider goes, between turns. The next turn makes one anew, which picks
  // the conversation up.
  void releaseAgent();

  PhArchive toJson() const;
  static std::unique_ptr<PhAgentSession> fromJson(const PhArchive &json);
};
