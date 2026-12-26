#pragma once

#include <ai/PhCliAgent.hpp>

#include <functional>
#include <string>

// OpenCode driven over the Agent Client Protocol (`opencode acp`, JSON-RPC in
// lines). One process lives across turns with the conversation; what is fixed
// at launch (the prompt, the tools) starts a new one that resumes it. Its own
// tools ask through the protocol; Phantom's are approved as their MCP calls
// arrive.
class PhOpenCodeAgent : public PhCliAgent {
public:
  static constexpr const char *kProgram = "opencode";

  PhOpenCodeAgent();
  ~PhOpenCodeAgent() override;

  // OpenCode tells the model when it is one that cannot read them.
  bool acceptsDocuments() const override { return true; }

  using PhAgentBackend::runTurn;
  void runTurn(const PhAgentTurn &turn, const EventCallback &callback) override;
  void reset() override;

  PhArchive saveState() const override;
  void restoreState(const PhArchive &state) override;

private:
  // What the CLI sends while a request is being answered.
  struct Incoming {
    std::function<void(const PhArchive &update)> update;
    // Whether the tool call it asks about may run.
    std::function<bool(const PhArchive &toolCall)> permission;
  };

  // The answer's result; throws std::runtime_error with what went wrong.
  PhArchive request(const std::string &method, const PhArchive &params,
                    const Incoming &incoming = {});
  void answerPermission(const PhArchive &asked, const Incoming &incoming);

  bool reachesEngine() const;
  PhArchive configuration();
  std::string toolsAtLaunch() const;
  void ensureSession(const EventCallback &emit);
  void setOption(const std::string &id, const std::string &value);
  void deleteSession();
  void detach();
  void removeInstructions();

  std::string _launched;     // what the process was started with
  std::string _sessionId;    // session/resume
  std::string _sessionModel; // as last set
  std::string _instructionsPath;
  int _nextId = 0;
  bool _attached = false; // the process has the session open
};
