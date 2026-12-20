#include "graph/nodes/signal/PhSignalScriptNode.hpp"

#include "PhEngine.hpp"
#include "audio/dsp/PhAudioNativeProcessor.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptDomain.hpp"
#include "scripting/PhScriptingLanguage.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <functional>

namespace {

// The api for a class, or an empty one. Asked fresh each time a chain is
// compiled: a rebuild is exactly when a script that has just finished
// compiling should start being heard.
PhAudioNativeProcessorApi apiFor(const std::string &language,
                                 const std::string &className) {
  if (className.empty())
    return {};
  auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!server)
    return {};

  const auto tryLanguage =
      [&](const std::string &name) -> PhAudioNativeProcessorApi {
    if (!server->languageCaps(name).realtimeSafe)
      return {};
    std::shared_ptr<PhScriptDomain> domain = server->domain(name);
    return domain ? domain->audioProcessorApi(className)
                  : PhAudioNativeProcessorApi{};
  };

  if (!language.empty())
    return tryLanguage(language);

  // No language named: whichever realtime-safe one has the class. There is
  // only ever one such backend today, and asking is cheaper than making a
  // person name it.
  for (const std::string &name : server->registeredLanguages()) {
    PhAudioNativeProcessorApi api = tryLanguage(name);
    if (api.isComplete())
      return api;
  }
  return {};
}

} // namespace

struct PhSignalScriptNode::Impl {
  std::string language;
  std::string className;
};

PhSignalScriptNode::PhSignalScriptNode() : _impl(std::make_unique<Impl>()) {
  setName("Signal Script");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
}

PhSignalScriptNode::~PhSignalScriptNode() = default;

const std::string &PhSignalScriptNode::language() const {
  return _impl->language;
}
void PhSignalScriptNode::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

const std::string &PhSignalScriptNode::className() const {
  return _impl->className;
}
void PhSignalScriptNode::setClassName(const std::string &className) {
  if (_impl->className == className)
    return;
  _impl->className = className;
  notifyPropertyChanged("className");
}

bool PhSignalScriptNode::isBound() const {
  return apiFor(_impl->language, _impl->className).isComplete();
}

std::unique_ptr<PhAudioProcessor>
PhSignalScriptNode::createProcessor(const PhAudioProcessSetup &) const {
  const PhAudioNativeProcessorApi api =
      apiFor(_impl->language, _impl->className);
  if (!api.isComplete())
    return nullptr; // nothing to run yet: the compiler passes the input along
  return std::make_unique<PhAudioNativeProcessor>(api);
}

uint64_t PhSignalScriptNode::processorSignature() const {
  // Which code runs, so it belongs in the signature. What it is set to would
  // be parameters, which a script declares for itself and which do not
  // rebuild anything.
  uint64_t seed = 14695981039346656037ull;
  for (unsigned char c : _impl->language)
    seed = (seed ^ c) * 1099511628211ull;
  for (unsigned char c : _impl->className)
    seed = (seed ^ c) * 1099511628211ull;
  return seed;
}

PH_REGISTRATION {
  PhType<PhSignalScriptNode>("SignalScriptNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .type_meta(PhMeta::LiveOnly)
      .property("language", &PhSignalScriptNode::language,
                &PhSignalScriptNode::setLanguage)
      .property("className", &PhSignalScriptNode::className,
                &PhSignalScriptNode::setClassName)
      .readonly_property("bound", &PhSignalScriptNode::isBound);
}
