#include "scene/graph/nodes/device/PhRfidNdefNode.hpp"

#include "device/rfid/PhRfidNdef.hpp"
#include "device/rfid/PhRfidReader.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>

namespace {

// NDEF here is the Type 2 layout, which is 4-byte pages. A Classic tag reaches
// its blocks through the block nodes; its NDEF needs the MAD sector decoded
// first, which is not done.
bool isType2(const PhRfidTag &tag) {
  return tag.layout.blockSize == 4 &&
         tag.layout.blockCount > phNdefType2UserPage;
}

} // namespace

// ── Read ─────────────────────────────────────────────────────────────────

struct PhRfidNdefReadNode::Impl {
  int jobBlockCount = 0;

  bool resultOk = false;
  PhNdefMessage resultMessage;

  std::string text;
  std::string uri;
  int records = 0;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhRfidNdefReadNode::PhRfidNdefReadNode() : _impl(std::make_unique<Impl>()) {
  setName("RFID NDEF Read");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("read");
  addOutput("text", "string");
  addOutput("uri", "string");
  addOutput("records", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRfidNdefReadNode::~PhRfidNdefReadNode() = default;

void PhRfidNdefReadNode::onAsyncReset() {
  _impl->text.clear();
  _impl->uri.clear();
  _impl->records = 0;
}

bool PhRfidNdefReadNode::prepareJob() {
  auto ins = getInputs();
  if (!detectTrigger(ins.empty() ? PhVariant() : ins[0]->value()))
    return false;
  // The edge is consumed either way, so a trigger the node cannot act on has
  // to be answered -- including "this card is not a Type 2 tag".
  if (!snapshotAccess() || !isType2(snapshotTag())) {
    ++_impl->failedPulse;
    return false;
  }
  _impl->jobBlockCount = snapshotTag().layout.blockCount;
  return true;
}

void PhRfidNdefReadNode::runJob() {
  _impl->resultOk = false;
  _impl->resultMessage = PhNdefMessage{};
  std::string memory;
  onReader([&](PhRfidReader &reader) {
    // From page 0: the capability container in page 3 is part of the answer to
    // "is this tag NDEF at all".
    reader.readBlocks(0, _impl->jobBlockCount, snapshotKey(), memory);
  });
  _impl->resultOk = phNdefParseType2(memory, _impl->resultMessage);
}

void PhRfidNdefReadNode::publishResult() {
  _impl->text.clear();
  _impl->uri.clear();
  _impl->records = static_cast<int>(_impl->resultMessage.records.size());
  for (const PhNdefRecord &record : _impl->resultMessage.records) {
    if (_impl->text.empty() && record.kind == PhNdefKind::Text)
      _impl->text = phNdefText(record);
    if (_impl->uri.empty() && record.kind == PhNdefKind::Uri)
      _impl->uri = phNdefUri(record);
  }
  if (_impl->resultOk)
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhRfidNdefReadNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->text));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->uri));
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(_impl->records));
  if (outs.size() > 3 && _impl->donePulse > 0)
    outs[3]->setValue(_impl->donePulse);
  if (outs.size() > 4 && _impl->failedPulse > 0)
    outs[4]->setValue(_impl->failedPulse);
}

// ── Write ────────────────────────────────────────────────────────────────

struct PhRfidNdefWriteNode::Impl {
  std::string language = "en";

  std::string jobPayload; // already padded to whole blocks
  bool jobFits = false;

  bool resultOk = false;

  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhRfidNdefWriteNode::PhRfidNdefWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("RFID NDEF Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("write");
  addInput("text", "string");
  addInput("uri", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRfidNdefWriteNode::~PhRfidNdefWriteNode() = default;

const std::string &PhRfidNdefWriteNode::language() const {
  return _impl->language;
}
void PhRfidNdefWriteNode::setLanguage(const std::string &language) {
  if (_impl->language == language)
    return;
  _impl->language = language;
  notifyPropertyChanged("language");
}

void PhRfidNdefWriteNode::onAsyncReset() { _impl->jobPayload.clear(); }

bool PhRfidNdefWriteNode::prepareJob() {
  auto ins = getInputs();
  if (!detectTrigger(ins.empty() ? PhVariant() : ins[0]->value()))
    return false;
  // The edge is consumed either way, so a trigger the node cannot act on has
  // to be answered -- including "this card is not a Type 2 tag".
  if (!snapshotAccess() || !isType2(snapshotTag())) {
    ++_impl->failedPulse;
    return false;
  }

  PhNdefMessage message;
  const std::string text = ins.size() > 1 ? ins[1]->value().toString() : "";
  const std::string uri = ins.size() > 2 ? ins[2]->value().toString() : "";
  if (!text.empty())
    message.records.push_back(phNdefMakeText(text, _impl->language));
  if (!uri.empty())
    message.records.push_back(phNdefMakeUri(uri));

  const PhRfidBlockLayout &layout = snapshotTag().layout;
  _impl->jobPayload = phNdefBuildType2(message);
  // Whole blocks: a card is written a block at a time, so the tail has to be
  // filled with something. Zero is the NULL TLV, which a reader skips.
  const size_t blockSize = static_cast<size_t>(layout.blockSize);
  if (const size_t tail = _impl->jobPayload.size() % blockSize; tail != 0)
    _impl->jobPayload.append(blockSize - tail, '\0');

  const size_t blocks = _impl->jobPayload.size() / blockSize;
  _impl->jobFits =
      phNdefType2UserPage + static_cast<int>(blocks) <= layout.blockCount;
  return true;
}

void PhRfidNdefWriteNode::runJob() {
  _impl->resultOk = false;
  if (!_impl->jobFits)
    return; // reported as a failure; the tag is left untouched
  onReader([this](PhRfidReader &reader) {
    _impl->resultOk = reader.writeBlocks(phNdefType2UserPage, _impl->jobPayload,
                                         snapshotKey());
  });
}

void PhRfidNdefWriteNode::publishResult() {
  if (_impl->resultOk)
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhRfidNdefWriteNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0 && _impl->donePulse > 0)
    outs[0]->setValue(_impl->donePulse);
  if (outs.size() > 1 && _impl->failedPulse > 0)
    outs[1]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhRfidNdefReadNode>("RfidNdefReadNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRfidAccessNode>()
      .type_meta(PhMeta::Category, "Device");
  PhType<PhRfidNdefWriteNode>("RfidNdefWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRfidAccessNode>()
      .type_meta(PhMeta::Category, "Device")
      .property(
          "language", [](const PhRfidNdefWriteNode &n) { return n.language(); },
          [](PhRfidNdefWriteNode &n, const std::string &v) {
            n.setLanguage(v);
          });
}
