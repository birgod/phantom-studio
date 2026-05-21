#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhTransform.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

class PhScene;
class PhComponent3d;

enum class PhNodeFlag : uint32_t {
  EditorOnly = 1u << 0,
  HiddenInHierarchy = 1u << 1,
  NotSerializable = 1u << 2,
  NotSelectable = 1u << 3,
};

/**
 * @brief Scene graph node (Unity/Godot GameObject equivalent)
 *
 * PhNode3d represents an object in the scene with a transform and components.
 * Nodes form a hierarchy with parent-child relationships.
 */
class PH_API PhNode3d : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNode3d();
  explicit PhNode3d(const std::string &name);
  ~PhNode3d() override;

  // Delete copy and move
  PhNode3d(const PhNode3d &) = delete;
  PhNode3d &operator=(const PhNode3d &) = delete;
  PhNode3d(PhNode3d &&) = delete;
  PhNode3d &operator=(PhNode3d &&) = delete;

  // Transform (composition, not inheritance)
  /**
   * @brief Get transform
   */
  PhTransformf &transform();
  const PhTransformf &transform() const;

  // Hierarchy
  /**
   * @brief Set parent node
   * @param parent New parent node (nullptr to remove parent)
   */
  void setParent(PhNode3d *parent);

  /**
   * @brief Get parent node
   */
  PhNode3d *getParent() const;

  /**
   * @brief Add child node
   * @param child Child node to add (must not be nullptr)
   */
  void addChild(PhNode3d *child);

  /**
   * @brief Insert child node at index
   * @param child Child node to insert (must not be nullptr)
   * @param index Destination index, clamped to child count
   */
  void insertChild(PhNode3d *child, size_t index);

  /**
   * @brief Remove child node
   * @param child Child node to remove
   */
  void removeChild(PhNode3d *child);

  /**
   * @brief Get child by index
   * @param index Child index
   * @return Pointer to child, or nullptr if index out of bounds
   */
  PhNode3d *getChild(size_t index) const;

  /**
   * @brief Get child count
   */
  size_t getChildCount() const;

  /**
   * @brief Get all children
   */
  std::vector<PhNode3d *> getChildren() const;

  // Component management
  /**
   * @brief Add component to this node
   * @param component Component to add
   */
  void addComponent(std::shared_ptr<PhComponent3d> component);

  /**
   * @brief Remove component from this node
   * @param component Component to remove
   */
  void removeComponent(PhComponent3d *component);

  /**
   * @brief Get first component of type T
   * @tparam T Component type
   * @return Pointer to component, or nullptr if not found
   */
  template <typename T> T *getComponent() const;

  /**
   * @brief Get all components of type T
   * @tparam T Component type
   * @return Vector of components
   */
  template <typename T> std::vector<T *> getComponents() const;

  /**
   * @brief Get all components
   * @return Vector of all components
   */
  std::vector<PhComponent3d *> getAllComponents() const;

  // Lifecycle (propagates to components)
  /**
   * @brief Start the node and all components
   */
  void start();

  /**
   * @brief Stop the node and all components
   */
  void stop();

  /**
   * @brief Update the node and all components
   * @param deltaTime Delta time in seconds
   */
  void update(double deltaTime);

  // Enable/disable (affects rendering and updates)
  /**
   * @brief Set node active state
   * @param active true to activate node
   */
  void setActive(bool active);

  /**
   * @brief Check if node is active
   */
  bool isActive() const;

  /**
   * @brief Check if node is active in hierarchy (considers parent active
   * state)
   */
  bool isActiveInHierarchy() const;

  // Tags and layers (for filtering)
  /**
   * @brief Set node tag
   * @param tag Tag string
   */
  void setTag(const std::string &tag);

  /**
   * @brief Get node tag
   */
  const std::string &getTag() const;

  /**
   * @brief Set node layer
   * @param layer Layer bitmask
   */
  void setLayer(uint32_t layer);

  /**
   * @brief Get node layer
   */
  uint32_t getLayer() const;

  /**
   * @brief Set node behavior flags.
   */
  void setFlags(uint32_t flags);

  /**
   * @brief Get node behavior flags.
   */
  uint32_t getFlags() const;

  /**
   * @brief Enable or disable one node behavior flag.
   */
  void setFlag(PhNodeFlag flag, bool enabled = true);

  /**
   * @brief Check if a node behavior flag is enabled.
   */
  bool hasFlag(PhNodeFlag flag) const;

  // Scene reference
  /**
   * @brief Get scene this node belongs to
   */
  PhScene *getScene() const;

  /**
   * @brief Set scene (internal use)
   * @param scene Scene pointer
   */
  void setScene(PhScene *scene);

  // Utility
  /**
   * @brief Find child by name
   * @param name Child name
   * @param recursive Search recursively
   * @return Pointer to child, or nullptr if not found
   */
  PhNode3d *findChild(const std::string &name, bool recursive = false) const;

  /**
   * @brief Get component in children
   * @tparam T Component type
   * @return Pointer to component, or nullptr if not found
   */
  template <typename T> T *getComponentInChildren() const;

  /**
   * @brief Get component in parent
   * @tparam T Component type
   * @return Pointer to component, or nullptr if not found
   */
  template <typename T> T *getComponentInParent() const;

  /**
   * @brief Get world matrix
   */
  PhMatrix4f getWorldMatrix() const;

  // Deferred destruction
  /**
   * @brief Mark this node for deferred deletion via the scene destroy queue.
   * After calling this, do not use the pointer — the scene owns it.
   */
  void destroyLater();

  /**
   * @brief Returns true if destroyLater() has been called on this node.
   */
  bool isDestroyPending() const;
};

// Template implementations
template <typename T> T *PhNode3d::getComponent() const {
  std::type_index typeIdx(typeid(T));
  auto allComponents = getAllComponents();

  for (auto *component : allComponents) {
    if (auto *derived = dynamic_cast<T *>(component)) {
      return derived;
    }
  }

  return nullptr;
}

template <typename T> std::vector<T *> PhNode3d::getComponents() const {
  std::vector<T *> result;
  auto allComponents = getAllComponents();

  for (auto *component : allComponents) {
    if (auto *derived = dynamic_cast<T *>(component)) {
      result.push_back(derived);
    }
  }

  return result;
}

template <typename T> T *PhNode3d::getComponentInChildren() const {
  // Search self first
  if (auto *component = getComponent<T>()) {
    return component;
  }

  // Search children recursively
  for (size_t i = 0; i < getChildCount(); ++i) {
    if (auto *child = getChild(i)) {
      if (auto *component = child->getComponentInChildren<T>()) {
        return component;
      }
    }
  }

  return nullptr;
}

template <typename T> T *PhNode3d::getComponentInParent() const {
  // Search parent chain
  PhNode3d *current = getParent();
  while (current) {
    if (auto *component = current->getComponent<T>()) {
      return component;
    }
    current = current->getParent();
  }

  return nullptr;
}
