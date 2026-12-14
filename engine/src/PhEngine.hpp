#pragma once

#include "core/PhSignal.hpp"
#include "reflection/PhApi.hpp"
#include "PhEngineConfig.hpp"
#include "PhProject.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <vector>

class PhSubsystem;
class PhVariant;

// Where the engine is in its life.
enum class PhEngineState {
  // Before initialize(), after finalize(), and when initialize() failed.
  Stopped,
  // Inside initialize(): the servers coming up, the plugins loading.
  Starting,
  Running,
  // quit() was asked, or finalize() is under way: run() returns, nothing new
  // should wait on the main thread. update() still steps.
  Quitting,
};

// One per process: SDL, the GPU device and the mapped plugins are all process
// wide. The way in to every subsystem.
class PH_API PhEngine {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  // Outside _impl: quit() reads and writes it from a signal handler.
  std::atomic<PhEngineState> _state{PhEngineState::Stopped};

  PhEngine();
  ~PhEngine();

public:
  PhEngine(const PhEngine &) = delete;
  PhEngine &operator=(const PhEngine &) = delete;
  PhEngine(PhEngine &&) = delete;
  PhEngine &operator=(PhEngine &&) = delete;

  static PhEngine &getInstance();

  // The machine's display and GPU are used when there are any: without, it
  // comes up all the same (config.display, config.gpu) and says so. True when
  // it is running, whether this call or an earlier one started it.
  bool
  initialize(const PhEngineConfig &config = PhEngineConfig::fromEnvironment());
  void finalize();
  PhEngineState getState() const;
  // What initialize() was given.
  const PhEngineConfig &getConfig() const;

  // One step of the thread that called initialize(): what was posted, input,
  // resource reloads, scenes without a thread of their own, outputs. For a
  // front end with a loop of its own (the editor).
  void update();
  // update() over and over while Running: the loop of a front end with none
  // of its own (the runtime). Between steps it sleeps until wake(), and steps
  // every millisecond only while something must be polled: a scene without a
  // thread of its own, a gamepad.
  void run();
  // Running (or Starting) becomes Quitting, and run() returns; finalize() is
  // still the host's to call. Safe from a signal handler and any thread;
  // SDL's quit (SIGINT / SIGTERM) asks it too. Seen within run()'s longest
  // sleep: a signal handler cannot wake it. Nothing while Stopped.
  void quit();
  // There is work for update(): run() steps at once instead of sleeping on.
  // ⚠️ Whatever hands the main thread work from another thread calls this, or
  // the work waits up to run()'s longest sleep. Thread-safe, cheap.
  void wake();
  // A front end with a loop of its own (the editor) is told here when wake()
  // is called, from that thread, once until its next update(); empty stops
  // it. ⚠️ Called under a lock: hand the update to the loop, do not run it.
  void setWakeHandler(std::function<void()> handler);
  // How long a loop may wait for wake() before the next update() is due all
  // the same: 1 ms while something must be polled (a scene without a thread of
  // its own, a gamepad), 100 ms otherwise.
  std::chrono::milliseconds getUpdateInterval() const;

  // Runs `task` on the thread that calls update(), at the start of the next
  // one: for work a worker thread finishes that must happen where assets and
  // resources are edited. Thread-safe; wakes run(). Tasks still waiting when
  // the engine finalizes are dropped unrun.
  void post(std::function<void()> task);

  // --- Subsystems -----------------------------------------------------------
  //
  // The engine's own are registered by initialize(), in the order they come up
  // (and the reverse of the order they go down). A plugin registers its own
  // from PhPlugin::initialize(): it comes up there and then, and goes down with
  // the plugin -- before the plugin's finalize(), so before its code is
  // unmapped -- without the plugin saying so.

  // Must be there: aborts naming the type when it is not. For code that only
  // runs inside an initialized engine.
  template <typename T> T &getSubsystem() const {
    T *subsystem = findSubsystem<T>();
    if (!subsystem)
      missingSubsystem(typeid(T));
    return *subsystem;
  }
  // Null when it is not there: for code that also runs without an engine, or
  // with only some of it (a test registering the one server it needs).
  template <typename T> T *findSubsystem() const {
    static_assert(std::is_base_of_v<PhSubsystem, T>,
                  "T must be derived from PhSubsystem");
    // The slot is the engine's for the type, so every module that caches it
    // here -- each DLL has its own copy of this static -- caches the same one.
    static const size_t slot = slotOf(typeid(T));
    return static_cast<T *>(subsystemAt(slot));
  }
  // Before initialize() it is only held (a test then initializes it itself);
  // after, it is initialized now and false when that fails. A type already
  // there is replaced before initialize() and refused after.
  template <typename T> bool registerSubsystem(std::unique_ptr<T> subsystem) {
    static_assert(std::is_base_of_v<PhSubsystem, T>,
                  "T must be derived from PhSubsystem");
    return add(typeid(T), std::move(subsystem));
  }
  // Finalizes and destroys every subsystem the plugin registered, last first.
  // The plugin server calls it before the plugin's finalize().
  void removeSubsystemsOf(const std::string &pluginId);

  // By reflected type name, for scripts and remote callers.
  std::vector<std::string> getSubsystemTypeNames() const;
  PhVariant getSubsystem(const std::string &typeName) const;

  // --- Project --------------------------------------------------------------

  //
  // Whoever opens or closes one -- a front end's menu, a script, a remote
  // tool -- goes through here, and projectClosing / projectOpened tell the
  // rest. Only on the engine's thread.

  // The project of this folder (or its phantom.toml), opened: the one open
  // until now closes first (closeProject). Null when there is no project
  // there or it cannot be read, and then the one open stays. Throws, with
  // nothing changed, when `unsaved` is Refuse and there are unsaved changes,
  // or Save and they could not be written. Only in a started engine.
  PhProject *openProject(const std::string &folderOrFile,
                         PhUnsavedChanges unsaved = PhUnsavedChanges::Discard);
  // Its scenes closed, its assets let go of, its settings read no more. False
  // when none is open; throws as openProject does.
  bool closeProject(PhUnsavedChanges unsaved = PhUnsavedChanges::Discard);
  // Null while none is open.
  PhProject *getProject() const;
  // A new project in `folder` from a template (getProjectTemplates; empty for
  // none), not opened. Its root; throws with the reason when it could not be
  // made (PhProject::create).
  std::string createProject(const std::string &folder, const std::string &name,
                            const std::string &templateId);
  std::vector<PhProjectTemplate> getProjectTemplates() const;
  // Latest first, as the front ends remember them (PhRecentProjects).
  std::vector<PhRecentProject> getRecentProjects() const;
  // Whether closing the project now would lose anything: an open scene or an
  // asset holding what its file does not.
  bool hasUnsavedChanges() const;
  // Before a project closes, while everything of it is still there: the last
  // moment to write down what is open in it.
  PhSignal<PhProjectEvent> &projectClosing();
  // Once a project is open, its assets found and its settings read.
  PhSignal<PhProjectEvent> &projectOpened();

private:
  static size_t slotOf(const std::type_info &type);
  // The changes `unsaved` says to refuse or save, dealt with: throws when
  // they stop the project closing.
  void settleUnsavedChanges(PhUnsavedChanges unsaved);
  void closeOpenProject();
  PhSubsystem *subsystemAt(size_t slot) const;
  bool add(const std::type_info &type, std::unique_ptr<PhSubsystem> subsystem);
  [[noreturn]] static void missingSubsystem(const std::type_info &type);
};
