#include "PhShaderNode.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

int PhShaderNode::drawPicture(PhShaderWriter &) const {
  return PhShaderWriter::kLayerPicture;
}

PH_REGISTRATION {
  PhType<PhShaderNode>("ShaderNode")
      .module("ShaderGraph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Description,
                "A node of a shader graph: worked out on the GPU for every "
                "pixel, every particle or every place in a solid.")
      // Of every kind of shader graph, unless one says otherwise.
      .typeMeta(PhMeta::GraphFamily,
                "shader layerShader particleGraph geometryGraph");

  PhType<PhShaderOutputNode>("ShaderOutputNode")
      .module("ShaderGraph")
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Output")
      .typeMeta(PhMeta::WholeGraph)
      .typeMeta(PhMeta::Description, "What a shader graph comes to.");

  PhType<PhShaderValueNode>("ShaderValueNode")
      .module("ShaderGraph")
      .base<PhShaderNode>()
      .property("parameter", &PhShaderValueNode::parameter,
                &PhShaderValueNode::setParameter)
      .meta(PhMeta::Description,
            "A name makes it a value each material or layer drawn with the "
            "graph sets for itself, with this one as its default. Empty, it "
            "is the same in all of them.")
      .property("description", &PhShaderValueNode::description,
                &PhShaderValueNode::setDescription)
      .meta(PhMeta::Description,
            "What the value is for, shown where it is set.");
}
