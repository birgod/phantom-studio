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

  std::shared_ptr<PhSceneRuntime> getRuntime(const std::string &name) const;
  std::shared_ptr<PhSceneRuntime>
  getRuntimeForSceneId(const std::string &sceneId) const;
  std::string getSceneId(const std::string &name) const;
  PhScene *getScene(const std::string &name) const;
  PhScene *findSceneById(const std::string &sceneId) const;
  bool hasSceneId(const std::string &sceneId) const;
  std::optional<PhScene::SceneType>
  getSceneTypeForId(const std::string &sceneId) const;
  PhSceneObjectLookup findObject(const std::string &objectId) const;

  bool hasScene(const std::string &name) const;
  std::vector<std::string> getSceneNames() const;
  size_t getSceneCount() const;

  bool registerScene(const std::string &name, std::shared_ptr<PhScene> scene);
  bool unregisterScene(const std::string &name);

  void startScene(const std::string &name);
  void stopScene(const std::string &name);
  void pauseScene(const std::string &name);
  void resumeScene(const std::string &name);

  void loadAllScenes();
  void unloadAllScenes();
  void startAllScenes();
  void stopAllScenes();
  void pauseAllScenes();
  void resumeAllScenes();

  void updateRuntimes();
};
