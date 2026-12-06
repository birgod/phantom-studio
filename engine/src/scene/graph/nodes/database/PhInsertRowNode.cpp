#include "scene/graph/nodes/database/PhInsertRowNode.hpp"

#include "db/PhSqlJson.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/database/PhDatabaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphTriggerState.hpp"

#include <algorithm>
#include <deque>
#include <future>

namespace {
constexpr const char *kTrigger = "trigger";
} // namespace

struct PhInsertRowNode::Impl {
  PhRef<PhDatabaseResource> database;
  std::string table;
  std::vector<std::string> columns;

  PhGraphTriggerState trigger;
  // Rows asked for and not answered yet, oldest first: answered in order.
  std::deque<std::future<PhDatabaseResource::Outcome>> pending;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhInsertRowNode::PhInsertRowNode() : _impl(std::make_unique<Impl>()) {
  setName("Insert Row");
  // Every frame, so a trigger is taken with that frame's values. Run only
  // because it waits for answers (needsGraphTick), it would hold the trigger
  // back a frame, and the next one would take its place.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput(kTrigger);
  addOutput("error", "string");
  addOutput("waiting", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

PhInsertRowNode::~PhInsertRowNode() = default;

PhRef<PhDatabaseResource> PhInsertRowNode::database() const {
  return _impl->database.shared();
}
void PhInsertRowNode::setDatabase(PhRef<PhDatabaseResource> database) {
  if (_impl->database.shared() == database.shared())
    return;
  _impl->database = database.shared();
  notifyPropertyChanged("database");
}

const std::string &PhInsertRowNode::table() const { return _impl->table; }
void PhInsertRowNode::setTable(const std::string &table) {
  if (_impl->table == table)
    return;
  _impl->table = table;
  notifyPropertyChanged("table");
}

const std::vector<std::string> &PhInsertRowNode::columns() const {
  return _impl->columns;
}
void PhInsertRowNode::setColumns(const std::vector<std::string> &columns) {
  std::vector<std::string> wanted;
  for (const auto &column : columns)
    if (!column.empty() && column != kTrigger &&
        std::ranges::find(wanted, column) == wanted.end())
      wanted.push_back(column);
  if (_impl->columns == wanted)
    return;
  _impl->columns = wanted;
  // A column that stays keeps its port, and what it is wired to.
  for (auto *port : getInputs()) {
    const std::string &name = port->getName();
    if (name != kTrigger && port->drivesProperty().empty() &&
        std::ranges::find(wanted, name) == wanted.end())
      removePort(port);
  }
  for (const auto &name : wanted)
    if (!findInput(name))
      addInput(name, "any");
  notifyPropertyChanged("columns");
}

std::string PhInsertRowNode::getTableListStr() const {
  const auto database = _impl->database.shared();
  return database ? database->getTableListStr() : std::string();
}

std::vector<std::string> PhInsertRowNode::tableColumns() const {
  const auto database = _impl->database.shared();
  std::vector<std::string> names;
  if (database)
    for (const auto &column : database->knownColumns(_impl->table))
      names.push_back(column.name);
  return names;
}

void PhInsertRowNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->pending.clear();
  _impl->error.clear();
}

bool PhInsertRowNode::needsGraphTick() const { return !_impl->pending.empty(); }

void PhInsertRowNode::process() {
  auto *trigger = findInput(kTrigger);
  if (trigger && _impl->trigger.detect(trigger->value())) {
    if (const auto database = _impl->database.shared()) {
      std::vector<PhSqlValue> values;
      values.reserve(_impl->columns.size());
      for (const auto &column : _impl->columns) {
        const auto *port = findInput(column);
        values.push_back(port ? phSqlValueFrom(port->value()) : PhSqlValue());
      }
      _impl->pending.push_back(
          database->insert(_impl->table, _impl->columns, std::move(values)));
    } else {
      _impl->error = "No database: choose a Database asset.";
      ++_impl->failedPulse;
    }
  }

  while (!_impl->pending.empty() &&
         _impl->pending.front().wait_for(std::chrono::seconds(0)) ==
             std::future_status::ready) {
    const auto outcome = _impl->pending.front().get();
    _impl->pending.pop_front();
    if (outcome.ok) {
      _impl->error.clear();
      ++_impl->donePulse;
    } else {
      _impl->error = outcome.error.message;
      ++_impl->failedPulse;
    }
  }

  findOutput("error")->setValue(PhVariant(_impl->error));
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_impl->pending.size())));
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(PhVariant(_impl->donePulse));
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(PhVariant(_impl->failedPulse));
}

PH_REGISTRATION {
  PhType<PhInsertRowNode>("InsertRowNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Database")
      .type_meta("label", std::string("Insert Row"))
      .type_meta(PhMeta::Description,
                 "Writes a row to a table of a Database asset when triggered, "
                 "a value per column from its inputs. It does not wait: rows "
                 "asked for together go in one transaction, and wait while "
                 "the database is not connected.")
      .property("database", &PhInsertRowNode::database,
                &PhInsertRowNode::setDatabase)
      .meta(PhMeta::Description, "The Database asset to write to.")
      .property(
          "table", [](const PhInsertRowNode &n) { return n.table(); },
          [](PhInsertRowNode &n, const std::string &v) { n.setTable(v); })
      .meta("options_method", "getTableListStr")
      // The list is what was last seen: a table made since is typed.
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The table to write to (schema.table where the database has "
            "schemas).")
      .method("getTableListStr", &PhInsertRowNode::getTableListStr)
      .meta(PhMeta::Internal, true)
      .property(
          "columns", [](const PhInsertRowNode &n) { return n.columns(); },
          [](PhInsertRowNode &n, const std::vector<std::string> &v) {
            n.setColumns(v);
          })
      .meta(PhMeta::Description,
            "The columns written, one per line: each is an input whose value "
            "goes in that column. Those left out take the table's default.")
      .method("tableColumns", &PhInsertRowNode::tableColumns)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The table's columns as the database has them, when they have "
            "been looked up (it looks them up meanwhile): what columns can "
            "start from.");
}
