#pragma once

#include "PhShaderNode.hpp"

// What a graph comes to when what is on one of its pins is looked at
// (PhShaderWriter::show): the numbers as a colour, or the picture. It is made
// for that and is in no graph.
class PhShaderPreviewNode : public PhShaderOutputNode {
public:
  PhShaderPreviewNode();
  // The type of the pin it shows.
  PhShaderPreviewNode(const std::string &type,
                      PhShaderGraphProgram::Shading shading);
  void write(PhShaderWriter &out) const override;
  PhShaderGraphProgram::Shading shading() const override { return _shading; }

private:
  PhShaderGraphProgram::Shading _shading = PhShaderGraphProgram::Shading::Unlit;
};
