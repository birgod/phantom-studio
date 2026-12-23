#include "graph/nodes/signal/PhSignalFormulaNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioTable.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhSignalTable.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace {

// What it can do with its rows, in the order of functions().
enum Call : size_t { kRead, kWrite, kAdd };

const std::vector<PhExpressionFunction> &functions() {
  static const std::vector<PhExpressionFunction> all = {
      {"read", "row", 1, 1},
      {"write", "row, value", 2, 2},
      {"add", "row, value", 2, 2}};
  return all;
}

bool writes(const PhExpression &expression) {
  return expression.calls(kWrite) || expression.calls(kAdd);
}
bool hasRows(const PhExpression &expression) {
  return expression.calls(kRead) || writes(expression);
}

enum class Own { None, Last, Time, SampleRate, Rows };

// `rows` is one only where there are any: elsewhere it is a name like others.
Own ownNamed(const std::string &name, bool hasRows) {
  if (hasRows && name == "rows")
    return Own::Rows;
  return name == "last"         ? Own::Last
         : name == "time"       ? Own::Time
         : name == "sampleRate" ? Own::SampleRate
                                : Own::None;
}

class FormulaProcessor : public PhAudioProcessor, private PhExpressionCaller {
private:
  PhExpression _expression;
  // For each of its names, the input it is, or what the node knows itself.
  struct Name {
    Own own = Own::None;
    int input = 0;
  };
  std::vector<Name> _names;
  std::vector<double> _given;
  std::vector<double> _room;
  std::vector<double> _last; // of each channel
  // One for all channels, of a Table, or one of its own for each.
  std::vector<std::shared_ptr<PhAudioTable>> _tables;
  size_t _ownRows = 0;
  bool _wrap = true;
  PhAudioTable *_table = nullptr; // of the channel it is at
  uint64_t _frame = 0;
  int _sampleRate = 48000;

  double call(size_t function, const double *given, int) override {
    if (!_table)
      return function == kRead ? 0.0 : given[1];
    switch (function) {
    case kRead:
      return _table->read(given[0], _wrap);
    case kWrite:
      _table->write(given[0], given[1], _wrap);
      return given[1];
    default:
      _table->add(given[0], given[1], _wrap);
      return given[1];
    }
  }

  PhAudioTable *tableOf(size_t channel) const {
    return _tables.empty() ? nullptr
           : _ownRows == 0 ? _tables.front().get()
                           : _tables[channel].get();
  }

public:
  // With no `table`, a memory of `ownRows`, or neither.
  FormulaProcessor(const PhExpression &expression,
                   std::shared_ptr<PhAudioTable> table, int ownRows, bool wrap)
      : _expression(expression), _wrap(wrap) {
    if (table)
      _tables.push_back(std::move(table));
    else
      _ownRows = static_cast<size_t>(std::max(0, ownRows));
    const bool rows = hasRows(_expression);
    int input = 0;
    for (const std::string &name : _expression.names()) {
      const Own own = ownNamed(name, rows);
      _names.push_back({own, own == Own::None ? input++ : 0});
    }
    _given.resize(_names.size());
    _room.resize(_expression.numbersNeeded().value_or(0));
  }

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _last.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), 0.0);
    _frame = 0;
    if (_ownRows > 0) {
      _tables.clear();
      for (size_t c = 0; c < _last.size(); ++c)
        _tables.push_back(std::make_shared<PhAudioTable>(_ownRows));
    }
  }

  void reset() override {
    std::ranges::fill(_last, 0.0);
    _frame = 0;
    if (_ownRows > 0)
      for (const auto &table : _tables)
        table->clear();
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<FormulaProcessor *>(&previous);
    if (!from || from->_last.size() != _last.size())
      return;
    _last.swap(from->_last);
    _frame = from->_frame;
    if (_ownRows > 0 && from->_ownRows == _ownRows)
      _tables.swap(from->_tables);
  }

  void process(const PhAudioProcessBlock &block) override {
    const int channels =
        std::min(static_cast<int>(_last.size()), block.outputChannels);
    // Frame by frame: all channels may be at the same rows.
    for (int f = 0; f < block.frames; ++f)
      for (int c = 0; c < channels; ++c) {
        _table = tableOf(static_cast<size_t>(c));
        for (size_t i = 0; i < _names.size(); ++i) {
          switch (_names[i].own) {
          case Own::Last:
            _given[i] = _last[c];
            break;
          case Own::Time:
            _given[i] = static_cast<double>(_frame + static_cast<uint64_t>(f)) /
                        _sampleRate;
            break;
          case Own::SampleRate:
            _given[i] = _sampleRate;
            break;
          case Own::Rows:
            _given[i] = _table ? static_cast<double>(_table->count()) : 0.0;
            break;
          case Own::None: {
            const float *from =
                phPinChannel(block, block.inputPort(_names[i].input), c);
            _given[i] = from ? from[f] : 0.0;
            break;
          }
          }
        }
        // Held to what a sound can be: one that runs away through `last` is
        // loud, but it can be brought back.
        const double value =
            _expression.evaluateNumbers(_given.data(), _room.data(), this);
        _last[c] = std::isfinite(value) ? std::clamp(value, -1e6, 1e6) : 0.0;
        block.output[c][f] = static_cast<float>(_last[c]);
      }
    _frame += static_cast<uint64_t>(block.frames);
  }
};

} // namespace

struct PhSignalFormulaNode::Impl {
  explicit Impl(PhSignalFormulaNode *node) : status(node) {}

  std::string text = "in * 0.5";
  std::string heard; // the last text that could be read
  PhExpression expression;
  PhSignalTable table;
  int rows = 0;
  bool wrap = true;
  std::string why; // the text cannot be read; empty when it can
  PhStatus status;
  // Inputs the formula no longer asks for, to come back with their wires when
  // it does again.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;
};

PhSignalFormulaNode::PhSignalFormulaNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Signal Expression");
  // Every frame: what is in a table is written from anywhere.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addSignalOutput("out");
  syncPins();
  report();
}

PhSignalFormulaNode::~PhSignalFormulaNode() = default;

const std::string &PhSignalFormulaNode::expression() const {
  return _impl->text;
}
void PhSignalFormulaNode::setExpression(const std::string &expression) {
  if (_impl->text == expression)
    return;
  _impl->text = expression;
  syncPins();
  report();
  notifyPropertyChanged("expression");
}

PhRef<PhTableResource> PhSignalFormulaNode::table() const {
  return _impl->table.table();
}
void PhSignalFormulaNode::setTable(PhRef<PhTableResource> table) {
  if (!_impl->table.setTable(std::move(table)))
    return;
  report();
  notifyPropertyChanged("table");
}

const std::string &PhSignalFormulaNode::column() const {
  return _impl->table.column();
}
void PhSignalFormulaNode::setColumn(const std::string &column) {
  if (!_impl->table.setColumn(column))
    return;
  report();
  notifyPropertyChanged("column");
}

std::string PhSignalFormulaNode::columnOptions() const {
  return _impl->table.columnOptions();
}

int PhSignalFormulaNode::rows() const { return _impl->rows; }
void PhSignalFormulaNode::setRows(int rows) {
  rows = std::clamp(rows, 0, kMostRows);
  if (_impl->rows == rows)
    return;
  _impl->rows = rows;
  report();
  notifyPropertyChanged("rows");
}

bool PhSignalFormulaNode::wrap() const { return _impl->wrap; }
void PhSignalFormulaNode::setWrap(bool wrap) {
  if (_impl->wrap == wrap)
    return;
  _impl->wrap = wrap;
  notifyPropertyChanged("wrap");
}

void PhSignalFormulaNode::onStart() {
  PhSignalGraphNode::onStart();
  process();
}

void PhSignalFormulaNode::onStop() {
  _impl->table.release();
  PhSignalGraphNode::onStop();
}

void PhSignalFormulaNode::process() {
  if (!hasRows(_impl->expression) || !_impl->table.table())
    return;
  _impl->table.sync();
  report();
}

bool PhSignalFormulaNode::isListener() const {
  return _impl->table.table().isValid() && writes(_impl->expression);
}

PhDiagnostic PhSignalFormulaNode::status() const { return _impl->status.get(); }

void PhSignalFormulaNode::report() {
  if (!_impl->why.empty())
    _impl->status.error(_impl->why);
  else if (!hasRows(_impl->expression))
    _impl->status.ok("Ready");
  else if (_impl->table.table())
    _impl->status.report(_impl->table.status());
  else if (_impl->rows == 0)
    _impl->status.error("It has no rows: choose a Table asset, or say how many "
                        "rows it has of its own");
  else
    _impl->status.ok("Ready");
}

void PhSignalFormulaNode::syncPins() {
  const PhExpression read(_impl->text, functions());
  std::string why;
  if (!read.numbersNeeded(&why)) {
    _impl->why = why;
    if (graph())
      return;
    // In no graph yet, it is being read from a file (PhGraphArchive), which
    // brings the pins it had after this: those of a new node would be there
    // too.
    for (PhGraphPort *port : inputs())
      if (port->drivesProperty().empty())
        removePort(port);
    _impl->heard.clear();
    _impl->expression = PhExpression();
    return;
  }
  _impl->why.clear();
  _impl->heard = _impl->text;
  _impl->expression = read;

  // All of them, to be put back in the order of the formula.
  for (PhGraphPort *port : inputs())
    if (port->drivesProperty().empty())
      _impl->formerPins[port->name()] = detachPort(port);
  const bool rows = hasRows(read);
  for (const std::string &name : read.names()) {
    if (ownNamed(name, rows) != Own::None)
      continue;
    if (auto former = _impl->formerPins.extract(name))
      addPort(std::move(former.mapped()));
    else
      addSignalInput(name);
  }
}

std::unique_ptr<PhAudioProcessor>
PhSignalFormulaNode::createProcessor(const PhAudioProcessSetup &) const {
  const bool isOfTable = _impl->table.table().isValid();
  return std::make_unique<FormulaProcessor>(
      _impl->expression, _impl->table.numbers(),
      isOfTable || !hasRows(_impl->expression) ? 0 : _impl->rows, _impl->wrap);
}

int PhSignalFormulaNode::outputPortChannels(int, std::span<const int> inputs,
                                            int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
}

uint64_t PhSignalFormulaNode::processorSignature() const {
  const uint64_t text = std::hash<std::string>{}(_impl->heard);
  if (!hasRows(_impl->expression))
    return text;
  constexpr uint64_t kPrime = 1099511628211ull;
  uint64_t rows = _impl->table.table()
                      ? ~_impl->table.signature() // never a number of rows
                      : static_cast<uint64_t>(_impl->rows);
  rows = rows * 2 + (_impl->wrap ? 1 : 0);
  return (text ^ rows) * kPrime;
}

PH_REGISTRATION {
  PhType<PhSignalFormulaNode>("SignalFormulaNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A formula worked out for every sample, such as tanh(in * 4). "
                "Every name in it becomes a signal input. It can keep numbers "
                "in rows and read them again: those of a Table, or its own.")
      .property("expression", &PhSignalFormulaNode::expression,
                &PhSignalFormulaNode::setExpression)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "As in the Expression node, for single numbers. last is what it "
            "gave a sample ago, so last + (in - last) * 0.1 is a low-pass "
            "filter. time is the seconds it has been running, and sampleRate "
            "the samples in one. read(row) is what is in a row, from 0, and "
            "between two of them on the line from one to the other. "
            "write(row, value) puts a value there, add(row, value) adds it to "
            "what is there, and rows is how many there are. Several formulas "
            "with a ; between them are worked out one after the other, and the "
            "last is what is heard: write(time * sampleRate, in); read(time * "
            "sampleRate - 1000) is what came in 1000 samples ago.")
      .property("table", &PhSignalFormulaNode::table,
                &PhSignalFormulaNode::setTable)
      .meta(PhMeta::Description,
            "What read, write and add are of. What is written is in the table, "
            "and heard by all that play it. With none they are of a memory of "
            "its own.")
      .property("column", &PhSignalFormulaNode::column,
                &PhSignalFormulaNode::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .method("columnOptions", &PhSignalFormulaNode::columnOptions)
      .meta(PhMeta::ReadOnly)
      .property("rows", &PhSignalFormulaNode::rows,
                &PhSignalFormulaNode::setRows)
      .meta(PhMeta::Description,
            "With no table, how many rows the memory of its own has: as many "
            "as a delay line is long, in samples. Each channel has one, with 0 "
            "in every row to begin with.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, PhSignalFormulaNode::kMostRows)
      .property("wrap", &PhSignalFormulaNode::wrap,
                &PhSignalFormulaNode::setWrap)
      .meta(PhMeta::Description,
            "The last row is followed by the first. Off, what is read beyond "
            "an end is as the end is, and nothing is written there.")
      .readOnlyProperty("status", &PhSignalFormulaNode::status)
      .meta(PhMeta::Description, "Whether it can be worked out as it is.");
}
