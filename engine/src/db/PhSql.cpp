#include "db/PhSql.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

#include <mutex>

namespace {

using HeldConnection = PhProviderServer::HeldOf<PhSqlConnection>;

// A provider's connection as it is handed out: the connection itself is kept
// by the provider server and closed when its provider goes.
class PhServedSql final : public PhSqlConnection {
  std::shared_ptr<HeldConnection> _held;
  // The held mutex is taken for a whole statement, so cancel() cannot take
  // it; it reaches the connection through `_running`, set only while a
  // statement holds the held mutex (which keeps the connection alive).
  std::mutex _runningMutex;
  PhSqlConnection *_running = nullptr;

  template <typename F> bool run(PhSqlError &error, F &&call) {
    std::lock_guard lock(_held->mutex);
    if (!_held->made) {
      error = {_held->gone(), {}, true};
      return false;
    }
    {
      std::lock_guard running(_runningMutex);
      _running = _held->made.get();
    }
    const bool ok = call(*_held->made);
    std::lock_guard running(_runningMutex);
    _running = nullptr;
    return ok;
  }

public:
  explicit PhServedSql(std::shared_ptr<HeldConnection> held)
      : _held(std::move(held)) {}

  bool execute(const PhSqlStatement &statement, PhSqlAccess access,
               PhSqlResult &result, PhSqlError &error) override {
    return run(error, [&](PhSqlConnection &c) {
      return c.execute(statement, access, result, error);
    });
  }
  bool executeAll(std::span<const PhSqlStatement> statements, PhSqlResult &last,
                  PhSqlError &error) override {
    return run(error, [&](PhSqlConnection &c) {
      return c.executeAll(statements, last, error);
    });
  }
  bool ping(PhSqlError &error) override {
    return run(error, [&](PhSqlConnection &c) { return c.ping(error); });
  }
  void cancel() override {
    std::lock_guard running(_runningMutex);
    if (_running)
      _running->cancel();
  }
  std::vector<std::string> tables(PhSqlError &error) override {
    std::vector<std::string> found;
    run(error, [&](PhSqlConnection &c) {
      found = c.tables(error);
      return error.message.empty();
    });
    return found;
  }
  std::vector<PhSqlColumn> columns(const std::string &table,
                                   PhSqlError &error) override {
    std::vector<PhSqlColumn> found;
    run(error, [&](PhSqlConnection &c) {
      found = c.columns(table, error);
      return error.message.empty();
    });
    return found;
  }
  std::string describe() const override {
    std::lock_guard lock(_held->mutex);
    return _held->made ? _held->made->describe() : _held->gone();
  }
  bool listen(std::span<const std::string> channels,
              PhSqlError &error) override {
    return run(error,
               [&](PhSqlConnection &c) { return c.listen(channels, error); });
  }
  bool notifications(std::vector<PhSqlNotification> &arrived,
                     PhSqlError &error) override {
    return run(error, [&](PhSqlConnection &c) {
      return c.notifications(arrived, error);
    });
  }
};

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
}

std::vector<PhProviderServer::Lease<PhSqlProvider>> sqlProviders() {
  auto *server = providers();
  return server ? server->leaseAll<PhSqlProvider>()
                : std::vector<PhProviderServer::Lease<PhSqlProvider>>{};
}

} // namespace

bool PhSqlConnection::listen(std::span<const std::string> channels,
                             PhSqlError &error) {
  if (channels.empty())
    return true;
  error.message = "This database has no notifications to listen to (LISTEN / "
                  "NOTIFY is PostgreSQL's).";
  return false;
}

bool PhSqlConnection::notifications(std::vector<PhSqlNotification> &,
                                    PhSqlError &) {
  return true;
}

std::vector<PhSqlDriver> phSqlDrivers() {
  std::vector<PhSqlDriver> found;
  for (const auto &provider : sqlProviders())
    found.push_back({provider->name(), provider->dialect(),
                     provider->usesFile(), provider->defaultPort()});
  return found;
}

std::optional<PhSqlDriver> phFindSqlDriver(const std::string &name) {
  for (PhSqlDriver &driver : phSqlDrivers())
    if (name.empty() || driver.name == name)
      return std::move(driver);
  return std::nullopt;
}

std::unique_ptr<PhSqlConnection> phSqlConnect(const std::string &driver,
                                              const PhSqlConnectInfo &info,
                                              PhSqlError &error) {
  for (const auto &provider : sqlProviders()) {
    if (!driver.empty() && provider->name() != driver)
      continue;
    auto connection = provider->connect(info, error);
    if (!connection) {
      if (error.message.empty())
        error.message = provider->name() + " could not connect.";
      return nullptr;
    }
    return std::make_unique<PhServedSql>(providers()->hold(
        PhSqlProvider::kKind, provider->name(), {}, std::move(connection)));
  }
  error = {};
  error.message = driver.empty()
                      ? std::string("No SQL driver is there: enable the "
                                    "plugin of your database (SQLite, "
                                    "PostgreSQL, MariaDB).")
                      : "No SQL driver is called '" + driver +
                            "': enable the plugin that has it.";
  return nullptr;
}

namespace {
std::vector<std::string> driverNames() {
  std::vector<std::string> names;
  for (const PhSqlDriver &driver : phSqlDrivers())
    names.push_back(driver.name);
  return names;
}
} // namespace

PH_REGISTRATION {
  PhEnum<PhSqlAccess>("SqlAccess")
      .module("Database")
      .value("Read", PhSqlAccess::Read)
      .value("Write", PhSqlAccess::Write);

  PhModule("Database")
      .function("sqlDriverNames", &driverNames)
      .meta(PhMeta::Description,
            "The SQL databases there are drivers for, from the plugins "
            "enabled. A Database asset names one.");
}
