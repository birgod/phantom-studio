#include "graph/nodes/signal/PhSignalTableNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>
#include <vector>

namespace {

// The numbers of the column. The node writes into them while they are read: one
// is the old or the new one, never half of each, which is all a sound needs.
// Another length of them is another of these.
using Cells = std::vector<std::atomic<float>>;

class TableProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const Cells> _cells;

  float at(int64_t row, bool wrap) const {
    const auto count = static_cast<int64_t>(_cells->size());
    row = wrap ? (row % count + count) % count
               : std::clamp<int64_t>(row, 0, count - 1);
    return (*_cells)[static_cast<size_t>(row)].load(std::memory_order_relaxed);
  }

public:
  explicit TableProcessor(std::shared_ptr<const Cells> cells)
      : _cells(std::move(cells)) {}

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const bool wrap = phParameter(block, 0) != 0.0f;
    const bool smooth = phParameter(block, 1) != 0.0f;
    const double count = static_cast<double>(_cells->size());
    for (int c = 0; c < block.outputChannels; ++c) {
      const float *place = phPinChannel(block, in, c);
      for (int f = 0; f < block.frames; ++f) {
        double x = place && std::isfinite(place[f]) ? place[f] : 0.0;
        x = wrap ? (x - std::floor(x)) * count
                 : std::clamp(x, 0.0, 1.0) * (smooth ? count - 1.0 : count);
        const double whole = std::floor(x);
        const auto row = static_cast<int64_t>(whole);
        if (!smooth) {
          block.output[c][f] = at(row, wrap);
          continue;
        }
        // Through four of them (Catmull-Rom).
        const auto t = static_cast<float>(x - whole);
        const float p = at(row - 1, wrap);
        const float q = at(row, wrap);
        const float r = at(row + 1, wrap);
        const float s = at(row + 2, wrap);
        block.output[c][f] = q + 0.5f * t *
                                     (r - p +
                                      t * (2.0f * p - 5.0f * q + 4.0f * r - s +
                                           t * (3.0f * (q - r) + s - p)));
      }
    }
  }
};

} // namespace

struct PhSignalTableNode::Impl {
  explicit Impl(PhSignalTableNode *node) : status(node) {}

  PhRef<PhTableResource> table;
  std::string column;
  PhStatus status;

  std::shared_ptr<Cells> cells; // null: nothing to read
  uint64_t generation = 0;      // of the cells
  uint64_t seen = 0;
};

PhSignalTableNode::PhSignalTableNode()
    : PhSignalSettingsNode("Table Signal", {1.0f, 1.0f}),
      _impl(std::make_unique<Impl>(this)) {
  // Every frame: a table is written from anywhere, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addSignalInput("at");
  addSignalOutput("out");
}

PhSignalTableNode::~PhSignalTableNode() = default;

PhRef<PhTableResource> PhSignalTableNode::table() const {
  return _impl->table.shared();
}
void PhSignalTableNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->seen = 0;
  readTable();
  notifyPropertyChanged("table");
}

const std::string &PhSignalTableNode::column() const { return _impl->column; }
void PhSignalTableNode::setColumn(const std::string &column) {
  if (_impl->column == column)
    return;
  _impl->column = column;
  _impl->seen = 0;
  readTable();
  notifyPropertyChanged("column");
}

std::string PhSignalTableNode::columnOptions() const {
  const auto table = _impl->table.shared();
  return table ? table->columnOptions() : std::string();
}

PhDiagnostic PhSignalTableNode::status() const { return _impl->status.get(); }

void PhSignalTableNode::onStart() {
  PhSignalSettingsNode::onStart();
  readTable();
}

void PhSignalTableNode::process() { readTable(); }

void PhSignalTableNode::readTable() {
  const auto table = _impl->table.shared();
  const uint64_t changes = table ? table->changes() : 0;
  if (table && changes == _impl->seen)
    return;
  _impl->seen = changes;
  const std::vector<double> numbers =
      table ? table->numbers(_impl->column) : std::vector<double>();
  if (!table)
    _impl->status.error("No table: choose a Table asset");
  else if (!table->hasColumn(_impl->column))
    _impl->status.error(_impl->column.empty()
                            ? "No column: choose one"
                            : "The table has no column " + _impl->column);
  else if (numbers.empty())
    _impl->status.warning("The table has no rows");
  else
    _impl->status.ok("Ready");

  if (numbers.size() != (_impl->cells ? _impl->cells->size() : 0)) {
    _impl->cells =
        numbers.empty() ? nullptr : std::make_shared<Cells>(numbers.size());
    ++_impl->generation;
  }
  for (size_t i = 0; i < numbers.size(); ++i)
    (*_impl->cells)[i].store(static_cast<float>(numbers[i]),
                             std::memory_order_relaxed);
}

std::unique_ptr<PhAudioProcessor>
PhSignalTableNode::createProcessor(const PhAudioProcessSetup &) const {
  return _impl->cells ? std::make_unique<TableProcessor>(_impl->cells)
                      : nullptr;
}

uint64_t PhSignalTableNode::processorSignature() const {
  return _impl->generation;
}

PH_REGISTRATION {
  PhType<PhSignalTableNode>("SignalTableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Table Signal")
      .typeMeta(
          PhMeta::Description,
          "A column of a Table read as a sound: at says where, from 0 to "
          "1 over all the rows. Under a Phasor the table is a waveform; "
          "under another sound it is the shape that one is given. What is "
          "written to the table is heard at once.")
      .property("table", &PhSignalTableNode::table,
                &PhSignalTableNode::setTable)
      .property("column", &PhSignalTableNode::column,
                &PhSignalTableNode::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .method("columnOptions", &PhSignalTableNode::columnOptions)
      .meta(PhMeta::ReadOnly)
      .property("wrap", &PhSignalTableNode::wrap, &PhSignalTableNode::setWrap)
      .meta(PhMeta::Description,
            "The last row is followed by the first, as in a waveform. Off, 1 "
            "is the last row and there is nothing beyond.")
      .property("smooth", &PhSignalTableNode::smooth,
                &PhSignalTableNode::setSmooth)
      .meta(PhMeta::Description,
            "A curve through the rows, rather than steps from one to the next.")
      .readOnlyProperty("status", &PhSignalTableNode::status)
      .meta(PhMeta::Description, "Whether it has a column to read.");
}
