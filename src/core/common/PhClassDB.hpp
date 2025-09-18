#pragma once

#include "PhClassInfo.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhClass;

class PhClassDB {
public:
  static PhClassDB &getInstance();

  PhClassDB(const PhClassDB &) = delete;
  PhClassDB &operator=(const PhClassDB &) = delete;
  PhClassDB(PhClassDB &&) = delete;
  PhClassDB &operator=(PhClassDB &&) = delete;

  void registerClass(const std::string &name, PhClassInfo *info);

  std::unique_ptr<PhClass> create(const std::string &name) const;

  template <typename T> std::unique_ptr<T> create() const {
    static_assert(std::is_base_of_v<PhClass, T>,
                  "T must be derived from PhClass");
    auto obj = create(T::getStaticClassInfo()->name);
    return std::unique_ptr<T>(static_cast<T *>(obj.release()));
  }

  const PhClassInfo *getClassInfo(const std::string &name) const;

  template <typename T> const PhClassInfo *getClassInfo() const {
    static_assert(std::is_base_of_v<PhClass, T>,
                  "T must be derived from PhClass");
    return T::getStaticClassInfo();
  }

  std::vector<std::string> getClassNames() const;

private:
  PhClassDB() = default;
  std::unordered_map<std::string, PhClassInfo *> _classes;
};
