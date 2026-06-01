#pragma once

#include "PhApi.hpp"
#include <memory>
#include <string>
#include <typeindex>

class PhSubsystem;

class PH_API PhEngine {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  // Private constructor for singleton
  PhEngine();
  ~PhEngine();

  // Delete copy/move
  PhEngine(const PhEngine &) = delete;
  PhEngine &operator=(const PhEngine &) = delete;
  PhEngine(PhEngine &&) = delete;
  PhEngine &operator=(PhEngine &&) = delete;

public:
  static PhEngine &getInstance();

  bool initialize();
  void finalize();

  // Server management
  void registerServerInternal(std::type_index typeIdx,
                              std::unique_ptr<PhSubsystem> server);
  PhSubsystem *getServerInternal(std::type_index typeIdx) const;

  // Template methods (must be in header)
  template <typename T> void registerServer(std::unique_ptr<T> server) {
    static_assert(std::is_base_of_v<PhSubsystem, T>,
                  "T must be derived from PhSubsystem");
    registerServerInternal(std::type_index(typeid(T)), std::move(server));
  }

  template <typename T> T *getServer() const {
    static_assert(std::is_base_of_v<PhSubsystem, T>,
                  "T must be derived from PhSubsystem");
    return static_cast<T *>(getServerInternal(std::type_index(typeid(T))));
  }

  // Engine state
  bool isInitialized() const;
  bool isRunning() const;
  size_t getServerCount() const;

  // Runtime control
  bool start();
  void stop();
  void update();

  // Project load / save (reads/writes phantom.toml and referenced sub-configs)
  bool load(const std::string &phantomTomlPath);
  bool save(const std::string &phantomTomlPath) const;

  // Absolute path of the loaded project directory (empty before load())
  std::string getProjectRoot() const;
};
