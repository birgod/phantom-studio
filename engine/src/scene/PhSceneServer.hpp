#pragma once

#include "PhEngineConfig.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneCapture.hpp"
#include "scene/PhSceneObjectDirectory.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhSceneRuntime;

struct PH_API PhSceneInfo {
  std::string name;
  std::string id;
  PhScene::SceneType type = PhScene::SceneType::Custom;
  PhScene::SceneState state = PhScene::SceneState::Stopped;
  bool loaded = false;
  bool hasRuntime = false;
  float targetFps = 0.0f;
  float currentFps = 0.0f;
  // Holds something its file does not, as of the scene's last look
  // (isSceneModified asks now).
  bool modified = false;
};

class PH_API PhSceneServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // config.sceneThreads: whether open scenes get threads of their own.
  explicit PhSceneServer(const PhEngineConfig &config = {});
  ~PhSceneServer() override;

  PhSceneServer(const PhSceneServer &) = delete;
  PhSceneServer &operator=(const PhSceneServer &) = delete;
  PhSceneServer(PhSceneServer &&) = delete;
  PhSceneServer &operator=(PhSceneServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  std::shared_ptr<PhSceneRuntime>
  getRuntimeForSceneId(const std::string &sceneId) const;
  std::string getSceneId(const std::string &name) const;
  bool hasSceneId(const std::string &sceneId) const;
  std::optional<PhScene::SceneType>
  getSceneTypeForId(const std::string &sceneId) const;
  std::optional<PhScene::SceneState>
  getSceneStateForId(const std::string &sceneId) const;
  std::shared_ptr<PhSceneRuntime>
  findRuntimeForObject(const std::string &objectId) const;

  std::vector<PhSceneInfo> getSceneInfos() const;
  // The scene itself, for code that goes on to call it. Calls made from
  // another thread are carried to the scene's runtime (phRunWhereOwned).
  PhScene *getScene(const std::string &sceneId) const;
  // The scene's objects as its runtime last published them: the whole tree,
  // properties and graph ports, read without touching the live scene.
  PhSceneObjectDirectory getObjectDirectory(const std::string &sceneId) const;
  // Which open scene draws with which one's pictures, and whether it waits for
  // them (PhSceneBoard). Inferred from the scenes' references.
  std::vector<PhSceneDependency> getSceneDependencies() const;
  // A picture of a live scene, drawn on its own thread. Throws when there is
  // no such scene or nothing could be drawn.
  PhSceneCaptureResult capture(const PhSceneCaptureRequest &request) const;
  size_t getSceneCount() const;

  // The scene a scene asset holds, opened and registered under the asset's
  // path; asking again hands back the one already open. Returns its id, empty
  // when the asset is not a scene. The scene is named by the asset's file.
  std::string openSceneAsset(const std::string &assetPath);
  // Open it and run it as a show runs: on a thread of its own (unless
  // threadsScenes() says not), and playing if its file was saved playing.
  // Returns its id, empty when it did not open.
  std::string runSceneAsset(const std::string &assetPath);
  // Run the scenes the project opens at launch (PhLaunchSettings). Returns how
  // many are running; each that did not open is logged.
  size_t runLaunchScenes();
  // Whether open scenes go on threads of their own (PhEngineConfig): false
  // drives them all from the engine's update instead.
  bool threadsScenes() const;
  // Told when openSceneAsset() opens a scene that was not open, on the thread
  // that opened it: what a front end listens to so that a scene opened by
  // anyone -- a script, a remote tool -- is shown too.
  using OpenedCallback = std::function<void(const std::string &assetPath,
                                            const std::string &sceneId)>;
  size_t addOpenedCallback(OpenedCallback callback);
  void removeOpenedCallback(size_t id);
  // Write an open scene back to its asset's file, on the scene's own thread.
  bool saveSceneAsset(const std::string &assetPath);

  // Whether an open scene holds something its file does not: whether saving
  // it would write anything else. Asked of the scene now, on its own thread.
  bool isSceneModified(const std::string &assetPath) const;
  // The asset paths of the open scenes that do.
  std::vector<std::string> getModifiedScenes() const;
  // Told whenever a scene comes to hold something its file does not, or stops
  // to. On the scene's own thread.
  using ModifiedCallback = std::function<void(
      const std::string &assetPath, const std::string &sceneId, bool modified)>;
  size_t addModifiedCallback(ModifiedCallback callback);
  void removeModifiedCallback(size_t id);
  // Told whenever an open scene starts, stops, pauses or resumes -- whoever
  // asked it to: what a front end listens to so a scene played by a script or
  // a remote tool shows as playing. On the thread that changed it.
  using StateCallback =
      std::function<void(const std::string &assetPath,
                         const std::string &sceneId, PhScene::SceneState)>;
  size_t addStateCallback(StateCallback callback);
  void removeStateCallback(size_t id);

  bool registerScene(const std::string &name, std::shared_ptr<PhScene> scene);
  bool unregisterScene(const std::string &name);
  // The asset of an open scene moved: the scene follows under its new path,
  // and takes its new file name.
  bool renameScene(const std::string &oldName, const std::string &newName);

  bool loadScene(const std::string &sceneId);
  bool unloadScene(const std::string &sceneId);
  bool startScene(const std::string &sceneId);
  bool stopScene(const std::string &sceneId);
  bool pauseScene(const std::string &sceneId);
  bool resumeScene(const std::string &sceneId);
  bool stepScene(const std::string &sceneId);

  void loadAllScenes();
  void unloadAllScenes();
  void startAllScenes();
  void stopAllScenes();
  void shutdownAllRuntimes();
  void pauseAllScenes();
  void resumeAllScenes();

  void updateRuntimes();
};
