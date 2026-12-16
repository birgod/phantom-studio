#pragma once

#include "ai/PhConversationMemory.hpp"
#include "ai/PhVectorIndex.hpp"
#include "core/PhInboxes.hpp"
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
// settings or the launch give (phSecret).
// Where a file database is written.
enum class PhDatabaseLocation {
  // The file in the project, shared with it.
  Project,
  // This machine's copy, made from the project's on first use: what a
  // shipped app writes, whose own folder may be read-only and is replaced by
  // the next version.
  UserData,
};

class PhDatabaseListener;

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
  // Notifications on `channel` (PostgreSQL's LISTEN / NOTIFY), kept in the
  // listener until taken; listening stops when it goes. The asset must be in
  // use, as for submit. A channel is matched exactly: NOTIFY folds an
  // unquoted name to lower case, pg_notify() does not.
  std::unique_ptr<PhDatabaseListener> listen(std::string channel);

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

// By channel.
using PhSqlInboxes = PhInboxes<PhSqlNotification, std::string>;

class PH_API PhDatabaseListener {
public:
  // `inbox` null with `error`: one that cannot listen.
  PhDatabaseListener(std::shared_ptr<PhDatabaseResource::Impl> impl,
                     std::shared_ptr<PhSqlInboxes::Inbox> inbox,
                     std::string error = {});
  ~PhDatabaseListener();
  PhDatabaseListener(const PhDatabaseListener &) = delete;
  PhDatabaseListener &operator=(const PhDatabaseListener &) = delete;

  // What arrived since taken last, oldest first. Any thread.
  std::vector<PhSqlNotification> take();
  // Why it cannot listen (a database without notifications); empty when it
  // can, or is not connected yet.
  std::string error() const;

private:
  std::shared_ptr<PhDatabaseResource::Impl> _impl;
  std::shared_ptr<PhSqlInboxes::Inbox> _inbox;
  std::string _error;
};

// A PhVectorIndex kept in a table of a Database asset, which the database
// searches (PostgreSQL's pgvector, MariaDB's VECTOR, DuckDB's arrays,
// SQLite's vec_distance_cosine from PhantomSQLite): a knowledge base that
// outlives the program and that other programs fill. The table (id, content,
// embedding) is made on the first add, with the embedding's length. Already
// durable: save and load do nothing.
class PH_API PhDatabaseVectorIndex : public PhVectorIndex {
public:
  PhDatabaseVectorIndex(std::shared_ptr<PhDatabaseResource> database,
                        std::string table);

  void add(std::string id, std::string text,
           std::vector<float> vector) override;
  std::vector<PhVectorMatch> search(const std::vector<float> &query,
                                    size_t k) const override;
  void removePrefix(std::string_view prefix) override;
  std::vector<std::string> ids() const override;
  // Empties the table.
  void clear() override;
  size_t size() const override;

  bool save(const std::string &) const override { return true; }
  bool load(const std::string &) override { return true; }

private:
  std::shared_ptr<PhDatabaseResource> _database;
  std::string _table;
  // The length the table was made for this run, 0 before.
  size_t _made = 0;
};

// A table of a Database asset, one row per message, made when missing:
// (conversation, created, seq, role, content). Rows are only added, so runs
// on one key at once do not overwrite each other, and the conversation can be
// read with SQL.
class PH_API PhDatabaseConversationStore : public PhConversationStore {
private:
  std::shared_ptr<PhDatabaseResource> _database;
  std::string _table;
  std::stop_token _stop;

public:
  PhDatabaseConversationStore(std::shared_ptr<PhDatabaseResource> database,
                              std::string table, std::stop_token stop = {});

  std::vector<PhAiMessage> load(const std::string &key, size_t count) override;
  void append(const std::string &key,
              const std::vector<PhAiMessage> &messages) override;
  void clear(const std::string &key) override;

private:
  void ensureTable();
};
