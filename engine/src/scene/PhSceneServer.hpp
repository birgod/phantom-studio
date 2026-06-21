#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhScene.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhSceneRuntime;

struct PH_API PhSceneObjectLookup {
  PhScene *scene = nullptr;
  std::shared_ptr<PhSceneRuntime> runtime;
  PhObject *object = nullptr;

  explicit operator bool() const {
    return scene != nullptr || runtime != nullptr || object != nullptr;
  }
};

struct PH_API PhSceneInfo {
  std::string name;
  std::string id;
  PhScene::SceneType type = PhScene::SceneType::Custom;
  PhScene::SceneState state = PhScene::SceneState::Stopped;
  bool loaded = false;
  bool hasRuntime = false;
};

class PH_API PhSceneServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneServer();
  ~PhSceneServer() override;

  PhSceneServer(const PhSceneServer &) = delete;
  PhSceneServer &operator=(const PhSceneServer &) = delete;
  PhSceneServer(PhSceneServer &&) = delete;
  PhSceneServer &operator=(PhSceneServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  /**
   * @brief Serialize a registered scene back to a .scene file.
   */
  bool saveToFile(const std::string &name, const std::string &path) const;

  std::shared_ptr<PhSceneRuntime>
  getRuntimeForSceneId(const std::string &sceneId) const;
  std::string getSceneId(const std::string &name) const;
  PhScene *findSceneById(const std::string &sceneId) const;
  bool hasSceneId(const std::string &sceneId) const;
  std::optional<PhScene::SceneType>
  getSceneTypeForId(const std::string &sceneId) const;
  std::optional<PhScene::SceneState>
  getSceneStateForId(const std::string &sceneId) const;
  PhSceneObjectLookup findObject(const std::string &objectId) const;

  std::vector<PhSceneInfo> getSceneInfos() const;
  size_t getSceneCount() const;

  bool registerScene(const std::string &name, std::shared_ptr<PhScene> scene);
  bool unregisterScene(const std::string &name);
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
  void pauseAllScenes();
  void resumeAllScenes();

  void updateRuntimes();
};
