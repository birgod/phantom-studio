#include "core/PhLog.hpp"
#include "db/PhSqlBind.hpp"
#include "resource/database/PhDatabaseResource.hpp"

#include <format>

namespace {

using Outcome = PhDatabaseResource::Outcome;

// `pattern` with each `hole` replaced by `with`.
std::string fill(std::string pattern, std::string_view hole,
                 const std::string &with) {
  for (size_t at = pattern.find(hole); at != std::string::npos;
       at = pattern.find(hole, at + with.size()))
    pattern.replace(at, hole.size(), with);
  return pattern;
}

// What every vector database reads as a vector: "[0.1,0.2]".
std::string vectorText(const std::vector<float> &vector) {
  std::string text = "[";
  for (size_t i = 0; i < vector.size(); ++i)
    text += (i ? "," : "") + std::format("{}", vector[i]);
  return text + "]";
}

void warn(const Outcome &outcome, const char *doing) {
  if (!outcome.ok)
    PH_LOG_WARN("Knowledge base table: {} failed: {}", doing,
                outcome.error.message);
}

} // namespace

PhDatabaseVectorIndex::PhDatabaseVectorIndex(
    std::shared_ptr<PhDatabaseResource> database, std::string table)
    : _database(std::move(database)), _table(std::move(table)) {}

namespace {

struct Sql {
  PhSqlDialect dialect;
  std::string table;

  // The parameter `name` as a vector of `dim` floats.
  std::string value(const std::string &name, size_t dim) const {
    return fill(fill(dialect.vectors.value, "{dim}", std::to_string(dim)), "{}",
                name);
  }
};

std::optional<Sql> sqlFor(const PhDatabaseResource &database,
                          const std::string &table) {
  const auto driver = phFindSqlDriver(database.getDriver());
  if (!driver || driver->dialect.vectors.type.empty())
    return std::nullopt;
  return Sql{driver->dialect, phSqlQuoteTable(table, driver->dialect)};
}

} // namespace

void PhDatabaseVectorIndex::add(std::string id, std::string text,
                                std::vector<float> vector) {
  const auto sql = sqlFor(*_database, _table);
  if (!sql) {
    PH_LOG_WARN("Knowledge base table: {} keeps no vectors",
                _database->getDriver());
    return;
  }
  if (_made != vector.size()) {
    if (!sql->dialect.vectors.prepare.empty())
      _database->run(sql->dialect.vectors.prepare, {}, PhSqlAccess::Write);
    const std::string type =
        fill(sql->dialect.vectors.type, "{dim}", std::to_string(vector.size()));
    const auto made = _database->run(
        std::format("CREATE TABLE IF NOT EXISTS {} (id VARCHAR(255) PRIMARY "
                    "KEY, content TEXT, embedding {})",
                    sql->table, type),
        {}, PhSqlAccess::Write);
    warn(made, "making the table");
    if (!made.ok)
      return;
    _made = vector.size();
  }
  // Replaced when it is there: no upsert reads the same everywhere.
  warn(_database->run(std::format("DELETE FROM {} WHERE id = :id", sql->table),
                      {{"id", id}}, PhSqlAccess::Write),
       "replacing a record");
  warn(_database->run(
           std::format("INSERT INTO {} (id, content, embedding) VALUES (:id, "
                       ":content, {})",
                       sql->table, sql->value(":embedding", vector.size())),
           {{"id", std::move(id)},
            {"content", std::move(text)},
            {"embedding", vectorText(vector)}},
           PhSqlAccess::Write),
       "adding a record");
}

std::vector<PhVectorMatch>
PhDatabaseVectorIndex::search(const std::vector<float> &query, size_t k) const {
  std::vector<PhVectorMatch> matches;
  const auto sql = sqlFor(*_database, _table);
  if (!sql || query.empty() || k == 0)
    return matches;
  const std::string distance =
      fill(fill(sql->dialect.vectors.distance, "{a}", "embedding"), "{b}",
           sql->value(":query", query.size()));
  const auto found = _database->run(
      std::format("SELECT id, content, {} AS distance FROM {} ORDER BY "
                  "distance LIMIT {}",
                  distance, sql->table, k),
      {{"query", vectorText(query)}}, PhSqlAccess::Read);
  warn(found, "searching");
  for (const auto &row : found.result.rows) {
    PhVectorMatch match;
    if (const auto *id = std::get_if<std::string>(&row[0]))
      match.id = *id;
    if (const auto *content = std::get_if<std::string>(&row[1]))
      match.text = *content;
    if (const auto *d = std::get_if<double>(&row[2]))
      match.score = static_cast<float>(1.0 - *d);
    matches.push_back(std::move(match));
  }
  return matches;
}

void PhDatabaseVectorIndex::removePrefix(std::string_view prefix) {
  // substr rather than LIKE: an id's % and _ would be patterns.
  if (const auto sql = sqlFor(*_database, _table))
    warn(
        _database->run(
            std::format("DELETE FROM {} WHERE substr(id, 1, :length) = :prefix",
                        sql->table),
            {{"length", static_cast<int64_t>(prefix.size())},
             {"prefix", std::string(prefix)}},
            PhSqlAccess::Write),
        "removing records");
}

std::vector<std::string> PhDatabaseVectorIndex::ids() const {
  std::vector<std::string> ids;
  const auto sql = sqlFor(*_database, _table);
  if (!sql)
    return ids;
  // A table not made yet has none.
  const auto found =
      _database->run("SELECT id FROM " + sql->table, {}, PhSqlAccess::Read);
  for (const auto &row : found.result.rows)
    if (const auto *id = std::get_if<std::string>(&row[0]))
      ids.push_back(*id);
  return ids;
}

void PhDatabaseVectorIndex::clear() {
  if (const auto sql = sqlFor(*_database, _table))
    warn(_database->run("DELETE FROM " + sql->table, {}, PhSqlAccess::Write),
         "emptying the table");
}

size_t PhDatabaseVectorIndex::size() const {
  const auto sql = sqlFor(*_database, _table);
  if (!sql)
    return 0;
  // A table not made yet is an empty one, not a failure.
  const auto counted = _database->run("SELECT count(*) FROM " + sql->table, {},
                                      PhSqlAccess::Read);
  if (!counted.ok || counted.result.rows.empty())
    return 0;
  const auto *n = std::get_if<int64_t>(&counted.result.rows[0][0]);
  return n ? static_cast<size_t>(*n) : 0;
}
