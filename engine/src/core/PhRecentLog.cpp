#include "core/PhRecentLog.hpp"

#include <nlohmann/json.hpp>

PhRecentLog::PhRecentLog(size_t capacity) : _capacity(capacity) {}

void PhRecentLog::add(std::string json) {
  std::lock_guard lock(_mutex);
  _entries.push_back(std::move(json));
  while (_entries.size() > _capacity)
    _entries.pop_front();
}

void PhRecentLog::addRefused(std::string_view json, std::string_view why) {
  auto entry = nlohmann::json::parse(json, nullptr, false);
  if (!entry.is_object())
    entry = nlohmann::json::object();
  entry["refused"] = std::string(why);
  add(entry.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

std::string PhRecentLog::toJson() const {
  std::lock_guard lock(_mutex);
  std::string out = "[";
  for (const auto &entry : _entries) {
    if (out.size() > 1)
      out += ',';
    out += entry;
  }
  return out + "]";
}

void PhRecentLog::clear() {
  std::lock_guard lock(_mutex);
  _entries.clear();
}
