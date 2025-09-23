#pragma once

#include <PhApi.hpp>
#include <string>

class PH_API PhObject {
public:
  explicit PhObject(int64_t id = -1);
  virtual ~PhObject() = default;

  int64_t getId() const;
  const std::string &getName() const;
  void setName(const std::string &name);

private:
  int64_t _id = -1;
  std::string _name;
};
