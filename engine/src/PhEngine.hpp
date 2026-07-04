#pragma once

#include "PhApi.hpp"
#include "PhEvent.hpp"
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

class PhSubsystem;
class PhVariant;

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

  // Subsystem management
  void registerSubsystemInternal(std::type_index typeIdx,
                                 std::unique_ptr<PhSubsystem> subsystem);
  PhSubsystem *getSubsystemInternal(std::type_index typeIdx) const;

  // Template methods (must be in header)
  template <typename T> void registerSubsystem(std::unique_ptr<T> subsystem) {
    static_assert(std::is_base_of_v<PhSubsystem, T>,
                  "T must be derived from PhSubsystem");
    registerSubsystemInternal(std::type_index(typeid(T)), std::move(subsystem));
  }

  template <typename T> T *getSubsystem() const {
    static_assert(std::is_base_of_v<PhSubsystem, T>,
                  "T must be derived from PhSubsystem");
    return static_cast<T *>(getSubsystemInternal(std::type_index(typeid(T))));
  }

  // Engine state
  bool isInitialized() const;
  bool isRunning() const;
  size_t getSubsystemCount() const;
  std::vector<std::string> getSubsystemTypeNames() const;
  bool hasSubsystem(const std::string &typeName) const;
  PhVariant getSubsystem(const std::string &typeName) const;

  // Runtime control
  bool start();
  void stop();
  void update(PhEventPollMode eventPollMode = PhEventPollMode::All);

  // Project load / save (reads/writes phantom.toml and referenced sub-configs)
  bool load(const std::string &phantomTomlPath);
  bool save(const std::string &phantomTomlPath) const;

  // Absolute path of the loaded project directory (empty before load())
  std::string getProjectRoot() const;
};
