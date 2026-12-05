#include "resource/database/PhDatabaseResource.hpp"

#include "PhEngine.hpp"
#include "db/PhDatabaseSettings.hpp"
#include "db/PhSqlBind.hpp"
#include "db/PhSqlJson.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <format>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;
using Outcome = PhDatabaseResource::Outcome;

// How long an idle connection goes before it is asked whether it still
// stands: a server drops connections quietly (a restart, a firewall's idle
// timeout), and the next statement should not be the one to find out.
constexpr auto kPingEvery = std::chrono::seconds(30);
// After a statement is stopped for taking too long, how long its answer is
// waited for before the caller is told anyway.
constexpr auto kCancelGrace = std::chrono::seconds(2);

struct Job {
  enum class Kind { Statement, Tables, Columns } kind = Kind::Statement;
  std::string sql; // the table for Columns
  PhSqlArgs args;
  PhSqlAccess access = PhSqlAccess::Read;
  std::promise<Outcome> promise;
  std::atomic<bool> abandoned{false};
};

Outcome failure(std::string message, bool connectionLost = false) {
  Outcome outcome;
  outcome.error.message = std::move(message);
  outcome.error.connectionLost = connectionLost;
  return outcome;
}

std::future<Outcome> ready(Outcome outcome) {
  std::promise<Outcome> promise;
  promise.set_value(std::move(outcome));
  return promise.get_future();
}

// Where the user data keeps `file` (a project path): under the project's
// name, at the path it has in the project, so two projects or two files do not
// share a copy.
std::filesystem::path userCopyOf(const std::string &file) {
  std::string project = "Project";
  if (const auto *opened = PhEngine::getInstance().getProject())
    project = opened->getName();
  for (char &c : project)
    if (std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ||
        static_cast<unsigned char>(c) < 32)
      c = '_';

  const std::string shortened = PhFilePath::shorten(file);
  std::filesystem::path inProject;
  if (shortened.starts_with(PhFilePath::AssetsPrefix))
    inProject =
        std::filesystem::path("assets") /
        PhFilePath::fromUtf8(shortened.substr(PhFilePath::AssetsPrefix.size()));
  else if (shortened.starts_with(PhFilePath::ProjectPrefix))
    inProject = PhFilePath::fromUtf8(
        shortened.substr(PhFilePath::ProjectPrefix.size()));
  else
    inProject = PhFilePath::resolve(file).filename();
  return PhFilePath::userRoot() / "databases" / PhFilePath::fromUtf8(project) /
         inProject.lexically_normal().relative_path();
}

// The project's file is the start of the copy; with none, the database
// starts empty.
bool makeUserCopy(const std::filesystem::path &original,
                  const std::filesystem::path &copy, std::string &why) {
  std::error_code error;
  if (std::filesystem::exists(copy, error) ||
      !std::filesystem::exists(original, error))
    return true;
  std::filesystem::create_directories(copy.parent_path(), error);
  // Beside it first, so a copy cut short is never taken for the database.
  auto partial = copy;
  partial += ".partial";
  if (std::filesystem::copy_file(
          original, partial, std::filesystem::copy_options::overwrite_existing,
          error)) {
    std::filesystem::rename(partial, copy, error);
    if (!error)
      return true;
  }
  why = std::format("Cannot copy {} to {}: {}", PhFilePath::toUtf8(original),
                    PhFilePath::toUtf8(copy), error.message());
  std::filesystem::remove(partial, error);
  return false;
}

} // namespace

struct PhDatabaseResource::Impl {
  mutable std::mutex settingsMutex; // the strings below
  std::string driver;
  std::string file;
  PhDatabaseLocation location = PhDatabaseLocation::Project;
  std::string host = "localhost";
  int port = 0;
  std::string database;
  std::string user;
  std::string credential;
  bool readOnly = false;
  std::map<std::string, std::string> options;
  std::atomic<double> timeout{30.0};

  std::mutex queueMutex;
  std::condition_variable queueChanged;
  std::deque<std::shared_ptr<Job>> queue;
  bool accepting = false; // in use: a job asked for now is run
  // Why the last connection was refused, until one is made or the settings
  // change: what is asked meanwhile is answered with it rather than held
  // until the next try.
  std::string refused;

  // The statement under way, for stopping it from another thread.
  std::mutex liveMutex;
  PhSqlConnection *live = nullptr;
  std::shared_ptr<Job> running;
  std::atomic<std::thread::id> driverThread;
  // A connection that stood and dropped is made again at once; one refused
  // is tried again after a while.
  std::atomic<bool> reconnectAtOnce{false};

  std::shared_ptr<Job> push(std::shared_ptr<Job> job) {
    {
      std::lock_guard lock(queueMutex);
      if (!accepting) {
        job->promise.set_value(failure(
            "The database is not in use: nothing that uses it is running."));
        return job;
      }
      if (!refused.empty()) {
        job->promise.set_value(failure(refused));
        return job;
      }
      queue.push_back(job);
    }
    queueChanged.notify_one();
    return job;
  }

  void cancel(const std::shared_ptr<Job> &job) {
    job->abandoned = true;
    std::lock_guard lock(liveMutex);
    if (live && running == job)
      live->cancel();
  }

  void setRefused(std::string why) {
    std::lock_guard lock(queueMutex);
    refused = std::move(why);
  }

  // Everything waiting is answered with `why`: nothing will run it now. Still
  // accepting unless `stop`.
  void answerWaiting(const std::string &why, bool stop) {
    std::deque<std::shared_ptr<Job>> left;
    {
      std::lock_guard lock(queueMutex);
      if (stop) {
        accepting = false;
        refused.clear();
      }
      left.swap(queue);
    }
    for (auto &job : left)
      job->promise.set_value(failure(why));
  }
};

namespace {

// The connection, on the asset's thread: takes what was asked, in turn.
class SqlDriver final : public PhDeviceResource::Driver {
public:
  SqlDriver(PhDatabaseResource::Impl &impl, PhStatus &status,
            std::unique_ptr<PhSqlConnection> connection, PhSqlDialect dialect,
            bool readOnly)
      : _impl(impl), _status(status), _connection(std::move(connection)),
        _dialect(dialect), _readOnly(readOnly), _lastUsed(Clock::now()) {
    std::lock_guard lock(_impl.liveMutex);
    _impl.live = _connection.get();
  }
  ~SqlDriver() override {
    // A thread id is reused once its thread ends.
    _impl.driverThread = std::thread::id();
    std::lock_guard lock(_impl.liveMutex);
    _impl.live = nullptr;
    _impl.running = nullptr;
  }

  std::string describe() const override { return _connection->describe(); }

  bool pump(std::chrono::milliseconds budget) override {
    _impl.driverThread = std::this_thread::get_id();
    std::deque<std::shared_ptr<Job>> jobs;
    {
      std::unique_lock lock(_impl.queueMutex);
      _impl.queueChanged.wait_for(lock, budget, [&] {
        return !_impl.queue.empty() || !_impl.accepting;
      });
      jobs.swap(_impl.queue);
    }
    if (jobs.empty())
      return keepAlive();

    while (!jobs.empty()) {
      auto job = std::move(jobs.front());
      jobs.pop_front();
      if (job->abandoned) {
        job->promise.set_value(failure("Stopped: it took too long."));
        continue;
      }
      {
        std::lock_guard lock(_impl.liveMutex);
        _impl.running = job;
      }
      Outcome outcome = run(*job);
      {
        std::lock_guard lock(_impl.liveMutex);
        _impl.running = nullptr;
      }
      const bool lost = !outcome.ok && outcome.error.connectionLost;
      if (lost)
        _status.error(outcome.error.message);
      job->promise.set_value(std::move(outcome));
      if (lost) {
        _impl.reconnectAtOnce = true;
        // The rest are run on the next connection.
        std::lock_guard lock(_impl.queueMutex);
        _impl.queue.insert(_impl.queue.begin(), jobs.begin(), jobs.end());
        return false;
      }
    }
    _lastUsed = Clock::now();
    return true;
  }

private:
  bool keepAlive() {
    if (Clock::now() - _lastUsed < kPingEvery)
      return true;
    _lastUsed = Clock::now();
    PhSqlError error;
    if (_connection->ping(error))
      return true;
    _status.error(error.message.empty() ? "The connection dropped."
                                        : error.message);
    _impl.reconnectAtOnce = true;
    return false;
  }

  Outcome run(const Job &job) {
    Outcome outcome;
    switch (job.kind) {
    case Job::Kind::Tables: {
      std::vector<std::string> tables = _connection->tables(outcome.error);
      outcome.ok = outcome.error.message.empty();
      outcome.result.columns = {{"name", {}}};
      for (auto &table : tables)
        outcome.result.rows.push_back({std::move(table)});
      return outcome;
    }
    case Job::Kind::Columns: {
      auto columns = _connection->columns(job.sql, outcome.error);
      outcome.ok = outcome.error.message.empty();
      outcome.result.columns = {{"name", {}}, {"type", {}}};
      for (auto &column : columns)
        outcome.result.rows.push_back(
            {std::move(column.name), std::move(column.type)});
      return outcome;
    }
    case Job::Kind::Statement:
      break;
    }
    if (job.access == PhSqlAccess::Write && _readOnly)
      return failure("This database is read-only (its readOnly is set).");
    std::vector<std::string> missing;
    const PhSqlStatement statement =
        phSqlStatement(phSqlBind(job.sql, _dialect), job.args, &missing);
    if (!missing.empty()) {
      std::string names;
      for (const auto &name : missing)
        names += (names.empty() ? ":" : ", :") + name;
      return failure("No value for " + names + ".");
    }
    outcome.ok = _connection->execute(statement, job.access, outcome.result,
                                      outcome.error);
    return outcome;
  }

  PhDatabaseResource::Impl &_impl;
  PhStatus &_status;
  std::unique_ptr<PhSqlConnection> _connection;
  PhSqlDialect _dialect;
  bool _readOnly;
  Clock::time_point _lastUsed;
};

} // namespace

PhDatabaseResource::PhDatabaseResource() : _impl(std::make_shared<Impl>()) {}

PhDatabaseResource::~PhDatabaseResource() {
  stopDriver();
  _impl->answerWaiting("The database asset is gone.", true);
}

std::unique_ptr<PhDeviceResource::Driver>
PhDatabaseResource::openDriver(std::string &why) {
  auto driver = connect(why);
  if (driver) {
    _impl->setRefused({});
    return driver;
  }
  // What waits is told why now rather than when its time runs out.
  const std::string reason = why.empty() ? getStatus().message : why;
  _impl->setRefused(reason);
  _impl->answerWaiting(reason, false);
  return driver;
}

std::unique_ptr<PhDeviceResource::Driver>
PhDatabaseResource::connect(std::string &why) {
  PhSqlConnectInfo info;
  std::string driverName;
  std::string file;
  PhDatabaseLocation location;
  std::string credential;
  {
    std::lock_guard lock(_impl->settingsMutex);
    driverName = _impl->driver;
    file = _impl->file;
    location = _impl->location;
    credential = _impl->credential;
    info.host = _impl->host;
    info.port = _impl->port;
    info.database = _impl->database;
    info.user = _impl->user;
    info.options = _impl->options;
    info.readOnly = _impl->readOnly;
  }
  const auto driver = phFindSqlDriver(driverName);
  if (!driver) {
    why = driverName.empty()
              ? "No SQL driver is there: enable the plugin of your database "
                "(SQLite, PostgreSQL, MariaDB)."
              : std::format("No SQL driver is called '{}': enable the plugin "
                            "that has it.",
                            driverName);
    return nullptr;
  }
  if (driver->usesFile) {
    if (file.empty()) {
      status().info("Choose its file.");
      return nullptr;
    }
    auto path = PhFilePath::resolve(file);
    if (location == PhDatabaseLocation::UserData) {
      const auto copy = userCopyOf(file);
      std::error_code missing;
      if (std::filesystem::exists(copy, missing) || !info.readOnly) {
        if (!makeUserCopy(path, copy, why))
          return nullptr;
        path = copy;
      }
    }
    if (!info.readOnly) {
      std::error_code ignored;
      std::filesystem::create_directories(path.parent_path(), ignored);
    }
    info.database = PhFilePath::toUtf8(path);
  } else {
    if (info.host.empty()) {
      status().info("Give its host.");
      return nullptr;
    }
    if (info.port == 0)
      info.port = driver->defaultPort;
  }
  if (!credential.empty()) {
    const auto password = phDatabasePassword(credential);
    if (!password) {
      status().error(std::format(
          "No password for '{}' on this machine: set it in the settings "
          "(Database) or give --db-password {}=...",
          credential, credential));
      return nullptr;
    }
    info.password = *password;
  }
  PhSqlError error;
  auto connection = phSqlConnect(driver->name, info, error);
  if (!connection) {
    why = error.message;
    return nullptr;
  }
  return std::make_unique<SqlDriver>(*_impl, status(), std::move(connection),
                                     driver->dialect, info.readOnly);
}

std::chrono::milliseconds PhDatabaseResource::retryInterval() const {
  if (_impl->reconnectAtOnce.exchange(false))
    return std::chrono::milliseconds(0);
  // A refused password tried every second would fill the server's log.
  return std::chrono::seconds(3);
}

void PhDatabaseResource::onEnable() {
  {
    std::lock_guard lock(_impl->queueMutex);
    _impl->accepting = true;
    _impl->refused.clear();
  }
  PhDeviceResource::onEnable();
}

void PhDatabaseResource::onDisable() {
  {
    std::lock_guard lock(_impl->queueMutex);
    _impl->accepting = false;
  }
  // The driver waiting for work returns, so stopping it is not a turn late.
  _impl->queueChanged.notify_all();
  PhDeviceResource::onDisable();
  _impl->answerWaiting("The database is no longer in use.", true);
}

std::future<PhDatabaseResource::Outcome>
PhDatabaseResource::submit(std::string sql, PhSqlArgs args,
                           PhSqlAccess access) {
  auto job = std::make_shared<Job>();
  job->sql = std::move(sql);
  job->args = std::move(args);
  job->access = access;
  auto future = job->promise.get_future();
  _impl->push(std::move(job));
  return future;
}

namespace {

template <typename Make>
Outcome waitFor(PhDatabaseResource &resource, PhDatabaseResource::Impl &impl,
                double timeout, Make &&make) {
  if (impl.driverThread.load() == std::this_thread::get_id())
    return failure("Asked from the database's own thread.");
  resource.enable();
  auto job = std::make_shared<Job>();
  make(*job);
  auto future = job->promise.get_future();
  impl.push(job);
  const auto limit = std::chrono::duration<double>(timeout);
  Outcome outcome;
  if (future.wait_for(limit) == std::future_status::ready) {
    outcome = future.get();
  } else {
    impl.cancel(job);
    if (future.wait_for(kCancelGrace) == std::future_status::ready)
      future.get();
    outcome = failure(std::format(
        "No answer in {:g} s: stopped. The status says whether it is "
        "connected.",
        timeout));
  }
  resource.disable();
  return outcome;
}

} // namespace

PhDatabaseResource::Outcome
PhDatabaseResource::run(std::string sql, PhSqlArgs args, PhSqlAccess access) {
  return waitFor(*this, *_impl, _impl->timeout, [&](Job &job) {
    job.sql = std::move(sql);
    job.args = std::move(args);
    job.access = access;
  });
}

PhDatabaseResource::Outcome PhDatabaseResource::tablesOf() {
  return waitFor(*this, *_impl, _impl->timeout,
                 [](Job &job) { job.kind = Job::Kind::Tables; });
}

PhDatabaseResource::Outcome
PhDatabaseResource::columnsOf(const std::string &table) {
  return waitFor(*this, *_impl, _impl->timeout, [&](Job &job) {
    job.kind = Job::Kind::Columns;
    job.sql = table;
  });
}

namespace {
std::string answer(const PhDatabaseResource::Outcome &outcome) {
  return outcome.ok ? phSqlResultJson(outcome.result)
                    : phSqlErrorJson(outcome.error);
}
} // namespace

std::string PhDatabaseResource::select(const std::string &sql,
                                       const std::string &args) {
  std::string why;
  auto parsed = phSqlArgsFromJson(args, why);
  if (!parsed)
    return phSqlErrorJson({why, {}, false});
  return answer(run(sql, std::move(*parsed), PhSqlAccess::Read));
}

std::string PhDatabaseResource::execute(const std::string &sql,
                                        const std::string &args) {
  std::string why;
  auto parsed = phSqlArgsFromJson(args, why);
  if (!parsed)
    return phSqlErrorJson({why, {}, false});
  return answer(run(sql, std::move(*parsed), PhSqlAccess::Write));
}

std::vector<std::string> PhDatabaseResource::tables() {
  std::vector<std::string> names;
  for (const auto &row : tablesOf().result.rows)
    if (!row.empty())
      if (const auto *name = std::get_if<std::string>(&row[0]))
        names.push_back(*name);
  return names;
}

std::string PhDatabaseResource::columns(const std::string &table) {
  const Outcome outcome = columnsOf(table);
  if (!outcome.ok)
    return phSqlErrorJson(outcome.error);
  std::vector<PhSqlColumn> found;
  for (const auto &row : outcome.result.rows)
    if (row.size() == 2)
      found.push_back(
          {std::get<std::string>(row[0]), std::get<std::string>(row[1])});
  return phSqlColumnsJson(found);
}

std::string PhDatabaseResource::getDriverListStr() const {
  std::string names;
  for (const PhSqlDriver &driver : phSqlDrivers())
    names += driver.name + "\n";
  return names;
}

// A setting the connection is made with: changing it connects again.
#define PH_DATABASE_SETTING(Type, Get, Set, field, name)                       \
  Type PhDatabaseResource::Get() const {                                       \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->field;                                                       \
  }                                                                            \
  void PhDatabaseResource::Set(Type value) {                                   \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      if (_impl->field == value)                                               \
        return;                                                                \
      _impl->field = value;                                                    \
    }                                                                          \
    _impl->setRefused({});                                                     \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

#define PH_DATABASE_TEXT(Get, Set, field, name)                                \
  std::string PhDatabaseResource::Get() const {                                \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->field;                                                       \
  }                                                                            \
  void PhDatabaseResource::Set(const std::string &value) {                     \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      if (_impl->field == value)                                               \
        return;                                                                \
      _impl->field = value;                                                    \
    }                                                                          \
    _impl->setRefused({});                                                     \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

PH_DATABASE_TEXT(getDriver, setDriver, driver, "driver")
PH_DATABASE_TEXT(getFile, setFile, file, "file")
PH_DATABASE_TEXT(getHost, setHost, host, "host")
PH_DATABASE_TEXT(getDatabase, setDatabase, database, "database")
PH_DATABASE_TEXT(getUser, setUser, user, "user")
PH_DATABASE_TEXT(getCredential, setCredential, credential, "credential")
PH_DATABASE_SETTING(PhDatabaseLocation, getLocation, setLocation, location,
                    "location")
PH_DATABASE_SETTING(int, getPort, setPort, port, "port")
PH_DATABASE_SETTING(bool, getReadOnly, setReadOnly, readOnly, "readOnly")

std::map<std::string, std::string> PhDatabaseResource::getOptions() const {
  std::lock_guard lock(_impl->settingsMutex);
  return _impl->options;
}
void PhDatabaseResource::setOptions(
    const std::map<std::string, std::string> &options) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->options == options)
      return;
    _impl->options = options;
  }
  _impl->setRefused({});
  restartDriver();
  notifyPropertyChanged("options");
}

std::string PhDatabaseResource::getOpenedFile() const {
  std::string file;
  PhDatabaseLocation location;
  {
    std::lock_guard lock(_impl->settingsMutex);
    file = _impl->file;
    location = _impl->location;
  }
  if (file.empty())
    return {};
  return PhFilePath::toUtf8(location == PhDatabaseLocation::UserData
                                ? userCopyOf(file)
                                : PhFilePath::resolve(file));
}

double PhDatabaseResource::getTimeout() const { return _impl->timeout; }
void PhDatabaseResource::setTimeout(double seconds) {
  seconds = std::clamp(seconds, 0.1, 3600.0);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
}

PH_REGISTRATION {
  PhEnum<PhDatabaseLocation>("DatabaseLocation")
      .module("Resource")
      .value("Project", PhDatabaseLocation::Project)
      .value("UserData", PhDatabaseLocation::UserData);

  PhType<PhDatabaseResource>("DatabaseResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Database")
      .type_meta(PhMeta::AssetIcon, "database")
      .type_meta("label", std::string("Database"))
      .type_meta(PhMeta::Description,
                 "A SQL database: a file (SQLite) or a server (PostgreSQL, "
                 "MariaDB, MySQL), through the plugin that knows it. It "
                 "connects while something uses it -- a SQL Query node, a "
                 "script -- and again when the connection drops.")
      .property(
          "driver", [](const PhDatabaseResource &r) { return r.getDriver(); },
          [](PhDatabaseResource &r, const std::string &v) { r.setDriver(v); })
      .meta(PhMeta::ProviderKind, "sql")
      .meta("options_method", "getDriverListStr")
      .meta(PhMeta::Description,
            "Which database it is, from the plugins enabled. Empty is the "
            "first.")
      .method("getDriverListStr", &PhDatabaseResource::getDriverListStr)
      .meta(PhMeta::Internal, true)
      .property(
          "file", [](const PhDatabaseResource &r) { return r.getFile(); },
          [](PhDatabaseResource &r, const std::string &v) { r.setFile(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "A file database's file (SQLite), made when it is not there. "
            "Unused by a server.")
      .property("location", &PhDatabaseResource::getLocation,
                &PhDatabaseResource::setLocation)
      .meta(PhMeta::Description,
            "Where the file is written. Project: the file itself. UserData: "
            "this machine's copy, made from the project's file on first use "
            "-- what a shipped app writes, as its own folder may be "
            "read-only and the next version replaces it.")
      .method("getOpenedFile", &PhDatabaseResource::getOpenedFile)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The file a file database opens: its file, or the copy in the "
            "user data.")
      .property(
          "host", [](const PhDatabaseResource &r) { return r.getHost(); },
          [](PhDatabaseResource &r, const std::string &v) { r.setHost(v); })
      .meta(PhMeta::Description, "A server's name or address.")
      .property("port", &PhDatabaseResource::getPort,
                &PhDatabaseResource::setPort)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "A server's port. 0 is the database's usual one (PostgreSQL "
            "5432, MariaDB 3306).")
      .property(
          "database",
          [](const PhDatabaseResource &r) { return r.getDatabase(); },
          [](PhDatabaseResource &r, const std::string &v) { r.setDatabase(v); })
      .meta(PhMeta::Description, "The database on the server, by name.")
      .property(
          "user", [](const PhDatabaseResource &r) { return r.getUser(); },
          [](PhDatabaseResource &r, const std::string &v) { r.setUser(v); })
      .meta(PhMeta::Description, "Who to connect as.")
      .property(
          "credential",
          [](const PhDatabaseResource &r) { return r.getCredential(); },
          [](PhDatabaseResource &r, const std::string &v) {
            r.setCredential(v);
          })
      .meta(PhMeta::Description,
            "The name of the password, which this machine's settings "
            "(Database) or the launch (--db-password name=...) give: the "
            "password is never saved with the project. Empty: none.")
      .property("readOnly", &PhDatabaseResource::getReadOnly,
                &PhDatabaseResource::setReadOnly)
      .meta(PhMeta::Description,
            "Connect so that nothing can be written: what to give an AI "
            "agent that should only look.")
      .property(
          "options", [](const PhDatabaseResource &r) { return r.getOptions(); },
          [](PhDatabaseResource &r,
             const std::map<std::string, std::string> &v) { r.setOptions(v); })
      .meta(PhMeta::Description,
            "The driver's own settings by its names: PostgreSQL's sslmode "
            "or connect_timeout, SQLite's journal_mode or busy_timeout.")
      .property("timeout", &PhDatabaseResource::getTimeout,
                &PhDatabaseResource::setTimeout)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long a statement may take before it is stopped.")
      .method("select", &PhDatabaseResource::select)
      .params({"sql", "args"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Runs a statement that only reads, with :name parameters from "
            "a JSON object, and answers JSON: {columns, rows: [{column: "
            "value}]} or {error}. A statement that would write fails.")
      .method("execute", &PhDatabaseResource::execute)
      .params({"sql", "args"})
      .meta(PhMeta::Description,
            "Runs a statement that may write, with :name parameters from a "
            "JSON object, and answers JSON: {columns, rows, affected, "
            "insertId} or {error}.")
      .method("tables", &PhDatabaseResource::tables)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "The tables (and views) there are.")
      .method("columns", &PhDatabaseResource::columns)
      .params({"table"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "A table's columns as JSON: [{name, type}].");
}
