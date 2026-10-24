#pragma once

#include "PhAiProvider.hpp"
#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhSubsystem.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Registry of AI providers. Plugins register their backends here (mirroring
// PhScriptingServer.registerLanguage); the editor agent and graph nodes resolve
// a provider by name or use the default. Headless-capable.
class PH_API PhAiServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAiServer();
  ~PhAiServer() override;

  PhAiServer(const PhAiServer &) = delete;
  PhAiServer &operator=(const PhAiServer &) = delete;
  PhAiServer(PhAiServer &&) = delete;
  PhAiServer &operator=(PhAiServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerProvider(const std::shared_ptr<PhAiProvider> &provider);
  void unregisterProvider(const std::string &name);
  bool hasProvider(const std::string &name) const;
  PhAiProvider *getProvider(const std::string &name) const;
  std::vector<std::string> getProviderNames() const;

  // A provider's models as far as they are known. Answering can mean asking a
  // CLI and waiting seconds, so a provider is asked once, on a thread of its
  // own: until it has answered this returns nothing, and `whenKnown` is
  // called (on that thread) once it has. For a dropdown that must not wait.
  std::vector<std::string>
  knownModelNames(const std::string &provider,
                  std::function<void()> whenKnown = {}) const;
  // The voices a provider's model speaks in, the same way: asked on a thread
  // of its own, `whenKnown` called once it has answered. A server's answer is
  // kept only a while (a VOICEVOX engine can be started after the editor).
  std::vector<PhAiVoice>
  knownVoices(const std::string &provider, const std::string &model,
              std::function<void()> whenKnown = {}) const;
  // Forget what a provider said, so the next question asks it again.
  void forgetModelNames(const std::string &provider);

  // The first registered provider is the default; override explicitly here.
  // A need narrows it: the default when it can, else the first that can.
  void setDefaultProvider(const std::string &name);
  PhAiProvider *getDefaultProvider(PhAiNeed need = PhAiNeed::Chat) const;
  // The provider a node or session names, or -- when it names none -- the
  // default for what it needs. Null when there is none; a named provider is
  // returned whether or not it can, so the caller can say why not.
  PhAiProvider *resolveProvider(const std::string &name,
                                PhAiNeed need = PhAiNeed::Chat) const;
};
