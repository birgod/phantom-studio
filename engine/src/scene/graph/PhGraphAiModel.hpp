#pragma once

#include "PhAiChoices.hpp"
#include "PhAiModelResource.hpp"
#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhReflection.hpp"
#include <functional>
#include <string>

class PhGraphNode;

// The model a graph AI node runs, in the field that fits its provider: a
// model asset of the project when the provider runs files on this machine
// (Llama, Whisper) -- picked, dropped and followed like any other asset --
// and an API's model by name otherwise. Both are kept, so switching provider
// and back loses neither.
class PH_API PhGraphAiModel {
public:
  // Which of the provider's model lists it draws on.
  enum class List { Conversation, Transcription, VoiceDetector, Speech };

  // `need` resolves an unnamed provider (the default for it); a voice
  // detector's empty provider is the built-in one, which has no model.
  PhGraphAiModel(List list, PhAiNeed need) : _list(list), _need(need) {}

  std::string name;
  PhSharedRef<PhAiModelResource> asset;

  // "asset", "name", or "" (no model to choose): which field is shown.
  std::string field(const std::string &provider) const;
  // What a request names for this provider: the asset's id when it runs
  // files (empty = its default), the name otherwise.
  std::string request(const std::string &provider) const;

  // The dropdown of names; asks off the calling thread and has the node's
  // graph publish again once the answer is in.
  std::string nameChoices(const PhGraphNode &node,
                          const std::string &provider) const;
  // The model assets the provider can run, "\tDefault (...)" first.
  std::string assetChoices(const std::string &provider) const;

private:
  List _list;
  PhAiNeed _need;
};

// Has the graph `node` is in publish its directory again, from any thread:
// for a dropdown whose choices were asked for off the graph thread and have
// now come in.
PH_API std::function<void()> phGraphRepublisher(const PhGraphNode &node);

// A graph node's model dropdown for a provider's conversation models.
PH_API std::string phGraphModelChoices(const PhGraphNode &node,
                                       const std::string &provider,
                                       const std::string &current);

// Registers the model rows on a node type: `model` (a name) and `modelAsset`
// (an asset), one shown at a time by the hidden `modelField`. The node
// forwards these to its PhGraphAiModel; the setters are its own so they can
// say what changed.
template <typename T>
void phRegisterGraphAiModel(PhType<T> &type, const char *description) {
  type.method("modelChoices", &T::modelChoices)
      .meta(PhMeta::ReadOnly, true)
      .method("modelAssetChoices", &T::modelAssetChoices)
      .meta(PhMeta::ReadOnly, true)
      .readonly_property("modelField", &T::modelField)
      .meta(PhMeta::EditorVisible, false)
      .property("model", &T::model, &T::setModel)
      .meta("options_method", "modelChoices")
      .meta(PhMeta::EditorVisibleWhen, "modelField")
      .meta(PhMeta::EditorVisibleEquals, std::string("name"))
      .meta(PhMeta::Description, description)
      .property("modelAsset", &T::modelAsset, &T::setModelAsset)
      .meta("options_method", "modelAssetChoices")
      .meta(PhMeta::EditorVisibleWhen, "modelField")
      .meta(PhMeta::EditorVisibleEquals, std::string("asset"))
      .meta("label", std::string("model"))
      .meta(PhMeta::Description,
            "The model file this provider runs here: a model asset of the "
            "project, picked or dropped from the asset browser. Empty runs the "
            "default (the provider's setting, then the project's first).");
}

// The members phRegisterGraphAiModel registers, declared in a node's class.
#define PH_GRAPH_AI_MODEL_MEMBERS                                              \
  const std::string &model() const;                                            \
  void setModel(const std::string &model);                                     \
  PhSharedRef<PhAiModelResource> modelAsset() const;                           \
  void setModelAsset(PhSharedRef<PhAiModelResource> asset);                    \
  std::string modelField() const;                                              \
  std::string modelChoices() const;                                            \
  std::string modelAssetChoices() const;

// Their definitions, forwarding to `ACCESS` (the node's PhGraphAiModel) with
// `PROVIDER` the provider it names.
#define PH_GRAPH_AI_MODEL_DEFINE(T, ACCESS, PROVIDER)                          \
  const std::string &T::model() const { return ACCESS.name; }                  \
  void T::setModel(const std::string &model) {                                 \
    if (ACCESS.name == model)                                                  \
      return;                                                                  \
    ACCESS.name = model;                                                       \
    notifyPropertyChanged("model");                                            \
  }                                                                            \
  PhSharedRef<PhAiModelResource> T::modelAsset() const {                       \
    return ACCESS.asset;                                                       \
  }                                                                            \
  void T::setModelAsset(PhSharedRef<PhAiModelResource> asset) {                \
    if (ACCESS.asset.shared() == asset.shared())                               \
      return;                                                                  \
    ACCESS.asset = asset;                                                      \
    notifyPropertyChanged("modelAsset");                                       \
  }                                                                            \
  std::string T::modelField() const { return ACCESS.field(PROVIDER); }         \
  std::string T::modelChoices() const {                                        \
    return ACCESS.nameChoices(*this, PROVIDER);                                \
  }                                                                            \
  std::string T::modelAssetChoices() const {                                   \
    return ACCESS.assetChoices(PROVIDER);                                      \
  }
