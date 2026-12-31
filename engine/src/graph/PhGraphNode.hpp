#pragma once

#include "core/PhNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhTextTemplate.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhGraphContainer;
class PhGraphRun;
class PhGraphRunHandoff;
class PhGraph;
class PhContainerNode;
class PhTypeInfo;

// A declared type as the graph names it. The vocabulary is the graph's own
// ("number" covers every width of number, and a connection is allowed when the
// words match), so it is spelled here rather than in each language backend --
// which knows the declared type and nothing about pins.
//
// Anything unlisted is "any", which connects to everything: an annotation the
// graph has no word for should not stop a wire from being drawn.
PH_API std::string phPortDataTypeOf(const PhTypeInfo *type);

enum class PhGraphExecutionPolicy {
  EveryFrame,
  OnInputChanged,
  OnExecute,
  Manual,
};

// A node in a graph: owns typed input/output ports and carries an editor
// layout position. Concrete node kinds derive from this and add ports in their
// constructor; execution is performed through process().
class PH_API PhGraphNode : public PhNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphNode();
  explicit PhGraphNode(const std::string &name);
  ~PhGraphNode() override;

  PhGraphNode(const PhGraphNode &) = delete;
  PhGraphNode &operator=(const PhGraphNode &) = delete;
  PhGraphNode(PhGraphNode &&) = delete;
  PhGraphNode &operator=(PhGraphNode &&) = delete;

  // Editor layout (graph canvas coordinates).
  const PhVector2f &position() const;
  void setPosition(const PhVector2f &position);

  // Editor layout width; 0 means "use the editor default".
  float width() const;
  void setWidth(float width);

  // Editor layout: how much of the node the canvas draws. Collapsed is the
  // header alone, every wire meeting one IN and one OUT; with params hidden the
  // node shows its pins and leaves editing to the property panel. Both are
  // kept apart so expanding a collapsed node gives back the form it had.
  bool collapsed() const;
  void setCollapsed(bool collapsed);
  bool paramsVisible() const;
  void setParamsVisible(bool visible);

  // Editor layout: a live look at one pin's value under the node (a picture,
  // a waveform, a plot of a number). Closed, the editor reads nothing for it.
  // The pin is named -- an output by its name, an input as "in:<name>" (a
  // node may have both of one name); empty lets the editor pick the most
  // telling one.
  bool previewVisible() const;
  void setPreviewVisible(bool visible);
  const std::string &previewPort() const;
  void setPreviewPort(const std::string &port);

  PhGraphExecutionPolicy executionPolicy() const;
  void setExecutionPolicy(PhGraphExecutionPolicy policy);

  // Ports
  PhGraphPort *addInput(const std::string &name, std::string dataType = "any",
                        PhGraphPortKind kind = PhGraphPortKind::Data);
  PhGraphPort *addOutput(const std::string &name, std::string dataType = "any",
                         PhGraphPortKind kind = PhGraphPortKind::Data);
  PhGraphPort *addDataInput(const std::string &name,
                            const std::string &dataType = "any");
  PhGraphPort *addDataOutput(const std::string &name,
                             const std::string &dataType = "any");
  PhGraphPort *addExecInput(const std::string &name);
  PhGraphPort *addExecOutput(const std::string &name);
  void addPort(std::shared_ptr<PhGraphPort> port);
  void removePort(PhGraphPort *port);
  bool removePortByName(const std::string &name);
  // Remove a port but keep it alive (returns ownership). Used by undoable
  // interface edits so the same port — and its id — can be reattached.
  std::shared_ptr<PhGraphPort> detachPort(PhGraphPort *port);
  std::shared_ptr<PhGraphPort> getPortShared(size_t index) const;
  std::vector<PhGraphPort *> inputs() const;
  std::vector<PhGraphPort *> outputs() const;
  std::vector<PhGraphPort *> allPorts() const;
  size_t inputCount() const;
  size_t outputCount() const;
  size_t portCount() const;
  PhGraphPort *findPort(const std::string &id) const;
  PhGraphPort *findPortByName(const std::string &name) const;
  PhGraphPort *findInput(const std::string &name) const;
  PhGraphPort *findOutput(const std::string &name) const;

  PhGraph *graph() const;
  // The run it is a node of: of the part that runs apart it is in, or of the
  // graph. Null in one that just plays.
  std::shared_ptr<PhGraphRun> run() const;
  virtual void setGraph(PhGraph *graph);
  // Whether its graph is one that plays, rather than one that is made into a
  // shader (PhGraph::family), in which nothing starts or ends.
  bool isPlayed() const;

  // Owning group (null when the node lives directly in the graph root). Set by
  // the owning container; used for hierarchy navigation and breadcrumbs.
  PhContainerNode *parent() const;
  void setParent(PhContainerNode *parent);
  // Also when it is in a node that is another graph: that graph's file is
  // where it is changed.
  bool isLockedInHierarchy() const override;

  // Fire an exec output: whatever it is wired to runs next.
  //
  // What a C++ node kind does by hand -- put a rising pulse on the pin, which
  // is what the executor watches. Named rather than by index so a script can
  // say `trigger("done")`, and reflected so anything that can reach a node can
  // pulse it (the console, a test, the AI tools). From outside the graph's own
  // run the pulse is sent on at once, the way the Trigger button runs a node.
  //
  // False when there is no output pin of that name, or it carries data rather
  // than execution.
  bool trigger(const std::string &name);

  // Execution hook (foundation: no-op). Override to evaluate the node.
  virtual void process();
  virtual bool needsGraphTick() const;

  // Whether an event of this node starts a run of a OneShot graph: what such
  // a graph keeps listening while it plays (PhMeta::StartsRuns).
  bool startsRun() const;
  // What a node that startsRun() is to do with its events.
  enum class TriggerRole {
    Plays,      // the graph is not OneShot: fire as they come
    StartsRuns, // the open OneShot graph: a run for each (startRunFor)
    GivesEvent  // a run's instance: only the one startRun gives, no listening
  };
  TriggerRole triggerRole() const;
  // StartsRuns: a run of this graph for `event`. Its id; empty without the
  // server.
  std::string startRunFor(const PhVariant &event,
                          std::shared_ptr<PhGraphRunHandoff> handoff = {});
  // In a run's instance of the graph, the event that started it: puts what it
  // brought on the outputs and fires. `event` is what the node in the open
  // graph, or whoever asked for the run, gave.
  virtual void startRun(const PhVariant & /*event*/) {}
  // What went wrong, as its `failed` fires with nothing wired to it: the
  // reason the run gives.
  virtual std::string failureMessage() const;

protected:
  // The holes of the node's texts (PhTextTemplate, PhMeta::TextTemplate) as its
  // input pins: one per name, added as a name appears and dropped as the last
  // hole asking for it goes, its wire with it. A hole named like a pin the node
  // has anyway reads that one. Every setter of such a text calls it with all of
  // the node's.
  void syncHoles(const std::vector<std::string_view> &texts);
  // `text` with its holes filled from the pins. Graph thread.
  std::string filled(std::string_view text,
                     PhTextEncoding encoding = PhTextEncoding::None) const;
  // The text of a pin that may stand in for a property: the pin's when it
  // carries any, else `text` filled.
  std::string textOr(const std::string &input, std::string_view text,
                     PhTextEncoding encoding = PhTextEncoding::None) const;

  // Move this frame's values between the pins and the script's members.
  //
  // Two halves because the node kinds sit either side of different work:
  // process() does both around one call, while an async node fills the members
  // before launching a job and reads them back when it finishes -- which is
  // also the native contract ("snapshot inputs into members", "move results to
  // output ports").
  void syncScriptInputs();
  void syncScriptOutputs();

public:
  // The ports a bound script class declares become the node's ports. A port
  // that is already there under the same name and direction is kept, id and
  // connections included, so a reload that changes one member does not rewire
  // the graph.
  void onScriptClassChanged() override;

  // The container this node lives in -- the owning group's, or the graph root's
  // -- or null while the node belongs to neither. Where its connections are.
  PhGraphContainer *owningContainer() const;
  // The node wired into the input `input`, or null when nothing is.
  PhGraphNode *wiredInto(const std::string &input) const;

  // A property driven from the graph, the way a node's parameter is driven in
  // TouchDesigner: an input pin of the property's name, and while something
  // is wired into it, what arrives is written into the property -- read the
  // way Set Property reads it (an enum by name, a reference by id, a number
  // or a truth value from text). A long text made in a Text node, a value
  // worked out elsewhere. Unwired, the property is what was set by hand.
  //
  // Null when it is no writable property of this node, or a pin already has
  // the name. The pin is a port like any other: it is saved, and dropping it
  // (removePort / detachPort) stops the driving.
  PhGraphPort *exposeProperty(const std::string &property);
  // The pin that drives `property`, or null.
  PhGraphPort *propertyPin(const std::string &property) const;
  // Whether `property` can be given a pin: writable, and no pin of its name.
  bool canExposeProperty(const std::string &property) const;
  // Whether whoever works out a graph that is not played (isPlayed) writes them
  // into this node; only then can one have a pin there.
  virtual bool readsPropertyPins() const { return false; }
  // Writes into the driven properties what has newly arrived on their wired
  // pins. The executor calls it each time it brings the node its inputs.
  void applyPropertyPins();
};
