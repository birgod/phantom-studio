#pragma once

#include "PhEvent.hpp"
#include "PhObject.hpp"
#include <memory>

class PH_API PhSceneObject : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneObject();
  ~PhSceneObject() override;

  PhSceneObject(const PhSceneObject &) = delete;
  PhSceneObject &operator=(const PhSceneObject &) = delete;
  PhSceneObject(PhSceneObject &&) noexcept;
  PhSceneObject &operator=(PhSceneObject &&) noexcept;

  bool isEnabled() const;
  void setEnabled(bool enabled);

  bool isLoaded() const;
  bool isStarted() const;

  virtual void load();
  virtual void unload();
  virtual void start();
  virtual void stop();
  virtual void update(double deltaTime);
  virtual void lateUpdate(double deltaTime);
  virtual bool onEvent(const PhEvent &event);

protected:
  virtual void onLoad();
  virtual void onUnload();
  virtual void onStart();
  virtual void onStop();
  virtual void onEnable();
  virtual void onDisable();
  virtual void onUpdate(double deltaTime);
  virtual void onLateUpdate(double deltaTime);

  void setStarted(bool started);
};
