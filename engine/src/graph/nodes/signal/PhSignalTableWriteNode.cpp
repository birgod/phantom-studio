#include "graph/nodes/signal/PhSignalTableWriteNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

// A step over more rows than this is a jump, not a stroke; and no more of them
// are gone through in a frame.
constexpr int64_t kLongestStroke = 128;

// What was written, on its way to the table: the numbers, and a bit for each
// that is new.
struct Cells {
  std::vector<std::atomic<float>> numbers;
  std::vector<std::atomic<uint64_t>> fresh;

  explicit Cells(size_t count) : numbers(count), fresh((count + 63) / 64) {}

  int64_t count() const { return static_cast<int64_t>(numbers.size()); }
  void mark(int64_t row) {
    fresh[static_cast<size_t>(row / 64)].fetch_or(uint64_t{1} << (row % 64),
                                                  std::memory_order_release);
  }
};

// Between the node and its processors, and where the pen is. A chain that takes
// over from another runs after it, never beside it.
struct Desk {
  std::atomic<uint64_t> orders{0}; // odd to write, even to stop
  std::atomic<bool> writing{false};
  std::atomic<uint32_t> times{0}; // it came to the end
  std::atomic<double> position{0.0};

  // The audio thread's own.
  uint64_t taken = 0;
  int64_t frame = 0; // since it started

  void order(bool write) {
    const uint64_t last = orders.load();
    // Another start is another order, and a stop of what is stopped is none.
    if (write)
      orders.store(last + (last % 2 == 1 ? 2 : 1), std::memory_order_release);
    else if (last % 2 == 1)
      orders.store(last + 1, std::memory_order_release);
  }
};

class TableWriter : public PhAudioProcessor {
private:
  std::shared_ptr<Cells> _cells;
  std::shared_ptr<Desk> _desk;
  int _sampleRate = 48000;

  // The row the pen is on, and what of the sound fell on it.
  int64_t _row = -1;
  float _value = 0.0f;
  double _sum = 0.0;
  int64_t _samples = 0;

  void write(int64_t row, float value) {
    _cells->numbers[static_cast<size_t>(row)].store(value,
                                                    std::memory_order_relaxed);
  }

  // From the row it was on to the one it goes to, the short way round.
  void stroke(int64_t to, float value) {
    const int64_t count = _cells->count();
    int64_t steps = to - _row;
    if (std::abs(steps) * 2 > count)
      steps -= steps > 0 ? count : -count;
    const int64_t length = std::abs(steps);
    if (length > kLongestStroke)
      return;
    const int64_t way = steps > 0 ? 1 : -1;
    for (int64_t i = 1; i < length; ++i) {
      const int64_t row = ((_row + i * way) % count + count) % count;
      write(row, _value + (value - _value) * static_cast<float>(i) /
                              static_cast<float>(length));
      _cells->mark(row);
    }
  }

  void put(int64_t row, float sample, PhTableKeep keep, bool fill) {
    if (row != _row) {
      if (_row >= 0) {
        _cells->mark(_row);
        if (fill)
          stroke(row, sample);
      }
      _row = row;
      _value = sample;
      _sum = 0.0;
      _samples = 0;
    }
    _sum += sample;
    ++_samples;
    if (keep == PhTableKeep::Mean)
      _value = static_cast<float>(_sum / static_cast<double>(_samples));
    else if (keep == PhTableKeep::Last || std::abs(sample) > std::abs(_value))
      _value = sample;
    write(row, _value);
  }

  void lift() {
    if (_row >= 0)
      _cells->mark(_row);
    _row = -1;
  }

public:
  TableWriter(std::shared_ptr<Cells> cells, std::shared_ptr<Desk> desk)
      : _cells(std::move(cells)), _desk(std::move(desk)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(setup.sampleRate, 1);
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<TableWriter *>(&previous);
    if (!from || from->_cells != _cells)
      return;
    _row = from->_row;
    _value = from->_value;
    _sum = from->_sum;
    _samples = from->_samples;
  }

  void process(const PhAudioProcessBlock &block) override {
    Desk &desk = *_desk;
    const uint64_t order = desk.orders.load(std::memory_order_acquire);
    if (std::exchange(desk.taken, order) != order) {
      lift();
      desk.frame = 0;
      desk.writing.store(order % 2 == 1, std::memory_order_relaxed);
    }
    if (!desk.writing.load(std::memory_order_relaxed))
      return;

    const float *in = phPinChannel(block, block.inputPort(0), 0);
    const PhAudioPort atPin = block.inputPort(1);
    const PhAudioPort gatePin = block.inputPort(2);
    const float *at = atPin.connected ? phPinChannel(block, atPin, 0) : nullptr;
    const float *gate =
        gatePin.connected ? phPinChannel(block, gatePin, 0) : nullptr;
    // Whole frames, so that the row of each is a matter of counting.
    const int64_t length = std::max<int64_t>(
        1 + _cells->count() / kLongestStroke,
        std::llround(static_cast<double>(phParameter(block, 0)) * _sampleRate));
    const bool loop = phParameter(block, 1) != 0.0f;
    const auto keep =
        static_cast<PhTableKeep>(static_cast<int>(phParameter(block, 2)));
    const bool fill = phParameter(block, 3) != 0.0f;
    const int64_t count = _cells->count();

    for (int f = 0; f < block.frames; ++f) {
      if (gate && !(gate[f] > 0.0f)) {
        lift();
        continue;
      }
      const float sample = in && std::isfinite(in[f]) ? in[f] : 0.0f;
      if (at) {
        if (!std::isfinite(at[f])) {
          lift();
          continue;
        }
        const double place = std::clamp(static_cast<double>(at[f]), 0.0, 1.0);
        const auto row =
            std::min(static_cast<int64_t>(place * static_cast<double>(count)),
                     count - 1);
        put(row, sample, keep, fill);
        continue;
      }
      if (desk.frame >= length) { // a shorter one was asked for meanwhile
        desk.frame = 0;
        lift();
      }
      put(desk.frame * count / length, sample, keep, fill);
      if (++desk.frame < length)
        continue;
      // What is left of the rows is as the last of them.
      if (fill && _row < count - 1)
        for (int64_t row = _row + 1; row < count; ++row) {
          write(row, _value);
          _cells->mark(row);
        }
      lift();
      desk.frame = 0;
      desk.times.fetch_add(1, std::memory_order_release);
      if (!loop) {
        desk.writing.store(false, std::memory_order_release);
        break;
      }
    }
    desk.position.store(at ? static_cast<double>(std::max<int64_t>(_row, 0)) /
                                 static_cast<double>(count)
                        : desk.writing.load(std::memory_order_relaxed)
                            ? static_cast<double>(desk.frame) /
                                  static_cast<double>(length)
                            : 1.0,
                        std::memory_order_relaxed);
    if (_row >= 0)
      _cells->mark(_row);
  }
};

} // namespace

struct PhSignalTableWriteNode::Impl {
  explicit Impl(PhSignalTableWriteNode *node) : status(node) {}

  PhRef<PhTableResource> table;
  std::string column;
  int rows = 0;
  bool writeOnStart = false;
  PhStatus status;

  std::shared_ptr<Desk> desk = std::make_shared<Desk>();
  std::shared_ptr<Cells> cells; // null: nothing to write to
  uint64_t generation = 0;      // of the cells
  uint64_t lastStart = 0;
  uint64_t lastStop = 0;
  uint32_t times = 0;
  uint64_t donePulse = 0;

  // What is new since it was last asked, by row.
  std::vector<std::pair<int64_t, double>> takeFresh() const {
    std::vector<std::pair<int64_t, double>> found;
    if (!cells)
      return found;
    for (size_t word = 0; word < cells->fresh.size(); ++word) {
      uint64_t bits = cells->fresh[word].load(std::memory_order_relaxed);
      if (bits == 0)
        continue;
      bits = cells->fresh[word].exchange(0, std::memory_order_acquire);
      for (; bits != 0; bits &= bits - 1) {
        const size_t row =
            word * 64 + static_cast<size_t>(std::countr_zero(bits));
        found.emplace_back(static_cast<int64_t>(row),
                           cells->numbers[row].load(std::memory_order_relaxed));
      }
    }
    return found;
  }

  void renew(int64_t count) {
    if (count == (cells ? cells->count() : 0))
      return;
    cells = count > 0 ? std::make_shared<Cells>(static_cast<size_t>(count))
                      : nullptr;
    ++generation;
  }
};

PhSignalTableWriteNode::PhSignalTableWriteNode()
    : PhSignalSettingsNode("Write Table Signal", {1.0f, 0.0f, 0.0f, 1.0f}),
      _impl(std::make_unique<Impl>(this)) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("start");
  addExecInput("stop");
  addSignalInput("in");
  addSignalInput("at");
  addSignalInput("gate");
  addOutput("writing", "bool");
  addOutput("position", "number");
  addExecOutput("done");
}

PhSignalTableWriteNode::~PhSignalTableWriteNode() = default;

PhRef<PhTableResource> PhSignalTableWriteNode::table() const {
  return _impl->table.shared();
}
void PhSignalTableWriteNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  // What was meant for the one is not the other's.
  _impl->renew(0);
  _impl->table = table.shared();
  findRows();
  notifyPropertyChanged("table");
}

const std::string &PhSignalTableWriteNode::column() const {
  return _impl->column;
}
void PhSignalTableWriteNode::setColumn(const std::string &column) {
  if (_impl->column == column)
    return;
  _impl->renew(0);
  _impl->column = column;
  findRows();
  notifyPropertyChanged("column");
}

std::string PhSignalTableWriteNode::columnOptions() const {
  const auto table = _impl->table.shared();
  return table ? table->columnOptions() : std::string();
}

int PhSignalTableWriteNode::rows() const { return _impl->rows; }
void PhSignalTableWriteNode::setRows(int rows) {
  rows = std::clamp(rows, 0, 65536);
  if (_impl->rows == rows)
    return;
  _impl->rows = rows;
  findRows();
  notifyPropertyChanged("rows");
}

bool PhSignalTableWriteNode::writeOnStart() const {
  return _impl->writeOnStart;
}
void PhSignalTableWriteNode::setWriteOnStart(bool write) {
  if (_impl->writeOnStart == write)
    return;
  _impl->writeOnStart = write;
  notifyPropertyChanged("writeOnStart");
}

PhDiagnostic PhSignalTableWriteNode::status() const {
  return _impl->status.get();
}

void PhSignalTableWriteNode::onStart() {
  PhSignalSettingsNode::onStart();
  findRows();
  _impl->takeFresh();
  _impl->times = _impl->desk->times.load();
  if (_impl->writeOnStart)
    _impl->desk->order(true);
}

void PhSignalTableWriteNode::onStop() {
  _impl->desk->order(false);
  PhSignalSettingsNode::onStop();
}

// How many there are to write to, those the table lacks among them. It is given
// them when there is something for them.
void PhSignalTableWriteNode::findRows() {
  const auto table = _impl->table.shared();
  if (!table) {
    _impl->status.error("No table: choose a Table asset");
    _impl->renew(0);
    return;
  }
  // One with no columns gets this one with its first number.
  const bool isMade = !_impl->column.empty() && table->columns().empty();
  if (!isMade && !table->hasColumn(_impl->column)) {
    _impl->status.error(_impl->column.empty()
                            ? "No column: choose one"
                            : "The table has no column " + _impl->column);
    _impl->renew(0);
    return;
  }
  const int64_t count = std::max<int64_t>(table->rowCount(), _impl->rows);
  if (count == 0)
    _impl->status.warning("The table has no rows: say how many it is to have");
  else
    _impl->status.ok("Ready");
  _impl->renew(count);
}

void PhSignalTableWriteNode::process() {
  const auto pulsed = [this](const char *name, uint64_t &last) {
    const uint64_t revision = findInput(name)->revision();
    return revision != 0 && std::exchange(last, revision) != revision;
  };
  Desk &desk = *_impl->desk;
  const bool stops = pulsed("stop", _impl->lastStop);
  const bool starts = pulsed("start", _impl->lastStart);
  if (starts)
    desk.order(true);
  else if (stops)
    desk.order(false);

  // First how often it has come to the end, and then what is new: all of what
  // it wrote up to there is in the table when it says so.
  const uint32_t times = desk.times.load(std::memory_order_acquire);
  const bool writing = desk.writing.load(std::memory_order_acquire);
  if (const auto fresh = _impl->takeFresh(); !fresh.empty())
    if (const auto table = _impl->table.shared()) {
      try {
        table->setNumbers(_impl->column, fresh, _impl->rows);
      } catch (const std::invalid_argument &) {
        // The column went meanwhile, which findRows() says.
      }
    }
  findRows();

  if (std::exchange(_impl->times, times) != times)
    findOutput("done")->setValue(++_impl->donePulse);
  findOutput("writing")->setValue(writing);
  findOutput("position")->setValue(desk.position.load());
}

std::unique_ptr<PhAudioProcessor>
PhSignalTableWriteNode::createProcessor(const PhAudioProcessSetup &) const {
  return _impl->cells ? std::make_unique<TableWriter>(_impl->cells, _impl->desk)
                      : nullptr;
}

uint64_t PhSignalTableWriteNode::processorSignature() const {
  return _impl->generation;
}

PH_REGISTRATION {
  using N = PhSignalTableWriteNode;
  PhEnum<PhTableKeep>("TableKeep")
      .module("Graph")
      .value("Last", PhTableKeep::Last)
      .value("Mean", PhTableKeep::Mean)
      .value("Loudest", PhTableKeep::Loudest);
  PhType<N>("SignalTableWriteNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Write Table Signal")
      .typeMeta(PhMeta::Description,
                "Writes sound to a column of a Table: from start, once "
                "through the rows in the time given. A signal at at says "
                "where instead, from 0 to 1 over all the rows, until stop; "
                "with a Phasor as fast as the sound, that is one turn of its "
                "waveform. Only the first channel is written, and with "
                "something at gate only while it is above 0.")
      .property("table", &N::table, &N::setTable)
      .property("column", &N::column, &N::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The column it writes to. A table with none is given it.")
      .method("columnOptions", &N::columnOptions)
      .meta(PhMeta::ReadOnly)
      .property("rows", &N::rows, &N::setRows)
      .meta(PhMeta::Description,
            "How many rows the table is to have at least; it is given those "
            "it lacks. 0 takes the table as it is.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 65536)
      .property("duration", &N::duration, &N::setDuration)
      .meta(PhMeta::Description,
            "How long once through the rows is, with nothing at at.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Step, 0.01)
      .property("loop", &N::loop, &N::setLoop)
      .meta(PhMeta::Description, "Begin again at the first row until stop.")
      .property("keep", &N::keep, &N::setKeep)
      .meta(PhMeta::Description,
            "What a row has of the samples that fall on it: the last of them, "
            "their mean, or the loudest, which shows how loud a sound was.")
      .property("fill", &N::fill, &N::setFill)
      .meta(PhMeta::Description,
            "Rows that are stepped over get what lies between.")
      .property("writeOnStart", &N::writeOnStart, &N::setWriteOnStart)
      .meta(PhMeta::Description, "Begin as the scene does.")
      .readOnlyProperty("status", &N::status)
      .meta(PhMeta::Description, "Whether it has a column to write to.");
}
