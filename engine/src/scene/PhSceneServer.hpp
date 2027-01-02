#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneCapture.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "PhEngineConfig.hpp"

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhSceneRuntime;

// What PhSceneServer tells. A scene is named by its asset's path.
struct PH_API PhSceneOpenedEvent {
  std::string assetPath;
  std::string sceneId;
  // Opened to be worked on or looked at, rather than by what plays the show
  // (openSceneToPlay): a front end shows this one as a document.
  bool isDocument = true;
};
struct PH_API PhSceneModifiedEvent {
  std::string assetPath;
  std::string sceneId;
  bool modified = false;
};
struct PH_API PhSceneStateEvent {
  std::string assetPath;
  std::string sceneId;
  PhScene::SceneState state = PhScene::SceneState::Stopped;
};

struct PH_API PhSceneInfo {
  std::string name;
  std::string id;
  PhScene::SceneType type = PhScene::SceneType::Custom;
  PhScene::SceneState state = PhScene::SceneState::Stopped;
  bool loaded = false;
  bool hasRuntime = false;
  float targetFps = 0.0f;
  float currentFps = 0.0f;
  // As PhSceneRuntime::StepTimes.
  float stepMs = 0.0f;
  float longestStepMs = 0.0f;
  float solveMs = 0.0f;
  float speed = 1.0f;
  bool isLate = false;
  // Holds something its file does not, as of the scene's last look
  // (isSceneModified asks now).
  bool modified = false;
  // Played at all: not one open on a model (PhScene::plays).
  bool plays = true;

  // For a person: the name is the path of its asset.
  std::string title() const;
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
  findRuntimeForSceneId(const std::string &sceneId) const;
  std::string getSceneId(const std::string &name) const;
  bool hasSceneId(const std::string &sceneId) const;
  std::optional<PhScene::SceneType>
  findSceneTypeForId(const std::string &sceneId) const;
  std::optional<PhScene::SceneState>
  findSceneStateForId(const std::string &sceneId) const;
  std::shared_ptr<PhSceneRuntime>
  findRuntimeForObject(const std::string &objectId) const;

  std::vector<PhSceneInfo> sceneInfos() const;
  // The scene itself, for code that goes on to call it. Calls made from
  // another thread are carried to the scene's runtime (phRunWhereOwned).
  PhScene *findScene(const std::string &sceneId) const;
  // The scene's objects as its runtime last published them: the whole tree,
  // properties and graph ports, read without touching the live scene.
  PhSceneObjectDirectory getObjectDirectory(const std::string &sceneId) const;
  // Which open scene draws with which one's pictures, and whether it waits for
  // them (PhSceneBoard). Inferred from the scenes' references.
  std::vector<PhSceneDependency> sceneDependencies() const;
  // A picture of a live scene, drawn on its own thread. Throws when there is
  // no such scene or nothing could be drawn.
  PhSceneCaptureResult capture(const PhSceneCaptureRequest &request) const;
  size_t sceneCount() const;

  // The scene a scene asset holds, opened and registered under the asset's
  // path; asking again hands back the one already open. Returns its id, empty
  // when the asset is not a scene. The scene is named by the asset's file.
  std::string openSceneAsset(const std::string &assetPath);
  // The same for what plays a show (PhSceneDirector): the event says that it is
  // no document, so an editor makes no tab for every scene of it.
  std::string openSceneToPlay(const std::string &assetPath);
  // Who has an open scene, by a name of their own ("editor"): closed by one, it
  // stays for the others.
  void holdScene(const std::string &sceneId, const std::string &holder);
  // `holder` no longer has it. It is closed once nobody has, if this one or one
  // before asked for that with `close`. True when it is closed now.
  bool releaseScene(const std::string &sceneId, const std::string &holder,
                    bool close);
  // What the scenes at `assetPaths` draw on, read on loading threads ahead of
  // opening them: every picture, model and the like their files name, and the
  // ones the materials and prefabs they name name in turn. Returns at once,
  // with what is ready once all of it is read (to wait on); `done`, when
  // given, runs on the engine's thread then. Opening a scene afterwards finds
  // it already there -- the parse of a model is what held the thread that
  // opened a scene.
  std::shared_future<void>
  preloadScenes(const std::vector<std::string> &assetPaths,
                std::function<void()> done = {});
  // For a show about to start: read ahead as preloadScenes does, then wait
  // until every load under way has finished too (a picture decoding, a sound),
  // so the first frame has all of it. False when `timeout` passed first.
  bool preloadScenesAndWait(const std::vector<std::string> &assetPaths,
                            std::chrono::milliseconds timeout);
  // A scene opened without holding the thread that asks: read ahead, then
  // opened (openSceneAsset) on the engine's thread; `opened` tells when.
  // Nothing when it is open, or being opened, already.
  void openSceneAssetInBackground(const std::string &assetPath);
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
  // When openSceneAsset() opens a scene that was not open, on the thread that
  // opened it: what a front end listens to so that a scene opened by anyone --
  // a script, a remote tool -- is shown too.
  PhSignal<PhSceneOpenedEvent> &opened();
  // Write an open scene back to its asset's file, on the scene's own thread.
  bool saveSceneAsset(const std::string &assetPath);

  // Whether an open scene holds something its file does not: whether saving
  // it would write anything else. Asked of the scene now, on its own thread.
  bool isSceneModified(const std::string &assetPath) const;
  // The asset paths of the open scenes that do.
  std::vector<std::string> modifiedScenes() const;
  // When an open scene comes to hold something its file does not, or stops
  // to. On the scene's own thread.
  PhSignal<PhSceneModifiedEvent> &modifiedChanged();
  // When an open scene starts, stops, pauses or resumes -- whoever asked it
  // to: what a front end listens to so a scene played by a script or a remote
  // tool shows as playing. On the thread that changed it.
  PhSignal<PhSceneStateEvent> &stateChanged();

  bool registerScene(const std::string &name, std::shared_ptr<PhScene> scene);
  bool unregisterScene(const std::string &name);
  // The asset of an open scene moved: the scene follows under its new path,
  // and takes its new file name. The AssetServer's renames and moves call it
  // themselves; a caller of its own is one that moved the file itself.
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
  // Every scene stopped and unregistered: the project they came from closing.
  void closeAllScenes();
  void startAllScenes();
  void stopAllScenes();
  void shutdownAllRuntimes();
  void pauseAllScenes();
  void resumeAllScenes();

  void updateRuntimes();
  // Whether updateRuntimes() steps a scene: one without a thread of its own,
  // stepped as often as it is called.
  bool stepsRuntimes() const;

private:
  std::string openAsset(const std::string &assetPath, bool isDocument);
  // As registerScene(); one that is loaded next says what is in it then.
  bool addScene(const std::string &name, std::shared_ptr<PhScene> scene,
                bool loadsNext);
  // An asset or a folder at `from` is now at `to`.
  void followAssetMove(const std::string &from, const std::string &to);
};
