#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhSensorLooperResource;

// The pedals of a Sensor Looper asset, and where its loop is.
class PH_API PhSensorLooperNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSensorLooperNode();
  ~PhSensorLooperNode() override;

  PhRef<PhSensorLooperResource> looper() const;
  void setLooper(PhRef<PhSensorLooperResource> looper);

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
