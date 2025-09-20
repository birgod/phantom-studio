#pragma once

#include "PhClass.hpp"
#include "PhServer.hpp"
#include <memory>
#include <typeindex>
#include <unordered_map>

class PhEngine : public PhClass {
  PH_SINGLETON_CLASS(PhEngine, PhClass)
public:
  PH_METHOD(bool, initialize)
  PH_METHOD(void, finalize)

  // This method remains for external/plugin servers if needed in the future.
  template <typename T> void registerServer(std::unique_ptr<T> server);

  template <typename T> T *getServer() const;

private:
  PhEngine() = default;
  ~PhEngine();

  std::unordered_map<std::type_index, std::unique_ptr<PhServer>> _servers;
};
