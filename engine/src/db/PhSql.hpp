#pragma once

#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// A SQL database the engine talks to through whichever plugin knows it
// (SQLite, PostgreSQL, MariaDB ...). The engine owns the shape -- values,
// results, named parameters, the asset and the nodes -- and a plugin only
// connects and runs one statement at a time.

using PhSqlBlob = std::vector<uint8_t>;
// Dates, decimals, uuids, json and arrays come as the database's own text: no
// two databases agree on them, and text round-trips through every one.
using PhSqlValue =
    std::variant<std::monostate, bool, int64_t, double, std::string, PhSqlBlob>;
// Named parameters (`:name` in the SQL) by name.
using PhSqlArgs = std::map<std::string, PhSqlValue>;

struct PhSqlColumn {
  std::string name;
  // The database's own name for it ("timestamptz", "INTEGER"); may be empty
  // (an SQLite expression).
  std::string type;
};

struct PhSqlResult {
  std::vector<PhSqlColumn> columns;
  std::vector<std::vector<PhSqlValue>> rows;
  // Rows a write changed; -1 for a read.
  int64_t affectedRows = -1;
  std::optional<int64_t> lastInsertId;
};

struct PhSqlError {
  std::string message;
  // The five-character SQLSTATE when the database gives one.
  std::string sqlState;
  // The connection is gone: the asset connects again. A statement's own error
  // leaves this false and the connection standing.
  bool connectionLost = false;
};

enum class PhSqlAccess : uint8_t { Read, Write };

// SQL already in the provider's placeholder style (phSqlBind), with one
// value per placeholder.
struct PhSqlStatement {
  std::string sql;
  std::vector<PhSqlValue> params;
};

struct PhSqlDialect {
  enum class Placeholder : uint8_t { Question, Dollar }; // ?  /  $1
  Placeholder placeholder = Placeholder::Question;
  char identifierQuote = '"';
  // Whether a backslash escapes inside '...' (MariaDB); PostgreSQL's only in
  // E'...'.
  bool backslashEscapes = false;
  // Whether it tells listeners on a channel (PostgreSQL's LISTEN / NOTIFY).
  bool notifications = false;

  // How it keeps embeddings and finds the nearest (a knowledge base in a
  // table). SQL with holes: {dim} the number of floats, {} a parameter
  // carrying them as text ("[0.1,0.2]"), {a} {b} two vectors. An empty
  // `type`: it has none.
  struct Vectors {
    std::string type;     // a column: "vector({dim})"
    std::string value;    // a parameter as a vector: "CAST({} AS vector)"
    std::string distance; // cosine distance, 0 alike: "{a} <=> {b}"
    // Run (and its failure let pass) before the first table is made:
    // "CREATE EXTENSION IF NOT EXISTS vector".
    std::string prepare;
  };
  Vectors vectors;
};

// One message on a channel (PostgreSQL: NOTIFY channel, 'payload').
struct PhSqlNotification {
  std::string channel;
  std::string payload;
};

struct PhSqlConnectInfo {
  std::string host;
  int port = 0; // 0: the driver's default
  // A server's database name, or a file database's absolute path.
  std::string database;
  std::string user;
  // Filled by the engine from the credential just before connecting.
  std::string password;
  // The driver's own (sslmode, connect_timeout, journal_mode ...).
  std::map<std::string, std::string> options;
  // Opened so that nothing can be written through it.
  bool readOnly = false;
};

// One connection. Used from one thread at a time (the asset's); cancel() from
// any.
class PH_API PhSqlConnection {
public:
  virtual ~PhSqlConnection() = default;
  // A Read statement that would write fails, whatever the connection allows.
  virtual bool execute(const PhSqlStatement &statement, PhSqlAccess access,
                       PhSqlResult &result, PhSqlError &error) = 0;
  // All in one transaction, or none. `last` is the last statement's result.
  virtual bool executeAll(std::span<const PhSqlStatement> statements,
                          PhSqlResult &last, PhSqlError &error) = 0;
  // Whether the connection still stands; asked when it has been idle.
  virtual bool ping(PhSqlError &error) = 0;
  // Stops the statement under way, which then fails. Any thread.
  virtual void cancel() = 0;
  virtual std::vector<std::string> tables(PhSqlError &error) = 0;
  virtual std::vector<PhSqlColumn> columns(const std::string &table,
                                           PhSqlError &error) = 0;
  // What it is connected to, for the status ("PostgreSQL 17.4 at db:5432").
  virtual std::string describe() const = 0;

  // The channels to be told about, all of them: the connection starts and
  // stops listening to make it so. Where the database has no notifications,
  // fails saying so.
  virtual bool listen(std::span<const std::string> channels, PhSqlError &error);
  // What has arrived on them since asked last, without waiting.
  virtual bool notifications(std::vector<PhSqlNotification> &arrived,
                             PhSqlError &error);
};

// Called from any thread, several at once.
class PH_API PhSqlProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "sql";

  virtual PhSqlDialect dialect() const = 0;
  // The database is a file (SQLite, DuckDB) rather than a server.
  virtual bool usesFile() const { return false; }
  virtual int defaultPort() const { return 0; }
  // Null with the reason when it cannot (the database's words).
  virtual std::unique_ptr<PhSqlConnection> connect(const PhSqlConnectInfo &info,
                                                   PhSqlError &error) = 0;
};

struct PhSqlDriver {
  std::string name;
  PhSqlDialect dialect;
  bool usesFile = false;
  int defaultPort = 0;
};

// The drivers the plugins bring. Safe from any thread.
PH_API std::vector<PhSqlDriver> phSqlDrivers();
// The one called `name`; empty: the first there is.
PH_API std::optional<PhSqlDriver> phFindSqlDriver(const std::string &name);
// A connection held as long as the caller likes: when its provider goes, the
// connection inside is closed first and this one fails with connectionLost.
PH_API std::unique_ptr<PhSqlConnection>
phSqlConnect(const std::string &driver, const PhSqlConnectInfo &info,
             PhSqlError &error);
