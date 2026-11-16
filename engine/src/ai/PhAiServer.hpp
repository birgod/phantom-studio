#pragma once

#include "ai/PhAiProvider.hpp"
#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Registry of AI providers. Plugins register their services here (mirroring
// PhScriptingServer.registerLanguage); the agent panel and a plugin's model
// nodes find a provider by name, or the default. Headless-capable.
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
  std::shared_ptr<PhAiProvider> getProvider(const std::string &name) const;
  std::vector<std::string> getProviderNames() const;

  // A provider's models as far as they are known. Answering can mean asking a
  // CLI and waiting seconds, so a provider is asked once, on a thread of its
  // own: until it has answered this returns nothing, and `whenKnown` is
  // called (on that thread) once it has. For a dropdown that must not wait.
  std::vector<std::string>
  knownModelNames(const std::string &provider,
                  std::function<void()> whenKnown = {}) const;
  // Forget what a provider said, so the next question asks it again.
  void forgetModelNames(const std::string &provider);

  // The first registered provider is the default; override explicitly here.
  // A need narrows it: the default when it can, else the first that can.
  void setDefaultProvider(const std::string &name);
  std::shared_ptr<PhAiProvider>
  getDefaultProvider(PhAiNeed need = PhAiNeed::Chat) const;
  // The provider a node or session names, or -- when it names none -- the
  // default for what it needs. Null when there is none; a named provider is
  // returned whether or not it can, so the caller can say why not.
  std::shared_ptr<PhAiProvider>
  resolveProvider(const std::string &name,
                  PhAiNeed need = PhAiNeed::Chat) const;
};
