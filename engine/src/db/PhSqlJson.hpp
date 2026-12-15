#pragma once

#include "db/PhSql.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <optional>
#include <string>
#include <string_view>

// The one way a result leaves C++ -- to a graph, a script, the MCP tools -- and
// the one way arguments come in. A row is an object by column name (a later
// column of the same name wins), a blob is Base64, a double that is not finite
// is null.

// [{"id": 1, "name": "a"}, ...]
PH_API std::string phSqlRowsJson(const PhSqlResult &result);
// {"columns": [{"name", "type"}], "rows": [...], "affected": n, "insertId": n}
PH_API std::string phSqlResultJson(const PhSqlResult &result);
// {"error": "...", "sqlState": "..."}
PH_API std::string phSqlErrorJson(const PhSqlError &error);
// [{"name", "type"}]
PH_API std::string phSqlColumnsJson(const std::vector<PhSqlColumn> &columns);
// An object of name -> value; an array or object value is passed as its JSON
// text. Empty text is no arguments; null with `error` when it is not an object.
PH_API std::optional<PhSqlArgs> phSqlArgsFromJson(std::string_view json,
                                                  std::string &error);

// A graph value as a parameter (a number stays a number, text stays text, a
// list or an object goes as its JSON) and a column's value as a graph value (a
// blob becomes Base64 text).
PH_API PhSqlValue phSqlValueFrom(const PhVariant &value);
PH_API PhVariant phSqlValueToVariant(const PhSqlValue &value);
// The rows as a list of objects: what a graph's json pin carries.
PH_API PhVariant phSqlRowsToVariant(const PhSqlResult &result);
