#include "ai/PhAiServer.hpp"

#include "ai/PhAiProvider.hpp"
#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>
#include <thread>
#include <unordered_map>

struct PhAiServer::Impl {
  std::unordered_map<std::string, std::shared_ptr<PhAiProvider>> providers;
  std::vector<std::string> providerOrder;
  std::string defaultProvider;
  bool initialized = false;

  // What a provider was asked off the calling thread -- its models, a model's
  // voices -- and what it answered.
  struct Question {
    std::string provider;
    bool known = false;
    bool asking = false; // a thread is out; it clears this as its last act
    std::vector<std::string> names;
    std::vector<std::function<void()>> waiting;
    std::thread thread;
  };
  mutable std::mutex questionsMutex;
  mutable std::unordered_map<std::string, Question> questions;

  // Asks `key` with `asker` on a thread of its own, unless one is out.
  // Called under questionsMutex.
  void ask(const std::string &key, const std::string &provider,
           std::function<void(Question &)> asker,
           std::function<void()> whenKnown) const {
    auto &question = questions[key];
    question.provider = provider;
    if (whenKnown)
      question.waiting.push_back(std::move(whenKnown));
    if (question.asking)
      return;
    // A thread that cleared `asking` locks nothing any more, so it can be
    // joined here.
    if (question.thread.joinable())
      question.thread.join();
    question.asking = true;
    question.thread = std::thread([this, key, asker = std::move(asker)] {
      Question answer;
      asker(answer);
      std::vector<std::function<void()>> waiting;
      {
        std::lock_guard lock(questionsMutex);
        auto &question = questions[key];
        question.known = true;
        question.names = std::move(answer.names);
        waiting = std::move(question.waiting);
      }
      for (const auto &callback : waiting)
        callback();
      std::lock_guard lock(questionsMutex);
      questions[key].asking = false;
    });
  }

  // The provider's code runs on these threads, so a provider is not let go
  // while one is still asking it.
  // Waits for its questions to be answered, then forgets the answers.
  void stopAsking(const std::string &name) {
    std::vector<std::pair<std::string, std::thread>> threads;
    {
      std::lock_guard lock(questionsMutex);
      for (auto &[key, question] : questions)
        if (question.provider == name)
          threads.emplace_back(key, std::move(question.thread));
    }
    for (auto &[key, thread] : threads)
      if (thread.joinable())
        thread.join();
    std::lock_guard lock(questionsMutex);
    // Someone may have asked again meanwhile; that question stays.
    for (const auto &[key, thread] : threads)
      if (auto it = questions.find(key);
          it != questions.end() && !it->second.thread.joinable())
        questions.erase(it);
  }

  ~Impl() {
    for (auto &[key, question] : questions)
      if (question.thread.joinable())
        question.thread.join();
  }
};

PhAiServer::PhAiServer() : _impl(std::make_unique<Impl>()) {}

PhAiServer::~PhAiServer() = default;

bool PhAiServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhAiServer::finalize() {
  if (!_impl->initialized)
    return;
  std::vector<std::string> asked;
  {
    std::lock_guard lock(_impl->questionsMutex);
    for (const auto &[key, question] : _impl->questions)
      if (std::find(asked.begin(), asked.end(), question.provider) ==
          asked.end())
        asked.push_back(question.provider);
  }
  for (const auto &name : asked)
    _impl->stopAsking(name);
  _impl->providers.clear();
  _impl->providerOrder.clear();
  _impl->defaultProvider.clear();
  _impl->initialized = false;
}

void PhAiServer::registerProvider(
    const std::shared_ptr<PhAiProvider> &provider) {
  if (!provider)
    return;
  const std::string name = provider->name();
  if (name.empty() || _impl->providers.contains(name))
    return;
  _impl->providers[name] = provider;
  _impl->providerOrder.push_back(name);
  PhProvided::note("ai", name);
  if (_impl->defaultProvider.empty())
    _impl->defaultProvider = name;
}

void PhAiServer::unregisterProvider(const std::string &name) {
  _impl->stopAsking(name);
  _impl->providers.erase(name);
  std::erase(_impl->providerOrder, name);
  if (_impl->defaultProvider == name)
    _impl->defaultProvider =
        _impl->providerOrder.empty() ? std::string() : _impl->providerOrder[0];
}

bool PhAiServer::hasProvider(const std::string &name) const {
  return _impl->providers.contains(name);
}

std::shared_ptr<PhAiProvider>
PhAiServer::getProvider(const std::string &name) const {
  auto it = _impl->providers.find(name);
  return it == _impl->providers.end() ? nullptr : it->second;
}

std::vector<std::string> PhAiServer::getProviderNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &name : _impl->providerOrder)
    if (_impl->providers.contains(name))
      names.push_back(name);
  return names;
}

std::vector<std::string>
PhAiServer::knownModelNames(const std::string &name,
                            std::function<void()> whenKnown) const {
  auto it = _impl->providers.find(name);
  if (it == _impl->providers.end())
    return {};
  if (it->second->modelsAreLocal())
    return it->second->modelNames();
  std::lock_guard lock(_impl->questionsMutex);
  const std::string key = "models\n" + name;
  if (auto known = _impl->questions.find(key);
      known != _impl->questions.end() && known->second.known)
    return known->second.names;
  _impl->ask(
      key, name,
      [provider = it->second](Impl::Question &answer) {
        answer.names = provider->modelNames();
      },
      std::move(whenKnown));
  return {};
}

void PhAiServer::forgetModelNames(const std::string &name) {
  _impl->stopAsking(name);
}

void PhAiServer::setDefaultProvider(const std::string &name) {
  if (_impl->providers.contains(name))
    _impl->defaultProvider = name;
}

std::shared_ptr<PhAiProvider>
PhAiServer::getDefaultProvider(PhAiNeed need) const {
  if (auto chosen = getProvider(_impl->defaultProvider);
      chosen && chosen->can(need))
    return chosen;
  for (const auto &name : _impl->providerOrder)
    if (auto provider = getProvider(name); provider && provider->can(need))
      return provider;
  return nullptr;
}

std::shared_ptr<PhAiProvider>
PhAiServer::resolveProvider(const std::string &name, PhAiNeed need) const {
  return name.empty() ? getDefaultProvider(need) : getProvider(name);
}

PH_REGISTRATION {
  PhType<PhAiServer>("AiServer")
      .module("AI")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("hasProvider", &PhAiServer::hasProvider)
      .params({"name"})
      .method("getProviderNames", &PhAiServer::getProviderNames)
      .method("unregisterProvider", &PhAiServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true)
      .method("setDefaultProvider", &PhAiServer::setDefaultProvider)
      .params({"name"});
}
