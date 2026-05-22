#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhTransform.hpp"
#include <memory>

class PhNode3d;

class PH_API PhComponent3d : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent3d();
  ~PhComponent3d() override;

  PhComponent3d(const PhComponent3d &) = delete;
  PhComponent3d &operator=(const PhComponent3d &) = delete;
  PhComponent3d(PhComponent3d &&) = delete;
  PhComponent3d &operator=(PhComponent3d &&) = delete;

  PhNode3d *getNode() const;
  void setNode(PhNode3d *node);

  PhTransformf &transform();
  const PhTransformf &transform() const;

  virtual void onStart();
  virtual void onStop();
  virtual void onEnable();
  virtual void onDisable();
  virtual void onUpdate(double deltaTime);
  virtual void onLateUpdate(double deltaTime);

  void start();
  void stop();
  void update(double deltaTime);
  void lateUpdate(double deltaTime);
  bool isStarted() const;

protected:
  void setStarted(bool started);
};
