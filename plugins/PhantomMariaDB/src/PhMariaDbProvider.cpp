#include "PhMariaDbProvider.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <optional>
#include <set>

#include <errmsg.h>
#include <mysql.h>

namespace {

// The option names a Database asset may give, and how each is set.
enum class OptionKind { Text, Flag, Seconds };
struct OptionSpec {
  const char *name;
  mysql_option option;
  OptionKind kind;
};
constexpr OptionSpec kOptions[] = {
    {"ssl_ca", MYSQL_OPT_SSL_CA, OptionKind::Text},
    {"ssl_cert", MYSQL_OPT_SSL_CERT, OptionKind::Text},
    {"ssl_key", MYSQL_OPT_SSL_KEY, OptionKind::Text},
    {"ssl_enforce", MYSQL_OPT_SSL_ENFORCE, OptionKind::Flag},
    {"ssl_verify_server_cert", MYSQL_OPT_SSL_VERIFY_SERVER_CERT,
     OptionKind::Flag},
    {"connect_timeout", MYSQL_OPT_CONNECT_TIMEOUT, OptionKind::Seconds},
    {"read_timeout", MYSQL_OPT_READ_TIMEOUT, OptionKind::Seconds},
    {"write_timeout", MYSQL_OPT_WRITE_TIMEOUT, OptionKind::Seconds},
};

bool isLost(unsigned int code) {
  return code == CR_SERVER_GONE_ERROR || code == CR_SERVER_LOST ||
         code == CR_CONNECTION_ERROR || code == CR_CONN_HOST_ERROR;
}

// Sets `options` (the asset's, over the defaults) on `mysql`. False with
// the reason for one it does not know.
bool applyOptions(MYSQL *mysql, std::map<std::string, std::string> options,
                  PhSqlError &error) {
  options.try_emplace("connect_timeout", "10");
  for (const auto &[name, value] : options) {
    const auto spec =
        std::find_if(std::begin(kOptions), std::end(kOptions),
                     [&](const OptionSpec &s) { return name == s.name; });
    if (spec == std::end(kOptions)) {
      std::string known;
      for (const auto &s : kOptions)
        known += (known.empty() ? "" : ", ") + std::string(s.name);
      error.message =
          std::format("MariaDB has no option '{}': it knows {}.", name, known);
      return false;
    }
    switch (spec->kind) {
    case OptionKind::Text:
      mysql_optionsv(mysql, spec->option, value.c_str());
      break;
    case OptionKind::Flag: {
      my_bool on = value == "on" || value == "1" || value == "true";
      mysql_optionsv(mysql, spec->option, &on);
      break;
    }
    case OptionKind::Seconds: {
      unsigned int seconds = static_cast<unsigned int>(std::stoul(value));
      mysql_optionsv(mysql, spec->option, &seconds);
      break;
    }
    }
  }
  mysql_optionsv(mysql, MYSQL_SET_CHARSET_NAME, "utf8mb4");
  return true;
}

// What a column comes back as.
enum class ColumnKind { Integer, Bool, Real, Bytes, Text };

ColumnKind kindOf(const MYSQL_FIELD &field) {
  switch (field.type) {
  case MYSQL_TYPE_TINY:
    // BOOL is TINYINT(1).
    return field.length == 1 ? ColumnKind::Bool : ColumnKind::Integer;
  case MYSQL_TYPE_SHORT:
  case MYSQL_TYPE_INT24:
  case MYSQL_TYPE_LONG:
  case MYSQL_TYPE_LONGLONG:
  case MYSQL_TYPE_YEAR:
    return ColumnKind::Integer;
  case MYSQL_TYPE_FLOAT:
  case MYSQL_TYPE_DOUBLE:
    return ColumnKind::Real;
  case MYSQL_TYPE_TINY_BLOB:
  case MYSQL_TYPE_MEDIUM_BLOB:
  case MYSQL_TYPE_LONG_BLOB:
  case MYSQL_TYPE_BLOB:
  case MYSQL_TYPE_VAR_STRING:
  case MYSQL_TYPE_STRING:
  case MYSQL_TYPE_GEOMETRY:
    // The binary character set: bytes, not text.
    return field.charsetnr == 63 ? ColumnKind::Bytes : ColumnKind::Text;
  default:
    // Decimals, dates and times, JSON, ENUM, SET: as the server writes them.
    return ColumnKind::Text;
  }
}

std::string typeNameOf(const MYSQL_FIELD &field) {
  const bool binary = field.charsetnr == 63;
  switch (field.type) {
  case MYSQL_TYPE_TINY:
    return field.length == 1 ? "BOOL" : "TINYINT";
  case MYSQL_TYPE_SHORT:
    return "SMALLINT";
  case MYSQL_TYPE_INT24:
    return "MEDIUMINT";
  case MYSQL_TYPE_LONG:
    return "INT";
  case MYSQL_TYPE_LONGLONG:
    return "BIGINT";
  case MYSQL_TYPE_YEAR:
    return "YEAR";
  case MYSQL_TYPE_FLOAT:
    return "FLOAT";
  case MYSQL_TYPE_DOUBLE:
    return "DOUBLE";
  case MYSQL_TYPE_DECIMAL:
  case MYSQL_TYPE_NEWDECIMAL:
    return "DECIMAL";
  case MYSQL_TYPE_DATE:
    return "DATE";
  case MYSQL_TYPE_TIME:
    return "TIME";
  case MYSQL_TYPE_DATETIME:
    return "DATETIME";
  case MYSQL_TYPE_TIMESTAMP:
    return "TIMESTAMP";
  case MYSQL_TYPE_JSON:
    return "JSON";
  case MYSQL_TYPE_BIT:
    return "BIT";
  case MYSQL_TYPE_ENUM:
    return "ENUM";
  case MYSQL_TYPE_SET:
    return "SET";
  case MYSQL_TYPE_GEOMETRY:
    return "GEOMETRY";
  case MYSQL_TYPE_VAR_STRING:
    return binary ? "VARBINARY" : "VARCHAR";
  case MYSQL_TYPE_STRING:
    return binary ? "BINARY" : "CHAR";
  case MYSQL_TYPE_TINY_BLOB:
  case MYSQL_TYPE_MEDIUM_BLOB:
  case MYSQL_TYPE_LONG_BLOB:
  case MYSQL_TYPE_BLOB:
    return binary ? "BLOB" : "TEXT";
  default:
    return {};
  }
}

// Where a parameter's value lives while the statement runs.
struct ParamBuffer {
  signed char flag = 0;
  int64_t integer = 0;
  double real = 0;
  unsigned long length = 0;
};

// Where a column's value lands, row by row.
struct ColumnBuffer {
  ColumnKind kind = ColumnKind::Text;
  int64_t integer = 0;
  double real = 0;
  std::vector<char> bytes;
  unsigned long length = 0;
  my_bool isNull = 0;
  my_bool error = 0;
};

class Statement {
public:
  explicit Statement(MYSQL *mysql) : _stmt(mysql_stmt_init(mysql)) {}
  ~Statement() {
    if (_stmt)
      mysql_stmt_close(_stmt);
  }
  Statement(const Statement &) = delete;
  Statement &operator=(const Statement &) = delete;
  operator MYSQL_STMT *() const { return _stmt; }

private:
  MYSQL_STMT *_stmt;
};

class Metadata {
public:
  explicit Metadata(MYSQL_RES *res) : _res(res) {}
  ~Metadata() {
    if (_res)
      mysql_free_result(_res);
  }
  Metadata(const Metadata &) = delete;
  Metadata &operator=(const Metadata &) = delete;
  MYSQL_RES *get() const { return _res; }

private:
  MYSQL_RES *_res;
};

class MariaDbConnection final : public PhSqlConnection {
public:
  MariaDbConnection(MYSQL *mysql, PhSqlConnectInfo info, std::string where)
      : _mysql(mysql), _info(std::move(info)), _where(std::move(where)),
        _threadId(mysql_thread_id(mysql)) {}
  ~MariaDbConnection() override { mysql_close(_mysql); }

  bool execute(const PhSqlStatement &statement, PhSqlAccess access,
               PhSqlResult &result, PhSqlError &error) override {
    // Not START TRANSACTION READ ONLY: DDL commits the transaction it is in
    // and runs, so CREATE TABLE would get through. The session's
    // transactions read-only refuse it.
    const bool guard =
        access == PhSqlAccess::Read && !_inTransaction && !_info.readOnly;
    if (guard && !query("SET SESSION TRANSACTION READ ONLY", error))
      return false;
    const bool ok = run(statement, access, result, error);
    if (guard) {
      PhSqlError reset;
      if (!query("SET SESSION TRANSACTION READ WRITE", reset) && ok) {
        error = reset;
        return false;
      }
    }
    return ok;
  }

  bool executeAll(std::span<const PhSqlStatement> statements, PhSqlResult &last,
                  PhSqlError &error) override {
    if (!query("START TRANSACTION", error))
      return false;
    _inTransaction = true;
    bool ok = true;
    for (const auto &statement : statements)
      if (!(ok = run(statement, PhSqlAccess::Write, last, error)))
        break;
    _inTransaction = false;
    if (!ok) {
      PhSqlError ignored;
      query("ROLLBACK", ignored);
      return false;
    }
    return query("COMMIT", error);
  }

  bool ping(PhSqlError &error) override {
    if (mysql_ping(_mysql) == 0)
      return true;
    return failConnection(error);
  }

  // A connection runs one statement at a time, so the stop comes from another
  // one: KILL QUERY names this one's thread on the server.
  void cancel() override {
    MYSQL *other = mysql_init(nullptr);
    PhSqlError ignored;
    if (other && applyOptions(other, _info.options, ignored) &&
        mysql_real_connect(other, _info.host.c_str(), _info.user.c_str(),
                           _info.password.c_str(), nullptr,
                           static_cast<unsigned int>(_info.port), nullptr, 0)) {
      const std::string kill = std::format("KILL QUERY {}", _threadId);
      mysql_real_query(other, kill.data(), kill.size());
    }
    if (other)
      mysql_close(other);
  }

  std::vector<std::string> tables(PhSqlError &error) override {
    PhSqlResult result;
    std::vector<std::string> names;
    if (!execute({"SELECT table_name FROM information_schema.tables WHERE "
                  "table_schema = DATABASE() ORDER BY table_name",
                  {}},
                 PhSqlAccess::Read, result, error))
      return names;
    for (auto &row : result.rows)
      if (const auto *name = std::get_if<std::string>(&row[0]))
        names.push_back(*name);
    return names;
  }

  std::vector<PhSqlColumn> columns(const std::string &table,
                                   PhSqlError &error) override {
    PhSqlResult result;
    std::vector<PhSqlColumn> found;
    if (!execute({"SELECT column_name, column_type FROM "
                  "information_schema.columns WHERE table_schema = "
                  "DATABASE() AND table_name = ? ORDER BY ordinal_position",
                  {table}},
                 PhSqlAccess::Read, result, error))
      return found;
    for (auto &row : result.rows) {
      const auto *name = std::get_if<std::string>(&row[0]);
      const auto *type = std::get_if<std::string>(&row[1]);
      found.push_back({name ? *name : "", type ? *type : ""});
    }
    if (found.empty())
      error.message = "There is no table called '" + table + "'.";
    return found;
  }

  std::string describe() const override {
    const std::string version = mysql_get_server_info(_mysql);
    const bool maria = version.find("MariaDB") != std::string::npos;
    return std::format("{} {} at {}", maria ? "MariaDB" : "MySQL",
                       version.substr(0, version.find('-')), _where);
  }

  bool query(const char *sql, PhSqlError &error) {
    if (mysql_real_query(_mysql, sql, std::strlen(sql)) == 0) {
      // Anything it answered is not wanted.
      if (MYSQL_RES *res = mysql_store_result(_mysql))
        mysql_free_result(res);
      return true;
    }
    return failConnection(error);
  }

private:
  bool failConnection(PhSqlError &error) const {
    const unsigned int code = mysql_errno(_mysql);
    error.message = mysql_error(_mysql);
    error.sqlState = mysql_sqlstate(_mysql);
    error.connectionLost = isLost(code);
    return false;
  }

  static bool failStatement(MYSQL_STMT *stmt, PhSqlError &error) {
    const unsigned int code = mysql_stmt_errno(stmt);
    error.message = mysql_stmt_error(stmt);
    error.sqlState = mysql_stmt_sqlstate(stmt);
    error.connectionLost = isLost(code);
    return false;
  }

  bool run(const PhSqlStatement &statement, PhSqlAccess access,
           PhSqlResult &result, PhSqlError &error) {
    Statement stmt(_mysql);
    if (!stmt)
      return failConnection(error);
    if (mysql_stmt_prepare(stmt, statement.sql.data(), statement.sql.size()) !=
        0)
      return failStatement(stmt, error);
    const size_t count = mysql_stmt_param_count(stmt);
    if (count != statement.params.size()) {
      error.message = std::format("It has {} parameters; {} were given.", count,
                                  statement.params.size());
      return false;
    }
    std::vector<ParamBuffer> values(count);
    std::vector<MYSQL_BIND> params(count);
    for (size_t i = 0; i < count; ++i)
      bindParam(statement.params[i], params[i], values[i]);
    if (count > 0 && mysql_stmt_bind_param(stmt, params.data()) != 0)
      return failStatement(stmt, error);

    // Each column's longest value, so a buffer is made big enough once.
    my_bool measure = 1;
    mysql_stmt_attr_set(stmt, STMT_ATTR_UPDATE_MAX_LENGTH, &measure);
    if (mysql_stmt_execute(stmt) != 0)
      return failStatement(stmt, error);

    result.columns.clear();
    result.rows.clear();
    if (mysql_stmt_field_count(stmt) == 0) {
      // Not a statement with rows.
      if (access == PhSqlAccess::Write) {
        result.affectedRows =
            static_cast<int64_t>(mysql_stmt_affected_rows(stmt));
        const auto id = mysql_stmt_insert_id(stmt);
        if (id > 0 && result.affectedRows > 0)
          result.lastInsertId = static_cast<int64_t>(id);
      }
      return true;
    }
    if (mysql_stmt_store_result(stmt) != 0)
      return failStatement(stmt, error);
    // After storing: the metadata is a copy, and only then has the lengths.
    Metadata meta(mysql_stmt_result_metadata(stmt));
    if (!meta.get())
      return failStatement(stmt, error);

    const unsigned int columns = mysql_num_fields(meta.get());
    const MYSQL_FIELD *fields = mysql_fetch_fields(meta.get());
    std::vector<ColumnBuffer> buffers(columns);
    std::vector<MYSQL_BIND> binds(columns);
    for (unsigned int c = 0; c < columns; ++c) {
      result.columns.push_back({fields[c].name, typeNameOf(fields[c])});
      bindColumn(fields[c], binds[c], buffers[c]);
    }
    if (mysql_stmt_bind_result(stmt, binds.data()) != 0)
      return failStatement(stmt, error);
    int fetched = 0;
    while ((fetched = mysql_stmt_fetch(stmt)) == 0 ||
           fetched == MYSQL_DATA_TRUNCATED) {
      auto &row = result.rows.emplace_back();
      row.reserve(columns);
      for (unsigned int c = 0; c < columns; ++c) {
        const auto &buffer = buffers[c];
        if (fetched == MYSQL_DATA_TRUNCATED && buffer.error && !buffer.isNull) {
          auto whole = fetchWhole(stmt, c, buffer);
          if (!whole)
            return failStatement(stmt, error);
          row.push_back(std::move(*whole));
        } else {
          row.push_back(valueOf(buffer));
        }
      }
    }
    if (fetched != MYSQL_NO_DATA)
      return failStatement(stmt, error);
    // A procedure's further results are not wanted.
    while (mysql_stmt_next_result(stmt) == 0) {
    }
    result.affectedRows = -1;
    return true;
  }

  static void bindParam(const PhSqlValue &value, MYSQL_BIND &bind,
                        ParamBuffer &buffer) {
    std::memset(&bind, 0, sizeof bind);
    std::visit(
        [&](const auto &v) {
          using T = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<T, std::monostate>) {
            bind.buffer_type = MYSQL_TYPE_NULL;
          } else if constexpr (std::is_same_v<T, bool>) {
            buffer.flag = v ? 1 : 0;
            bind.buffer_type = MYSQL_TYPE_TINY;
            bind.buffer = &buffer.flag;
          } else if constexpr (std::is_same_v<T, int64_t>) {
            buffer.integer = v;
            bind.buffer_type = MYSQL_TYPE_LONGLONG;
            bind.buffer = &buffer.integer;
          } else if constexpr (std::is_same_v<T, double>) {
            buffer.real = v;
            bind.buffer_type = MYSQL_TYPE_DOUBLE;
            bind.buffer = &buffer.real;
          } else {
            // The value outlives the statement (the caller's), so it is
            // pointed at rather than copied. An empty vector's null data
            // would go as NULL, not as no bytes.
            static char nothing = 0;
            bind.buffer_type = std::is_same_v<T, std::string>
                                   ? MYSQL_TYPE_STRING
                                   : MYSQL_TYPE_BLOB;
            bind.buffer =
                v.empty()
                    ? &nothing
                    : const_cast<void *>(static_cast<const void *>(v.data()));
            buffer.length = static_cast<unsigned long>(v.size());
            bind.buffer_length = buffer.length;
            bind.length = &buffer.length;
          }
        },
        value);
  }

  static void bindColumn(const MYSQL_FIELD &field, MYSQL_BIND &bind,
                         ColumnBuffer &buffer) {
    std::memset(&bind, 0, sizeof bind);
    buffer.kind = kindOf(field);
    bind.is_null = &buffer.isNull;
    bind.error = &buffer.error;
    bind.length = &buffer.length;
    switch (buffer.kind) {
    case ColumnKind::Integer:
    case ColumnKind::Bool:
      bind.buffer_type = MYSQL_TYPE_LONGLONG;
      bind.buffer = &buffer.integer;
      bind.is_unsigned = (field.flags & UNSIGNED_FLAG) != 0;
      break;
    case ColumnKind::Real:
      bind.buffer_type = MYSQL_TYPE_DOUBLE;
      bind.buffer = &buffer.real;
      break;
    case ColumnKind::Bytes:
    case ColumnKind::Text:
      // A date or a decimal is written out longer than it is stored.
      buffer.bytes.resize(std::max<unsigned long>(field.max_length, 64) + 1);
      bind.buffer_type = buffer.kind == ColumnKind::Bytes ? MYSQL_TYPE_BLOB
                                                          : MYSQL_TYPE_STRING;
      bind.buffer = buffer.bytes.data();
      bind.buffer_length = static_cast<unsigned long>(buffer.bytes.size());
      break;
    }
  }

  // A value longer than its buffer (the measured lengths should prevent it)
  // is read again whole. Not into the bound buffer: the statement keeps that
  // pointer for the rows still to come.
  static std::optional<PhSqlValue> fetchWhole(MYSQL_STMT *stmt,
                                              unsigned int column,
                                              const ColumnBuffer &buffer) {
    if (buffer.kind != ColumnKind::Bytes && buffer.kind != ColumnKind::Text)
      return std::nullopt;
    std::vector<char> whole(buffer.length);
    unsigned long length = 0;
    MYSQL_BIND bind;
    std::memset(&bind, 0, sizeof bind);
    bind.buffer_type =
        buffer.kind == ColumnKind::Bytes ? MYSQL_TYPE_BLOB : MYSQL_TYPE_STRING;
    bind.buffer = whole.data();
    bind.buffer_length = static_cast<unsigned long>(whole.size());
    bind.length = &length;
    if (mysql_stmt_fetch_column(stmt, &bind, column, 0) != 0)
      return std::nullopt;
    if (buffer.kind == ColumnKind::Bytes)
      return PhSqlBlob(whole.begin(), whole.end());
    return std::string(whole.data(), whole.size());
  }

  static PhSqlValue valueOf(const ColumnBuffer &buffer) {
    if (buffer.isNull)
      return std::monostate{};
    const size_t length = std::min<size_t>(buffer.length, buffer.bytes.size());
    switch (buffer.kind) {
    case ColumnKind::Integer:
      return buffer.integer;
    case ColumnKind::Bool:
      return buffer.integer != 0;
    case ColumnKind::Real:
      return buffer.real;
    case ColumnKind::Bytes:
      return PhSqlBlob(buffer.bytes.begin(), buffer.bytes.begin() + length);
    case ColumnKind::Text:
      return std::string(buffer.bytes.data(), length);
    }
    return std::monostate{};
  }

  MYSQL *_mysql;
  PhSqlConnectInfo _info;
  std::string _where;
  unsigned long _threadId;
  bool _inTransaction = false;
};

} // namespace

PhSqlDialect PhMariaDbProvider::dialect() const {
  PhSqlDialect dialect;
  dialect.placeholder = PhSqlDialect::Placeholder::Question;
  dialect.identifierQuote = '`';
  dialect.backslashEscapes = true;
  // MariaDB 11.7 and later.
  dialect.vectors = {"VECTOR({dim})", "VEC_FromText({})",
                     "VEC_DISTANCE_COSINE({a}, {b})", ""};
  return dialect;
}

std::unique_ptr<PhSqlConnection>
PhMariaDbProvider::connect(const PhSqlConnectInfo &info, PhSqlError &error) {
  MYSQL *mysql = mysql_init(nullptr);
  if (!mysql) {
    error.message = "Out of memory.";
    return nullptr;
  }
  PhSqlConnectInfo used = info;
  if (used.port <= 0)
    used.port = 3306;
  try {
    if (!applyOptions(mysql, used.options, error)) {
      mysql_close(mysql);
      return nullptr;
    }
  } catch (const std::exception &) {
    error.message = "A timeout option is not a number of seconds.";
    mysql_close(mysql);
    return nullptr;
  }
  if (!mysql_real_connect(
          mysql, used.host.c_str(), used.user.c_str(), used.password.c_str(),
          used.database.empty() ? nullptr : used.database.c_str(),
          static_cast<unsigned int>(used.port), nullptr, 0)) {
    error.message = mysql_error(mysql);
    error.sqlState = mysql_sqlstate(mysql);
    mysql_close(mysql);
    return nullptr;
  }
  std::string where = std::format("{}:{}", used.host, used.port);
  if (!used.database.empty())
    where += "/" + used.database;
  auto connection =
      std::make_unique<MariaDbConnection>(mysql, used, std::move(where));
  if (used.readOnly &&
      !connection->query("SET SESSION TRANSACTION READ ONLY", error))
    return nullptr;
  return connection;
}
