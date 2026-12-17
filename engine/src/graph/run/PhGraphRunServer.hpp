#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "graph/run/PhGraphRunRecord.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

class PhGraphClaims;
class PhGraphLibrary;
class PhGraphNode;
class PhGraphPartNode;
class PhGraphRun;
class PhGraph;
class PhContainerNode;

// The graphs' files were read again: a graph that has one of them as a part
// brings that part up to date (PhGraph::refreshParts).
struct PhGraphsChangedEvent {
  uint64_t revision = 0; // PhGraphLibrary::revision now
};

// Runs node graphs that have an end, for whoever is not a graph: an assistant,
// a script, a webhook. Each run is an instance of the graph of its own, stepped
// to its end on a thread of this server's, so a hundred calls at once are a
// hundred graphs and no value of one is seen by another. A run cleans up
// before it ends, also when it is stopped.
//
// A graph is named by its scene asset: its id, or its path. It runs as its
// file is, read again when the file changes -- save the graph to have a call
// run the edit.
class PH_API PhGraphRunServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphRunServer();
  ~PhGraphRunServer() override;

  bool initialize() override;
  void finalize() override;

  // Puts a run in the queue and returns its id; getRun or finished() tell how
  // it went. `input` is an object of the Graph Input's values by name.
  // Any thread.
  std::string start(const std::string &graph, const PhVariant &input);
  // An event of `trigger` in the open `graph`, unsaved edits and all. On the
  // graph's thread.
  std::string startGraph(const PhGraph &graph, const PhGraphNode &trigger,
                         const PhVariant &event = {},
                         std::shared_ptr<PhGraphRunHandoff> handoff = {});
  // An earlier run of `graph` again, from the node the file calls `nodeId`:
  // the other nodes give what they gave in that run (PhGraphRunRequest::from).
  // Of the last few runs of each graph; one that cannot is a run that failed
  // saying why. On the graph's thread.
  std::string rerunGraph(const PhGraph &graph, const std::string &runId,
                         const std::string &nodeId);
  // The same, by the graph as its file is. Any thread.
  std::string rerun(const std::string &runId, const std::string &nodeId);
  // Asks the run to end; false when it has, or was never there.
  bool stop(const std::string &runId);

  // The project's graphs, for whoever is to choose one: {graph, name,
  // execution, description, inputs, outputs}. The engine's thread.
  std::vector<PhVariant> getGraphs() const;

  // One without an id when it is unknown, or forgotten since: the last few
  // hundred are kept.
  PhGraphRunInfo getRun(const std::string &runId) const;
  // The latest first, going on or over, those called from others too; of one
  // graph, by its asset or its own id, or of all.
  std::vector<PhGraphRunInfo> getRuns(const std::string &graph = {}) const;
  // What its nodes did, in order, those of a For Each's items after the
  // graph's own. Empty for a run older than the last few of
  // its graph (PhGraphRunSettings::history).
  std::vector<PhGraphRunStep> getSteps(const std::string &runId) const;
  // The Graph nodes that are a Graph now, wherever they are (open scenes,
  // runs): {id, name}, the name saying where ("Main › Pick"). By the Graph's
  // asset or its graph's id. Any thread.
  std::vector<PhVariant> getInstances(const std::string &graph) const;
  // What the nodes of the Graph node `instance` hold now, by what the
  // Graph's model calls them: {node id: {inputs, outputs}}, each by the pin's
  // name. Null when it is gone. Waits for the node's thread.
  PhVariant getInstanceValues(const std::string &instance) const;
  // A Graph node says which Graph it is now (its asset and its graph's id),
  // and where; none, with an empty asset.
  void setInstance(PhGraphPartNode &node, const std::string &assetId,
                   const std::string &graphId, const std::string &where);
  // Moves as a run starts, ends or is forgotten. Any thread.
  uint64_t revision() const;
  // On the run's thread, as it ends.
  PhSignal<PhGraphRunInfo> &finished();
  // On the engine's thread, as graphs' files are read again.
  PhSignal<PhGraphsChangedEvent> &graphsChanged();

  // Runs it here and now, holding this thread to its end: for one already
  // given to it (a node's worker, a run inside a run). ⚠️ Not the engine's
  // thread unless the graph was read already (hold).
  PhGraphRunInfo runHere(const std::string &graph, const PhVariant &input,
                         std::stop_token stop,
                         std::shared_ptr<PhGraphRun> outer = {});
  // Keeps the graph read, with what it draws on (a model) loaded, for as
  // long as what is returned is held; reads it soon when it is not.
  std::shared_ptr<void> hold(const std::string &graph);

  // Makes a graph asset of a group at `assetPath` (.asset), and a node that is
  // that graph of the group; its message is the asset's path, or why not.
  // Undo puts the group back; the asset stays. The engine's thread.
  PhDiagnostic extractGraph(PhContainerNode *group,
                            const std::string &assetPath);
  // Makes a copy of the graph a node is, for a version of its own, and the
  // node that copy.
  PhDiagnostic duplicateGraph(PhGraphPartNode *node,
                              const std::string &assetPath);

  // The graphs the project has, as their files have them.
  PhGraphLibrary &library();
  // What the started graphs going on have to themselves.
  PhGraphClaims &claims();

  // Every run stopped and every graph let go of: before what they are made
  // of goes (a project closing, plugins being unmapped). The engine's thread.
  void clear();
  // Reads what was asked for and lets go of what nothing uses. The engine's
  // update calls it.
  void update();
};
