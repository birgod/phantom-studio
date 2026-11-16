#include "scene/graph/nodes/os/PhSharedMemoryNodes.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "os/PhSharedMemory.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cstring>

namespace {

// How often to look for a block that is not there yet, and how long a reader
// waits with nothing new before it opens the name again (a writer that went
// and came back has a new block by it).
constexpr int64_t kRetryNs = 1'000'000'000;
constexpr int64_t kStaleNs = 2'000'000'000;
constexpr int kLargest = 1 << 30;

} // namespace

// ── Write ───────────────────────────────────────────────────────────────────

struct PhSharedMemoryWriteNode::Impl {
  std::string name = "phantom";
  int size = 1 << 20;
  bool header = true;
  std::unique_ptr<PhSharedMemory> memory;
  bool stale = true;
  int64_t lastTryNs = 0;
};

PhSharedMemoryWriteNode::PhSharedMemoryWriteNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Shared Memory Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addExecInput("write");
  addInput("data", "string");
  addOutput("success", "bool");
  addOutput("error", "string");
  addExecOutput("written");
  addExecOutput("failed");
}

PhSharedMemoryWriteNode::~PhSharedMemoryWriteNode() = default;

const std::string &PhSharedMemoryWriteNode::getMemoryName() const {
  return _impl->name;
}
void PhSharedMemoryWriteNode::setMemoryName(const std::string &name) {
  if (_impl->name == name)
    return;
  _impl->name = name;
  _impl->stale = true;
  notifyPropertyChanged("memoryName");
}
int PhSharedMemoryWriteNode::getSize() const { return _impl->size; }
void PhSharedMemoryWriteNode::setSize(int bytes) {
  bytes = std::clamp(bytes, 64, kLargest);
  if (_impl->size == bytes)
    return;
  _impl->size = bytes;
  _impl->stale = true;
  notifyPropertyChanged("size");
}
bool PhSharedMemoryWriteNode::getHeader() const { return _impl->header; }
void PhSharedMemoryWriteNode::setHeader(bool header) {
  _impl->header = header;
  notifyPropertyChanged("header");
}

void PhSharedMemoryWriteNode::onStart() {
  _impl->stale = true;
  _impl->lastTryNs = 0;
}

void PhSharedMemoryWriteNode::onStop() { _impl->memory.reset(); }

void PhSharedMemoryWriteNode::process() {
  const auto fail = [&](const std::string &why) {
    findOutput("success")->setValue(false);
    findOutput("error")->setValue(why);
    trigger("failed");
  };
  if (_impl->stale) {
    // Not again and again within a second, for a name that cannot be made.
    const int64_t now = PhFrameStamp::now();
    if (!_impl->memory && _impl->lastTryNs && now - _impl->lastTryNs < kRetryNs)
      return;
    _impl->lastTryNs = now;
    _impl->memory.reset();
    std::string why;
    _impl->memory = PhSharedMemory::create(
        _impl->name, static_cast<size_t>(_impl->size), &why);
    if (!_impl->memory) {
      PH_LOG_WARN("Shared Memory Write '{}': {}", _impl->name, why);
      fail(why);
      return;
    }
    _impl->stale = false;
  }
  const std::string bytes = findInput("data")->value().toString();
  bool ok;
  if (_impl->header) {
    ok = _impl->memory->writeMessage(bytes, PhFrameStamp::now());
  } else {
    ok = bytes.size() <= _impl->memory->size();
    if (ok)
      std::memcpy(_impl->memory->data(), bytes.data(), bytes.size());
  }
  if (!ok) {
    fail("The data (" + std::to_string(bytes.size()) +
         " bytes) does not fit in the block");
    return;
  }
  findOutput("success")->setValue(true);
  findOutput("error")->setValue(std::string());
  trigger("written");
}

// ── Read ────────────────────────────────────────────────────────────────────

struct PhSharedMemoryReadNode::Impl {
  std::string name = "phantom";
  std::unique_ptr<PhSharedMemory> memory;
  uint64_t sequence = 0;
  int64_t lastTryNs = 0;
  int64_t lastNewNs = 0;
};

PhSharedMemoryReadNode::PhSharedMemoryReadNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Shared Memory Read");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("data", "string");
  addOutput("sequence", "number");
  addOutput("open", "bool");
  addExecOutput("received");
}

PhSharedMemoryReadNode::~PhSharedMemoryReadNode() = default;

const std::string &PhSharedMemoryReadNode::getMemoryName() const {
  return _impl->name;
}
void PhSharedMemoryReadNode::setMemoryName(const std::string &name) {
  if (_impl->name == name)
    return;
  _impl->name = name;
  _impl->memory.reset();
  _impl->lastTryNs = 0;
  notifyPropertyChanged("memoryName");
}

void PhSharedMemoryReadNode::onStart() {
  _impl->sequence = 0;
  _impl->lastTryNs = 0;
}

void PhSharedMemoryReadNode::onStop() { _impl->memory.reset(); }

void PhSharedMemoryReadNode::process() {
  const int64_t now = PhFrameStamp::now();
  if (_impl->memory && _impl->lastNewNs && now - _impl->lastNewNs > kStaleNs &&
      now - _impl->lastTryNs > kStaleNs) {
    // Quiet for a while: the name may be another block by now.
    _impl->memory.reset();
    _impl->lastTryNs = 0;
  }
  if (!_impl->memory) {
    if (_impl->lastTryNs && now - _impl->lastTryNs < kRetryNs) {
      findOutput("open")->setValue(false);
      return;
    }
    _impl->lastTryNs = now;
    _impl->memory = PhSharedMemory::open(_impl->name);
    _impl->lastNewNs = now;
  }
  findOutput("open")->setValue(_impl->memory != nullptr);
  if (!_impl->memory)
    return;
  auto message = _impl->memory->readMessage(_impl->sequence);
  if (!message)
    return;
  _impl->sequence = message->sequence;
  _impl->lastNewNs = now;
  findOutput("sequence")->setValue(static_cast<double>(message->sequence));
  findOutput("data")->setValue(std::move(message->bytes));
  trigger("received");
}

PH_REGISTRATION {
  using W = PhSharedMemoryWriteNode;
  PhType<W>("SharedMemoryWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "OS")
      .type_meta("label", std::string("Shared Memory Write"))
      .property(
          "memoryName", [](const W &n) { return n.getMemoryName(); },
          [](W &n, const std::string &v) { n.setMemoryName(v); })
      .meta(PhMeta::Description,
            "The block's name, as another program opens it: /name with "
            "shm_open, Local\\name on Windows, name in Python's "
            "shared_memory. Letters, digits, - _ and .")
      .property("size", &W::getSize, &W::setSize)
      .meta(PhMeta::Min, 64)
      .meta(PhMeta::Description,
            "Bytes in the block. The largest message is this less 32.")
      .property("header", &W::getHeader, &W::setHeader)
      .meta(PhMeta::Description,
            "Write a 32-byte header first (\"PHSM\", version, sequence, "
            "length, time) so a reader knows a message is new and whole.");

  using R = PhSharedMemoryReadNode;
  PhType<R>("SharedMemoryReadNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "OS")
      .type_meta("label", std::string("Shared Memory Read"))
      .property(
          "memoryName", [](const R &n) { return n.getMemoryName(); },
          [](R &n, const std::string &v) { n.setMemoryName(v); })
      .meta(PhMeta::Description,
            "The block's name. It reads messages written with a header.");
}
