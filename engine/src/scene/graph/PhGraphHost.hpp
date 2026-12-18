#pragma once

#include "graph/PhGraphPlayer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneNode.hpp"

#include <string>

// A component that is a graph: the same for each kind of scene, on that
// kind's component base.
template <typename Base> class PhGraphHost : public Base {
public:
  using Base::Base;

  const std::string &graph() const { return _player.graph(); }
  PhGraphMode mode() const { return _player.mode(); }
  void setMode(PhGraphMode mode) {
    _player.setMode(mode);
    this->notifyPropertyChanged("mode");
  }
  void setGraph(const std::string &graph) {
    _player.setGraph(graph);
    this->notifyPropertyChanged("graph");
  }
  std::string graphOptions() const { return PhGraphPlayer::choices(); }
  const PhVariant &inputs() const { return _player.inputs(); }
  void setInputs(const PhVariant &inputs) {
    _player.setInputs(inputs);
    this->notifyPropertyChanged("inputs");
  }
  void setInput(const std::string &name, const PhVariant &value) {
    _player.setInput(name, value);
    this->notifyPropertyChanged("inputs");
  }
  bool startsWithScene() const { return _startsWithScene; }
  void setStartsWithScene(bool starts) {
    _startsWithScene = starts;
    this->notifyPropertyChanged("startWithScene");
  }

  PhVariant parameters() const { return _player.parameters(); }
  PhVariant outputs() const { return _player.outputs(); }
  PhVariant output(const std::string &name) const {
    return _player.output(name);
  }
  bool running() const { return _player.isRunning(); }
  std::string error() const { return _player.error(); }
  PhDiagnostic status() const { return _player.status(); }

  void start() { _player.start(); }
  void cancel() { _player.cancel(); }
  void pulse(const std::string &input) { _player.pulse(input); }
  PhSignal<PhGraphRunInfo> &finished() { return _player.finished(); }

  // A change to the graph's file reaches it while the scene stands still too.
  void onUpdateContent() override {
    Base::onUpdateContent();
    _player.refresh();
  }
  void onLoad() override {
    Base::onLoad();
    _player.load();
  }
  void onUnload() override {
    _player.unload();
    Base::onUnload();
  }
  void onStart() override {
    Base::onStart();
    _started = true;
    play();
  }
  void onStop() override {
    _started = false;
    _player.stop();
    Base::onStop();
  }
  void onUpdate(double deltaTime) override {
    Base::onUpdate(deltaTime);
    _player.step(deltaTime);
  }
  // Switched off, it is not stepped: what goes on ends now, cleaned up.
  void onActiveInHierarchyChanged(bool active) override {
    Base::onActiveInHierarchyChanged(active);
    _active = active;
    if (!_started)
      return;
    if (active)
      play();
    else
      _player.stop();
  }

protected:
  void onOwnerChanged() override {
    Base::onOwnerChanged();
    const auto *node = this->ownerNode();
    _player.setSelf(node ? node->id() : std::string());
  }

private:
  void play() {
    if (!_active)
      return;
    _player.play(_startsWithScene);
  }

  PhGraphPlayer _player;
  bool _startsWithScene = true;
  bool _started = false;
  bool _active = true;
};

// What it has in common, on the type of one kind.
template <typename T> void phRegisterGraphHost(PhType<T> &type) {
  type.type_meta(PhMeta::NodePreset, "Graph")
      .type_meta(PhMeta::PresetCategory, "Logic")
      .type_meta(PhMeta::Description,
                 "A Graph of the project on this node. Started, it runs to "
                 "the end of its Graph Output each time it is started; "
                 "Always, it runs while the scene plays.")
      .property(
          "graph", [](const T &c) { return c.graph(); },
          [](T &c, const std::string &v) { c.setGraph(v); })
      .meta(PhMeta::OptionsMethod, "graphOptions")
      .meta(PhMeta::NewAsset, "GraphResource")
      .meta(PhMeta::Description, "The Graph this component is.")
      .property(
          "mode", [](const T &c) { return static_cast<int>(c.mode()); },
          [](T &c, int v) { c.setMode(static_cast<PhGraphMode>(v)); })
      .meta(PhMeta::Enum, "GraphMode")
      .meta(PhMeta::Description,
            "Started: `start` runs the Graph until its Graph Output "
            "finishes, and `cancel` ends it. Always: it runs from `start` "
            "until `cancel`, stepped every frame.")
      .property(
          "startWithScene", [](const T &c) { return c.startsWithScene(); },
          [](T &c, bool v) { c.setStartsWithScene(v); })
      .meta(PhMeta::Description,
            "Start as the scene starts to play; otherwise `start` does.")
      .property(
          "inputs", [](const T &c) { return c.inputs(); },
          [](T &c, const PhVariant &v) { c.setInputs(v); })
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "What the graph is given: an object by the names of its inputs. "
            "One left out has the graph's own default, and a `node` input is "
            "this component's node.")
      .readonly_property("parameters",
                         [](const T &c) { return c.parameters(); })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What the graph takes: a list of {name, type, description, "
            "default}.")
      .readonly_property("running", [](const T &c) { return c.running(); })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Whether it runs, a started one's clean-up included.")
      .readonly_property("outputs", [](const T &c) { return c.outputs(); })
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What the graph gives now, by the names of its outputs.")
      .readonly_property("error", [](const T &c) { return c.error(); })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Why it failed, until it is started again.")
      .readonly_property("status", [](const T &c) { return c.status(); })
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Whether the graph is there, and whole.")
      .signal("finished", &T::finished)
      .method("graphOptions", &T::graphOptions)
      .meta(PhMeta::ReadOnly, true)
      .method("start", &T::start)
      .meta(PhMeta::ComponentAction, "Start")
      .meta(PhMeta::Description,
            "Start the graph while the scene plays. One that has an end "
            "signals `finished` with how it went.")
      .method("cancel", &T::cancel)
      .meta(PhMeta::ComponentAction, "Cancel")
      .meta(PhMeta::Description,
            "End it: a started one once it has cleaned up, which "
            "`finished` tells.")
      .method("setInput", &T::setInput)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Give one input; no value is the graph's own default again.")
      .method("output", &T::output)
      .params({"name"})
      .meta(PhMeta::ReadOnly, true)
      .method("pulse", &T::pulse)
      .params({"input"})
      .meta(PhMeta::Description, "Fire an input of the graph that is a pulse.");
}
