#pragma once

#include "PhApi.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <typeindex>
#include <unordered_map>

class PH_API PhEngine {

public:
  static PhEngine &getInstance() {
    static PhEngine instance;
    return instance;
  }

  bool initialize();
  void finalize();

  // Template methods (must be in header)
  template <typename T> void registerServer(std::unique_ptr<T> server) {
    static_assert(std::is_base_of_v<PhServerInterface, T>,
                  "T must be derived from PhServer");
    _servers[std::type_index(typeid(T))] = std::move(server);
  }

  template <typename T> T *getServer() const {
    static_assert(std::is_base_of_v<PhServerInterface, T>,
                  "T must be derived from PhServer");
    auto it = _servers.find(std::type_index(typeid(T)));
    if (it != _servers.end()) {
      return static_cast<T *>(it->second.get());
    }
    return nullptr;
  }

private:
  PhEngine() = default;
  ~PhEngine();

  PhEngine(const PhEngine&) = delete;
  PhEngine& operator=(const PhEngine&) = delete;
  PhEngine(PhEngine&&) = delete;
  PhEngine& operator=(PhEngine&&) = delete;

  std::unordered_map<std::type_index, std::unique_ptr<PhServerInterface>>
      _servers;
};
