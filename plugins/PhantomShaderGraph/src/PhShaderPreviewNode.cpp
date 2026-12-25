#include "PhShaderPreviewNode.hpp"

#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <format>

using Shading = PhShaderGraphProgram::Shading;

PhShaderPreviewNode::PhShaderPreviewNode()
    : PhShaderPreviewNode(kAny, Shading::Unlit) {}

PhShaderPreviewNode::PhShaderPreviewNode(const std::string &type,
                                         Shading shading)
    : _shading(shading) {
  // The same each time, or the shader would be another one.
  setId("preview");
  setName("Preview");
  addInput("value", type);
}

void PhShaderPreviewNode::write(PhShaderWriter &out) const {
  const std::string color = out.local("shown");
  if (findInput("value")->dataType() == kPhShaderPicture)
    out.line(std::format("float3 {} = {}.rgb;", color,
                         out.sample("value", std::string())));
  else
    // Two numbers are red and green.
    out.line(std::format("float3 {} = {};", color, out.input("value", 3)));
  out.line(_shading == Shading::Layer
               ? std::format("return phGraphLayer({}, 1.0);", color)
               : std::format("return float4({}, 1.0);", color));
}

PH_REGISTRATION {
  // Without a constructor: it is not one to add.
  PhType<PhShaderPreviewNode>("ShaderPreviewNode")
      .module("ShaderGraph")
      .base<PhShaderOutputNode>()
      .typeMeta(PhMeta::Description, "Shows what is on a pin of the graph.");
}
