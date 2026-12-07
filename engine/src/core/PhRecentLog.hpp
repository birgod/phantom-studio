#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>

// The last few things a source took (JSON objects), for a person or a model
// to look at what came: what its recent() says. Any thread.
class PH_API PhRecentLog {
public:
  explicit PhRecentLog(size_t capacity = 20);

  void add(std::string json);
  // `json` with "refused": `why` in it: one that was turned away.
  void addRefused(std::string_view json, std::string_view why);
  // A JSON array, oldest first.
  std::string toJson() const;
  void clear();

private:
  size_t _capacity;
  mutable std::mutex _mutex;
  std::deque<std::string> _entries;
};
