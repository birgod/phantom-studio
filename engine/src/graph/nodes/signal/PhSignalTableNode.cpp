#include "graph/nodes/signal/PhSignalTableNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioTable.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhSignalTable.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

class TableProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhAudioTable> _cells;

  float at(int64_t row, bool wrap) const {
    const int64_t count = _cells->count();
    row = wrap ? (row % count + count) % count
               : std::clamp<int64_t>(row, 0, count - 1);
    return _cells->at(row);
  }

public:
  explicit TableProcessor(std::shared_ptr<const PhAudioTable> cells)
      : _cells(std::move(cells)) {}

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const bool wrap = phParameter(block, 0) != 0.0f;
    const bool smooth = phParameter(block, 1) != 0.0f;
    const double count = static_cast<double>(_cells->count());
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

  PhSignalTable table;
  PhStatus status;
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
  return _impl->table.table();
}
void PhSignalTableNode::setTable(PhRef<PhTableResource> table) {
  if (!_impl->table.setTable(std::move(table)))
    return;
  _impl->status.report(_impl->table.status());
  notifyPropertyChanged("table");
}

const std::string &PhSignalTableNode::column() const {
  return _impl->table.column();
}
void PhSignalTableNode::setColumn(const std::string &column) {
  if (!_impl->table.setColumn(column))
    return;
  _impl->status.report(_impl->table.status());
  notifyPropertyChanged("column");
}

std::string PhSignalTableNode::columnOptions() const {
  return _impl->table.columnOptions();
}

PhDiagnostic PhSignalTableNode::status() const { return _impl->status.get(); }

void PhSignalTableNode::onStart() {
  PhSignalSettingsNode::onStart();
  process();
}

void PhSignalTableNode::onStop() {
  _impl->table.release();
  PhSignalSettingsNode::onStop();
}

void PhSignalTableNode::process() {
  _impl->table.sync();
  _impl->status.report(_impl->table.status());
}

std::unique_ptr<PhAudioProcessor>
PhSignalTableNode::createProcessor(const PhAudioProcessSetup &) const {
  const auto &numbers = _impl->table.numbers();
  return numbers ? std::make_unique<TableProcessor>(numbers) : nullptr;
}

uint64_t PhSignalTableNode::processorSignature() const {
  return _impl->table.signature();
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
