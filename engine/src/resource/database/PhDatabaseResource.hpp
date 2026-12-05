#pragma once

#include "db/PhSql.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

// A SQL database as a project asset: where it is and who to be, for a driver a
// plugin brings. It is a device -- something outside that can be missing or
// refuse -- so it connects while something uses it, connects again when the
// connection drops, and says how it is doing in its status, all as a device's
// driver does.
//
// One connection, on the asset's own thread, runs what is asked in turn: no
// database client lets one connection be used from two threads, and nothing
// else waits on the database (a graph's node waits on its own worker). A slow
// query holds up the others of its asset; another asset on the same database
// is another connection.
//
// Passwords are not here: `credential` names one, which this machine's
// settings or the launch give (phDatabasePassword).
// Where a file database is written.
enum class PhDatabaseLocation {
  // The file in the project, shared with it.
  Project,
  // This machine's copy, made from the project's on first use: what a
  // shipped app writes, whose own folder may be read-only and is replaced by
  // the next version.
  UserData,
};

class PH_API PhDatabaseResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhDatabaseResource();
  ~PhDatabaseResource() override;

  std::string getDriver() const;
  void setDriver(const std::string &driver);
  // A file database's file (SQLite, DuckDB), as a project path.
  std::string getFile() const;
  void setFile(const std::string &file);
  PhDatabaseLocation getLocation() const;
  void setLocation(PhDatabaseLocation location);
  // The file a file database opens: `file`, or its copy under the user data.
  std::string getOpenedFile() const;
  std::string getHost() const;
  void setHost(const std::string &host);
  // 0: the driver's.
  int getPort() const;
  void setPort(int port);
  std::string getDatabase() const;
  void setDatabase(const std::string &database);
  std::string getUser() const;
  void setUser(const std::string &user);
  std::string getCredential() const;
  void setCredential(const std::string &credential);
  bool getReadOnly() const;
  void setReadOnly(bool readOnly);
  std::map<std::string, std::string> getOptions() const;
  void setOptions(const std::map<std::string, std::string> &options);
  // Seconds a blocking call waits for its answer before it stops the
  // statement.
  double getTimeout() const;
  void setTimeout(double seconds);
  // Rows insert() holds while there is no connection, at most: past it the
  // oldest are dropped.
  int getQueueLimit() const;
  void setQueueLimit(int rows);

  std::string getDriverListStr() const;

  struct Outcome {
    bool ok = false;
    PhSqlResult result;
    PhSqlError error;
  };

  // Runs `sql` (with `:name` parameters from `args`) on the asset's
  // connection. Any thread. Fails at once when nothing uses the asset (it
  // is not connected): a caller that is not a property holds it enabled.
  std::future<Outcome> submit(std::string sql, PhSqlArgs args,
                              PhSqlAccess access);
  // Waits for it, holding the asset in use meanwhile (it connects if it was
  // not), for up to the timeout or until `stop`; then the statement is
  // stopped. Not from the asset's own thread.
  Outcome run(std::string sql, PhSqlArgs args, PhSqlAccess access,
              std::stop_token stop = {});
  Outcome tablesOf(std::stop_token stop = {});
  Outcome columnsOf(const std::string &table, std::stop_token stop = {});

  // A row for `table`, a value per column. Any thread. Rows asked for
  // together go in one transaction (a sensor's 100 rows a second are not 100
  // commits), and while the connection is refused or gone they wait for it,
  // up to queueLimit. Like submit, fails at once when nothing uses the asset.
  // `table` may be "schema.table".
  std::future<Outcome> insert(std::string table,
                              std::vector<std::string> columns,
                              std::vector<PhSqlValue> values);

  // The tables, and a table's columns, as last looked up -- without waiting,
  // for a list to choose from: what is not known yet, or was seen a while
  // ago, is looked up again in the background.
  std::vector<std::string> knownTables();
  std::vector<PhSqlColumn> knownColumns(const std::string &table);
  std::string getTableListStr();

  // For scripts and the MCP tools: JSON in (an object of argument by name)
  // and JSON out (phSqlResultJson, or {"error"}).
  std::string select(const std::string &sql, const std::string &args);
  std::string execute(const std::string &sql, const std::string &args);
  std::vector<std::string> tables();
  std::string columns(const std::string &table);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
  void onEnable() override;
  void onDisable() override;

private:
  std::unique_ptr<Driver> connect(std::string &why);
};
