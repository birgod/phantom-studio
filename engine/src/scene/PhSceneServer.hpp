#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <string>
#include <vector>

class PhScene;
class PhSceneLoop;
class PhAssetServer;
class PhResourceServer;

class PH_API PhSceneServer : public PhServerInterface, public PhObject {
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

  // --- File <-> Scene ---

  /**
   * @brief Create a Scene3d from a .scene file, wrap it in a PhSceneLoop,
   *        and register it under the given name.
   */
  std::shared_ptr<PhSceneLoop> createFromFile(const std::string &name,
                                              const std::string &path,
                                              PhResourceServer *rs = nullptr,
                                              PhAssetServer *as = nullptr);

  /**
   * @brief Serialize a registered scene back to a .scene file.
   */
  bool saveToFile(const std::string &name, const std::string &path) const;

  // --- Loop / scene access ---

  std::shared_ptr<PhSceneLoop> getLoop(const std::string &name) const;
  PhScene *getScene(const std::string &name) const;

  bool hasScene(const std::string &name) const;
  std::vector<std::string> getSceneNames() const;
  size_t getSceneCount() const;

  // --- Registration (for manually created scenes) ---

  bool registerScene(const std::string &name, std::shared_ptr<PhScene> scene);
  bool unregisterScene(const std::string &name);

  // --- Per-scene lifecycle ---

  void startScene(const std::string &name);
  void stopScene(const std::string &name);
  void pauseScene(const std::string &name);
  void resumeScene(const std::string &name);

  // --- Bulk lifecycle ---

  void startAllScenes();
  void stopAllScenes();
  void pauseAllScenes();
  void resumeAllScenes();
};
