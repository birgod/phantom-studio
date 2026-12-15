#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhGraphAudioPreview;
class PhGraphNode;
class PhGraphPort;
class PhGraphConnection;
class PhGraphContainer;
class PhGraphRun;
struct PhGraphRunInfo;

// How a graph runs while it plays.
enum class PhGraphExecution {
  // One graph stepped every frame, its values the latest there are: sensors,
  // pictures, sound, robots, a show.
  Continuous,
  // Started, it runs to its end, stepped every frame meanwhile: grasp, drive
  // to the dock. A node of another graph, which starts it and can cancel it
  // (PhGraphTask). Open, it plays as a Continuous one does, and its Graph
  // Input's button starts it.
  Task,
  // A workflow: every event (a call, a mail, a press of a trigger) runs an
  // instance of the graph of its own, to its end. The graph that is open only
  // listens for events.
  PerEvent,
};

// A node-graph scene: a flat set of nodes linked by directed connections.
// Mirrors the Node + Serialization conventions of the 2D/3D scenes; rendering
// and editor interaction live outside the engine core.
class PH_API PhGraphScene : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphScene();
  ~PhGraphScene() override;

  PhGraphScene(const PhGraphScene &) = delete;
  PhGraphScene &operator=(const PhGraphScene &) = delete;
  PhGraphScene(PhGraphScene &&) = delete;
  PhGraphScene &operator=(PhGraphScene &&) = delete;

  // Root container (nodes/connections that live directly in the graph, not in
  // any group). Sub-graphs live inside PhGroupNode containers.
  PhGraphContainer &rootContainer();
  const PhGraphContainer &rootContainer() const;

  // Resolve the container for a group id (empty id = root). Returns null if the
  // id does not name a live group. Used by the editor to scope a view / edits
  // to the currently open sub-graph.
  PhGraphContainer *containerForGroup(const std::string &groupId);

  // Add / detach / remove a node in a given group (empty id = root). These
  // route through the owning host (scene or group) so lifecycle and graph /
  // parent wiring stay correct at every depth.
  PhGraphNode *addNodeToGroup(const std::string &groupId,
                              std::shared_ptr<PhGraphNode> node);
  std::shared_ptr<PhGraphNode> detachNodeFromGroup(const std::string &groupId,
                                                   PhGraphNode *node);
  void removeNodeFromGroup(const std::string &groupId, PhGraphNode *node);

  // Nodes at the root level (scene owns them).
  PhGraphNode *addNode(std::shared_ptr<PhGraphNode> node);
  PhGraphNode *createNode(const std::string &typeName);
  PhGraphNode *createNodeInGroup(const std::string &groupId,
                                 const std::string &typeName);
  std::shared_ptr<PhGraphNode> detachNode(PhGraphNode *node);
  void removeNode(PhGraphNode *node);
  std::vector<PhGraphNode *> getNodes() const;
  size_t getNodeCount() const;
  PhGraphNode *findNode(const std::string &id) const;
  // Recursive lookups across the whole group tree (ids are globally unique).
  PhGraphNode *findNodeRecursive(const std::string &id) const;
  PhGraphPort *findPort(const std::string &portId) const;
  std::vector<PhGraphNode *> getAllNodesRecursive() const;
  std::vector<PhGraphConnection *> getAllConnectionsRecursive() const;
  std::vector<std::string> getNodeTypeNames() const;
  std::vector<PhVariant> getNodeTypeCatalog() const;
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
  std::vector<PhGraphConnection *> getConnections() const;
  size_t getConnectionCount() const;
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

  PhGraphExecution execution() const;
  void setExecution(PhGraphExecution execution);

  // Makes this graph the instance of one run: it steps whole whatever
  // execution() says. Before it loads and starts.
  void beginRun(std::shared_ptr<PhGraphRun> run);
  // That run, or the one of an open Task that was started; null otherwise.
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
  // Starts this graph, a Task, while it plays and gives it `input`, an object
  // of its Graph Input's values. Why not, when it cannot; taskInfo() has it
  // too.
  std::string startTask(const PhVariant &input);
  // Ends it once it has cleaned up.
  void cancelTask();
  // How the open Task goes, or went.
  const PhGraphRunInfo &taskInfo() const;
  // What it gives now: PhGraphTask::outputs.
  PhVariant taskOutputs() const;

  // Evaluate nodes in dependency (topological) order.
  void process();
  // Runs the node now, with what it fires. One that starts runs, in a
  // PerEvent graph, starts one (PhGraphRunServer).
  void processNode(PhGraphNode *node);
  // Whether a Task, or a For Each, goes on in it.
  bool isAnyGoing() const;
  // Ends those, once they have cleaned up: they go on until then.
  void endGoing();

  // See PhGraphExecutor::readInputs / routePulses / startMoment.
  void readInputs(PhGraphNode &node);
  void routePulses(PhGraphNode &node);
  double startMoment();
  int64_t processUntilIdle(int64_t maxTicks = 64,
                           int64_t sleepMilliseconds = 1);

  // The recent waveform on an audio pin of a node whose preview is open
  // (PhGraphNode::previewVisible), recorded tick by tick while the scene
  // runs; null for any other pin. Read it on the scene's thread.
  const PhGraphAudioPreview *audioPreview(const std::string &portId) const;

  // Serialization helpers for scripting and tools.
  std::string dumpArchive(const std::string &format = "yaml") const;
  bool loadArchiveText(const std::string &text,
                       const std::string &format = "yaml");
  bool saveToFile(const std::string &path) const override;
  bool startAs(const std::string &starter) override;
  PhArchive saveArchive() const override;
  bool loadFromFile(const std::string &path) override;

  std::vector<PhObject *> collectObjects() const override;

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;

private:
  // Lets the Tasks going on clean up, while the graph steps on.
  void endTasks();
  // Queue this tick's audio for the open previews' waveforms, draw the next
  // `deltaTime` of each, and drop the waveforms of previews that have closed.
  void recordAudioPreviews(double deltaTime);
};
