#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>

class PhNode2d;

class PH_API PhComponent2d : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent2d();
  ~PhComponent2d() override;

  PhComponent2d(const PhComponent2d &) = delete;
  PhComponent2d &operator=(const PhComponent2d &) = delete;
  PhComponent2d(PhComponent2d &&) = delete;
  PhComponent2d &operator=(PhComponent2d &&) = delete;

  PhNode2d *getNode() const;
  void setNode(PhNode2d *node);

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
