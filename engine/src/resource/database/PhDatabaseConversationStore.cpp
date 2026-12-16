#include "resource/database/PhDatabaseResource.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <stdexcept>

namespace {
std::string_view roleName(PhAiRole role) { return phAiRoleName(role); }

PhAiMessage said(const std::string &role, const std::string &content) {
  PhAiMessage message;
  message.role = phAiRoleFromName(role);
  message.content = content;
  return message;
}

// A name SQL can take as it is, so a table name is never a way in.
bool plainName(const std::string &name) {
  if (name.empty() || name.size() > 128 ||
      !(std::isalpha(static_cast<unsigned char>(name[0])) || name[0] == '_'))
    return false;
  return std::all_of(name.begin(), name.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.';
  });
}

std::string sqlText(const PhSqlValue &value) {
  if (const auto *text = std::get_if<std::string>(&value))
    return *text;
  return {};
}

// Sorts as it reads: one message after another, to the microsecond.
std::string now() {
  return std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::microseconds>(
                                      std::chrono::system_clock::now()));
}
} // namespace

PhDatabaseConversationStore::PhDatabaseConversationStore(
    std::shared_ptr<PhDatabaseResource> database, std::string table,
    std::stop_token stop)
    : _database(std::move(database)), _table(std::move(table)),
      _stop(std::move(stop)) {
  if (!_database)
    throw std::runtime_error("no database: choose a Database asset");
  if (!plainName(_table))
    throw std::runtime_error("\"" + _table +
                             "\" is not a table name: letters, digits and _");
}

void PhDatabaseConversationStore::ensureTable() {
  // VARCHAR, not TEXT, where it is compared: MariaDB cannot index TEXT and
  // every database reads VARCHAR.
  const auto made = _database->run(
      "CREATE TABLE IF NOT EXISTS " + _table +
          " (conversation VARCHAR(255) NOT NULL, created VARCHAR(32) NOT "
          "NULL, seq INTEGER NOT NULL, role VARCHAR(16) NOT NULL, content "
          "TEXT NOT NULL)",
      {}, PhSqlAccess::Write, _stop);
  if (!made.ok)
    throw std::runtime_error(made.error.message);
}

std::vector<PhAiMessage>
PhDatabaseConversationStore::load(const std::string &key, size_t count) {
  ensureTable();
  const auto read = _database->run(
      "SELECT role, content FROM " + _table +
          " WHERE conversation = :key ORDER BY created DESC, seq DESC LIMIT "
          ":count",
      {{"key", key}, {"count", static_cast<int64_t>(count)}}, PhSqlAccess::Read,
      _stop);
  if (!read.ok)
    throw std::runtime_error(read.error.message);
  std::vector<PhAiMessage> messages;
  for (auto row = read.result.rows.rbegin(); row != read.result.rows.rend();
       ++row)
    if (row->size() >= 2)
      messages.push_back(said(sqlText((*row)[0]), sqlText((*row)[1])));
  return messages;
}

void PhDatabaseConversationStore::append(
    const std::string &key, const std::vector<PhAiMessage> &messages) {
  ensureTable();
  const std::string created = now();
  for (size_t i = 0; i < messages.size(); ++i) {
    const auto added = _database->run(
        "INSERT INTO " + _table +
            " (conversation, created, seq, role, content) VALUES (:key, "
            ":created, :seq, :role, :content)",
        {{"key", key},
         {"created", created},
         {"seq", static_cast<int64_t>(i)},
         {"role", std::string(roleName(messages[i].role))},
         {"content", messages[i].content}},
        PhSqlAccess::Write, _stop);
    if (!added.ok)
      throw std::runtime_error(added.error.message);
  }
}

void PhDatabaseConversationStore::clear(const std::string &key) {
  ensureTable();
  const auto removed =
      _database->run("DELETE FROM " + _table + " WHERE conversation = :key",
                     {{"key", key}}, PhSqlAccess::Write, _stop);
  if (!removed.ok)
    throw std::runtime_error(removed.error.message);
}
