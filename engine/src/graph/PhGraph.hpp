#pragma once

#include "core/PhNode.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class PhArchive;
class PhGraphAudioPreview;
class PhGraphConnection;
class PhGraphContainer;
class PhGraphNode;
class PhGraphPort;
class PhGraphRun;
class PhTypeInfo;
struct PhGraphRunInfo;
struct PhLinkEdit;
enum class PhGraphRunState;

// How a Graph Scene plays its graph. A Graph has none: whoever plays it
// decides (a Graph node's mode, a run).
enum class PhGraphExecution {
  // Stepped every frame, its values the latest there are: sensors, pictures,
  // sound, robots, a show.
  Continuous,
  // Every event (a call, a mail, a press of a trigger) runs an instance of the
  // graph of its own, to its end. The graph that is open only listens.
  OneShot,
};

// A graph: nodes linked by directed connections, and what steps them. Whoever
// holds one plays it as a node -- a Graph Scene, a Graph component, a run --
// and gives it the affinity its nodes take.
class PH_API PhGraph : public PhNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraph();
  ~PhGraph() override;

  PhGraph(const PhGraph &) = delete;
  PhGraph &operator=(const PhGraph &) = delete;
  PhGraph(PhGraph &&) = delete;
  PhGraph &operator=(PhGraph &&) = delete;

  // Root container (nodes/connections that live directly in the graph, not in
  // any group). Sub-graphs live inside PhContainerNode containers.
  PhGraphContainer &rootContainer();
  const PhGraphContainer &rootContainer() const;

  // Resolve the container for a group id (empty id = root). Returns null if the
  // id does not name a live group. Used by the editor to scope a view / edits
  // to the currently open sub-graph.
  PhGraphContainer *containerForGroup(const std::string &groupId);

  // Add / detach / remove a node in a given group (empty id = root). These
  // route through the owning host (graph or group) so lifecycle and graph /
  // parent wiring stay correct at every depth.
  PhGraphNode *addNodeToGroup(const std::string &groupId,
                              std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNodeFromGroup(const std::string &groupId,
                                                   PhGraphNode *node);
  void removeNodeFromGroup(const std::string &groupId, PhGraphNode *node);

  // Nodes at the root level (the graph owns them).
  PhGraphNode *addNode(std::shared_ptr<PhGraphNode> node);
  PhGraphNode *createNode(const std::string &typeName);
  PhGraphNode *createNodeInGroup(const std::string &groupId,
                                 const std::string &typeName);
  std::shared_ptr<PhGraphNode> detachNode(PhGraphNode *node);
  void removeNode(PhGraphNode *node);
  std::vector<PhGraphNode *> nodes() const;
  size_t nodeCount() const;
  PhGraphNode *findNode(const std::string &id) const;
  // Recursive lookups across the whole group tree (ids are globally unique).
  PhGraphNode *findNodeRecursive(const std::string &id) const;
  PhGraphPort *findPort(const std::string &portId) const;
  // A node or a port of it, at any depth, by id; null when none.
  PhObject *findObjectById(const std::string &id) const;
  std::vector<PhGraphNode *> allNodesRecursive() const;
  std::vector<PhGraphConnection *> allConnectionsRecursive() const;
  // The node kinds it can have (family).
  std::vector<std::string> nodeTypeNames() const;
  std::vector<PhVariant> nodeTypeCatalog() const;
  std::map<std::string, PhVariant>
  describeNodeType(const std::string &typeName) const;

  // Connections.
  bool canConnect(const PhGraphPort *from, const PhGraphPort *to) const;
  PhGraphConnection *connect(PhGraphPort *from, PhGraphPort *to);
  PhGraphConnection *connectByPortIds(const std::string &fromPortId,
                                      const std::string &toPortId);
  PhGraphConnection *connectByPortNames(PhGraphNode *fromNode,
                                        const std::string &fromPortName,
                                        PhGraphNode *toNode,
                                        const std::string &toPortName);
  PhGraphConnection *addConnection(std::shared_ptr<PhGraphConnection> conn);
  std::shared_ptr<PhGraphConnection> detachConnection(PhGraphConnection *conn);
  void removeConnection(PhGraphConnection *conn);
  std::vector<PhGraphConnection *> connections() const;
  size_t connectionCount() const;
  PhGraphConnection *findConnection(const std::string &id) const;
  std::vector<PhGraphConnection *>
  connectionsForNode(const PhGraphNode *node) const;

  // Port value helpers for scripting and tool automation.
  bool setPortValueById(const std::string &portId, PhVariant value);
  PhVariant getPortValueById(const std::string &portId) const;
  bool setInputValue(PhGraphNode *node, const std::string &portName,
                     PhVariant value);
  bool setInputValueByNodeId(const std::string &nodeId,
                             const std::string &portName, PhVariant value);
  bool setOutputValue(PhGraphNode *node, const std::string &portName,
                      PhVariant value);
  bool setOutputValueByNodeId(const std::string &nodeId,
                              const std::string &portName, PhVariant value);
  PhVariant getInputValue(PhGraphNode *node, const std::string &portName) const;
  PhVariant getInputValueByNodeId(const std::string &nodeId,
                                  const std::string &portName) const;
  PhVariant getOutputValue(PhGraphNode *node,
                           const std::string &portName) const;
  PhVariant getOutputValueByNodeId(const std::string &nodeId,
                                   const std::string &portName) const;

  // Re-resolve connection endpoints to live ports (after load).
  void rebindConnections();

  // The nodes it is made of (PhMeta::GraphFamily): empty for a graph that
  // plays, "shader" for one that is made into a shader. Whoever holds the graph
  // says so; it is no part of its file.
  const std::string &family() const;
  void setFamily(const std::string &family);
  // A family whose nodes it takes beside its own: a Scene Flow plays as any
  // graph does, and has states as well. Empty for none.
  const std::string &extraFamily() const;
  // `inside` is that of the nodes that go only into some of those
  // (PhContainerNode::contentsFamily); nodeTypeNames() has them as well.
  void setExtraFamily(const std::string &family,
                      const std::string &inside = {});
  // Whether a graph of `family` is made of nodes of this kind.
  static bool takesNode(const std::string &family, const PhTypeInfo &type);

  PhGraphExecution execution() const;
  void setExecution(PhGraphExecution execution);

  // A Graph's model, which is never played: running its Graph Input runs the
  // Graph instead, from `trial` with the input's sample.
  void setTrial(std::function<void(const PhVariant &input)> trial);
  // Whether it is a Graph's model (setTrial).
  bool isModel() const;

  // Makes this graph the instance of one run: it steps whole whatever
  // execution() says. Before it loads and starts.
  void beginRun(std::shared_ptr<PhGraphRun> run);
  // That run, or the one it is (beginSession); null otherwise.
  const std::shared_ptr<PhGraphRun> &run() const;
  // Whether nothing is left to do: no pulse waiting, no node at work.
  bool isIdle() const;
  // Whether a pulse is waiting for the next step.
  bool hasPulses() const;

  // Brings the nodes that are other graphs up to date with those graphs'
  // files. Put off to the next step when called from within one.
  void refreshParts();
  // See PhGraphExecutor::forgetPulses.
  void forgetPulses(const PhGraphPort *port);
  bool isStepping() const;
  // Starts this graph from its Graph Input, as a part that is started, and
  // gives it `input`, an object of the Graph Input's values: `run` is its
  // run, or one of its own. Why not, when it cannot; sessionInfo() has it too.
  std::string beginSession(const PhVariant &input,
                           std::shared_ptr<PhGraphRun> run = {});
  // Ends it as `state` once it has cleaned up.
  void endSession(PhGraphRunState state, const std::string &why = {});
  // How the run it is goes, or went.
  const PhGraphRunInfo &sessionInfo() const;
  // What it gives now: PhGraphSession::outputs.
  PhVariant sessionOutputs() const;

  // Evaluate nodes in dependency (topological) order.
  void process();
  // Runs the node now, with what it fires. One that starts runs, in a
  // OneShot graph, starts one (PhGraphRunServer).
  void processNode(PhGraphNode *node);
  // Whether a part that runs apart, or a For Each, goes on in it.
  bool isAnyGoing() const;
  // Ends those, once they have cleaned up: they go on until then.
  void endGoing();

  // See PhGraphExecutor::readInputs / routePulses / startMoment.
  static constexpr double kStartLead = 0.1; // seconds
  void readInputs(PhGraphNode &node);
  void routePulses(PhGraphNode &node);
  double startMoment();
  int64_t processUntilIdle(int64_t maxTicks = 64,
                           int64_t sleepMilliseconds = 1);

  // The recent waveform on an audio pin of a node whose preview is open
  // (PhGraphNode::previewVisible), recorded tick by tick while it plays; null
  // for any other pin. Read it on the graph's thread.
  const PhGraphAudioPreview *audioPreview(const std::string &portId) const;

  // Serialization helpers for scripting and tools.
  std::string dumpArchive(const std::string &format = "yaml") const;
  bool loadArchiveText(const std::string &text,
                       const std::string &format = "yaml");

  // Comes round to the graph's thread from any other, so what a node took in
  // off it is published; given by whoever holds the graph. Nothing until then.
  void setWake(std::function<void()> wake);
  const std::function<void()> &wake() const;

  // The nodes at every depth, for whoever lists the objects it holds.
  std::vector<PhObject *> collectObjects() const;

  // Works out the expressions on its nodes (PhObjectExpressions) without
  // changing anything but what is linked, for the editor to show while it
  // stands still; and the rest of what PhScene has of these.
  void previewExpressions();
  bool settleLinks(bool ifOthersChanged = false);
  std::vector<PhLinkEdit> takeLinkEdits();

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  // Ends what goes on and steps until it has cleaned up, at the pace of a
  // frame.
  void endGoingAndWait();
  // Queue this tick's audio for the open previews' waveforms, draw the next
  // `deltaTime` of each, and drop the waveforms of previews that have closed.
  void recordAudioPreviews(double deltaTime);
};
