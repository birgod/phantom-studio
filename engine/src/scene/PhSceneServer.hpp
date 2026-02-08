#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <string>
#include <vector>

class PhScene;

/**
 * @brief Scene management server
 *
 * PhSceneServer manages the lifecycle of all scenes in the engine.
 * It provides thread-safe registration, retrieval, and control of scenes.
 */
class PH_API PhSceneServer : public PhServerInterface, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneServer();
  ~PhSceneServer() override;

  // Delete copy and move
  PhSceneServer(const PhSceneServer &) = delete;
  PhSceneServer &operator=(const PhSceneServer &) = delete;
  PhSceneServer(PhSceneServer &&) = delete;
  PhSceneServer &operator=(PhSceneServer &&) = delete;

  // PhServerInterface implementation
  bool initialize() override;
  void finalize() override;

  /**
   * @brief Register a scene
   * @param name Unique name for the scene
   * @param scene Scene to register
   * @return true if registration succeeded
   */
  bool registerScene(const std::string &name, std::shared_ptr<PhScene> scene);

  /**
   * @brief Unregister a scene
   * @param name Name of the scene to unregister
   * @return true if unregistration succeeded
   */
  bool unregisterScene(const std::string &name);

  /**
   * @brief Get a scene by name
   * @param name Name of the scene
   * @return Pointer to the scene, or nullptr if not found
   */
  std::shared_ptr<PhScene> getScene(const std::string &name) const;

  /**
   * @brief Get all scene names
   * @return Vector of scene names
   */
  std::vector<std::string> getSceneNames() const;

  /**
   * @brief Check if a scene exists
   * @param name Name of the scene
   * @return true if scene exists
   */
  bool hasScene(const std::string &name) const;

  /**
   * @brief Get scene count
   * @return Number of registered scenes
   */
  size_t getSceneCount() const;

  /**
   * @brief Start all registered scenes
   */
  void startAllScenes();

  /**
   * @brief Stop all registered scenes
   */
  void stopAllScenes();

  /**
   * @brief Pause all registered scenes
   */
  void pauseAllScenes();

  /**
   * @brief Resume all registered scenes
   */
  void resumeAllScenes();
};
