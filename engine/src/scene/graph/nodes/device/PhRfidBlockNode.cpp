#include "scene/graph/nodes/device/PhRfidBlockNode.hpp"

#include "device/rfid/PhRfidReader.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>

// ── Read ─────────────────────────────────────────────────────────────────

struct PhRfidBlockReadNode::Impl {
  int jobBlock = 0;
  int jobCount = 1;

  bool resultOk = false;
  std::string resultData;

  std::string data;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhRfidBlockReadNode::PhRfidBlockReadNode() : _impl(std::make_unique<Impl>()) {
  setName("RFID Block Read");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("read");
  addInput("block", "number");
  addInput("count", "number");
  addOutput("data", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRfidBlockReadNode::~PhRfidBlockReadNode() = default;

void PhRfidBlockReadNode::onAsyncReset() { _impl->data.clear(); }

bool PhRfidBlockReadNode::prepareJob() {
  auto ins = getInputs();
  if (!detectTrigger(ins.empty() ? PhVariant() : ins[0]->value()))
    return false;
  // The edge is consumed either way, so a trigger the node cannot act on has
  // to be answered. Silence would read as "still working".
  if (!snapshotAccess()) {
    ++_impl->failedPulse;
    return false;
  }
  _impl->jobBlock =
      ins.size() > 1 ? static_cast<int>(ins[1]->value().toInteger()) : 0;
  _impl->jobCount =
      ins.size() > 2 ? static_cast<int>(ins[2]->value().toInteger()) : 1;
  if (_impl->jobCount <= 0)
    _impl->jobCount = 1;
  return true;
}

void PhRfidBlockReadNode::runJob() {
  _impl->resultOk = false;
  _impl->resultData.clear();
  onReader([this](PhRfidReader &reader) {
    _impl->resultOk = reader.readBlocks(_impl->jobBlock, _impl->jobCount,
                                        snapshotKey(), _impl->resultData);
  });
}

void PhRfidBlockReadNode::publishResult() {
  _impl->data = _impl->resultData;
  if (_impl->resultOk)
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhRfidBlockReadNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->data));
  if (outs.size() > 1 && _impl->donePulse > 0)
    outs[1]->setValue(_impl->donePulse);
  if (outs.size() > 2 && _impl->failedPulse > 0)
    outs[2]->setValue(_impl->failedPulse);
}

// ── Write ────────────────────────────────────────────────────────────────

struct PhRfidBlockWriteNode::Impl {
  int jobBlock = 0;
  std::string jobData;

  bool resultOk = false;

  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhRfidBlockWriteNode::PhRfidBlockWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("RFID Block Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("write");
  addInput("block", "number");
  addInput("data", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRfidBlockWriteNode::~PhRfidBlockWriteNode() = default;

void PhRfidBlockWriteNode::onAsyncReset() { _impl->jobData.clear(); }

bool PhRfidBlockWriteNode::prepareJob() {
  auto ins = getInputs();
  if (!detectTrigger(ins.empty() ? PhVariant() : ins[0]->value()))
    return false;
  // The edge is consumed either way, so a trigger the node cannot act on has
  // to be answered. Silence would read as "still working".
  if (!snapshotAccess()) {
    ++_impl->failedPulse;
    return false;
  }
  _impl->jobBlock =
      ins.size() > 1 ? static_cast<int>(ins[1]->value().toInteger()) : 0;
  _impl->jobData = ins.size() > 2 ? ins[2]->value().toString() : std::string();
  return true;
}

void PhRfidBlockWriteNode::runJob() {
  _impl->resultOk = false;
  onReader([this](PhRfidReader &reader) {
    _impl->resultOk =
        reader.writeBlocks(_impl->jobBlock, _impl->jobData, snapshotKey());
  });
}

void PhRfidBlockWriteNode::publishResult() {
  if (_impl->resultOk)
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhRfidBlockWriteNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0 && _impl->donePulse > 0)
    outs[0]->setValue(_impl->donePulse);
  if (outs.size() > 1 && _impl->failedPulse > 0)
    outs[1]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhRfidBlockReadNode>("RfidBlockReadNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRfidAccessNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhRfidBlockWriteNode>("RfidBlockWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRfidAccessNode>()
      .type_meta(PhMeta::Category, "Device");
}
