#include "scene/graph/nodes/scene/PhCallMethodNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhReflectionRpc.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/PhResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <exception>
#include <future>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace {

constexpr const char *kTrigger = "trigger";

struct Reply {
  bool ok = false;
  PhVariant value;
  std::string error;

  static Reply failed(std::string error) {
    return {false, PhVariant(), std::move(error)};
  }
};

using Arguments = std::map<std::string, PhVariant>; // by the input's name

std::string inputNameOf(const PhParameterInfo &parameter, size_t index) {
  if (parameter.name().empty())
    return "argument" + std::to_string(index + 1);
  return parameter.name() == kTrigger ? parameter.name() + "Value"
                                      : parameter.name();
}

// What the engine calls by itself: the lifecycle, what a script may implement,
// and what every object has only for a binding to reach the rest by.
std::set<std::string> enginesMethods(PhTypeInfo &type) {
  std::set<std::string> names;
  for (const PhTypeInfo *base :
       {PhTypeRegistry::getType<PhObject>(), PhTypeRegistry::getType<PhNode>()})
    for (const PhMethodInfo &method : base->methods())
      names.insert(method.name());
  for (const PhTypeInfo *each : type.lineage()) {
    for (const PhScriptHookInfo &hook : each->scriptHooks())
      names.insert(hook.signature.name());
    for (const PhMethodInfo &method : each->methods())
      if (method.meta(PhMeta::Internal))
        names.insert(method.name());
  }
  return names;
}

// What came back, as a wire carries it.
PhVariant resultOf(const PhMethodInfo &method, const PhVariant &value) {
  const PhTypeInfo *returned = method.returnType();
  if (const PhEnumInfo *names = returned ? returned->enumInfo() : nullptr;
      names && value.isInteger())
    return PhVariant(names->toString(value.toInteger()));
  if (!value.isObjectRef() && !value.isRawRef())
    return value;
  void *held = value.isRawRef() ? value.rawPtr() : value.objectRef().get();
  static const PhTypeInfo *const object = PhTypeRegistry::getType<PhObject>();
  const PhTypeInfo *type = PhTypeRegistry::findType(&value.typeInfo());
  if (held && type && type->isDerivedFrom(object))
    return PhVariant(static_cast<PhObject *>(type->castTo(held, object))->id());
  // Lent for the length of the call: it may be gone by the time it is read.
  return value.isRawRef() ? PhVariant() : value;
}

// On the thread `target` is touched on.
Reply callMethod(PhObject *target, const std::string &name,
                 const Arguments &given) {
  PhTypeInfo *type = target ? target->typeInfo() : nullptr;
  if (!type)
    return Reply::failed("the object is gone");
  void *self = dynamic_cast<void *>(target);
  PhMethodInfo *method = type->resolveMethod(name, self, &self);
  if (!method)
    return Reply::failed(type->name() + " has no method " + name);
  if (enginesMethods(*type).contains(name))
    return Reply::failed(name + " is called by the engine itself");

  const auto &parameters = method->parameters();
  std::vector<PhVariant> arguments;
  arguments.reserve(parameters.size());
  for (size_t i = 0; i < parameters.size(); ++i) {
    const std::string input = inputNameOf(parameters[i], i);
    const auto it = given.find(input);
    if (it == given.end() || !it->second.isValid()) {
      if (!parameters[i].hasDefaultValue())
        return Reply::failed(name + " needs a value for " + input);
      arguments.push_back(parameters[i].defaultValue());
      continue;
    }
    try {
      arguments.push_back(
          PhReflectionRpc::toArgument(it->second, parameters[i]));
    } catch (const PhJsonRpcPeer::Error &e) {
      return Reply::failed(input + ": " + e.message);
    } catch (const std::exception &e) {
      return Reply::failed(input + ": " + e.what());
    }
  }
  PhInvokeResult result = method->tryCall(self, arguments);
  if (!result.success)
    return Reply::failed(std::move(result.diagnostic));
  return {true, resultOf(*method, result.value), {}};
}

} // namespace

struct PhCallMethodNode::Impl {
  std::string targetId;
  PhRef<PhResource> asset;
  std::string method;

  PhGraphTriggerState trigger;
  // Calls asked for and not answered yet, oldest first.
  std::deque<std::future<Reply>> pending;
  std::string error;
  // The inputs of a method that is no longer the one, by name: with it back,
  // as an undo does, they are the same ones and their wires hold.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerInputs;

  // A promise whose call is dropped -- its scene closed -- is broken, which
  // `pending` hears.
  std::shared_ptr<std::promise<Reply>> ask() {
    auto promise = std::make_shared<std::promise<Reply>>();
    pending.push_back(promise->get_future());
    return promise;
  }
};

PhCallMethodNode::PhCallMethodNode() : _impl(std::make_unique<Impl>()) {
  setName("Call Method");
  // Every frame, for the reason Insert Row is: a trigger is taken with its own
  // frame's values, even while an answer is waited for.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput(kTrigger);
  addOutput("result", "any");
  addOutput("error", "string");
  addOutput("waiting", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

PhCallMethodNode::~PhCallMethodNode() = default;

const std::string &PhCallMethodNode::targetId() const {
  return _impl->targetId;
}
void PhCallMethodNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  _impl->targetId = id;
  syncArguments();
  notifyPropertyChanged("targetId");
}

PhRef<PhResource> PhCallMethodNode::asset() const {
  return _impl->asset.shared();
}
void PhCallMethodNode::setAsset(PhRef<PhResource> asset) {
  if (_impl->asset.shared() == asset.shared())
    return;
  _impl->asset = asset.shared();
  syncArguments();
  notifyPropertyChanged("asset");
}

const std::string &PhCallMethodNode::method() const { return _impl->method; }
void PhCallMethodNode::setMethod(const std::string &name) {
  if (_impl->method == name)
    return;
  _impl->method = name;
  syncArguments();
  notifyPropertyChanged("method");
}

PhTypeInfo *PhCallMethodNode::targetType() const {
  if (const auto asset = _impl->asset.shared())
    return asset->typeInfo();
  if (_impl->targetId.empty())
    return nullptr;
  if (const auto *ownerGraph = graph())
    if (const auto *object = ownerGraph->findObjectById(_impl->targetId))
      return object->typeInfo();
  // By what its scene published: the object is on another thread.
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  const auto runtime =
      scenes ? scenes->findRuntimeForObject(_impl->targetId) : nullptr;
  const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
  const auto *entry =
      directory ? directory->findObject(_impl->targetId) : nullptr;
  return entry ? PhTypeRegistry::findType(entry->typeName) : nullptr;
}

std::string PhCallMethodNode::methodOptions() const {
  PhTypeInfo *type = targetType();
  if (!type)
    return {};
  std::vector<std::string> names = type->allMethodNames();
  std::erase_if(names, [engines = enginesMethods(*type)](const auto &name) {
    // What a panel fills its lists with.
    return name.ends_with("Options") || engines.contains(name);
  });
  std::ranges::sort(names);
  std::string options;
  for (const std::string &name : names) {
    const PhMethodInfo *method = type->resolveMethod(name, nullptr, nullptr);
    std::string inputs;
    for (size_t i = 0; i < method->parameterCount(); ++i)
      inputs += (i > 0 ? ", " : "") + inputNameOf(method->parameters()[i], i);
    options += name + "\t" + name + "(" + inputs + ")\n";
  }
  return options;
}

void PhCallMethodNode::syncArguments(bool onlyAdd) {
  // While the target is not open there is nothing to go by: the inputs stay as
  // they were saved.
  PhTypeInfo *type = targetType();
  const PhMethodInfo *method =
      type ? type->resolveMethod(_impl->method, nullptr, nullptr) : nullptr;
  if (!method && !_impl->method.empty())
    return;

  // All of them, to be put back in the order of the parameters.
  if (!onlyAdd)
    for (auto *port : inputs())
      if (port->isData() && port->drivesProperty().empty())
        _impl->formerInputs[port->name()] = detachPort(port);

  for (size_t i = 0; method && i < method->parameterCount(); ++i) {
    const PhParameterInfo &parameter = method->parameters()[i];
    const std::string name = inputNameOf(parameter, i);
    if (findInput(name))
      continue;
    const std::string dataType =
        parameter.enumInfo() ? "any" : phPortDataTypeOf(parameter.type());
    PhGraphPort *port = nullptr;
    if (auto former = _impl->formerInputs.extract(name)) {
      port = former.mapped().get();
      addPort(std::move(former.mapped()));
      if (port->dataType() == dataType)
        continue;
      port->setDataType(dataType);
    } else {
      port = addInput(name, dataType);
    }
    // What its row shows is what it is called with.
    const PhVariant &fallback = parameter.defaultValue();
    if (parameter.hasDefaultValue() &&
        (fallback.isNumeric() || fallback.isBool() || fallback.isString()))
      port->setValue(fallback);
    else if (dataType == "number")
      port->setValue(0.0);
    else if (dataType == "bool")
      port->setValue(false);
    else if (dataType == "string")
      port->setValue(PhVariant(std::string()));
    else
      port->setValue(PhVariant());
  }
}

void PhCallMethodNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->pending.clear();
  _impl->error.clear();
  // What it calls may have been opened, or its script changed, since.
  syncArguments(/*onlyAdd=*/true);
}

void PhCallMethodNode::onStop() {
  _impl->pending.clear();
  PhGraphNode::onStop();
}

bool PhCallMethodNode::needsGraphTick() const {
  return !_impl->pending.empty();
}

std::string PhCallMethodNode::failureMessage() const { return _impl->error; }

void PhCallMethodNode::call() {
  const auto promise = _impl->ask();
  const auto asset = _impl->asset.shared();
  const std::string &id = _impl->targetId;
  if (!asset && id.empty())
    return promise->set_value(
        Reply::failed("nothing to call: choose an object or an asset"));
  if (_impl->method.empty())
    return promise->set_value(Reply::failed("no method: choose one"));

  Arguments arguments;
  for (const auto *port : inputs())
    if (port->isData() && port->drivesProperty().empty())
      arguments[port->name()] = port->value();

  if (asset) {
    PhEngine::instance().post(
        [promise, asset, method = _impl->method, arguments] {
          promise->set_value(callMethod(asset.get(), method, arguments));
        });
    return;
  }
  if (const auto *ownerGraph = graph())
    if (auto *object = ownerGraph->findObjectById(id))
      return promise->set_value(callMethod(object, _impl->method, arguments));

  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  const auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr;
  if (!runtime)
    return promise->set_value(
        Reply::failed("the object is in no scene that is open"));
  runtime->postTask([promise, id, method = _impl->method,
                     arguments](PhScene &scene) {
    promise->set_value(callMethod(scene.findObjectById(id), method, arguments));
  });
}

void PhCallMethodNode::process() {
  if (_impl->trigger.detect(findInput(kTrigger)->value()))
    call();

  // One a step, so that every answer is there with its own pulse.
  std::string fired;
  if (!_impl->pending.empty() &&
      _impl->pending.front().wait_for(std::chrono::seconds(0)) ==
          std::future_status::ready) {
    Reply reply;
    try {
      reply = _impl->pending.front().get();
    } catch (const std::future_error &) {
      reply = Reply::failed("its scene was closed before it was called");
    }
    _impl->pending.pop_front();
    _impl->error = reply.error;
    findOutput("result")->setValue(reply.value);
    fired = reply.ok ? "done" : "failed";
  }
  findOutput("error")->setValue(PhVariant(_impl->error));
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_impl->pending.size())));
  if (!fired.empty())
    trigger(fired);
}

PH_REGISTRATION {
  PhType<PhCallMethodNode>("CallMethodNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Calls a method of an object or an asset when triggered, with "
                "an input for each of its parameters.")
      .property("targetId", &PhCallMethodNode::targetId,
                &PhCallMethodNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The object to call, of this graph or of any open scene.")
      .property("asset", &PhCallMethodNode::asset, &PhCallMethodNode::setAsset)
      .meta(PhMeta::Description, "An asset to call instead of the object.")
      .property("method", &PhCallMethodNode::method,
                &PhCallMethodNode::setMethod)
      .meta(PhMeta::OptionsMethod, "methodOptions")
      .meta(PhMeta::Description, "What to call. Its parameters become inputs.")
      .method("methodOptions", &PhCallMethodNode::methodOptions)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The methods of what it calls that can be called, one per line.");
}
