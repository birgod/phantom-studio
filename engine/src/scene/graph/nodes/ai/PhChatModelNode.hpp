#pragma once

#include "ai/PhChatModel.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// A conversation model, wired into an LLM, Vision or Agent node's `model`. A
// plugin derives one per service (Claude, OpenAI, Llama, a CLI agent) and says
// what that service can be told as the node's own properties: the nodes that
// run it know none of them. One model can feed several nodes.
class PH_API PhChatModelNode : public PhGraphNode {
public:
  PhChatModelNode();

  // The model as the properties are now; null with `error` saying why. On
  // the graph thread; what it returns is used off it.
  virtual std::shared_ptr<PhChatModel> chatModel(std::string &error) const = 0;
};

// The input a node takes a model on.
PH_API PhChatModelNode *phWiredChatModel(const PhGraphNode &node,
                                         const std::string &input = "model");
// The model wired into `node`'s `model`, as set up now; null with `error`
// saying why (nothing is wired, or the model node's own reason). On the graph
// thread.
PH_API std::shared_ptr<PhChatModel> phTakeChatModel(const PhGraphNode &node,
                                                    std::string &error);

// A registered provider's model, asked with the settings held here: what a
// plugin's model node is unless its service needs more.
class PH_API PhProviderChatModelNode : public PhChatModelNode {
private:
  std::string _provider;
  PhChatSettings _settings;

public:
  explicit PhProviderChatModelNode(std::string provider);

  const std::string &provider() const { return _provider; }
  const std::string &model() const {
    return _settings.model;
  } // empty = default
  void setModel(const std::string &model);
  float temperature() const { return _settings.temperature; }
  void setTemperature(float temperature);
  int maxTokens() const { return _settings.maxTokens; } // 0 = the default
  void setMaxTokens(int maxTokens);

  // The provider's models, asked off the graph thread (a CLI takes seconds).
  std::string modelChoices() const;

  std::shared_ptr<PhChatModel> chatModel(std::string &error) const override;
};

// The model by name, with its dropdown, on a node type.
template <typename T> void phRegisterChatModelName(PhType<T> &type) {
  type.method("modelChoices",
              static_cast<std::string (T::*)() const>(&T::modelChoices))
      .meta(PhMeta::ReadOnly, true);
  type.property(
          "model", [](const T &n) { return n.model(); },
          [](T &n, const std::string &v) { n.setModel(v); })
      .meta("options_method", "modelChoices")
      .meta(PhMeta::Description,
            "The model to run, as the service names it. Default is the "
            "service's (its setting's).");
}

// How it is asked: temperature and the length of a reply, on a node type
// whose service takes them (an API's, not a CLI agent's).
template <typename T> void phRegisterChatSampling(PhType<T> &type) {
  type.property(
          "temperature", [](const T &n) { return n.temperature(); },
          [](T &n, float v) { n.setTemperature(v); })
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How freely it answers: lower is steadier, higher more varied.")
      .property(
          "maxTokens", [](const T &n) { return n.maxTokens(); },
          [](T &n, int v) { n.setMaxTokens(v); })
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "The longest reply in tokens; 0 is the service's default.");
}
