#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhWebPageResource;

// Shows the controls on `canvas` of a composite at the Web Page `page`, to be
// touched from a phone or a tablet: every finger of every visitor, as on an
// output window. What is not a control -- pictures, video -- is not shown.
//
// Who may is the Web Page's to say: a password, and which networks.
class PH_API PhCanvasPageNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasPageNode();
  ~PhCanvasPageNode() override;

  PhRef<PhWebPageResource> page() const;
  void setPage(PhRef<PhWebPageResource> page);
  // The layer that is the canvas.
  const std::string &canvas() const;
  void setCanvas(const std::string &id);
  const std::string &title() const;
  void setTitle(const std::string &title);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;
};
