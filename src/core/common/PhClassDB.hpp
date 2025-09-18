#pragma once

#include "PhClassInfo.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class ClassDB {
public:
  static ClassDB &getInstance();

  ClassDB(const ClassDB &) = delete;
  ClassDB &operator=(const ClassDB &) = delete;
  ClassDB(ClassDB &&) = delete;
  ClassDB &operator=(ClassDB &&) = delete;

  template <typename T> void registerClass();

  template <typename T> std::unique_ptr<T> create() const;
  std::unique_ptr<PhClass> create(const std::string &name) const;

  template <typename T> const PhClassInfo *getClassInfo() const;
  const PhClassInfo *getClassInfo(const std::string &name) const;

  template <typename T> std::string getClassName() const;

  std::vector<std::string> getClassNames() const;

private:
  ClassDB() = default;
  std::unordered_map<std::string, PhClassInfo *> _classes;
};

template <typename T> void ClassDB::registerClass() {
  static_assert(std::is_base_of_v<PhClass, T>,
                "T must be derived from PhClass");
  PhClassInfo *info = T::getClassInfo();
  _classes[T::getClassName()] = info;
}

template <typename T> std::unique_ptr<T> ClassDB::create() const {
  static_assert(std::is_base_of_v<PhClass, T>,
                "T must be derived from PhClass");

  auto it = _classes.find(T::getClassName());
  if (it != _classes.end()) {
    auto base = it->second->factory();
    return std::unique_ptr<T>(static_cast<T *>(base.release()));
  }
  return nullptr;
}

template <typename T> const PhClassInfo *ClassDB::getClassInfo() const {
  static_assert(std::is_base_of_v<PhClass, T>,
                "T must be derived from PhClass");

  auto it = _classes.find(T::getClassName());
  if (it != _classes.end()) {
    return it->second;
  }
  return nullptr;
}

template <typename T> std::string ClassDB::getClassName() const {
  return T::getClassName();
}
