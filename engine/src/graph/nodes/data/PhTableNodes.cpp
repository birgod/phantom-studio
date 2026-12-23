#include "graph/nodes/data/PhTableNodes.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

constexpr const char *kNoTable = "No table: choose a Table asset";

std::string optionsOf(const PhRef<PhTableResource> &table) {
  const auto shared = table.shared();
  return shared ? shared->columnOptions() : std::string();
}

bool isNothing(const PhVariant &value) {
  return !value.isValid() || value.isNull();
}

} // namespace

// --- Table Row ---------------------------------------------------------------

struct PhTableRowNode::Impl {
  explicit Impl(PhTableRowNode *node) : status(node) {}

  PhRef<PhTableResource> table;
  std::string by;
  std::string column;
  PhStatus status;

  // What was read last: the table's changes, the pin's and the settings'.
  uint64_t seenTable = 0;
  uint64_t seenRow = 0;
  bool read = false;
};

PhTableRowNode::PhTableRowNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Table Row");
  // Every frame: a table is written from anywhere, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("row", "any")->setValue(0.0);
  addOutput("value", "any");
  addOutput("row", "json");
  addOutput("index", "number");
  addOutput("found", "bool");
}

PhTableRowNode::~PhTableRowNode() = default;

PhRef<PhTableResource> PhTableRowNode::table() const {
  return _impl->table.shared();
}
void PhTableRowNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->read = false;
  notifyPropertyChanged("table");
}

const std::string &PhTableRowNode::by() const { return _impl->by; }
void PhTableRowNode::setBy(const std::string &column) {
  if (_impl->by == column)
    return;
  _impl->by = column;
  _impl->read = false;
  notifyPropertyChanged("by");
}

const std::string &PhTableRowNode::column() const { return _impl->column; }
void PhTableRowNode::setColumn(const std::string &column) {
  if (_impl->column == column)
    return;
  _impl->column = column;
  _impl->read = false;
  notifyPropertyChanged("column");
}

std::string PhTableRowNode::columnOptions() const {
  return optionsOf(_impl->table);
}

PhDiagnostic PhTableRowNode::status() const { return _impl->status.get(); }

void PhTableRowNode::onStart() {
  PhGraphNode::onStart();
  _impl->read = false;
}

void PhTableRowNode::process() {
  const auto table = _impl->table.shared();
  if (!table) {
    _impl->status.error(kNoTable);
    return;
  }
  // Asked for before it is read: what comes after is for the next time.
  const uint64_t changes = table->changes();
  const PhGraphPort *row = findInput("row");
  if (std::exchange(_impl->read, true) && changes == _impl->seenTable &&
      row->revision() == _impl->seenRow)
    return;
  _impl->seenTable = changes;
  _impl->seenRow = row->revision();

  const std::string missing =
      !_impl->by.empty() && !table->hasColumn(_impl->by) ? _impl->by
      : !_impl->column.empty() && !table->hasColumn(_impl->column)
          ? _impl->column
          : std::string();
  if (missing.empty())
    _impl->status.ok("Ready");
  else
    _impl->status.error("The table has no column " + missing);

  const PhVariant &wanted = row->value();
  int64_t at = -1;
  if (!_impl->by.empty()) {
    at = table->find(_impl->by, wanted);
  } else if (const auto place =
                 phPlaceIn(static_cast<size_t>(table->rowCount()), wanted)) {
    at = static_cast<int64_t>(*place);
  }
  findOutput("value")->setValue(at >= 0 && !_impl->column.empty()
                                    ? table->value(at, _impl->column)
                                    : PhVariant());
  findOutput("row")->setValue(at >= 0 ? table->row(at) : PhVariant());
  findOutput("index")->setValue(PhVariant(at));
  findOutput("found")->setValue(PhVariant(at >= 0));
}

// --- Table Column ------------------------------------------------------------

struct PhTableColumnNode::Impl {
  explicit Impl(PhTableColumnNode *node) : status(node) {}

  PhRef<PhTableResource> table;
  std::string column;
  PhStatus status;
  uint64_t seen = 0;
  bool read = false;
};

PhTableColumnNode::PhTableColumnNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Table Column");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("list", "json");
  addOutput("count", "number");
}

PhTableColumnNode::~PhTableColumnNode() = default;

PhRef<PhTableResource> PhTableColumnNode::table() const {
  return _impl->table.shared();
}
void PhTableColumnNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->read = false;
  notifyPropertyChanged("table");
}
const std::string &PhTableColumnNode::column() const { return _impl->column; }
void PhTableColumnNode::setColumn(const std::string &column) {
  if (_impl->column == column)
    return;
  _impl->column = column;
  _impl->read = false;
  notifyPropertyChanged("column");
}
std::string PhTableColumnNode::columnOptions() const {
  return optionsOf(_impl->table);
}
PhDiagnostic PhTableColumnNode::status() const { return _impl->status.get(); }

void PhTableColumnNode::onStart() {
  PhGraphNode::onStart();
  _impl->read = false;
}

void PhTableColumnNode::process() {
  const auto table = _impl->table.shared();
  if (!table) {
    _impl->status.error(kNoTable);
    return;
  }
  const uint64_t changes = table->changes();
  if (std::exchange(_impl->read, true) && changes == _impl->seen)
    return;
  _impl->seen = changes;
  if (_impl->column.empty())
    _impl->status.error("No column: choose one");
  else if (!table->hasColumn(_impl->column))
    _impl->status.error("The table has no column " + _impl->column);
  else
    _impl->status.ok("Ready");
  PhValueList cells = table->cells(_impl->column);
  findOutput("count")->setValue(PhVariant(static_cast<double>(cells.size())));
  findOutput("list")->setValue(phListValue(std::move(cells)));
}

// --- Write Table -------------------------------------------------------------

struct PhWriteTableNode::Impl {
  PhRef<PhTableResource> table;
  PhTableEdit operation = PhTableEdit::SetValue;
  std::string by;
  std::string column;
  PhGraphTriggerState trigger;
  std::string error;

  // Which row it was; -1 for none.
  int64_t write(const PhVariant &row, const PhVariant &value) const {
    const auto into = table.shared();
    if (!into)
      throw std::invalid_argument(kNoTable);
    if (operation == PhTableEdit::AddRow)
      return into->addRow(value);
    if (operation == PhTableEdit::Clear || operation == PhTableEdit::Reset) {
      operation == PhTableEdit::Clear ? into->clear() : into->reset();
      return -1;
    }

    if (operation == PhTableEdit::SetColumn) {
      into->setColumn(column, value);
      return -1;
    }

    int64_t at = -1;
    if (by.empty()) {
      const auto place = phPlaceIn(static_cast<size_t>(into->rowCount()), row);
      if (!place)
        throw std::invalid_argument("the table has no row " + phValueText(row));
      at = static_cast<int64_t>(*place);
    } else {
      if (!into->hasColumn(by))
        throw std::invalid_argument("the table has no column " + by);
      if (isNothing(row))
        throw std::invalid_argument("no " + by + " to look for");
      at = into->find(by, row);
    }
    if (operation == PhTableEdit::RemoveRow) {
      // One that is not there is as wanted.
      if (at >= 0)
        into->removeRow(at);
      return at;
    }

    if (operation == PhTableEdit::SetValue && !into->hasColumn(column))
      throw std::invalid_argument(column.empty()
                                      ? "no column: choose one"
                                      : "the table has no column " + column);
    const PhVariant values = operation == PhTableEdit::SetValue
                                 ? phObjectValue({{column, value}})
                                 : value;
    if (at >= 0) {
      into->setRow(at, values);
      return at;
    }
    PhValueObject made = phMembersOf(values);
    if (made.empty() && !phItemsOf(values).empty())
      throw std::invalid_argument(
          "a new row is made of a dictionary by the columns' names");
    made[by] = row;
    return into->addRow(phObjectValue(std::move(made)));
  }
};

PhWriteTableNode::PhWriteTableNode() : _impl(std::make_unique<Impl>()) {
  setName("Write Table");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("row", "any")->setValue(0.0);
  addInput("value", "any");
  addOutput("index", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhWriteTableNode::~PhWriteTableNode() = default;

PhRef<PhTableResource> PhWriteTableNode::table() const {
  return _impl->table.shared();
}
void PhWriteTableNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  notifyPropertyChanged("table");
}

PhTableEdit PhWriteTableNode::operation() const { return _impl->operation; }
void PhWriteTableNode::setOperation(PhTableEdit operation) {
  if (_impl->operation == operation)
    return;
  _impl->operation = operation;
  notifyPropertyChanged("operation");
}

const std::string &PhWriteTableNode::by() const { return _impl->by; }
void PhWriteTableNode::setBy(const std::string &column) {
  if (_impl->by == column)
    return;
  _impl->by = column;
  notifyPropertyChanged("by");
}

const std::string &PhWriteTableNode::column() const { return _impl->column; }
void PhWriteTableNode::setColumn(const std::string &column) {
  if (_impl->column == column)
    return;
  _impl->column = column;
  notifyPropertyChanged("column");
}

std::string PhWriteTableNode::columnOptions() const {
  return optionsOf(_impl->table);
}

std::string PhWriteTableNode::failureMessage() const { return _impl->error; }

void PhWriteTableNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->error.clear();
}

void PhWriteTableNode::process() {
  if (!_impl->trigger.detect(findInput("trigger")->value()))
    return;
  _impl->error.clear();
  try {
    findOutput("index")->setValue(PhVariant(
        _impl->write(findInput("row")->value(), findInput("value")->value())));
  } catch (const std::invalid_argument &e) {
    _impl->error = e.what();
  }
  findOutput("error")->setValue(PhVariant(_impl->error));
  trigger(_impl->error.empty() ? "done" : "failed");
}

// --- Table Curve -------------------------------------------------------------

struct PhTableCurveNode::Impl {
  explicit Impl(PhTableCurveNode *node) : status(node) {}

  PhRef<PhTableResource> table;
  std::string xColumn;
  std::string yColumn;
  PhTableBetween between = PhTableBetween::Linear;
  PhStatus status;

  std::vector<std::pair<double, double>> points; // by x
  uint64_t seenTable = 0;
  bool read = false;

  void readPoints(const PhTableResource &from) {
    points.clear();
    const std::vector<double> y = from.numbers(yColumn);
    const std::vector<double> x =
        xColumn.empty() ? std::vector<double>() : from.numbers(xColumn);
    for (size_t i = 0; i < y.size(); ++i)
      if (xColumn.empty())
        points.emplace_back(static_cast<double>(i), y[i]);
      // Written to between the two: the rest is there the next time.
      else if (i < x.size())
        points.emplace_back(x[i], y[i]);
    std::ranges::stable_sort(points, {}, &std::pair<double, double>::first);
  }

  double at(double x) const {
    // The first point after it.
    const auto next = std::ranges::upper_bound(
        points, x, {}, &std::pair<double, double>::first);
    if (next == points.begin())
      return points.front().second;
    const auto last = std::prev(next);
    if (next == points.end() || between == PhTableBetween::Step)
      return last->second;
    double t = (x - last->first) / (next->first - last->first);
    if (between == PhTableBetween::Smooth)
      t = t * t * (3.0 - 2.0 * t);
    return last->second + (next->second - last->second) * t;
  }
};

PhTableCurveNode::PhTableCurveNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Table Curve");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("x", "number")->setValue(0.0);
  addOutput("y", "number");
}

PhTableCurveNode::~PhTableCurveNode() = default;

PhRef<PhTableResource> PhTableCurveNode::table() const {
  return _impl->table.shared();
}
void PhTableCurveNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->read = false;
  notifyPropertyChanged("table");
}

const std::string &PhTableCurveNode::xColumn() const { return _impl->xColumn; }
void PhTableCurveNode::setXColumn(const std::string &column) {
  if (_impl->xColumn == column)
    return;
  _impl->xColumn = column;
  _impl->read = false;
  notifyPropertyChanged("xColumn");
}

const std::string &PhTableCurveNode::yColumn() const { return _impl->yColumn; }
void PhTableCurveNode::setYColumn(const std::string &column) {
  if (_impl->yColumn == column)
    return;
  _impl->yColumn = column;
  _impl->read = false;
  notifyPropertyChanged("yColumn");
}

std::string PhTableCurveNode::columnOptions() const {
  return optionsOf(_impl->table);
}

PhTableBetween PhTableCurveNode::between() const { return _impl->between; }
void PhTableCurveNode::setBetween(PhTableBetween between) {
  if (_impl->between == between)
    return;
  _impl->between = between;
  notifyPropertyChanged("between");
}

PhDiagnostic PhTableCurveNode::status() const { return _impl->status.get(); }

void PhTableCurveNode::onStart() {
  PhGraphNode::onStart();
  _impl->read = false;
}

void PhTableCurveNode::process() {
  const auto table = _impl->table.shared();
  if (!table) {
    _impl->status.error(kNoTable);
    return;
  }
  const uint64_t changes = table->changes();
  if (!std::exchange(_impl->read, true) || changes != _impl->seenTable) {
    _impl->seenTable = changes;
    _impl->readPoints(*table);
    if (!table->hasColumn(_impl->yColumn))
      _impl->status.error(_impl->yColumn.empty()
                              ? "No column: choose the one y is in"
                              : "The table has no column " + _impl->yColumn);
    else if (!_impl->xColumn.empty() && !table->hasColumn(_impl->xColumn))
      _impl->status.error("The table has no column " + _impl->xColumn);
    else
      _impl->status.ok("Ready");
  }
  const double x = findInput("x")->value().toReal();
  if (_impl->points.empty() || std::isnan(x))
    return;
  findOutput("y")->setValue(_impl->at(x));
}

PH_REGISTRATION {
  PhType<PhTableRowNode>("TableRowNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Table Row")
      .typeMeta(PhMeta::Description,
                "A row of a Table as it is now, as a dictionary, and one value "
                "of it. index is which row it is, -1 for none.")
      .property("table", &PhTableRowNode::table, &PhTableRowNode::setTable)
      .property("by", &PhTableRowNode::by, &PhTableRowNode::setBy)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The column to look in for what comes in at row: the first row "
            "that has it. Empty, row is the row's number: 0 is the first and "
            "-1 the last.")
      .property("column", &PhTableRowNode::column, &PhTableRowNode::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "The column value is taken from.")
      .method("columnOptions", &PhTableRowNode::columnOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("status", &PhTableRowNode::status)
      .meta(PhMeta::Description, "Whether it has a table to read.");

  PhEnum<PhTableEdit>("TableEdit")
      .module("Graph")
      .value("SetValue", PhTableEdit::SetValue)
      .value("SetRow", PhTableEdit::SetRow)
      .value("AddRow", PhTableEdit::AddRow)
      .value("RemoveRow", PhTableEdit::RemoveRow)
      .value("Clear", PhTableEdit::Clear)
      .value("Reset", PhTableEdit::Reset)
      .value("SetColumn", PhTableEdit::SetColumn);
  PhType<PhTableColumnNode>("TableColumnNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Table Column")
      .typeMeta(PhMeta::Description,
                "A column of a Table as a list, as it is now. Write Table with "
                "SetColumn takes one back.")
      .property("table", &PhTableColumnNode::table,
                &PhTableColumnNode::setTable)
      .property("column", &PhTableColumnNode::column,
                &PhTableColumnNode::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .method("columnOptions", &PhTableColumnNode::columnOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("status", &PhTableColumnNode::status)
      .meta(PhMeta::Description, "Whether it has a table to read.");

  PhType<PhWriteTableNode>("WriteTableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Write Table")
      .typeMeta(PhMeta::Description,
                "Writes to a Table when triggered: a value, a row, a new row. "
                "What is written is there until the last scene stops, unless "
                "the table is kept.")
      .property("table", &PhWriteTableNode::table, &PhWriteTableNode::setTable)
      .property("operation", &PhWriteTableNode::operation,
                &PhWriteTableNode::setOperation)
      .meta(PhMeta::Description,
            "SetRow and AddRow take a dictionary by the columns' names, or a "
            "list in their order. SetColumn takes a list from the first row "
            "down, and adds rows for what is over. Clear removes every row, "
            "and Reset has the table as it was at the start.")
      .property("by", &PhWriteTableNode::by, &PhWriteTableNode::setBy)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The column to look in for what comes in at row; what is set where "
            "there is none makes a new row. Empty, row is the row's number.")
      .property("column", &PhWriteTableNode::column,
                &PhWriteTableNode::setColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "The column SetValue and SetColumn set.")
      .method("columnOptions", &PhWriteTableNode::columnOptions)
      .meta(PhMeta::ReadOnly);

  PhEnum<PhTableBetween>("TableBetween")
      .module("Graph")
      .value("Step", PhTableBetween::Step)
      .value("Linear", PhTableBetween::Linear)
      .value("Smooth", PhTableBetween::Smooth);
  PhType<PhTableCurveNode>("TableCurveNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Table Curve")
      .typeMeta(PhMeta::Description,
                "A Table read as a curve: y for any x between its rows. Beyond "
                "the first and the last it stays as they are.")
      .property("table", &PhTableCurveNode::table, &PhTableCurveNode::setTable)
      .property("xColumn", &PhTableCurveNode::xColumn,
                &PhTableCurveNode::setXColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "Where x is found, in any order. Empty, the rows are one apart, "
            "from 0 on.")
      .property("yColumn", &PhTableCurveNode::yColumn,
                &PhTableCurveNode::setYColumn)
      .meta(PhMeta::OptionsMethod, "columnOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .property("between", &PhTableCurveNode::between,
                &PhTableCurveNode::setBetween)
      .meta(PhMeta::Description,
            "What is between two rows: the value of the one before, a "
            "straight line, or a smooth one.")
      .method("columnOptions", &PhTableCurveNode::columnOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("status", &PhTableCurveNode::status)
      .meta(PhMeta::Description, "Whether it has a table to read.");
}
