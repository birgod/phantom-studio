#include "scene/graph/nodes/database/PhSqlQueryNode.hpp"

#include "db/PhSqlBind.hpp"
#include "db/PhSqlJson.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/database/PhDatabaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <array>
#include <stop_token>

namespace {
constexpr std::array<std::string_view, 1> kFixedInputs = {"trigger"};
} // namespace

struct PhSqlQueryNode::Impl {
  PhRef<PhDatabaseResource> database;
  std::string sql;
  PhSqlAccess access = PhSqlAccess::Read;

  // Taken in prepareJob() for the worker.
  std::shared_ptr<PhDatabaseResource> jobDatabase;
  std::string jobSql;
  PhSqlArgs jobArgs;
  PhSqlAccess jobAccess = PhSqlAccess::Read;
  std::stop_source jobStop;
  PhDatabaseResource::Outcome jobOutcome;

  // What the outputs show (graph thread).
  std::string rows = "[]";
  PhVariant first;
  int64_t rowCount = 0;
  int64_t affected = 0;
  int64_t insertId = 0;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhSqlQueryNode::PhSqlQueryNode() : _impl(std::make_unique<Impl>()) {
  setName("SQL Query");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addOutput("rows", "string");
  addOutput("first", "any");
  addOutput("rowCount", "number");
  addOutput("affected", "number");
  addOutput("insertId", "number");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

// The job uses this node's members: it ends before they go, not in the base's
// destructor.
PhSqlQueryNode::~PhSqlQueryNode() { onStop(); }

void PhSqlQueryNode::onStop() {
  _impl->jobStop.request_stop();
  PhAsyncGraphNode::onStop();
}

PhRef<PhDatabaseResource> PhSqlQueryNode::database() const {
  return _impl->database.shared();
}
void PhSqlQueryNode::setDatabase(PhRef<PhDatabaseResource> database) {
  if (_impl->database.shared() == database.shared())
    return;
  _impl->database = database.shared();
  notifyPropertyChanged("database");
}

const std::string &PhSqlQueryNode::sql() const { return _impl->sql; }
void PhSqlQueryNode::setSql(const std::string &sql) {
  if (_impl->sql == sql)
    return;
  _impl->sql = sql;
  // A parameter that stays keeps its port, and what it is wired to.
  const auto wanted = phSqlParamNames(sql);
  for (auto *port : getInputs()) {
    const std::string &name = port->getName();
    const bool fixed = std::find(kFixedInputs.begin(), kFixedInputs.end(),
                                 name) != kFixedInputs.end();
    if (!fixed && port->drivesProperty().empty() &&
        std::find(wanted.begin(), wanted.end(), name) == wanted.end())
      removePort(port);
  }
  for (const auto &name : wanted)
    if (!findInput(name))
      addInput(name, "any");
  notifyPropertyChanged("sql");
}

PhSqlAccess PhSqlQueryNode::access() const { return _impl->access; }
void PhSqlQueryNode::setAccess(PhSqlAccess access) {
  if (_impl->access == access)
    return;
  _impl->access = access;
  notifyPropertyChanged("access");
}

void PhSqlQueryNode::onAsyncReset() {
  _impl->rows = "[]";
  _impl->first = PhVariant();
  _impl->rowCount = 0;
  _impl->affected = 0;
  _impl->insertId = 0;
  _impl->error.clear();
}

bool PhSqlQueryNode::prepareJob() {
  auto *trigger = findInput("trigger");
  if (!trigger || !detectTrigger(trigger->value()))
    return false;
  _impl->jobDatabase = _impl->database.shared();
  _impl->jobSql = _impl->sql;
  _impl->jobAccess = _impl->access;
  _impl->jobArgs.clear();
  _impl->jobStop = std::stop_source();
  for (const auto &name : phSqlParamNames(_impl->sql))
    if (auto *port = findInput(name))
      _impl->jobArgs[name] = phSqlValueFrom(port->value());
  return true;
}

void PhSqlQueryNode::runJob() {
  if (!_impl->jobDatabase) {
    _impl->jobOutcome = {};
    _impl->jobOutcome.error.message = "No database: choose a Database asset.";
    return;
  }
  _impl->jobOutcome = _impl->jobDatabase->run(
      std::move(_impl->jobSql), std::move(_impl->jobArgs), _impl->jobAccess,
      _impl->jobStop.get_token());
  _impl->jobDatabase.reset();
}

void PhSqlQueryNode::publishResult() {
  const auto outcome = std::move(_impl->jobOutcome);
  if (!outcome.ok) {
    _impl->error = outcome.error.message;
    ++_impl->failedPulse;
    return;
  }
  const PhSqlResult &result = outcome.result;
  _impl->error.clear();
  _impl->rows = phSqlRowsJson(result);
  _impl->rowCount = static_cast<int64_t>(result.rows.size());
  _impl->first = !result.rows.empty() && !result.rows[0].empty()
                     ? phSqlValueToVariant(result.rows[0][0])
                     : PhVariant();
  _impl->affected = std::max<int64_t>(result.affectedRows, 0);
  _impl->insertId = result.lastInsertId.value_or(0);
  ++_impl->donePulse;
}

void PhSqlQueryNode::onProcessTick() {
  auto set = [&](const char *name, PhVariant value) {
    if (auto *port = findOutput(name))
      port->setValue(std::move(value));
  };
  set("rows", PhVariant(_impl->rows));
  set("first", _impl->first);
  set("rowCount", PhVariant(_impl->rowCount));
  set("affected", PhVariant(_impl->affected));
  set("insertId", PhVariant(_impl->insertId));
  set("error", PhVariant(_impl->error));
  if (_impl->donePulse > 0)
    set("done", PhVariant(_impl->donePulse));
  if (_impl->failedPulse > 0)
    set("failed", PhVariant(_impl->failedPulse));
}

PH_REGISTRATION {
  PhType<PhSqlQueryNode>("SqlQueryNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "Database")
      .type_meta(PhMeta::Description,
                 "Runs SQL on a Database asset when triggered. Each :name in "
                 "the SQL becomes an input whose value is passed as a "
                 "parameter. rows is JSON, an object per row.")
      .property("database", &PhSqlQueryNode::database,
                &PhSqlQueryNode::setDatabase)
      .meta(PhMeta::Description, "The Database asset to run it on.")
      .property(
          "sql", [](const PhSqlQueryNode &n) { return n.sql(); },
          [](PhSqlQueryNode &n, const std::string &v) { n.setSql(v); })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "One statement. Write :name where a value goes: each becomes an "
            "input of that name.")
      .property("access", &PhSqlQueryNode::access, &PhSqlQueryNode::setAccess)
      .meta(PhMeta::Description,
            "Read refuses a statement that would write; Write lets it.");
}
