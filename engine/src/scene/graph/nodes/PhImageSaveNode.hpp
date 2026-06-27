#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include <memory>
#include <string>

// Writes the input image to a file when the "trigger" input changes. The file
// format is inferred from the path extension (png/jpg).
class PH_API PhImageSaveNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageSaveNode();
  ~PhImageSaveNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);

  void process() override;

protected:
  void onStart() override;
};
