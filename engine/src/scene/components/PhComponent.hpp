#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhTransform.hpp"
#include <memory>

class PhNode;

/**
 * @brief Base component class
 *
 * PhComponent is attached to PhNode and provides specific functionality.
 * Components have lifecycle hooks that are called by the owning node.
 */
class PH_API PhComponent : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent();
  ~PhComponent() override;

  // Delete copy and move
  PhComponent(const PhComponent &) = delete;
  PhComponent &operator=(const PhComponent &) = delete;
  PhComponent(PhComponent &&) = delete;
  PhComponent &operator=(PhComponent &&) = delete;

  // Node reference (owner)
  /**
   * @brief Get node this component is attached to
   */
  PhNode *getNode() const;

  /**
   * @brief Set node (internal use)
   * @param node Node pointer
   */
  void setNode(PhNode *node);

  // Transform shortcut
  /**
   * @brief Get transform of the owning node
   */
  PhTransformf &transform();
  const PhTransformf &transform() const;

  // Lifecycle hooks (override in derived classes)
  /**
   * @brief Called when component starts (first frame it's active)
   */
  virtual void onStart();

  /**
   * @brief Called when component stops
   */
  virtual void onStop();

  /**
   * @brief Called when component is enabled
   */
  virtual void onEnable();

  /**
   * @brief Called when component is disabled
   */
  virtual void onDisable();

  /**
   * @brief Called every update (fixed timestep)
   * @param deltaTime Delta time in seconds
   */
  virtual void onUpdate(double deltaTime);

  /**
   * @brief Called after hierarchy update (for things like camera follow)
   * @param deltaTime Delta time in seconds
   */
  virtual void onLateUpdate(double deltaTime);

  // State
  /**
   * @brief Start the component
   */
  void start();

  /**
   * @brief Stop the component
   */
  void stop();

  /**
   * @brief Update the component
   * @param deltaTime Delta time in seconds
   */
  void update(double deltaTime);

  /**
   * @brief Late update the component
   * @param deltaTime Delta time in seconds
   */
  void lateUpdate(double deltaTime);

  /**
   * @brief Check if component is started
   */
  bool isStarted() const;

protected:
  /**
   * @brief Set started state (internal use)
   * @param started Started state
   */
  void setStarted(bool started);
};
