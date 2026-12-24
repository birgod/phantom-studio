#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhImage;

// Source node: loads an image file and emits it as a shared CPU image on its
// "image" output (plus width/height numbers). The file is (re)loaded only when
// the path changes, or by a pulse at "reload".
class PH_API PhImageLoadNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageLoadNode();
  ~PhImageLoadNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);

  void process() override;

protected:
  void onStart() override;
};
