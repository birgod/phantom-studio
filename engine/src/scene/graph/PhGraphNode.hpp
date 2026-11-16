#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneObject.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>
#include <string>
#include <vector>

class PhGraphContainer;
class PhGraphScene;
class PhGroupNode;

enum class PhGraphExecutionPolicy {
  EveryFrame,
  OnInputChanged,
  OnExecute,
  Manual,
};

// A node in a graph: owns typed input/output ports and carries an editor
// layout position. Concrete node kinds derive from this and add ports in their
// constructor; execution is performed through process().
class PH_API PhGraphNode : public PhSceneObject {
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
  std::vector<PhGraphPort *> getInputs() const;
  std::vector<PhGraphPort *> getOutputs() const;
  std::vector<PhGraphPort *> getAllPorts() const;
  size_t getInputCount() const;
  size_t getOutputCount() const;
  size_t getPortCount() const;
  PhGraphPort *findPort(const std::string &id) const;
  PhGraphPort *findPortByName(const std::string &name) const;
  PhGraphPort *findInput(const std::string &name) const;
  PhGraphPort *findOutput(const std::string &name) const;

  PhGraphScene *getGraph() const;
  virtual void setGraph(PhGraphScene *graph);

  // Owning group (null when the node lives directly in the graph root). Set by
  // the owning container; used for hierarchy navigation and breadcrumbs.
  PhGroupNode *getParent() const;
  void setParent(PhGroupNode *parent);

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

protected:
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
  // Writes into the driven properties what has newly arrived on their wired
  // pins. The executor calls it each time it brings the node its inputs.
  void applyPropertyPins();
};
