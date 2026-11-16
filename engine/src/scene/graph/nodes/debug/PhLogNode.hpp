#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstddef>
#include <memory>
#include <string>

// Sink node: logs the value arriving on its single input. By default it logs
// only when the value changes (empty/unchanged frames are skipped) so a sticky
// per-frame source such as a UDP node does not spam the log.
class PH_API PhLogNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLogNode();
  ~PhLogNode() override;

  const PhVariant &lastValue() const;
  std::string lastValueString() const;

  // When true (default) log only on change; when false log every frame.
  bool logOnChange() const;
  void setLogOnChange(bool enable);

  // Number of lines actually logged since the last start.
  size_t logCount() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
