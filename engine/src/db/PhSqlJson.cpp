#include "db/PhSqlJson.hpp"

#include "core/PhBase64.hpp"
#include "serialization/PhArchive.hpp"

#include <cmath>
#include <map>
#include <memory>
#include <vector>

#include <nlohmann/json.hpp>

namespace {

using Json = nlohmann::json;

Json toJson(const PhSqlValue &value) {
  return std::visit(
      [](const auto &v) -> Json {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::monostate>)
          return nullptr;
        else if constexpr (std::is_same_v<T, double>)
          return std::isfinite(v) ? Json(v) : Json(nullptr);
        else if constexpr (std::is_same_v<T, PhSqlBlob>)
          return phBase64Encode(v.data(), v.size());
        else
          return v;
      },
      value);
}

Json rowsOf(const PhSqlResult &result) {
  Json rows = Json::array();
  for (const auto &row : result.rows) {
    Json object = Json::object();
    for (size_t i = 0; i < row.size() && i < result.columns.size(); ++i)
      object[result.columns[i].name] = toJson(row[i]);
    rows.push_back(std::move(object));
  }
  return rows;
}

Json columnsOf(const std::vector<PhSqlColumn> &columns) {
  Json array = Json::array();
  for (const auto &column : columns)
    array.push_back({{"name", column.name}, {"type", column.type}});
  return array;
}

std::string dump(const Json &json) {
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace

std::string phSqlRowsJson(const PhSqlResult &result) {
  return dump(rowsOf(result));
}

std::string phSqlResultJson(const PhSqlResult &result) {
  Json json = {{"columns", columnsOf(result.columns)},
               {"rows", rowsOf(result)}};
  if (result.affectedRows >= 0)
    json["affected"] = result.affectedRows;
  if (result.lastInsertId)
    json["insertId"] = *result.lastInsertId;
  return dump(json);
}

std::string phSqlErrorJson(const PhSqlError &error) {
  Json json = {{"error", error.message}};
  if (!error.sqlState.empty())
    json["sqlState"] = error.sqlState;
  return dump(json);
}

std::string phSqlColumnsJson(const std::vector<PhSqlColumn> &columns) {
  return dump(columnsOf(columns));
}

std::optional<PhSqlArgs> phSqlArgsFromJson(std::string_view json,
                                           std::string &error) {
  PhSqlArgs args;
  if (json.find_first_not_of(" \t\r\n") == std::string_view::npos)
    return args;
  const Json parsed = Json::parse(json, nullptr, false);
  if (!parsed.is_object()) {
    error = "The arguments are not a JSON object of name to value.";
    return std::nullopt;
  }
  for (const auto &[name, value] : parsed.items()) {
    if (value.is_null())
      args[name] = std::monostate{};
    else if (value.is_boolean())
      args[name] = value.get<bool>();
    else if (value.is_number_integer())
      args[name] = value.get<int64_t>();
    else if (value.is_number())
      args[name] = value.get<double>();
    else if (value.is_string())
      args[name] = value.get<std::string>();
    else
      args[name] = dump(value);
  }
  return args;
}

PhSqlValue phSqlValueFrom(const PhVariant &value) {
  if (!value.isValid() || value.isNull())
    return std::monostate{};
  if (value.isBool())
    return value.toBool();
  if (value.isInteger())
    return value.toInteger();
  if (value.isReal())
    return value.toDouble();
  if (value.isString())
    return value.toString();
  const PhArchive archive = PhArchive::fromVariant(value);
  if (archive.isNull())
    return std::monostate{};
  return archive.toJson();
}

PhVariant phSqlRowsToVariant(const PhSqlResult &result) {
  auto rows = std::make_shared<std::vector<PhVariant>>();
  rows->reserve(result.rows.size());
  for (const auto &row : result.rows) {
    auto object = std::make_shared<std::map<std::string, PhVariant>>();
    for (size_t i = 0; i < row.size() && i < result.columns.size(); ++i)
      (*object)[result.columns[i].name] = phSqlValueToVariant(row[i]);
    rows->push_back(PhVariant(std::move(object)));
  }
  return PhVariant(std::move(rows));
}

PhVariant phSqlValueToVariant(const PhSqlValue &value) {
  return std::visit(
      [](const auto &v) -> PhVariant {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, std::monostate>)
          return PhVariant();
        else if constexpr (std::is_same_v<T, PhSqlBlob>)
          return PhVariant(phBase64Encode(v.data(), v.size()));
        else
          return PhVariant(v);
      },
      value);
}
