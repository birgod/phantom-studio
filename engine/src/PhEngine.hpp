#pragma once

#include "event/PhEvent.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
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
  void update();
  // update() over and over, a millisecond apart, until quitting is asked for:
  // the loop of a front end with none of its own (the runtime).
  void run();
  // Ask run() to return. Safe from a signal handler and from any thread; the
  // engine's own windows ask it on SDL's quit (SIGINT / SIGTERM).
  static void requestQuit();
  static bool isQuitRequested();

  // Runs `task` on the thread that calls update(), at the start of the next
  // one: for work a worker thread finishes that must happen where assets and
  // resources are edited (importing what it made, say). Thread-safe. Tasks
  // still waiting when the engine finalizes are dropped unrun.
  void post(std::function<void()> task);

  // Project load / save (reads/writes phantom.toml)
  bool load(const std::string &phantomTomlPath);
  bool save(const std::string &phantomTomlPath) const;

  // Write a fresh phantom.toml. The shape of a project file is the engine's to
  // know, so a front end creating a project asks for one rather than
  // assembling the fields itself.
  static bool createProject(const std::string &phantomTomlPath,
                            const std::string &name);

  // Absolute path of the loaded project directory (empty before load())
  std::string getProjectRoot() const;
  // Name the loaded project declares (empty before load())
  std::string getProjectName() const;
};
