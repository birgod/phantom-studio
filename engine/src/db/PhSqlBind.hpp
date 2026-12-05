#pragma once

#include "db/PhSql.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
#include <vector>

// `:name` parameters, the one way SQL is written for every database here: a
// node makes a port of each, and no provider parses SQL. Inside strings,
// quoted names, comments and PostgreSQL's dollar quotes a colon is left alone,
// as is PostgreSQL's `::type`.
struct PhSqlBound {
  // The SQL in the dialect's placeholders.
  std::string sql;
  // The name each placeholder takes its value from, by placeholder: one per
  // occurrence for `?`; one per name for `$n`, which a name reuses.
  std::vector<std::string> params;
};

PH_API PhSqlBound phSqlBind(std::string_view sql, const PhSqlDialect &dialect);
// Each name once, in the order they first appear.
PH_API std::vector<std::string> phSqlParamNames(std::string_view sql);
// The statement for `bound`, with each placeholder's value from `args`
// (missing: NULL). The names missing are added to `missing` when asked.
PH_API PhSqlStatement
phSqlStatement(const PhSqlBound &bound, const PhSqlArgs &args,
               std::vector<std::string> *missing = nullptr);
// `name` quoted as an identifier ("a""b" / `a``b`).
PH_API std::string phSqlQuoteIdentifier(std::string_view name,
                                        const PhSqlDialect &dialect);
// A table's name quoted a part at a time: "schema"."table".
PH_API std::string phSqlQuoteTable(std::string_view name,
                                   const PhSqlDialect &dialect);
