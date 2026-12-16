#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

class PhChatModel;
#include <string>

// When an Agent runs.
enum class PhAgentRunMode {
  Trigger,  // when `trigger` fires
  Interval, // every `interval` seconds
  OnChange, // when an observation changes, at most every `interval` seconds
};

// What it remembers between runs.
enum class PhAgentMemory {
  Auto,         // Trigger keeps the conversation; the others start afresh
  Conversation, // every run continues the one before
  PerRun,       // every run starts afresh, from what it observes now
};

// What it may do in the engine beyond its own outputs and tools. A graph has
// no one to ask, so "asks" is not one of the choices.
enum class PhAgentToolAccess {
  None,     // only what is wired to it (observations, actions, agent tools)
  ReadOnly, // plus everything the engine's tools can look at
  Full,     // plus every edit they can make (each is still undoable)
};

// What happens to its actions when a run fails (an error, a timeout).
enum class PhAgentFailureAction { Hold, Reset };

// An agent in the graph: a model with tools that runs on its own, the way an
// n8n or Dify agent does, and that can also be a robot's brain. The model it
// thinks with is the one wired into `model` (a plugin's model node); with
// none wired, a run says so and fails.
//
// What it works with is wired to its `agent` output:
//   Observation  what it sees -- sensor values, camera frames, any value
//   Action       what it drives, through its set_outputs tool
//   Agent Tool   a piece of graph it can call, answered by a Tool Result
// and, with toolAccess, the engine's own tools (the MCP catalog).
//
// It runs on `trigger`, every `interval`, or when what it observes changes.
// A run is a full tool-use turn (a PhAgentSession) on a worker thread; the
// graph keeps running meanwhile, so actions it sets mid-run take effect at
// once. A run that is going on when the next is due is not stacked up: the
// next starts from what is observed then.
class PH_API PhAgentNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentNode();
  ~PhAgentNode() override;

  // Who it is: comes first in what the model is told, before how it is run.
  const std::string &instructions() const;
  void setInstructions(const std::string &instructions);
  PhAgentRunMode mode() const;
  void setMode(PhAgentRunMode mode);
  double interval() const; // seconds
  void setInterval(double seconds);
  PhAgentMemory memory() const;
  void setMemory(PhAgentMemory memory);
  PhAgentToolAccess toolAccess() const;
  void setToolAccess(PhAgentToolAccess access);
  int maxIterations() const;
  void setMaxIterations(int maxIterations);
  // Pictures a conversation that goes on keeps (the latest); 0 = all.
  int keptImages() const;
  void setKeptImages(int count);
  double timeout() const; // seconds a run may take; 0 = no limit
  void setTimeout(double seconds);
  PhAgentFailureAction onFailure() const;
  void setOnFailure(PhAgentFailureAction action);
  // A JSON Schema as text: the shape of its final answer, on `data`. Empty
  // for an answer in words.
  const std::string &schema() const;
  void setSchema(const std::string &schema);
  PhDiagnostic status() const;

  bool needsGraphTick() const override;

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
  void onStop() override;

private:
  void shapeAnswer(PhChatModel &model);
};
