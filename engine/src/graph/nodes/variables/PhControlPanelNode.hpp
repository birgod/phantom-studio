#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhControlPanelResource;

// Serves a Control Panel while the graph plays, and fires when somebody
// presses the button `button` says, or any of them when it is empty: "name" is
// then which. Its sliders and the like need no node: they set variables.
class PH_API PhControlPanelNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhControlPanelNode();
  ~PhControlPanelNode() override;

  PhRef<PhControlPanelResource> panel() const;
  void setPanel(PhRef<PhControlPanelResource> panel);
  const std::string &button() const;
  void setButton(const std::string &name);
  std::string buttonOptions() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;
};
