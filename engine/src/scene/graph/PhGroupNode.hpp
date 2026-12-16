#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>
#include <string>
#include <vector>

class PhGraphInterfaceNode;
class PhGraphConnection;

// One entry of a group's exposed interface. Each slot ties an external port on
// the group node (what the parent graph sees) to a mirrored proxy port on one
// of the group's interior anchor nodes (what internal nodes wire to). The two
// faces carry the same signal; the executor splices the boundary at flatten
// time so data/exec flow straight through.
struct PhGraphInterfaceSlot {
  std::string id;
  std::string name;
  std::string dataType = "any";
  PhGraphPortKind kind = PhGraphPortKind::Data;
  PhGraphPortDirection direction = PhGraphPortDirection::Input;
  std::string externalPortId; // port on the group node
  std::string proxyPortId;    // port on the interior anchor node
};

// A node that contains a nested sub-graph (TouchDesigner COMP / Blender node
// group). It owns its own nodes and connections plus two interior anchors that
// expose the group's inputs and outputs. Execution is transparent: the graph is
// flattened across group boundaries, so a group is purely an editing, display
// and reuse unit.
class PH_API PhGroupNode : public PhGraphNode {
public:
  PhGroupNode();
  explicit PhGroupNode(const std::string &name);
  ~PhGroupNode() override;

  // Propagate the owning graph to descendants (getGraph() is the root scene
  // for nodes at any depth).
  void setGraph(PhGraphScene *graph) override;

  // Sub-graph contents.
  PhGraphContainer &container();
  const PhGraphContainer &container() const;

  // Child nodes (owned by the internal container). These wrappers drive
  // lifecycle and graph/parent wiring the same way PhGraphScene does at root.
  PhGraphNode *addNode(std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNode(PhGraphNode *node);
  void removeNode(PhGraphNode *node);

  // Interior anchors (always present). Input anchor exposes group inputs as
  // output pins; output anchor exposes group outputs as input pins.
  PhGraphInterfaceNode *inputAnchor() const;
  PhGraphInterfaceNode *outputAnchor() const;

  // Interface slots. Adding a slot creates the external port on the group node
  // and the mirrored proxy port on the matching anchor. Returns the slot id.
  const std::vector<PhGraphInterfaceSlot> &interfaceSlots() const;
  std::string addSlot(PhGraphPortDirection direction, const std::string &name,
                      std::string dataType = "any",
                      PhGraphPortKind kind = PhGraphPortKind::Data);
  void removeSlot(const std::string &slotId);
  void renameSlot(const std::string &slotId, const std::string &name);
  // Change a slot's data type, updating both the external and proxy ports.
  void retypeSlot(const std::string &slotId, const std::string &dataType);
  // Change a slot's kind (Data <-> Exec) on both faces. Incident connections
  // become cross-kind and are the caller's responsibility to drop/restore.
  void setSlotKind(const std::string &slotId, PhGraphPortKind kind);
  // The slot's face inside the group.
  PhGraphPort *proxyPort(const PhGraphInterfaceSlot &slot) const;
  // What an input the parent gives nothing is inside; nothing to leave what
  // reads it with what it has.
  virtual PhVariant slotFallback(const PhGraphInterfaceSlot & /*slot*/) const {
    return {};
  }
  // A Graph Input or Output in it changed what it declares.
  virtual void contentsDeclared() {}
  // Whether the sub-graph is this node's own, saved and edited with it.
  virtual bool ownsContents() const { return true; }
  // Whether the sub-graph steps on its own when this node is run, rather than
  // as if it were spliced into the graph around it.
  virtual bool runsApart() const { return false; }
  // The innermost one around `node` that does; null when the node steps with
  // its graph.
  static PhGroupNode *apartAround(const PhGraphNode &node);
  // Of one that runs apart: whether it is under way, its clean-up included, and
  // to end it, once what goes on in it has cleaned up.
  virtual bool isGoing() const { return false; }
  virtual void cancel() {}
  const PhGraphInterfaceSlot *findSlot(const std::string &slotId) const;
  const PhGraphInterfaceSlot *slotForPort(const std::string &portId) const;

  // Restore a slot record verbatim during load (ports are rebuilt separately
  // from the archive; this only re-registers the external/proxy pairing).
  void restoreSlot(const PhGraphInterfaceSlot &slot);
  // Remove only the slot record, leaving the ports untouched. Used by undoable
  // interface edits that detach and keep the ports alive themselves.
  void eraseSlotRecord(const std::string &slotId);
  // Detach every child node (used by the loader before repopulating).
  void clearContents();

  // Re-bind anchors and slot faces to live ports after a load (ids are stable).
  virtual void rebindInterface();

  void process() override; // no-op; groups do not execute

protected:
  // Its inner nodes.
  size_t drivenCount() const override;
  PhSceneObject *drivenAt(size_t index) const override;
  void ensureAnchors();
  void clearSlots();
  // Takes the sub-graph out as it is, loaded: letGo() ends it. What replaces
  // it in between keeps the resources both use from being let go of.
  std::vector<std::shared_ptr<PhGraphNode>> takeContents();
  static void letGo(std::vector<std::shared_ptr<PhGraphNode>> contents);

private:
  PhGraphInterfaceNode *anchorFor(PhGraphPortDirection direction) const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
