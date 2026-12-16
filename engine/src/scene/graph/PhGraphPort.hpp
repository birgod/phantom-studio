#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhGraphNode;

enum class PhGraphPortDirection { Input, Output };
enum class PhGraphPortKind { Data, Exec };

// A typed connection point on a node. Identity (PhObject id) is stable across
// save/load so connections can reference ports by id.
class PH_API PhGraphPort : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGraphPort();
  PhGraphPort(const std::string &name, PhGraphPortDirection direction,
              std::string dataType = "any");
  ~PhGraphPort() override;

  PhGraphPort(const PhGraphPort &) = delete;
  PhGraphPort &operator=(const PhGraphPort &) = delete;
  PhGraphPort(PhGraphPort &&) = delete;
  PhGraphPort &operator=(PhGraphPort &&) = delete;

  PhGraphPortDirection direction() const;
  void setDirection(PhGraphPortDirection direction);
  bool isInput() const;
  bool isOutput() const;

  const std::string &dataType() const;
  void setDataType(const std::string &dataType);

  PhGraphPortKind kind() const;
  void setKind(PhGraphPortKind kind);
  bool isData() const;
  bool isExec() const;

  // Whether an input accepts multiple incoming connections. Single-value
  // inputs (the default) keep only the most recent connection.
  bool allowsMultipleConnections() const;
  void setAllowsMultipleConnections(bool allows);

  PhGraphNode *getNode() const;
  void setNode(PhGraphNode *node);

  // The property of its node this input drives (PhGraphNode::exposeProperty),
  // or empty for a pin of the node's own.
  const std::string &drivesProperty() const;
  void setDrivesProperty(const std::string &property);

  // Transient dataflow value (carried during process(); not serialized).
  const PhVariant &value() const;
  void setValue(PhVariant value);
  // An execution pulse arriving. The pin then holds how many it has had, so
  // each is a new value: the sources' own counts would not do, as two of them
  // send the same number and one that starts over repeats it.
  void receivePulse();
  // Forgets its value as no change: an output a node fires by counting, which
  // counts from 0 again once started over, then fires on its first count.
  void forgetPulses();
  uint64_t revision() const;
};
