#pragma once

#include "PhClassInfo.hpp"
#include <memory>
#include <string>
#include <unordered_map>

class PhObject;

class ClassDB {
public:
  static ClassDB &getInstance();

  ClassDB(const ClassDB &) = delete;
  ClassDB &operator=(const ClassDB &) = delete;
  ClassDB(ClassDB &&) = delete;
  ClassDB &operator=(ClassDB &&) = delete;

  void registerClass(PhClassInfo info);

  std::unique_ptr<PhObject> create(const std::string &name) const;

  const PhClassInfo *getClassInfo(const std::string &name) const;

private:
  ClassDB() = default;

  std::unordered_map<std::string, PhClassInfo> _classes;
};
