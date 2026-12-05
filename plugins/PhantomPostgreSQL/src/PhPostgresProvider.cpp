#include "PhPostgresProvider.hpp"

#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>

#include <libpq-fe.h>

namespace {

// The types read as something other than text, by their fixed OIDs.
constexpr Oid kBool = 16, kBytea = 17, kInt8 = 20, kInt2 = 21, kInt4 = 23,
              kOid = 26, kFloat4 = 700, kFloat8 = 701;

std::string trimmed(const char *message) {
  std::string text = message ? message : "";
  while (!text.empty() && (text.back() == '\n' || text.back() == ' '))
    text.pop_back();
  return text;
}

std::string textOf(double v) {
  if (std::isnan(v))
    return "NaN";
  if (std::isinf(v))
    return v > 0 ? "Infinity" : "-Infinity";
  return std::format("{:.17g}", v);
}

int hexDigit(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// bytea in its text form ("\x0001ff"; the hex form is the default since 9.0).
PhSqlBlob byteaOf(std::string_view text) {
  PhSqlBlob bytes;
  if (!text.starts_with("\\x"))
    return PhSqlBlob(text.begin(), text.end());
  text.remove_prefix(2);
  bytes.reserve(text.size() / 2);
  for (size_t i = 0; i + 1 < text.size(); i += 2)
    bytes.push_back(
        static_cast<uint8_t>(hexDigit(text[i]) * 16 + hexDigit(text[i + 1])));
  return bytes;
}

PhSqlValue valueOf(const PGresult *res, int row, int column, Oid type) {
  if (PQgetisnull(res, row, column))
    return std::monostate{};
  const char *text = PQgetvalue(res, row, column);
  const int length = PQgetlength(res, row, column);
  const std::string_view view(text, length);
  switch (type) {
  case kBool:
    return view == "t";
  case kInt2:
  case kInt4:
  case kInt8:
  case kOid: {
    int64_t v = 0;
    std::from_chars(text, text + length, v);
    return v;
  }
  case kFloat4:
  case kFloat8:
    if (view == "NaN")
      return std::nan("");
    if (view == "Infinity")
      return HUGE_VAL;
    if (view == "-Infinity")
      return -HUGE_VAL;
    {
      double v = 0;
      std::from_chars(text, text + length, v);
      return v;
    }
  case kBytea:
    return byteaOf(view);
  default:
    return std::string(view);
  }
}

class Result {
public:
  explicit Result(PGresult *res) : _res(res) {}
  ~Result() { PQclear(_res); }
  Result(const Result &) = delete;
  Result &operator=(const Result &) = delete;
  operator PGresult *() const { return _res; }

private:
  PGresult *_res;
};

class PostgresConnection final : public PhSqlConnection {
public:
  PostgresConnection(PGconn *conn, std::string where)
      : _conn(conn), _cancel(PQgetCancel(conn)), _where(std::move(where)) {
    // Notices (a table that already exists) would go to stderr.
    PQsetNoticeProcessor(_conn, [](void *, const char *) {}, nullptr);
  }
  ~PostgresConnection() override {
    {
      std::lock_guard lock(_cancelMutex);
      PQfreeCancel(_cancel);
      _cancel = nullptr;
    }
    PQfinish(_conn);
  }

  bool execute(const PhSqlStatement &statement, PhSqlAccess access,
               PhSqlResult &result, PhSqlError &error) override {
    // A read runs in a transaction that cannot write, unless one is open
    // already (executeAll) or the connection cannot write at all.
    const bool guard = access == PhSqlAccess::Read && !_inTransaction;
    if (guard && !command("BEGIN READ ONLY", error))
      return false;
    const bool ok = run(statement, access, result, error);
    if (guard) {
      PhSqlError ignored;
      command(ok ? "COMMIT" : "ROLLBACK", ok ? error : ignored);
    }
    return ok && error.message.empty();
  }

  bool executeAll(std::span<const PhSqlStatement> statements, PhSqlResult &last,
                  PhSqlError &error) override {
    if (!command("BEGIN", error))
      return false;
    _inTransaction = true;
    bool ok = true;
    for (const auto &statement : statements)
      if (!(ok = run(statement, PhSqlAccess::Write, last, error)))
        break;
    _inTransaction = false;
    if (!ok) {
      PhSqlError ignored;
      command("ROLLBACK", ignored);
      return false;
    }
    return command("COMMIT", error);
  }

  bool ping(PhSqlError &error) override { return command("SELECT 1", error); }

  void cancel() override {
    std::lock_guard lock(_cancelMutex);
    char buffer[256];
    if (_cancel)
      PQcancel(_cancel, buffer, sizeof buffer);
  }

  std::vector<std::string> tables(PhSqlError &error) override {
    PhSqlResult result;
    std::vector<std::string> names;
    if (!execute({"SELECT table_name::text FROM information_schema.tables "
                  "WHERE table_schema = ANY (current_schemas(false)) "
                  "ORDER BY 1",
                  {}},
                 PhSqlAccess::Read, result, error))
      return names;
    for (auto &row : result.rows)
      names.push_back(std::get<std::string>(row[0]));
    return names;
  }

  std::vector<PhSqlColumn> columns(const std::string &table,
                                   PhSqlError &error) override {
    // to_regclass reads the name as SQL does: "schema.table", quoted or not,
    // through the search path.
    PhSqlResult result;
    std::vector<PhSqlColumn> found;
    if (!execute({"SELECT attname::text, format_type(atttypid, atttypmod) "
                  "FROM pg_attribute WHERE attrelid = to_regclass($1) "
                  "AND attnum > 0 AND NOT attisdropped ORDER BY attnum",
                  {table}},
                 PhSqlAccess::Read, result, error))
      return found;
    for (auto &row : result.rows)
      found.push_back(
          {std::get<std::string>(row[0]), std::get<std::string>(row[1])});
    if (found.empty())
      error.message = "There is no table called '" + table + "'.";
    return found;
  }

  std::string describe() const override {
    const int version = PQserverVersion(_conn);
    return std::format("PostgreSQL {}.{} at {}", version / 10000,
                       version % 10000, _where);
  }

  bool listen(std::span<const std::string> channels,
              PhSqlError &error) override {
    const std::set<std::string> wanted(channels.begin(), channels.end());
    auto change = [&](const char *verb, const std::string &channel) {
      // Quoted, so the channel is the name as given, not lower-cased.
      char *quoted = PQescapeIdentifier(_conn, channel.data(), channel.size());
      if (!quoted)
        return fail(nullptr, error);
      const std::string sql = std::string(verb) + " " + quoted;
      PQfreemem(quoted);
      return command(sql.c_str(), error);
    };
    for (const auto &channel : _listening)
      if (!wanted.contains(channel) && !change("UNLISTEN", channel))
        return false;
    for (const auto &channel : wanted)
      if (!_listening.contains(channel) && !change("LISTEN", channel))
        return false;
    _listening = wanted;
    return true;
  }

  bool notifications(std::vector<PhSqlNotification> &arrived,
                     PhSqlError &error) override {
    // Reads what the socket has without waiting; libpq also keeps those that
    // came in with a statement's answer.
    if (!PQconsumeInput(_conn))
      return fail(nullptr, error);
    while (PGnotify *notify = PQnotifies(_conn)) {
      arrived.push_back({notify->relname, notify->extra ? notify->extra : ""});
      PQfreemem(notify);
    }
    return true;
  }

private:
  bool fail(const PGresult *res, PhSqlError &error) const {
    error.message =
        trimmed(res ? PQresultErrorMessage(res) : PQerrorMessage(_conn));
    if (error.message.empty())
      error.message = trimmed(PQerrorMessage(_conn));
    const char *state =
        res ? PQresultErrorField(res, PG_DIAG_SQLSTATE) : nullptr;
    error.sqlState = state ? state : "";
    error.connectionLost = PQstatus(_conn) == CONNECTION_BAD;
    return false;
  }

  bool command(const char *sql, PhSqlError &error) {
    Result res(PQexec(_conn, sql));
    const auto status = PQresultStatus(res);
    if (status == PGRES_COMMAND_OK || status == PGRES_TUPLES_OK)
      return true;
    return fail(res, error);
  }

  bool run(const PhSqlStatement &statement, PhSqlAccess access,
           PhSqlResult &result, PhSqlError &error) {
    const int count = static_cast<int>(statement.params.size());
    std::vector<std::string> texts(count);
    std::vector<const char *> values(count, nullptr);
    std::vector<int> lengths(count, 0), formats(count, 0);
    std::vector<Oid> types(count, 0);
    for (int i = 0; i < count; ++i) {
      std::visit(
          [&](const auto &v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::monostate>)
              return;
            else if constexpr (std::is_same_v<T, bool>)
              texts[i] = v ? "true" : "false";
            else if constexpr (std::is_same_v<T, int64_t>)
              texts[i] = std::to_string(v);
            else if constexpr (std::is_same_v<T, double>)
              texts[i] = textOf(v);
            else if constexpr (std::is_same_v<T, std::string>)
              texts[i] = v;
            else {
              texts[i].assign(v.begin(), v.end());
              formats[i] = 1;
              types[i] = kBytea;
            }
            values[i] = texts[i].data();
            lengths[i] = static_cast<int>(texts[i].size());
          },
          statement.params[i]);
    }
    Result res(PQexecParams(_conn, statement.sql.c_str(), count, types.data(),
                            values.data(), lengths.data(), formats.data(), 0));
    const auto status = PQresultStatus(res);
    if (status != PGRES_TUPLES_OK && status != PGRES_COMMAND_OK)
      return fail(res, error);

    const int columns = PQnfields(res);
    std::vector<Oid> columnTypes(columns);
    for (int c = 0; c < columns; ++c)
      columnTypes[c] = PQftype(res, c);
    result.columns.clear();
    for (int c = 0; c < columns; ++c)
      result.columns.push_back(
          {PQfname(res, c), typeName(columnTypes[c], error)});
    result.rows.clear();
    const int rows = PQntuples(res);
    result.rows.reserve(rows);
    for (int r = 0; r < rows; ++r) {
      auto &row = result.rows.emplace_back();
      row.reserve(columns);
      for (int c = 0; c < columns; ++c)
        row.push_back(valueOf(res, r, c, columnTypes[c]));
    }
    // A read says how many it read; that is rows.size().
    const std::string_view tag = PQcmdStatus(res);
    if (access == PhSqlAccess::Write && !tag.starts_with("SELECT")) {
      const char *changed = PQcmdTuples(res);
      int64_t n = 0;
      std::from_chars(changed,
                      changed + std::char_traits<char>::length(changed), n);
      result.affectedRows = n;
    } else {
      result.affectedRows = -1;
    }
    error = {};
    return true;
  }

  // The name of a column's type, asked of the server once per type.
  std::string typeName(Oid type, PhSqlError &) {
    if (const auto found = _typeNames.find(type); found != _typeNames.end())
      return found->second;
    const std::string oid = std::to_string(type);
    const char *values[] = {oid.c_str()};
    Result res(PQexecParams(_conn, "SELECT format_type($1::oid, NULL)", 1,
                            nullptr, values, nullptr, nullptr, 0));
    std::string name;
    if (PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) == 1)
      name = PQgetvalue(res, 0, 0);
    _typeNames[type] = name;
    return name;
  }

  PGconn *_conn;
  std::mutex _cancelMutex;
  PGcancel *_cancel;
  std::string _where;
  bool _inTransaction = false;
  std::map<Oid, std::string> _typeNames;
  std::set<std::string> _listening;
};

} // namespace

PhSqlDialect PhPostgresProvider::dialect() const {
  PhSqlDialect dialect;
  dialect.placeholder = PhSqlDialect::Placeholder::Dollar;
  dialect.identifierQuote = '"';
  dialect.notifications = true;
  // pgvector, which the server must have.
  dialect.vectors = {"vector({dim})", "CAST({} AS vector)", "({a} <=> {b})",
                     "CREATE EXTENSION IF NOT EXISTS vector"};
  return dialect;
}

std::unique_ptr<PhSqlConnection>
PhPostgresProvider::connect(const PhSqlConnectInfo &info, PhSqlError &error) {
  std::map<std::string, std::string> keywords = {
      {"connect_timeout", "10"},
      {"application_name", "Phantom Studio"},
  };
  for (const auto &[name, value] : info.options)
    keywords[name] = value;
  keywords["host"] = info.host;
  keywords["port"] = std::to_string(info.port > 0 ? info.port : 5432);
  if (!info.database.empty())
    keywords["dbname"] = info.database;
  if (!info.user.empty())
    keywords["user"] = info.user;
  if (!info.password.empty())
    keywords["password"] = info.password;
  // Text in and out is UTF-8 whatever the server's encoding.
  keywords["client_encoding"] = "UTF8";
  if (info.readOnly)
    keywords["options"] = keywords["options"] +
                          (keywords["options"].empty() ? "" : " ") +
                          "-c default_transaction_read_only=on";

  std::vector<const char *> names, values;
  for (const auto &[name, value] : keywords) {
    names.push_back(name.c_str());
    values.push_back(value.c_str());
  }
  names.push_back(nullptr);
  values.push_back(nullptr);
  PGconn *conn = PQconnectdbParams(names.data(), values.data(), 0);
  if (!conn) {
    error.message = "Out of memory.";
    return nullptr;
  }
  if (PQstatus(conn) != CONNECTION_OK) {
    error.message = trimmed(PQerrorMessage(conn));
    error.sqlState = "08001";
    PQfinish(conn);
    return nullptr;
  }
  std::string where = std::format("{}:{}", info.host, keywords["port"]);
  if (!info.database.empty())
    where += "/" + info.database;
  return std::make_unique<PostgresConnection>(conn, std::move(where));
}
