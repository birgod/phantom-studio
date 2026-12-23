#include "graph/PhSignalTable.hpp"

#include "audio/dsp/PhAudioTable.hpp"
#include "resource/control/PhTableResource.hpp"

#include <atomic>
#include <map>
#include <mutex>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

// One column as it is played, for all the nodes that have it.
class Shared {
private:
  const std::shared_ptr<PhTableResource> _table;
  const std::string _column;

  mutable std::mutex _mutex; // of the pointer
  std::shared_ptr<PhAudioTable> _numbers;

  // ⚠️ One at a time, and another goes on without waiting: two scenes may be on
  // two threads, and what the Table tells its listeners may lead back here.
  std::atomic_flag _busy = ATOMIC_FLAG_INIT;
  uint64_t _seen = 0; // of the Table's changes
  // What the Table has as far as is known here: only what is not that any more
  // is new, and the rest may have been written by a sound meanwhile.
  std::vector<float> _known;

  void bringBack() {
    const auto played = numbers();
    if (!played)
      return;
    const auto fresh = played->takeFresh();
    if (fresh.empty())
      return;
    for (const auto &[row, number] : fresh)
      _known[static_cast<size_t>(row)] = static_cast<float>(number);
    const uint64_t before = _table->changes();
    try {
      _table->setNumbers(_column, fresh);
    } catch (const std::invalid_argument &) {
      return; // the column went meanwhile
    }
    if (_seen == before && _table->changes() == before + 1)
      _seen = before + 1;
  }

  void takeIn() {
    const uint64_t changes = _table->changes();
    if (std::exchange(_seen, changes) == changes)
      return;
    const std::vector<double> now = _table->numbers(_column);
    auto played = numbers();
    const bool isAnother = now.size() != _known.size();
    if (isAnother) {
      played =
          now.empty() ? nullptr : std::make_shared<PhAudioTable>(now.size());
      _known.assign(now.size(), 0.0f);
    }
    for (size_t row = 0; row < now.size(); ++row) {
      const float number = PhAudioTable::held(now[row]);
      if (std::exchange(_known[row], number) != number)
        played->numbers[row].store(number, std::memory_order_relaxed);
    }
    if (isAnother) {
      const std::lock_guard lock(_mutex);
      _numbers = std::move(played);
    }
  }

public:
  Shared(std::shared_ptr<PhTableResource> table, std::string column)
      : _table(std::move(table)), _column(std::move(column)) {}

  std::shared_ptr<PhAudioTable> numbers() const {
    const std::lock_guard lock(_mutex);
    return _numbers;
  }

  void sync() {
    if (_busy.test_and_set(std::memory_order_acquire))
      return;
    bringBack();
    takeIn();
    _busy.clear(std::memory_order_release);
  }

  // The one of this column, which keeps the Table: no other has its address.
  static std::shared_ptr<Shared>
  of(const std::shared_ptr<PhTableResource> &table, const std::string &column) {
    static std::mutex mutex;
    static std::map<std::pair<const PhTableResource *, std::string>,
                    std::weak_ptr<Shared>>
        all;
    const std::lock_guard lock(mutex);
    std::erase_if(all, [](const auto &each) { return each.second.expired(); });
    std::weak_ptr<Shared> &known = all[{table.get(), column}];
    auto shared = known.lock();
    if (!shared) {
      shared = std::make_shared<Shared>(table, column);
      known = shared;
    }
    return shared;
  }
};

} // namespace

struct PhSignalTable::Impl {
  PhRef<PhTableResource> table;
  std::string column;
  std::shared_ptr<Shared> shared;
  std::shared_ptr<PhAudioTable> numbers;
  PhDiagnostic status = PhDiagnostic::error("No table: choose a Table asset");

  PhDiagnostic look() const {
    const auto from = table.shared();
    if (!from)
      return PhDiagnostic::error("No table: choose a Table asset");
    if (!from->hasColumn(column))
      return PhDiagnostic::error(column.empty()
                                     ? "No column: choose one"
                                     : "The table has no column " + column);
    if (!numbers)
      return PhDiagnostic::warning("The table has no rows");
    return PhDiagnostic::ok("Ready");
  }
};

PhSignalTable::PhSignalTable() : _impl(std::make_unique<Impl>()) {}
PhSignalTable::~PhSignalTable() = default;

PhRef<PhTableResource> PhSignalTable::table() const {
  return _impl->table.shared();
}
const std::string &PhSignalTable::column() const { return _impl->column; }

bool PhSignalTable::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return false;
  _impl->shared.reset();
  _impl->table = table.shared();
  sync();
  return true;
}

bool PhSignalTable::setColumn(const std::string &column) {
  if (_impl->column == column)
    return false;
  _impl->shared.reset();
  _impl->column = column;
  sync();
  return true;
}

std::string PhSignalTable::columnOptions() const {
  const auto table = _impl->table.shared();
  return table ? table->columnOptions() : std::string();
}

void PhSignalTable::sync() {
  const auto table = _impl->table.shared();
  if (table && !_impl->shared)
    _impl->shared = Shared::of(table, _impl->column);
  if (_impl->shared)
    _impl->shared->sync();
  _impl->numbers = _impl->shared ? _impl->shared->numbers() : nullptr;
  _impl->status = _impl->look();
}

void PhSignalTable::release() {
  _impl->shared.reset();
  _impl->numbers.reset();
}

const std::shared_ptr<PhAudioTable> &PhSignalTable::numbers() const {
  return _impl->numbers;
}
uint64_t PhSignalTable::signature() const {
  return _impl->numbers ? _impl->numbers->id : 0;
}
const PhDiagnostic &PhSignalTable::status() const { return _impl->status; }
