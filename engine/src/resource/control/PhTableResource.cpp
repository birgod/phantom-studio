#include "resource/control/PhTableResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

namespace {

constexpr size_t kMostRows = 1'000'000;
constexpr size_t kMostColumns = 1000;

// Of all there are: a scene stops on its thread while an asset is let go of on
// another. An asset takes itself out before it is gone.
struct Registry {
  std::mutex mutex;
  std::set<PhTableResource *> all;
  std::atomic<int> playing{0};
};
Registry &registry() {
  // Never freed: an asset may outlive every static there is.
  static auto *instance = new Registry;
  return *instance;
}

// One on its way out has nobody left to share it with. Told after the lock is
// let go of: who listens may let go of a table, or make one.
std::vector<std::shared_ptr<PhTableResource>> allTables() {
  std::vector<std::shared_ptr<PhTableResource>> found;
  std::lock_guard lock(registry().mutex);
  for (PhTableResource *each : registry().all)
    if (auto shared = each->weak_from_this().lock())
      found.push_back(std::move(shared));
  return found;
}

struct Rows {
  std::vector<std::string> columns;
  std::vector<PhValueList> rows; // each as long as there are columns
};

bool isNothing(const PhVariant &value) {
  return !value.isValid() || value.isNull();
}

// --- As text -----------------------------------------------------------------

PhVariant cellFrom(std::string_view text, bool quoted) {
  if (quoted)
    return PhVariant(std::string(text));
  if (text.empty())
    return {};
  if (text == "true" || text == "false")
    return PhVariant(text == "true");
  double number = 0.0;
  if (PhString::parseDouble(text, number) == text.size() &&
      std::isfinite(number))
    return PhVariant(number);
  return PhVariant(std::string(text));
}

// A quoted cell may hold the separator, a quote written twice, and a new line.
std::vector<std::vector<std::pair<std::string, bool>>>
readCells(std::string_view text) {
  if (text.starts_with("\xEF\xBB\xBF")) // what Excel begins a file with
    text.remove_prefix(3);
  const char separator =
      text.substr(0, text.find('\n')).find('\t') != std::string_view::npos
          ? '\t'
          : ',';
  std::vector<std::vector<std::pair<std::string, bool>>> lines(1);
  std::string cell;
  bool quoted = false;
  const auto finishCell = [&] {
    lines.back().emplace_back(quoted ? cell : std::string(PhString::trim(cell)),
                              quoted);
    cell.clear();
    quoted = false;
  };
  const auto finishLine = [&] {
    finishCell();
    // A line with nothing in it is none.
    if (lines.back().size() == 1 && lines.back()[0].first.empty() &&
        !lines.back()[0].second)
      lines.back().clear();
    else
      lines.emplace_back();
  };
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '"' && !quoted && PhString::trim(cell).empty()) {
      quoted = true;
      cell.clear();
      for (++i; i < text.size(); ++i) {
        if (text[i] != '"')
          cell += text[i];
        else if (i + 1 < text.size() && text[i + 1] == '"')
          cell += text[++i];
        else
          break;
      }
    } else if (c == separator) {
      finishCell();
    } else if (c == '\n') {
      finishLine();
    } else if (!quoted) {
      cell += c;
    } // and what follows a closing quote is no part of the cell
  }
  finishLine();
  lines.pop_back(); // the one after the last, or the last that was none
  return lines;
}

Rows readTable(std::string_view text) {
  const auto lines = readCells(text);
  Rows read;
  if (lines.empty())
    return read;
  for (const auto &[name, quoted] : lines.front()) {
    // Every column has a name, and no two the same one.
    std::string wanted =
        name.empty() ? std::format("column{}", read.columns.size() + 1) : name;
    const std::string first = wanted;
    for (int i = 2;
         std::ranges::find(read.columns, wanted) != read.columns.end(); ++i)
      wanted = std::format("{} {}", first, i);
    read.columns.push_back(std::move(wanted));
    if (read.columns.size() == kMostColumns)
      break;
  }
  for (size_t i = 1; i < lines.size() && read.rows.size() < kMostRows; ++i) {
    PhValueList row(read.columns.size());
    for (size_t c = 0; c < std::min(row.size(), lines[i].size()); ++c) {
      const auto &[cell, quoted] = lines[i][c];
      row[c] = cellFrom(cell, quoted);
      // A list or an object is quoted for the commas in it.
      if (quoted && (cell.starts_with('[') || cell.starts_with('{')))
        if (auto value = phValueFromJson(cell); value && phIsStructured(*value))
          row[c] = std::move(*value);
    }
    read.rows.push_back(std::move(row));
  }
  return read;
}

std::string cellText(const PhVariant &value) {
  const std::string text = phValueText(value);
  const bool saysItself =
      !value.isString() || (text == PhString::trim(text) && !text.empty() &&
                            cellFrom(text, false).isString());
  if (saysItself && text.find_first_of(",\"\n\r\t") == std::string::npos)
    return text;
  std::string quoted = "\"";
  for (const char c : text) {
    quoted += c;
    if (c == '"')
      quoted += c;
  }
  return quoted + "\"";
}

std::string writeTable(const Rows &table) {
  std::string text;
  const auto line = [&](const auto &cells, const auto &written) {
    // A row of one empty cell would be a line with nothing in it: no row.
    std::string made;
    bool first = true;
    for (const auto &cell : cells) {
      made += std::exchange(first, false) ? "" : ", ";
      made += written(cell);
    }
    text += made.empty() ? "\"\"" : made;
    text += '\n';
  };
  if (table.columns.empty())
    return text;
  line(table.columns,
       [](const std::string &name) { return cellText(PhVariant(name)); });
  for (const PhValueList &row : table.rows)
    line(row, cellText);
  return text;
}

// --- Cells -------------------------------------------------------------------

PhVariant held(const PhVariant &value) {
  if (isNothing(value))
    return {};
  if (value.isReal() && !std::isfinite(value.toReal()))
    throw std::invalid_argument("a table cannot hold what is no number");
  if (value.isBool() || value.isNumeric() || value.isString() ||
      phIsStructured(value))
    return value;
  if (const auto numbers = PhNumericValue::from(value))
    return phListValue({numbers->all().begin(), numbers->all().end()});
  const std::string text = phValueText(value);
  if (text.empty() || !value.isObjectRef())
    throw std::invalid_argument(
        "a table cannot hold this: only numbers, texts, lists and objects");
  return PhVariant(text);
}

} // namespace

struct PhTableResource::Impl {
  mutable std::mutex mutex;
  std::string text;
  Rows start;
  // What it is while it is not that.
  std::optional<Rows> now;
  bool resetWhenStopped = true;
  std::atomic<uint64_t> changes{1};

  // --- The caller holds the mutex. ------------------------------------------

  const Rows &shown() const { return now ? *now : start; }
  Rows &written() {
    if (!now)
      now = start;
    return *now;
  }
  static std::optional<size_t> columnIn(const Rows &table,
                                        const std::string &column) {
    const auto at = std::ranges::find(table.columns, column);
    return at == table.columns.end()
               ? std::nullopt
               : std::optional(static_cast<size_t>(at - table.columns.begin()));
  }
  static size_t placeOf(const Rows &table, int64_t row) {
    const auto at = phPlaceIn(table.rows.size(), PhVariant(row));
    if (!at)
      throw std::invalid_argument(std::format(
          "there is no row {}: the table has {}", row, table.rows.size()));
    return *at;
  }

  // The row `values` makes of `row`, checked before anything is changed.
  static PhValueList filled(const Rows &table, PhValueList row,
                            const PhVariant &values) {
    row.resize(table.columns.size());
    const PhValueObject members = phMembersOf(values);
    if (!members.empty()) {
      for (const auto &[name, value] : members) {
        const auto column = columnIn(table, name);
        if (!column)
          throw std::invalid_argument("the table has no column " + name);
        row[*column] = held(value);
      }
      return row;
    }
    const PhValueList list = phItemsOf(values);
    if (list.size() > row.size())
      throw std::invalid_argument(std::format(
          "{} values, and the table has {} columns", list.size(), row.size()));
    for (size_t i = 0; i < list.size(); ++i)
      row[i] = held(list[i]);
    return row;
  }

  void changed() { changes.fetch_add(1, std::memory_order_release); }
};

PhTableResource::PhTableResource() : _impl(std::make_unique<Impl>()) {
  std::lock_guard lock(registry().mutex);
  registry().all.insert(this);
}

PhTableResource::~PhTableResource() {
  std::lock_guard lock(registry().mutex);
  registry().all.erase(this);
}

std::string PhTableResource::table() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->text;
}

void PhTableResource::setTable(const std::string &text) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->text == text)
      return;
    _impl->text = text;
    _impl->start = readTable(text);
    _impl->changed();
  }
  notifyPropertyChanged("table");
}

bool PhTableResource::resetWhenStopped() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->resetWhenStopped;
}

void PhTableResource::setResetWhenStopped(bool reset) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->resetWhenStopped == reset)
      return;
    _impl->resetWhenStopped = reset;
  }
  notifyPropertyChanged("resetWhenStopped");
}

std::vector<std::string> PhTableResource::columns() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->shown().columns;
}

std::string PhTableResource::columnOptions() const {
  std::string options;
  for (const std::string &column : columns())
    options += column + "\n";
  return options;
}

int64_t PhTableResource::rowCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int64_t>(_impl->shown().rows.size());
}

bool PhTableResource::hasColumn(const std::string &column) const {
  std::lock_guard lock(_impl->mutex);
  return Impl::columnIn(_impl->shown(), column).has_value();
}

PhVariant PhTableResource::value(int64_t row, const std::string &column) const {
  std::lock_guard lock(_impl->mutex);
  const Rows &table = _impl->shown();
  const auto at = phPlaceIn(table.rows.size(), PhVariant(row));
  const auto in = Impl::columnIn(table, column);
  return at && in ? table.rows[*at][*in] : PhVariant();
}

PhVariant PhTableResource::row(int64_t row) const {
  std::lock_guard lock(_impl->mutex);
  const Rows &table = _impl->shown();
  const auto at = phPlaceIn(table.rows.size(), PhVariant(row));
  if (!at)
    return {};
  PhValueObject members;
  for (size_t i = 0; i < table.columns.size(); ++i)
    if (!isNothing(table.rows[*at][i]))
      members[table.columns[i]] = table.rows[*at][i];
  return phObjectValue(std::move(members));
}

int64_t PhTableResource::find(const std::string &column,
                              const PhVariant &value) const {
  std::lock_guard lock(_impl->mutex);
  const Rows &table = _impl->shown();
  const auto in = Impl::columnIn(table, column);
  if (!in)
    return -1;
  const auto at = std::ranges::find_if(table.rows, [&](const auto &row) {
    return phSameValue(row[*in], value);
  });
  return at == table.rows.end() ? -1 : at - table.rows.begin();
}

std::vector<PhVariant> PhTableResource::cells(const std::string &column) const {
  std::lock_guard lock(_impl->mutex);
  const Rows &table = _impl->shown();
  std::vector<PhVariant> cells;
  if (const auto in = Impl::columnIn(table, column)) {
    cells.reserve(table.rows.size());
    for (const PhValueList &row : table.rows)
      cells.push_back(row[*in]);
  }
  return cells;
}

std::vector<double> PhTableResource::numbers(const std::string &column) const {
  std::lock_guard lock(_impl->mutex);
  const Rows &table = _impl->shown();
  std::vector<double> numbers;
  if (const auto in = Impl::columnIn(table, column)) {
    numbers.reserve(table.rows.size());
    for (const PhValueList &row : table.rows)
      numbers.push_back(row[*in].isNumeric() ? row[*in].toReal() : 0.0);
  }
  return numbers;
}

std::vector<std::vector<double>>
PhTableResource::numbersOf(std::span<const std::string> columns,
                           double none) const {
  std::lock_guard lock(_impl->mutex);
  const Rows &table = _impl->shown();
  std::vector<std::vector<double>> all(columns.size());
  for (size_t i = 0; i < columns.size(); ++i) {
    const auto in = Impl::columnIn(table, columns[i]);
    if (!in)
      continue;
    all[i].reserve(table.rows.size());
    for (const PhValueList &row : table.rows)
      all[i].push_back(row[*in].isNumeric() ? row[*in].toReal() : none);
  }
  return all;
}

void PhTableResource::setValue(int64_t row, const std::string &column,
                               const PhVariant &value) {
  {
    std::lock_guard lock(_impl->mutex);
    const auto in = Impl::columnIn(_impl->shown(), column);
    if (!in)
      throw std::invalid_argument("the table has no column " + column);
    const size_t at = Impl::placeOf(_impl->shown(), row);
    PhVariant cell = held(value);
    _impl->written().rows[at][*in] = std::move(cell);
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::setColumn(const std::string &column,
                                const PhVariant &values) {
  PhValueList cells = phItemsOf(values);
  if (cells.size() > kMostRows)
    throw std::invalid_argument(
        std::format("a table has no more than {} rows", kMostRows));
  for (PhVariant &cell : cells)
    cell = held(cell);
  {
    std::lock_guard lock(_impl->mutex);
    const Rows &table = _impl->shown();
    const bool isMade = table.columns.empty() && !column.empty();
    const auto in = isMade ? 0 : Impl::columnIn(table, column);
    if (!in)
      throw std::invalid_argument(column.empty()
                                      ? "no column: choose one"
                                      : "the table has no column " + column);
    Rows &written = _impl->written();
    if (isMade)
      written.columns.push_back(column);
    if (written.rows.size() < cells.size())
      written.rows.resize(cells.size(), PhValueList(written.columns.size()));
    for (size_t row = 0; row < cells.size(); ++row)
      written.rows[row][*in] = std::move(cells[row]);
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::setAll(
    std::span<const std::pair<std::string, std::vector<double>>> columns) {
  Rows made;
  size_t rows = 0;
  for (const auto &[name, numbers] : columns) {
    made.columns.push_back(name);
    rows = std::max(rows, std::min(numbers.size(), kMostRows));
  }
  made.rows.assign(rows, PhValueList(columns.size()));
  for (size_t c = 0; c < columns.size(); ++c)
    for (size_t row = 0; row < std::min(columns[c].second.size(), rows); ++row)
      if (std::isfinite(columns[c].second[row]))
        made.rows[row][c] = PhVariant(columns[c].second[row]);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->now = std::move(made);
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::setNumbers(
    const std::string &column,
    std::span<const std::pair<int64_t, double>> numbers, int64_t rows) {
  {
    std::lock_guard lock(_impl->mutex);
    const Rows &table = _impl->shown();
    const bool isMade = table.columns.empty() && !column.empty();
    const auto in = isMade ? 0 : Impl::columnIn(table, column);
    if (!in)
      throw std::invalid_argument("the table has no column " + column);
    Rows &written = _impl->written();
    if (isMade)
      written.columns.push_back(column);
    const size_t wanted =
        std::min(static_cast<size_t>(std::max<int64_t>(rows, 0)), kMostRows);
    if (written.rows.size() < wanted)
      written.rows.resize(wanted, PhValueList(written.columns.size()));
    for (const auto &[row, number] : numbers)
      if (row >= 0 && static_cast<size_t>(row) < written.rows.size() &&
          std::isfinite(number))
        written.rows[static_cast<size_t>(row)][*in] = PhVariant(number);
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::setRow(int64_t row, const PhVariant &values) {
  {
    std::lock_guard lock(_impl->mutex);
    const Rows &table = _impl->shown();
    const size_t at = Impl::placeOf(table, row);
    PhValueList made = Impl::filled(table, table.rows[at], values);
    _impl->written().rows[at] = std::move(made);
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

int64_t PhTableResource::addRow(const PhVariant &values) {
  int64_t at = 0;
  {
    std::lock_guard lock(_impl->mutex);
    Rows made;
    const Rows *table = &_impl->shown();
    if (table->columns.empty()) {
      for (const auto &[name, value] : phMembersOf(values))
        made.columns.push_back(name);
      if (made.columns.empty())
        throw std::invalid_argument(
            "the table has no columns: write their names in its first line");
      table = &made;
    }
    if (table->rows.size() >= kMostRows)
      throw std::invalid_argument(
          std::format("the table is full: {} rows", kMostRows));
    PhValueList row = Impl::filled(*table, {}, values);
    Rows &written = _impl->written();
    if (table == &made)
      written.columns = std::move(made.columns);
    written.rows.push_back(std::move(row));
    at = static_cast<int64_t>(written.rows.size()) - 1;
    _impl->changed();
  }
  notifyPropertyChanged("current");
  return at;
}

void PhTableResource::removeRow(int64_t row) {
  {
    std::lock_guard lock(_impl->mutex);
    const size_t at = Impl::placeOf(_impl->shown(), row);
    auto &rows = _impl->written().rows;
    rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(at));
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::clear() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->shown().rows.empty())
      return;
    _impl->written().rows.clear();
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::reset() {
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->now)
      return;
    _impl->now.reset();
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

void PhTableResource::keep() {
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->now)
      return;
    _impl->start = std::move(*_impl->now);
    _impl->now.reset();
    _impl->text = writeTable(_impl->start);
  }
  markDirty();
  notifyPropertyChanged("table");
  notifyPropertyChanged("current");
}

std::string PhTableResource::current() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->now ? writeTable(*_impl->now) : _impl->text;
}

void PhTableResource::setCurrent(const std::string &text) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->now = readTable(text);
    _impl->changed();
  }
  notifyPropertyChanged("current");
}

bool PhTableResource::isWritten() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->now.has_value();
}

bool PhTableResource::isLive() const {
  std::lock_guard lock(_impl->mutex);
  return registry().playing > 0 || _impl->now;
}

uint64_t PhTableResource::changes() const {
  return _impl->changes.load(std::memory_order_acquire);
}

void PhTableResource::sceneStarted() {
  if (registry().playing++ > 0)
    return;
  for (const auto &each : allTables())
    each->notifyPropertyChanged("live");
}

void PhTableResource::sceneStopped() {
  if (--registry().playing > 0)
    return;
  for (const auto &each : allTables()) {
    if (each->resetWhenStopped())
      each->reset();
    each->notifyPropertyChanged("live");
  }
}

PH_REGISTRATION {
  using R = PhTableResource;
  PhType<R>("TableResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "table")
      .typeMeta(PhMeta::Label, "Table")
      .typeMeta(PhMeta::Description,
                "Rows of values under named columns, for graphs to read and "
                "write while they play. What is written to it while scenes "
                "play is not saved, unless it is kept.")
      .property("table", &R::table, &R::setTable)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::EditorVisibleWhen, "live")
      .meta(PhMeta::EditorVisibleEquals, PhVariant(false))
      .meta(PhMeta::Description,
            "What it starts with: a line of column names, then one for each "
            "row, cut by commas, or by tabs as they are pasted from a "
            "spreadsheet. A cell with a comma in it goes in quotes.")
      .property("current", &R::current, &R::setCurrent)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::EditorVisibleWhen, "live")
      .meta(PhMeta::Description, "What it is now.")
      .property("resetWhenStopped", &R::resetWhenStopped,
                &R::setResetWhenStopped)
      .meta(PhMeta::Description,
            "When the last scene stops, it is back at what it starts with. "
            "Off, it stays as it is until the project is closed.")
      .readOnlyProperty("live", &R::isLive)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("rowCount", &R::rowCount)
      .meta(PhMeta::Transient)
      .method("columns", &R::columns)
      .meta(PhMeta::ReadOnly)
      .method("columnOptions", &R::columnOptions)
      .meta(PhMeta::ReadOnly)
      .method("value", &R::value)
      .params({"row", "column"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "A cell as it is now. Row -1 is the last one.")
      .method("row", &R::row)
      .params({"row"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "A row as an object by its columns.")
      .method("find", &R::find)
      .params({"column", "value"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The first row with this value in the column, -1 for none.")
      .method("setValue", &R::setValue)
      .params({"row", "column", "value"})
      .method("setColumn", &R::setColumn)
      .params({"column", "values"})
      .meta(PhMeta::Description,
            "Set the cells of a column from the first row down, with new rows "
            "where the list is longer than the table.")
      .method("setRow", &R::setRow)
      .params({"row", "values"})
      .meta(PhMeta::Description,
            "Set the cells of a row: an object by columns, or a list in their "
            "order.")
      .method("addRow", &R::addRow)
      .params({"values"})
      .meta(PhMeta::Description, "Add a row at the end. Returns which it is.")
      .method("removeRow", &R::removeRow)
      .params({"row"})
      .method("clear", &R::clear)
      .meta(PhMeta::Description, "Remove every row.")
      .method("reset", &R::reset)
      .meta(PhMeta::AssetAction, "Reset")
      .meta(PhMeta::Description, "Back at what it starts with.")
      .method("keep", &R::keep)
      .meta(PhMeta::AssetAction, "Keep Current")
      .meta(PhMeta::Description,
            "Make what it is now what it starts with, to be saved.");
}
