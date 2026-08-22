#include "PhMockRfidProvider.hpp"
#include <condition_variable>
#include <map>
#include <mutex>

namespace {

// One simulated reader's field.
struct MockField {
  bool present = false;
  PhRfidTag tag;
  std::string memory;
  PhRfidKeyBytes lastKey;
};

} // namespace

struct PhMockRfidProvider::State {
  mutable std::mutex mutex;
  std::condition_variable changed;
  std::map<std::string, MockField> fields;

  MockField *find(const std::string &localId) {
    auto it = fields.find(localId);
    return it != fields.end() ? &it->second : nullptr;
  }
};

namespace {

// A handle onto one simulated reader. `_reported` is this handle's own view of
// the field: waitInsertion answers an arrival it has not reported yet, so the
// same field can be watched by a second handle without one swallowing the
// other's edge.
class MockReader : public PhRfidReader {
public:
  MockReader(std::shared_ptr<PhMockRfidProvider::State> state,
             std::string localId)
      : _state(std::move(state)), _localId(std::move(localId)) {}

  bool waitInsertion(std::chrono::milliseconds timeout,
                     PhRfidTag &tag) override {
    std::unique_lock<std::mutex> lock(_state->mutex);
    MockField *field = _state->find(_localId);
    if (!field)
      return false;
    if (!_state->changed.wait_for(lock, timeout,
                                  [&] { return field->present && !_reported; }))
      return false;
    _reported = true;
    tag = field->tag;
    return true;
  }

  bool waitRemoval(std::chrono::milliseconds timeout) override {
    std::unique_lock<std::mutex> lock(_state->mutex);
    MockField *field = _state->find(_localId);
    if (!field)
      return false;
    if (!_state->changed.wait_for(lock, timeout,
                                  [&] { return !field->present && _reported; }))
      return false;
    _reported = false;
    return true;
  }

  bool readBlocks(int block, int count, const PhRfidKeyBytes &key,
                  std::string &out) override {
    std::lock_guard<std::mutex> lock(_state->mutex);
    MockField *field = _state->find(_localId);
    size_t offset, length;
    if (!span(field, block, count, offset, length))
      return false;
    field->lastKey = key;
    out = field->memory.substr(offset, length);
    return true;
  }

  bool writeBlocks(int block, const std::string &data,
                   const PhRfidKeyBytes &key) override {
    std::lock_guard<std::mutex> lock(_state->mutex);
    MockField *field = _state->find(_localId);
    if (!field || field->tag.layout.blockSize <= 0 ||
        data.size() % static_cast<size_t>(field->tag.layout.blockSize) != 0)
      return false;
    const int count =
        static_cast<int>(data.size()) / field->tag.layout.blockSize;
    size_t offset, length;
    if (!span(field, block, count, offset, length))
      return false;
    field->lastKey = key;
    field->memory.replace(offset, length, data);
    return true;
  }

private:
  // The byte range `count` blocks from `block` occupy, when the tag in the
  // field has memory and the range is inside it.
  static bool span(MockField *field, int block, int count, size_t &offset,
                   size_t &length) {
    if (!field || !field->present || block < 0 || count <= 0)
      return false;
    const PhRfidBlockLayout &layout = field->tag.layout;
    if (layout.blockSize <= 0 || block + count > layout.blockCount)
      return false;
    offset = static_cast<size_t>(block) * layout.blockSize;
    length = static_cast<size_t>(count) * layout.blockSize;
    return offset + length <= field->memory.size();
  }

  std::shared_ptr<PhMockRfidProvider::State> _state;
  std::string _localId;
  bool _reported = false;
};

} // namespace

std::string PhMockRfidProvider::qualifiedId(const std::string &localId) {
  return std::string(kName) + ":" + localId;
}

PhMockRfidProvider::PhMockRfidProvider() : _state(std::make_shared<State>()) {
  _state->fields[kReaderA];
  _state->fields[kReaderB];
}

PhMockRfidProvider::~PhMockRfidProvider() = default;

std::string PhMockRfidProvider::name() const { return kName; }

std::vector<PhRfidReaderInfo> PhMockRfidProvider::listReaders() const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  std::vector<PhRfidReaderInfo> readers;
  readers.reserve(_state->fields.size());
  for (const auto &[localId, field] : _state->fields) {
    PhRfidReaderInfo info;
    info.id = localId;
    info.name = "Mock Reader " + localId;
    readers.push_back(std::move(info));
  }
  return readers;
}

std::unique_ptr<PhRfidReader>
PhMockRfidProvider::openReader(const std::string &id) {
  std::lock_guard<std::mutex> lock(_state->mutex);
  if (!_state->fields.contains(id))
    return nullptr;
  return std::make_unique<MockReader>(_state, id);
}

void PhMockRfidProvider::presentTag(const std::string &localId,
                                    const PhRfidTag &tag,
                                    const std::string &memory) {
  {
    std::lock_guard<std::mutex> lock(_state->mutex);
    MockField *field = _state->find(localId);
    if (!field)
      return;
    field->present = true;
    field->tag = tag;
    field->memory = memory;
  }
  _state->changed.notify_all();
}

void PhMockRfidProvider::removeTag(const std::string &localId) {
  {
    std::lock_guard<std::mutex> lock(_state->mutex);
    MockField *field = _state->find(localId);
    if (!field)
      return;
    field->present = false;
  }
  _state->changed.notify_all();
}

std::string PhMockRfidProvider::memory(const std::string &localId) const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  MockField *field = _state->find(localId);
  return field ? field->memory : std::string{};
}

PhRfidKeyBytes PhMockRfidProvider::lastKey(const std::string &localId) const {
  std::lock_guard<std::mutex> lock(_state->mutex);
  MockField *field = _state->find(localId);
  return field ? field->lastKey : PhRfidKeyBytes{};
}
