#include "PhShaderNode.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhShaderNode>("ShaderNode")
      .module("ShaderGraph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Description,
                "A node of a shader graph: worked out on the GPU for every "
                "pixel.")
      .typeMeta(PhMeta::GraphFamily, "shader");

  PhType<PhShaderValueNode>("ShaderValueNode")
      .module("ShaderGraph")
      .base<PhShaderNode>()
      .property("parameter", &PhShaderValueNode::parameter,
                &PhShaderValueNode::setParameter)
      .meta(PhMeta::Description,
            "A name makes it a value each material sets for itself, with this "
            "one as its default. Empty, it is the same in all of them.")
      .property("description", &PhShaderValueNode::description,
                &PhShaderValueNode::setDescription)
      .meta(PhMeta::Description,
            "What the value is for, shown where a material sets it.");
}
