#include "PhDuckDbProvider.hpp"

#include <array>
#include <cstring>
#include <format>
#include <limits>
#include <map>

#include <duckdb.h>
#include <nlohmann/json.hpp>

namespace {

using Json = nlohmann::ordered_json;

// A logical type the caller owns.
class Type {
public:
  explicit Type(duckdb_logical_type type) : _type(type) {}
  Type(const Type &) = delete;
  Type &operator=(const Type &) = delete;
  ~Type() { duckdb_destroy_logical_type(&_type); }
  operator duckdb_logical_type() const { return _type; }
  duckdb_type id() const { return duckdb_get_type_id(_type); }

private:
  duckdb_logical_type _type;
};

std::string taken(char *text) {
  std::string copy = text ? text : "";
  duckdb_free(text);
  return copy;
}

std::string typeName(duckdb_logical_type type) {
  if (std::string alias = taken(duckdb_logical_type_get_alias(type));
      !alias.empty())
    return alias;
  switch (duckdb_get_type_id(type)) {
  case DUCKDB_TYPE_BOOLEAN:
    return "BOOLEAN";
  case DUCKDB_TYPE_TINYINT:
    return "TINYINT";
  case DUCKDB_TYPE_SMALLINT:
    return "SMALLINT";
  case DUCKDB_TYPE_INTEGER:
    return "INTEGER";
  case DUCKDB_TYPE_BIGINT:
    return "BIGINT";
  case DUCKDB_TYPE_UTINYINT:
    return "UTINYINT";
  case DUCKDB_TYPE_USMALLINT:
    return "USMALLINT";
  case DUCKDB_TYPE_UINTEGER:
    return "UINTEGER";
  case DUCKDB_TYPE_UBIGINT:
    return "UBIGINT";
  case DUCKDB_TYPE_HUGEINT:
    return "HUGEINT";
  case DUCKDB_TYPE_UHUGEINT:
    return "UHUGEINT";
  case DUCKDB_TYPE_FLOAT:
    return "FLOAT";
  case DUCKDB_TYPE_DOUBLE:
    return "DOUBLE";
  case DUCKDB_TYPE_VARCHAR:
    return "VARCHAR";
  case DUCKDB_TYPE_BLOB:
    return "BLOB";
  case DUCKDB_TYPE_DECIMAL:
    return std::format("DECIMAL({},{})", duckdb_decimal_width(type),
                       duckdb_decimal_scale(type));
  case DUCKDB_TYPE_DATE:
    return "DATE";
  case DUCKDB_TYPE_TIME:
    return "TIME";
  case DUCKDB_TYPE_TIME_NS:
    return "TIME_NS";
  case DUCKDB_TYPE_TIME_TZ:
    return "TIME WITH TIME ZONE";
  case DUCKDB_TYPE_TIMESTAMP:
    return "TIMESTAMP";
  case DUCKDB_TYPE_TIMESTAMP_S:
    return "TIMESTAMP_S";
  case DUCKDB_TYPE_TIMESTAMP_MS:
    return "TIMESTAMP_MS";
  case DUCKDB_TYPE_TIMESTAMP_NS:
    return "TIMESTAMP_NS";
  case DUCKDB_TYPE_TIMESTAMP_TZ:
  case DUCKDB_TYPE_TIMESTAMP_TZ_NS:
    return "TIMESTAMP WITH TIME ZONE";
  case DUCKDB_TYPE_INTERVAL:
    return "INTERVAL";
  case DUCKDB_TYPE_UUID:
    return "UUID";
  case DUCKDB_TYPE_ENUM:
    return "ENUM";
  case DUCKDB_TYPE_LIST:
    return typeName(Type(duckdb_list_type_child_type(type))) + "[]";
  case DUCKDB_TYPE_ARRAY:
    return std::format("{}[{}]",
                       typeName(Type(duckdb_array_type_child_type(type))),
                       duckdb_array_type_array_size(type));
  case DUCKDB_TYPE_MAP:
    return std::format("MAP({}, {})",
                       typeName(Type(duckdb_map_type_key_type(type))),
                       typeName(Type(duckdb_map_type_value_type(type))));
  case DUCKDB_TYPE_STRUCT:
    return "STRUCT";
  case DUCKDB_TYPE_UNION:
    return "UNION";
  case DUCKDB_TYPE_BIT:
    return "BIT";
  case DUCKDB_TYPE_BIGNUM:
    return "BIGNUM";
  case DUCKDB_TYPE_GEOMETRY:
    return "GEOMETRY";
  case DUCKDB_TYPE_VARIANT:
    return "VARIANT";
  default:
    return "";
  }
}

// 128-bit integers in decimal, without a 128-bit type (MSVC has none).
std::string unsignedText(uint64_t hi, uint64_t lo) {
  std::array<uint32_t, 4> limbs = {uint32_t(hi >> 32), uint32_t(hi),
                                   uint32_t(lo >> 32), uint32_t(lo)};
  std::string digits;
  do {
    uint64_t rest = 0;
    for (uint32_t &limb : limbs) {
      const uint64_t value = (rest << 32) | limb;
      limb = static_cast<uint32_t>(value / 10);
      rest = value % 10;
    }
    digits.insert(digits.begin(), char('0' + rest));
  } while (limbs[0] || limbs[1] || limbs[2] || limbs[3]);
  return digits;
}

std::string hugeText(uint64_t lower, int64_t upper) {
  if (upper >= 0)
    return unsignedText(static_cast<uint64_t>(upper), lower);
  const uint64_t lo = ~lower + 1; // two's complement
  const uint64_t hi = ~static_cast<uint64_t>(upper) + (lo == 0 ? 1 : 0);
  return "-" + unsignedText(hi, lo);
}

std::string withScale(std::string digits, uint8_t scale) {
  if (scale == 0)
    return digits;
  const bool negative = !digits.empty() && digits[0] == '-';
  if (negative)
    digits.erase(0, 1);
  if (digits.size() <= scale)
    digits.insert(0, scale + 1 - digits.size(), '0');
  digits.insert(digits.size() - scale, ".");
  return negative ? "-" + digits : digits;
}

std::string fraction(int64_t part, int width) {
  if (part == 0)
    return "";
  std::string text = std::format(".{:0{}}", part, width);
  while (text.back() == '0')
    text.pop_back();
  return text;
}

std::string dateText(duckdb_date date) {
  if (!duckdb_is_finite_date(date))
    return date.days < 0 ? "-infinity" : "infinity";
  const duckdb_date_struct d = duckdb_from_date(date);
  return std::format("{:04}-{:02}-{:02}", d.year, d.month, d.day);
}

std::string timeText(duckdb_time_struct t) {
  return std::format("{:02}:{:02}:{:02}{}", t.hour, t.min, t.sec,
                     fraction(t.micros, 6));
}

// `micros` since the epoch, and nanoseconds past them when there are any.
std::string timestampText(int64_t micros, int64_t nanos = -1) {
  const duckdb_timestamp ts{micros};
  if (!duckdb_is_finite_timestamp(ts))
    return micros < 0 ? "-infinity" : "infinity";
  const duckdb_timestamp_struct s = duckdb_from_timestamp(ts);
  std::string text = std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}",
                                 s.date.year, s.date.month, s.date.day,
                                 s.time.hour, s.time.min, s.time.sec);
  return text + (nanos < 0 ? fraction(s.time.micros, 6)
                           : fraction(s.time.micros * 1000 + nanos, 9));
}

std::string intervalText(duckdb_interval interval) {
  std::string text;
  const auto part = [&](int64_t n, const char *unit) {
    if (n != 0)
      text += std::format("{}{} {}{}", text.empty() ? "" : " ", n, unit,
                          n == 1 || n == -1 ? "" : "s");
  };
  part(interval.months / 12, "year");
  part(interval.months % 12, "month");
  part(interval.days, "day");
  if (interval.micros != 0 || text.empty()) {
    int64_t micros = interval.micros;
    const bool negative = micros < 0;
    if (negative)
      micros = -micros;
    const int64_t seconds = micros / 1000000;
    text += std::format("{}{}{:02}:{:02}:{:02}{}", text.empty() ? "" : " ",
                        negative ? "-" : "", seconds / 3600, seconds / 60 % 60,
                        seconds % 60, fraction(micros % 1000000, 6));
  }
  return text;
}

std::string uuidText(duckdb_hugeint value) {
  // Stored with the top bit flipped so that uuids sort as their text does.
  const uint64_t hi = static_cast<uint64_t>(value.upper) ^ (1ull << 63);
  const uint64_t lo = value.lower;
  return std::format("{:08x}-{:04x}-{:04x}-{:04x}-{:012x}", hi >> 32,
                     (hi >> 16) & 0xffff, hi & 0xffff, lo >> 48,
                     lo & 0xffffffffffffull);
}

template <typename T> T at(duckdb_vector vector, idx_t row) {
  return static_cast<const T *>(duckdb_vector_get_data(vector))[row];
}

std::string_view bytesAt(duckdb_vector vector, idx_t row) {
  auto *strings =
      static_cast<duckdb_string_t *>(duckdb_vector_get_data(vector));
  return {duckdb_string_t_data(&strings[row]),
          duckdb_string_t_length(strings[row])};
}

PhSqlValue valueAt(duckdb_vector vector, duckdb_logical_type type, idx_t row);

Json jsonOf(const PhSqlValue &value) {
  return std::visit(
      [](const auto &v) -> Json {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::monostate>)
          return nullptr;
        else if constexpr (std::is_same_v<T, PhSqlBlob>) {
          std::string text = "\\x";
          for (uint8_t byte : v)
            text += std::format("{:02X}", byte);
          return text;
        } else
          return v;
      },
      value);
}

// A LIST / ARRAY / STRUCT / MAP / UNION as JSON, to be read as text.
Json nestedAt(duckdb_vector vector, duckdb_logical_type type, idx_t row) {
  if (const uint64_t *validity = duckdb_vector_get_validity(vector);
      validity &&
      !duckdb_validity_row_is_valid(const_cast<uint64_t *>(validity), row))
    return nullptr;
  switch (duckdb_get_type_id(type)) {
  case DUCKDB_TYPE_LIST: {
    const Type child(duckdb_list_type_child_type(type));
    const duckdb_vector items = duckdb_list_vector_get_child(vector);
    const auto entry = at<duckdb_list_entry>(vector, row);
    Json list = Json::array();
    for (idx_t i = 0; i < entry.length; ++i)
      list.push_back(nestedAt(items, child, entry.offset + i));
    return list;
  }
  case DUCKDB_TYPE_ARRAY: {
    const Type child(duckdb_array_type_child_type(type));
    const idx_t size = duckdb_array_type_array_size(type);
    const duckdb_vector items = duckdb_array_vector_get_child(vector);
    Json list = Json::array();
    for (idx_t i = 0; i < size; ++i)
      list.push_back(nestedAt(items, child, row * size + i));
    return list;
  }
  case DUCKDB_TYPE_STRUCT: {
    Json object = Json::object();
    const idx_t count = duckdb_struct_type_child_count(type);
    for (idx_t i = 0; i < count; ++i)
      object[taken(duckdb_struct_type_child_name(type, i))] =
          nestedAt(duckdb_struct_vector_get_child(vector, i),
                   Type(duckdb_struct_type_child_type(type, i)), row);
    return object;
  }
  case DUCKDB_TYPE_MAP: {
    // A list of (key, value) structs.
    const Type keyType(duckdb_map_type_key_type(type));
    const Type valueType(duckdb_map_type_value_type(type));
    const duckdb_vector pairs = duckdb_list_vector_get_child(vector);
    const duckdb_vector keys = duckdb_struct_vector_get_child(pairs, 0);
    const duckdb_vector values = duckdb_struct_vector_get_child(pairs, 1);
    const auto entry = at<duckdb_list_entry>(vector, row);
    Json object = Json::object();
    for (idx_t i = entry.offset; i < entry.offset + entry.length; ++i) {
      const Json key = nestedAt(keys, keyType, i);
      object[key.is_string() ? key.get<std::string>() : key.dump()] =
          nestedAt(values, valueType, i);
    }
    return object;
  }
  case DUCKDB_TYPE_UNION: {
    // A struct whose first member is the tag of the one that is set.
    const auto tag =
        at<uint8_t>(duckdb_struct_vector_get_child(vector, 0), row);
    return nestedAt(duckdb_struct_vector_get_child(vector, tag + 1),
                    Type(duckdb_union_type_member_type(type, tag)), row);
  }
  case DUCKDB_TYPE_DECIMAL: // a number inside JSON, as DuckDB writes it
    return Json::parse(std::get<std::string>(valueAt(vector, type, row)));
  default:
    return jsonOf(valueAt(vector, type, row));
  }
}

PhSqlValue valueAt(duckdb_vector vector, duckdb_logical_type type, idx_t row) {
  if (const uint64_t *validity = duckdb_vector_get_validity(vector);
      validity &&
      !duckdb_validity_row_is_valid(const_cast<uint64_t *>(validity), row))
    return std::monostate{};
  switch (duckdb_get_type_id(type)) {
  case DUCKDB_TYPE_BOOLEAN:
    return at<bool>(vector, row);
  case DUCKDB_TYPE_TINYINT:
    return int64_t(at<int8_t>(vector, row));
  case DUCKDB_TYPE_SMALLINT:
    return int64_t(at<int16_t>(vector, row));
  case DUCKDB_TYPE_INTEGER:
    return int64_t(at<int32_t>(vector, row));
  case DUCKDB_TYPE_BIGINT:
    return at<int64_t>(vector, row);
  case DUCKDB_TYPE_UTINYINT:
    return int64_t(at<uint8_t>(vector, row));
  case DUCKDB_TYPE_USMALLINT:
    return int64_t(at<uint16_t>(vector, row));
  case DUCKDB_TYPE_UINTEGER:
    return int64_t(at<uint32_t>(vector, row));
  case DUCKDB_TYPE_UBIGINT: {
    const auto v = at<uint64_t>(vector, row);
    if (v <= uint64_t(std::numeric_limits<int64_t>::max()))
      return int64_t(v);
    return std::to_string(v);
  }
  case DUCKDB_TYPE_HUGEINT: {
    const auto v = at<duckdb_hugeint>(vector, row);
    // Within int64: the upper half is the lower's sign.
    if (v.upper == (int64_t(v.lower) < 0 ? -1 : 0))
      return int64_t(v.lower);
    return hugeText(v.lower, v.upper);
  }
  case DUCKDB_TYPE_UHUGEINT: {
    const auto v = at<duckdb_uhugeint>(vector, row);
    if (v.upper == 0 &&
        v.lower <= uint64_t(std::numeric_limits<int64_t>::max()))
      return int64_t(v.lower);
    return unsignedText(v.upper, v.lower);
  }
  case DUCKDB_TYPE_FLOAT:
    return double(at<float>(vector, row));
  case DUCKDB_TYPE_DOUBLE:
    return at<double>(vector, row);
  case DUCKDB_TYPE_VARCHAR:
    return std::string(bytesAt(vector, row));
  case DUCKDB_TYPE_BLOB:
  case DUCKDB_TYPE_GEOMETRY: // well-known binary
  case DUCKDB_TYPE_BIGNUM: {
    const std::string_view bytes = bytesAt(vector, row);
    return PhSqlBlob(bytes.begin(), bytes.end());
  }
  case DUCKDB_TYPE_DECIMAL: {
    const uint8_t scale = duckdb_decimal_scale(type);
    switch (duckdb_decimal_internal_type(type)) {
    case DUCKDB_TYPE_SMALLINT:
      return withScale(std::to_string(at<int16_t>(vector, row)), scale);
    case DUCKDB_TYPE_INTEGER:
      return withScale(std::to_string(at<int32_t>(vector, row)), scale);
    case DUCKDB_TYPE_BIGINT:
      return withScale(std::to_string(at<int64_t>(vector, row)), scale);
    default: {
      const auto v = at<duckdb_hugeint>(vector, row);
      return withScale(hugeText(v.lower, v.upper), scale);
    }
    }
  }
  case DUCKDB_TYPE_DATE:
    return dateText(at<duckdb_date>(vector, row));
  case DUCKDB_TYPE_TIME:
    return timeText(duckdb_from_time(at<duckdb_time>(vector, row)));
  case DUCKDB_TYPE_TIME_NS: {
    const auto nanos = at<int64_t>(vector, row);
    const duckdb_time_struct t = duckdb_from_time({nanos / 1000});
    return std::format("{:02}:{:02}:{:02}{}", t.hour, t.min, t.sec,
                       fraction(nanos % 1000000000, 9));
  }
  case DUCKDB_TYPE_TIME_TZ: {
    const duckdb_time_tz_struct t =
        duckdb_from_time_tz(at<duckdb_time_tz>(vector, row));
    const int offset = t.offset < 0 ? -t.offset : t.offset;
    return timeText(t.time) +
           std::format("{}{:02}", t.offset < 0 ? '-' : '+', offset / 3600) +
           (offset % 3600 ? std::format(":{:02}", offset / 60 % 60) : "");
  }
  case DUCKDB_TYPE_TIMESTAMP:
    return timestampText(at<int64_t>(vector, row));
  case DUCKDB_TYPE_TIMESTAMP_TZ:
    return timestampText(at<int64_t>(vector, row)) + "+00";
  case DUCKDB_TYPE_TIMESTAMP_S:
    return timestampText(at<int64_t>(vector, row) * 1000000);
  case DUCKDB_TYPE_TIMESTAMP_MS:
    return timestampText(at<int64_t>(vector, row) * 1000);
  case DUCKDB_TYPE_TIMESTAMP_NS:
  case DUCKDB_TYPE_TIMESTAMP_TZ_NS: {
    const auto nanos = at<int64_t>(vector, row);
    int64_t micros = nanos / 1000, rest = nanos % 1000;
    if (rest < 0) {
      micros -= 1;
      rest += 1000;
    }
    return timestampText(micros, rest) +
           (duckdb_get_type_id(type) == DUCKDB_TYPE_TIMESTAMP_TZ_NS ? "+00"
                                                                    : "");
  }
  case DUCKDB_TYPE_INTERVAL:
    return intervalText(at<duckdb_interval>(vector, row));
  case DUCKDB_TYPE_UUID:
    return uuidText(at<duckdb_hugeint>(vector, row));
  case DUCKDB_TYPE_ENUM: {
    idx_t index = 0;
    switch (duckdb_enum_internal_type(type)) {
    case DUCKDB_TYPE_UTINYINT:
      index = at<uint8_t>(vector, row);
      break;
    case DUCKDB_TYPE_USMALLINT:
      index = at<uint16_t>(vector, row);
      break;
    default:
      index = at<uint32_t>(vector, row);
      break;
    }
    return taken(duckdb_enum_dictionary_value(type, index));
  }
  case DUCKDB_TYPE_LIST:
  case DUCKDB_TYPE_ARRAY:
  case DUCKDB_TYPE_STRUCT:
  case DUCKDB_TYPE_MAP:
  case DUCKDB_TYPE_UNION:
    return nestedAt(vector, type, row).dump();
  default:
    return std::monostate{};
  }
}

// DuckDB's error kinds in SQLSTATE, as the other drivers give them.
std::string sqlStateOf(duckdb_error_type type) {
  switch (type) {
  case DUCKDB_ERROR_CONSTRAINT:
    return "23000";
  case DUCKDB_ERROR_INTERRUPT:
    return "57014";
  case DUCKDB_ERROR_TRANSACTION:
    return "40001";
  case DUCKDB_ERROR_PARSER:
  case DUCKDB_ERROR_SYNTAX:
    return "42601";
  case DUCKDB_ERROR_CATALOG:
    return "42P01";
  case DUCKDB_ERROR_DIVIDE_BY_ZERO:
    return "22012";
  case DUCKDB_ERROR_CONVERSION:
  case DUCKDB_ERROR_OUT_OF_RANGE:
    return "22000";
  case DUCKDB_ERROR_PERMISSION:
    return "25006";
  case DUCKDB_ERROR_IO:
    return "58030";
  default:
    return "HY000";
  }
}

// A statement refused before it ran has only its words ("Catalog Error: ...").
std::string sqlStateOf(std::string_view message) {
  const auto starts = [&](std::string_view kind) {
    return message.starts_with(kind);
  };
  if (starts("Catalog Error"))
    return "42P01";
  if (starts("Parser Error"))
    return "42601";
  if (starts("Constraint Error"))
    return "23000";
  return "42000";
}

class Result {
public:
  Result() = default;
  Result(const Result &) = delete;
  Result &operator=(const Result &) = delete;
  ~Result() { duckdb_destroy_result(&result); }
  duckdb_result result{};
};

class Prepared {
public:
  Prepared() = default;
  Prepared(const Prepared &) = delete;
  Prepared &operator=(const Prepared &) = delete;
  ~Prepared() { duckdb_destroy_prepare(&statement); }
  duckdb_prepared_statement statement = nullptr;
};

class Extracted {
public:
  Extracted() = default;
  Extracted(const Extracted &) = delete;
  Extracted &operator=(const Extracted &) = delete;
  ~Extracted() { duckdb_destroy_extracted(&statements); }
  duckdb_extracted_statements statements = nullptr;
};

bool isReading(duckdb_statement_type type) {
  return type == DUCKDB_STATEMENT_TYPE_SELECT ||
         type == DUCKDB_STATEMENT_TYPE_EXPLAIN;
}

class DuckDbConnection final : public PhSqlConnection {
public:
  DuckDbConnection(duckdb_database db, duckdb_connection connection,
                   std::string path)
      : _db(db), _connection(connection), _path(std::move(path)) {}
  ~DuckDbConnection() override {
    duckdb_disconnect(&_connection);
    duckdb_close(&_db);
  }

  bool execute(const PhSqlStatement &statement, PhSqlAccess access,
               PhSqlResult &result, PhSqlError &error) override {
    Prepared prepared;
    if (!prepare(statement.sql, prepared, error))
      return false;
    const duckdb_statement_type type =
        duckdb_prepared_statement_type(prepared.statement);
    if (access == PhSqlAccess::Read && !isReading(type)) {
      error.message = "This statement writes; it was asked only to read.";
      error.sqlState = "25006";
      return false;
    }
    const idx_t count = duckdb_nparams(prepared.statement);
    if (count != statement.params.size()) {
      error.message = std::format("It has {} parameters; {} were given.", count,
                                  statement.params.size());
      return false;
    }
    for (idx_t i = 0; i < count; ++i)
      if (bind(prepared.statement, i + 1, statement.params[i]) !=
          DuckDBSuccess) {
        const char *message = duckdb_prepare_error(prepared.statement);
        error.message = std::format("Parameter {} could not be bound: {}",
                                    i + 1, message ? message : "its type.");
        return false;
      }

    // A SELECT can still write (nextval, a function with effects): run it
    // where nothing can be. Within a transaction already open (BEGIN sent as
    // a statement) another cannot start, and it runs as it is.
    PhSqlError ignored;
    const bool guard = access == PhSqlAccess::Read && !_inTransaction &&
                       run("BEGIN TRANSACTION READ ONLY", ignored);
    Result run;
    const bool ok = duckdb_execute_prepared(prepared.statement, &run.result) ==
                    DuckDBSuccess;
    if (guard)
      this->run(ok ? "COMMIT" : "ROLLBACK", ignored);
    if (!ok) {
      const char *message = duckdb_result_error(&run.result);
      error.message = message ? message : "The statement failed.";
      error.sqlState = sqlStateOf(duckdb_result_error_type(&run.result));
      // A read-only database or transaction says so only in words.
      if (error.message.find("read-only") != std::string::npos)
        error.sqlState = "25006";
      return false;
    }
    return read(run.result, result, error);
  }

  bool executeAll(std::span<const PhSqlStatement> statements, PhSqlResult &last,
                  PhSqlError &error) override {
    if (!run("BEGIN TRANSACTION", error))
      return false;
    _inTransaction = true;
    for (const auto &statement : statements)
      if (!execute(statement, PhSqlAccess::Write, last, error)) {
        _inTransaction = false;
        PhSqlError ignored;
        run("ROLLBACK", ignored);
        return false;
      }
    _inTransaction = false;
    return run("COMMIT", error);
  }

  bool ping(PhSqlError &) override { return true; }

  void cancel() override { duckdb_interrupt(_connection); }

  std::vector<std::string> tables(PhSqlError &error) override {
    PhSqlResult result;
    std::vector<std::string> names;
    if (!execute({"SELECT CASE WHEN table_schema = 'main' THEN table_name "
                  "ELSE table_schema || '.' || table_name END AS name FROM "
                  "information_schema.tables WHERE table_catalog = "
                  "current_database() AND table_schema NOT IN "
                  "('information_schema', 'pg_catalog') ORDER BY name",
                  {}},
                 PhSqlAccess::Read, result, error))
      return names;
    for (auto &row : result.rows)
      names.push_back(std::get<std::string>(row[0]));
    return names;
  }

  std::vector<PhSqlColumn> columns(const std::string &table,
                                   PhSqlError &error) override {
    const size_t dot = table.find('.');
    const std::string schema =
        dot == std::string::npos ? "main" : table.substr(0, dot);
    const std::string name =
        dot == std::string::npos ? table : table.substr(dot + 1);
    PhSqlResult result;
    std::vector<PhSqlColumn> found;
    if (!execute({"SELECT column_name, data_type FROM "
                  "information_schema.columns WHERE table_catalog = "
                  "current_database() AND table_schema = ? AND table_name = ? "
                  "ORDER BY ordinal_position",
                  {schema, name}},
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
    return std::format("DuckDB {} at {}", duckdb_library_version(), _path);
  }

private:
  // One statement and nothing more, though a comment may follow it.
  bool prepare(const std::string &sql, Prepared &prepared, PhSqlError &error) {
    Extracted extracted;
    const idx_t count = duckdb_extract_statements(_connection, sql.c_str(),
                                                  &extracted.statements);
    if (count == 0) {
      const char *message =
          duckdb_extract_statements_error(extracted.statements);
      error.message = message ? message : "There is no statement in it.";
      error.sqlState = message ? "42601" : "";
      return false;
    }
    if (count > 1) {
      error.message = "One statement at a time.";
      return false;
    }
    if (duckdb_prepare_extracted_statement(_connection, extracted.statements, 0,
                                           &prepared.statement) ==
        DuckDBSuccess)
      return true;
    const char *message = duckdb_prepare_error(prepared.statement);
    error.message = message ? message : "The statement could not be prepared.";
    error.sqlState = sqlStateOf(error.message);
    return false;
  }

  bool run(const char *sql, PhSqlError &error) {
    Result result;
    if (duckdb_query(_connection, sql, &result.result) == DuckDBSuccess)
      return true;
    const char *message = duckdb_result_error(&result.result);
    error.message = message ? message : sql;
    error.sqlState = sqlStateOf(duckdb_result_error_type(&result.result));
    return false;
  }

  static duckdb_state bind(duckdb_prepared_statement statement, idx_t index,
                           const PhSqlValue &value) {
    return std::visit(
        [&](const auto &v) {
          using T = std::decay_t<decltype(v)>;
          if constexpr (std::is_same_v<T, std::monostate>)
            return duckdb_bind_null(statement, index);
          else if constexpr (std::is_same_v<T, bool>)
            return duckdb_bind_boolean(statement, index, v);
          else if constexpr (std::is_same_v<T, int64_t>)
            return duckdb_bind_int64(statement, index, v);
          else if constexpr (std::is_same_v<T, double>)
            return duckdb_bind_double(statement, index, v);
          else if constexpr (std::is_same_v<T, std::string>)
            return duckdb_bind_varchar_length(statement, index, v.data(),
                                              v.size());
          else {
            static const uint8_t nothing = 0;
            return duckdb_bind_blob(statement, index,
                                    v.empty() ? &nothing : v.data(), v.size());
          }
        },
        value);
  }

  static bool read(duckdb_result &from, PhSqlResult &result,
                   PhSqlError &error) {
    result.columns.clear();
    result.rows.clear();
    result.lastInsertId.reset();
    switch (duckdb_result_return_type(from)) {
    case DUCKDB_RESULT_TYPE_NOTHING:
      result.affectedRows = 0;
      return true;
    case DUCKDB_RESULT_TYPE_CHANGED_ROWS: {
      // One row, one BIGINT: how many.
      result.affectedRows = 0;
      if (duckdb_data_chunk chunk = duckdb_fetch_chunk(from)) {
        if (duckdb_data_chunk_get_size(chunk) > 0)
          result.affectedRows =
              at<int64_t>(duckdb_data_chunk_get_vector(chunk, 0), 0);
        duckdb_destroy_data_chunk(&chunk);
      }
      return true;
    }
    default:
      break;
    }
    const idx_t columnCount = duckdb_column_count(&from);
    std::vector<std::unique_ptr<Type>> types;
    for (idx_t i = 0; i < columnCount; ++i) {
      types.push_back(
          std::make_unique<Type>(duckdb_column_logical_type(&from, i)));
      result.columns.push_back(
          {duckdb_column_name(&from, i), typeName(*types.back())});
    }
    while (duckdb_data_chunk chunk = duckdb_fetch_chunk(from)) {
      const idx_t size = duckdb_data_chunk_get_size(chunk);
      std::vector<duckdb_vector> vectors(columnCount);
      for (idx_t i = 0; i < columnCount; ++i)
        vectors[i] = duckdb_data_chunk_get_vector(chunk, i);
      for (idx_t row = 0; row < size; ++row) {
        auto &values = result.rows.emplace_back();
        values.reserve(columnCount);
        for (idx_t i = 0; i < columnCount; ++i)
          values.push_back(valueAt(vectors[i], *types[i], row));
      }
      duckdb_destroy_data_chunk(&chunk);
    }
    // A NULL chunk also ends a result that failed part way.
    if (const char *message = duckdb_result_error(&from)) {
      error.message = message;
      error.sqlState = sqlStateOf(duckdb_result_error_type(&from));
      return false;
    }
    // A write with RETURNING: the rows it returned are the ones it changed.
    result.affectedRows = -1;
    return true;
  }

  duckdb_database _db;
  duckdb_connection _connection;
  std::string _path;
  bool _inTransaction = false;
};

// A config the caller owns.
class Config {
public:
  Config() { duckdb_create_config(&_config); }
  Config(const Config &) = delete;
  Config &operator=(const Config &) = delete;
  ~Config() { duckdb_destroy_config(&_config); }
  operator duckdb_config() const { return _config; }

private:
  duckdb_config _config = nullptr;
};

} // namespace

PhDuckDbProvider::PhDuckDbProvider()
    : _instances(duckdb_create_instance_cache()) {}

PhDuckDbProvider::~PhDuckDbProvider() {
  auto cache = static_cast<duckdb_instance_cache>(_instances);
  duckdb_destroy_instance_cache(&cache);
}

std::unique_ptr<PhSqlConnection>
PhDuckDbProvider::connect(const PhSqlConnectInfo &info, PhSqlError &error) {
  if (info.database.empty()) {
    error.message = "No file: choose one.";
    return nullptr;
  }
  const bool memory = info.database == ":memory:";
  Config config;
  std::map<std::string, std::string> settings = {
      // Installing reaches the network and runs what it brings: only when
      // asked (an option, or INSTALL in SQL).
      {"autoinstall_known_extensions", "false"}};
  // An in-memory database cannot be opened read-only.
  if (info.readOnly && !memory)
    settings["access_mode"] = "READ_ONLY";
  for (const auto &[name, value] : info.options)
    settings[name] = value;
  for (const auto &[name, value] : settings)
    if (duckdb_set_config(config, name.c_str(), value.c_str()) !=
        DuckDBSuccess) {
      error.message = std::format("'{} = {}' is not a DuckDB setting it takes.",
                                  name, value);
      return nullptr;
    }

  duckdb_database db = nullptr;
  char *message = nullptr;
  // Through the cache: a second asset on the same file shares the one
  // database (DuckDB locks a file to one instance). Each :memory: is its own.
  const duckdb_state opened =
      memory ? duckdb_open_ext(nullptr, &db, config, &message)
             : duckdb_get_or_create_from_cache(
                   static_cast<duckdb_instance_cache>(_instances),
                   info.database.c_str(), &db, config, &message);
  if (opened != DuckDBSuccess) {
    error.message = std::format("Cannot open {}: {}", info.database,
                                message ? message : "it would not open.");
    error.sqlState = "08001";
    duckdb_free(message);
    return nullptr;
  }
  duckdb_connection connection = nullptr;
  if (duckdb_connect(db, &connection) != DuckDBSuccess) {
    error.message = "Cannot connect to " + info.database + ".";
    error.sqlState = "08001";
    duckdb_close(&db);
    return nullptr;
  }
  return std::make_unique<DuckDbConnection>(db, connection, info.database);
}

PhSqlDialect PhDuckDbProvider::dialect() const {
  PhSqlDialect dialect;
  dialect.vectors = {"FLOAT[{dim}]", "CAST({} AS FLOAT[{dim}])",
                     "array_cosine_distance({a}, {b})", ""};
  return dialect;
}
