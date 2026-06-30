#pragma once

#include "PhApi.hpp"
#include "PhGraphPort.hpp"
#include "PhSceneObject.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>
#include <vector>

class PhGraphScene;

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

  PhGraphExecutionPolicy executionPolicy() const;
  void setExecutionPolicy(PhGraphExecutionPolicy policy);

  // Ports
  PhGraphPort *addInput(const std::string &name, std::string dataType = "any",
                        PhGraphPortKind kind = PhGraphPortKind::Data);
  PhGraphPort *addOutput(const std::string &name, std::string dataType = "any",
                         PhGraphPortKind kind = PhGraphPortKind::Data);
  PhGraphPort *addExecInput(const std::string &name);
  PhGraphPort *addExecOutput(const std::string &name);
  void addPort(std::shared_ptr<PhGraphPort> port);
  void removePort(PhGraphPort *port);
  std::shared_ptr<PhGraphPort> getPortShared(size_t index) const;
  std::vector<PhGraphPort *> getInputs() const;
  std::vector<PhGraphPort *> getOutputs() const;
  std::vector<PhGraphPort *> getAllPorts() const;
  PhGraphPort *findPort(const std::string &id) const;

  PhGraphScene *getGraph() const;
  void setGraph(PhGraphScene *graph);

  // Execution hook (foundation: no-op). Override to evaluate the node.
  virtual void process();
  virtual bool needsGraphTick() const;
};
