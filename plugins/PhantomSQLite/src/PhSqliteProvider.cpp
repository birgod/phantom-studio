#include "PhSqliteProvider.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>

#include <sqlite3.h>

namespace {

// A vector as sqlite-vec takes one: JSON text "[0.1,0.2]" or a blob of
// little-endian float32. False when it is neither.
bool vectorOf(sqlite3_value *value, std::vector<float> &out) {
  out.clear();
  if (sqlite3_value_type(value) == SQLITE_BLOB) {
    const int bytes = sqlite3_value_bytes(value);
    if (bytes % sizeof(float) != 0)
      return false;
    out.resize(bytes / sizeof(float));
    if (bytes > 0)
      std::memcpy(out.data(), sqlite3_value_blob(value), bytes);
    return true;
  }
  const auto *text = reinterpret_cast<const char *>(sqlite3_value_text(value));
  if (!text || *text != '[')
    return false;
  const char *at = text + 1;
  while (true) {
    while (*at == ' ')
      ++at;
    if (*at == ']')
      return true;
    char *end = nullptr;
    const float number = std::strtof(at, &end);
    if (end == at)
      return false;
    out.push_back(number);
    at = end;
    while (*at == ' ')
      ++at;
    if (*at == ',')
      ++at;
  }
}

// vec_distance_cosine(a, b): 1 - cos, as sqlite-vec names and means it, so a
// knowledge base's table reads the same with it loaded.
void cosineDistance(sqlite3_context *context, int, sqlite3_value **args) {
  std::vector<float> a, b;
  if (sqlite3_value_type(args[0]) == SQLITE_NULL ||
      sqlite3_value_type(args[1]) == SQLITE_NULL) {
    sqlite3_result_null(context);
    return;
  }
  if (!vectorOf(args[0], a) || !vectorOf(args[1], b)) {
    sqlite3_result_error(context, "vec_distance_cosine: not a vector", -1);
    return;
  }
  if (a.size() != b.size()) {
    sqlite3_result_error(
        context, "vec_distance_cosine: vectors of different lengths", -1);
    return;
  }
  double dot = 0, na = 0, nb = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    dot += double(a[i]) * b[i];
    na += double(a[i]) * a[i];
    nb += double(b[i]) * b[i];
  }
  const double norms = std::sqrt(na) * std::sqrt(nb);
  sqlite3_result_double(context, norms > 0 ? 1.0 - dot / norms : 1.0);
}

// SQLite's result codes in SQLSTATE, so a caller can tell a constraint from a
// busy database the same way on every driver.
std::string sqlStateOf(int code) {
  switch (code & 0xff) {
  case SQLITE_CONSTRAINT:
    return "23000";
  case SQLITE_BUSY:
  case SQLITE_LOCKED:
    return "40001";
  case SQLITE_INTERRUPT:
    return "57014";
  case SQLITE_READONLY:
    return "25006";
  case SQLITE_CORRUPT:
  case SQLITE_NOTADB:
    return "XX001";
  case SQLITE_CANTOPEN:
    return "08001";
  default:
    return "HY000";
  }
}

bool isWord(std::string_view text) {
  return !text.empty() &&
         std::all_of(text.begin(), text.end(), [](unsigned char c) {
           return std::isalnum(c) || c == '_' || c == '-' || c == '.';
         });
}

bool isBoolType(const char *declared) {
  if (!declared)
    return false;
  std::string type(declared);
  std::transform(type.begin(), type.end(), type.begin(),
                 [](unsigned char c) { return std::toupper(c); });
  return type == "BOOL" || type == "BOOLEAN";
}

class Statement {
public:
  ~Statement() { sqlite3_finalize(_stmt); }
  sqlite3_stmt *&get() { return _stmt; }
  operator sqlite3_stmt *() const { return _stmt; }

private:
  sqlite3_stmt *_stmt = nullptr;
};

class SqliteConnection final : public PhSqlConnection {
public:
  SqliteConnection(sqlite3 *db, std::string path)
      : _db(db), _path(std::move(path)) {}
  ~SqliteConnection() override { sqlite3_close_v2(_db); }

  bool execute(const PhSqlStatement &statement, PhSqlAccess access,
               PhSqlResult &result, PhSqlError &error) override {
    Statement stmt;
    const char *tail = nullptr;
    int code = sqlite3_prepare_v2(_db, statement.sql.c_str(),
                                  static_cast<int>(statement.sql.size()),
                                  &stmt.get(), &tail);
    if (code != SQLITE_OK)
      return fail(code, error);
    if (!stmt) {
      error.message = "There is no statement in it.";
      return false;
    }
    // Comments and blanks after it compile to nothing.
    if (tail && *tail) {
      Statement next;
      if (sqlite3_prepare_v2(_db, tail, -1, &next.get(), nullptr) !=
              SQLITE_OK ||
          next) {
        error.message = "One statement at a time.";
        return false;
      }
    }
    if (access == PhSqlAccess::Read && !sqlite3_stmt_readonly(stmt)) {
      error.message = "This statement writes; it was asked only to read.";
      error.sqlState = "25006";
      return false;
    }
    const int count = sqlite3_bind_parameter_count(stmt);
    if (count != static_cast<int>(statement.params.size())) {
      error.message = std::format("It has {} parameters; {} were given.", count,
                                  statement.params.size());
      return false;
    }
    for (int i = 0; i < count; ++i)
      if ((code = bind(stmt, i + 1, statement.params[i])) != SQLITE_OK)
        return fail(code, error);

    const int columns = sqlite3_column_count(stmt);
    std::vector<bool> boolColumn(columns);
    result.columns.clear();
    for (int i = 0; i < columns; ++i) {
      const char *declared = sqlite3_column_decltype(stmt, i);
      result.columns.push_back(
          {sqlite3_column_name(stmt, i), declared ? declared : ""});
      boolColumn[i] = isBoolType(declared);
    }
    const sqlite3_int64 rowidBefore = sqlite3_last_insert_rowid(_db);
    result.rows.clear();
    while ((code = sqlite3_step(stmt)) == SQLITE_ROW) {
      auto &row = result.rows.emplace_back();
      row.reserve(columns);
      for (int i = 0; i < columns; ++i)
        row.push_back(read(stmt, i, boolColumn[i]));
    }
    if (code != SQLITE_DONE)
      return fail(code, error);
    if (!sqlite3_stmt_readonly(stmt)) {
      result.affectedRows = sqlite3_changes64(_db);
      const sqlite3_int64 rowid = sqlite3_last_insert_rowid(_db);
      if (rowid != rowidBefore && result.affectedRows > 0)
        result.lastInsertId = rowid;
    }
    return true;
  }

  bool executeAll(std::span<const PhSqlStatement> statements, PhSqlResult &last,
                  PhSqlError &error) override {
    if (!run("BEGIN IMMEDIATE", error))
      return false;
    for (const auto &statement : statements)
      if (!execute(statement, PhSqlAccess::Write, last, error)) {
        PhSqlError ignored;
        run("ROLLBACK", ignored);
        return false;
      }
    return run("COMMIT", error);
  }

  bool ping(PhSqlError &) override { return true; }

  void cancel() override { sqlite3_interrupt(_db); }

  std::vector<std::string> tables(PhSqlError &error) override {
    PhSqlResult result;
    std::vector<std::string> names;
    if (!execute({"SELECT name FROM sqlite_schema WHERE type IN "
                  "('table', 'view') AND name NOT LIKE 'sqlite\\_%' "
                  "ESCAPE '\\' ORDER BY name",
                  {}},
                 PhSqlAccess::Read, result, error))
      return names;
    for (auto &row : result.rows)
      names.push_back(std::get<std::string>(row[0]));
    return names;
  }

  std::vector<PhSqlColumn> columns(const std::string &table,
                                   PhSqlError &error) override {
    PhSqlResult result;
    std::vector<PhSqlColumn> found;
    if (!execute({"SELECT name, type FROM pragma_table_info(?)", {table}},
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
    return std::format("SQLite {} at {}", sqlite3_libversion(), _path);
  }

  // A statement of its own, for the connection's setup.
  bool run(const std::string &sql, PhSqlError &error) {
    char *message = nullptr;
    const int code = sqlite3_exec(_db, sql.c_str(), nullptr, nullptr, &message);
    if (code == SQLITE_OK)
      return true;
    error.message = message ? message : sqlite3_errstr(code);
    error.sqlState = sqlStateOf(code);
    sqlite3_free(message);
    return false;
  }

private:
  bool fail(int code, PhSqlError &error) const {
    error.message = sqlite3_errmsg(_db);
    error.sqlState = sqlStateOf(code);
    return false;
  }

  static int bind(sqlite3_stmt *stmt, int index, const PhSqlValue &value) {
    return std::visit(
        [&](const auto &v) {
          using T = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<T, std::monostate>)
            return sqlite3_bind_null(stmt, index);
          else if constexpr (std::is_same_v<T, bool>)
            return sqlite3_bind_int(stmt, index, v ? 1 : 0);
          else if constexpr (std::is_same_v<T, int64_t>)
            return sqlite3_bind_int64(stmt, index, v);
          else if constexpr (std::is_same_v<T, double>)
            return sqlite3_bind_double(stmt, index, v);
          else if constexpr (std::is_same_v<T, std::string>)
            return sqlite3_bind_text64(stmt, index, v.data(), v.size(),
                                       SQLITE_TRANSIENT, SQLITE_UTF8);
          // An empty blob through bind_blob is NULL.
          else if (v.empty())
            return sqlite3_bind_zeroblob(stmt, index, 0);
          else
            return sqlite3_bind_blob64(stmt, index, v.data(), v.size(),
                                       SQLITE_TRANSIENT);
        },
        value);
  }

  static PhSqlValue read(sqlite3_stmt *stmt, int i, bool asBool) {
    switch (sqlite3_column_type(stmt, i)) {
    case SQLITE_INTEGER: {
      const sqlite3_int64 v = sqlite3_column_int64(stmt, i);
      if (asBool)
        return v != 0;
      return static_cast<int64_t>(v);
    }
    case SQLITE_FLOAT:
      return sqlite3_column_double(stmt, i);
    case SQLITE_TEXT:
      return std::string(
          reinterpret_cast<const char *>(sqlite3_column_text(stmt, i)),
          sqlite3_column_bytes(stmt, i));
    case SQLITE_BLOB: {
      const auto *bytes =
          static_cast<const uint8_t *>(sqlite3_column_blob(stmt, i));
      return PhSqlBlob(bytes, bytes + sqlite3_column_bytes(stmt, i));
    }
    default:
      return std::monostate{};
    }
  }

  sqlite3 *_db;
  std::string _path;
};

} // namespace

std::unique_ptr<PhSqlConnection>
PhSqliteProvider::connect(const PhSqlConnectInfo &info, PhSqlError &error) {
  if (info.database.empty()) {
    error.message = "No file: choose one.";
    return nullptr;
  }
  sqlite3 *db = nullptr;
  const int flags = info.readOnly ? SQLITE_OPEN_READONLY
                                  : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
  const int code = sqlite3_open_v2(info.database.c_str(), &db, flags, nullptr);
  if (code != SQLITE_OK) {
    error.message = std::format("Cannot open {}: {}", info.database,
                                db ? sqlite3_errmsg(db) : sqlite3_errstr(code));
    error.sqlState = sqlStateOf(code);
    sqlite3_close_v2(db);
    return nullptr;
  }
  sqlite3_extended_result_codes(db, 1);
  sqlite3_create_function_v2(db, "vec_distance_cosine", 2,
                             SQLITE_UTF8 | SQLITE_DETERMINISTIC, nullptr,
                             cosineDistance, nullptr, nullptr, nullptr);
  auto connection = std::make_unique<SqliteConnection>(db, info.database);

  std::map<std::string, std::string> pragmas = {{"busy_timeout", "5000"},
                                                {"foreign_keys", "ON"}};
  // WAL needs to write its files beside the database.
  if (!info.readOnly && info.database != ":memory:")
    pragmas["journal_mode"] = "WAL";
  for (const auto &[name, value] : info.options)
    pragmas[name] = value;
  for (const auto &[name, value] : pragmas) {
    if (!isWord(name) || !isWord(value)) {
      error.message =
          std::format("'{} = {}' is not a pragma: a name and a word or number.",
                      name, value);
      return nullptr;
    }
    if (!connection->run(std::format("PRAGMA {} = {}", name, value), error))
      return nullptr;
  }
  return connection;
}

PhSqlDialect PhSqliteProvider::dialect() const {
  PhSqlDialect dialect;
  dialect.vectors = {"TEXT", "{}", "vec_distance_cosine({a}, {b})", ""};
  return dialect;
}
