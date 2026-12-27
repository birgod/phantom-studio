#include "ai/PhAiServer.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace {

PhProviderServer *providerServer() {
  return PhEngine::instance().findSubsystem<PhProviderServer>();
}

} // namespace

struct PhAiServer::Impl {
  bool initialized = false;
  uint64_t removedCallback = 0;

  // What a provider was asked off the calling thread -- its models, a model's
  // voices -- and what it answered.
  struct Question {
    std::string provider;
    bool known = false;
    bool asking = false; // a thread is out; it clears this as its last act
    std::vector<std::string> names;
    std::vector<std::function<void()>> waiting;
    std::stop_source stop; // of the question that is out
    std::thread thread;
  };
  mutable std::mutex questionsMutex;
  mutable std::unordered_map<std::string, Question> questions;

  // Asks `key` with `asker` on a thread of its own, unless one is out.
  // Called under questionsMutex.
  void ask(const std::string &key, const std::string &provider,
           std::function<void(Question &, std::stop_token)> asker,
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
    question.stop = {};
    question.thread = std::thread([this, key, asker = std::move(asker),
                                   stop = question.stop.get_token()] {
      Question answer;
      asker(answer, stop);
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
  // Ends its questions, waits for them, then forgets the answers.
  void stopAsking(const std::string &name) {
    std::vector<std::pair<std::string, std::thread>> threads;
    {
      std::lock_guard lock(questionsMutex);
      for (auto &[key, question] : questions)
        if (question.provider == name) {
          question.stop.request_stop();
          threads.emplace_back(key, std::move(question.thread));
        }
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
    for (auto &[key, question] : questions) {
      question.stop.request_stop();
      if (question.thread.joinable())
        question.thread.join();
    }
  }
};

PhAiServer::PhAiServer() : _impl(std::make_unique<Impl>()) {}

PhAiServer::~PhAiServer() = default;

bool PhAiServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  // A provider going (its plugin unloading) stops being asked first: the
  // question runs its code.
  if (auto *providers = providerServer())
    _impl->removedCallback =
        providers->removed().connect([this](const PhProviderRemovedEvent &e) {
          if (e.kind == PhAiProvider::kKind)
            _impl->stopAsking(e.name);
        });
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
  if (auto *providers = providerServer())
    providers->removed().disconnect(_impl->removedCallback);
  _impl->removedCallback = 0;
  _impl->initialized = false;
}

std::shared_ptr<PhAiProvider>
PhAiServer::findProvider(const std::string &name) const {
  auto *providers = providerServer();
  return providers ? providers->find<PhAiProvider>(name) : nullptr;
}

std::vector<std::string> PhAiServer::providerNames() const {
  auto *providers = providerServer();
  return providers ? providers->getNames(std::string(PhAiProvider::kKind))
                   : std::vector<std::string>{};
}

std::vector<std::string>
PhAiServer::knownModelNames(const std::string &name,
                            std::function<void()> whenKnown) const {
  const auto provider = findProvider(name);
  if (!provider)
    return {};
  if (provider->modelsAreLocal())
    return provider->modelNames();
  std::lock_guard lock(_impl->questionsMutex);
  const std::string key = "models\n" + name;
  if (auto known = _impl->questions.find(key);
      known != _impl->questions.end() && known->second.known)
    return known->second.names;
  _impl->ask(
      key, name,
      [provider](Impl::Question &answer, std::stop_token stop) {
        answer.names = provider->modelNames(std::move(stop));
      },
      std::move(whenKnown));
  return {};
}

void PhAiServer::forgetModelNames(const std::string &name) {
  _impl->stopAsking(name);
}

std::shared_ptr<PhAiProvider>
PhAiServer::findDefaultProvider(PhAiNeed need) const {
  auto *providers = providerServer();
  if (!providers)
    return nullptr;
  if (auto chosen = providers->choose<PhAiProvider>({});
      chosen && chosen->can(need))
    return chosen;
  for (const auto &provider : providers->all<PhAiProvider>())
    if (provider->can(need))
      return provider;
  return nullptr;
}

std::shared_ptr<PhAiProvider>
PhAiServer::resolveProvider(const std::string &name, PhAiNeed need) const {
  return name.empty() ? findDefaultProvider(need) : findProvider(name);
}

PH_REGISTRATION {
  PhType<PhAiServer>("AiServer")
      .module("AI")
      .base<PhSubsystem>()
      .method("providerNames", &PhAiServer::providerNames)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The AI providers there are (ProviderServer kind \"ai\"); "
            "ProviderServer.setDefault(\"ai\", name) picks the default.");
}
