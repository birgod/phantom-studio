#include "PhShaderUvNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include "PhShaderWriter.hpp"

#include <format>

PhShaderRotateUvNode::PhShaderRotateUvNode() {
  setName("Rotate UV");
  addInput("uv", "float2");
  addInput("angle", "float");
  addInput("center", "float2");
  addOutput("uv", "float2");
}
void PhShaderRotateUvNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("phGraphRotate({}, {}, {})", out.uv(),
                      out.input("center", 2), out.input("angle", 1)));
}

PhShaderTwirlNode::PhShaderTwirlNode() {
  setName("Twirl");
  addInput("uv", "float2");
  addInput("angle", "float");
  addInput("center", "float2");
  addInput("radius", "float");
  addOutput("uv", "float2");
}
void PhShaderTwirlNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("phGraphTwirl({}, {}, {}, {})", out.uv(),
                      out.input("center", 2), out.input("angle", 1),
                      out.input("radius", 1)));
}

PhShaderKaleidoscopeNode::PhShaderKaleidoscopeNode() {
  setName("Kaleidoscope");
  addInput("uv", "float2");
  addInput("center", "float2");
  addInput("slices", "float");
  addInput("angle", "float");
  addOutput("uv", "float2");
}
void PhShaderKaleidoscopeNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("phGraphKaleidoscope({}, {}, {}, {})", out.uv(),
                      out.input("center", 2), out.input("slices", 1),
                      out.input("angle", 1)));
}

PhShaderRippleNode::PhShaderRippleNode() {
  setName("Ripple");
  addInput("uv", "float2");
  addInput("center", "float2");
  addInput("amount", "float");
  addInput("wave", "float");
  addInput("phase", "float");
  addOutput("uv", "float2");
}
void PhShaderRippleNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("phGraphRipple({}, {}, {}, {}, {})", out.uv(),
                      out.input("center", 2), out.input("amount", 1),
                      out.input("wave", 1), out.input("phase", 1)));
}

PhShaderSpherizeNode::PhShaderSpherizeNode() {
  setName("Spherize");
  addInput("uv", "float2");
  addInput("amount", "float");
  addInput("center", "float2");
  addInput("radius", "float");
  addOutput("uv", "float2");
}
void PhShaderSpherizeNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("phGraphSpherize({}, {}, {}, {})", out.uv(),
                      out.input("center", 2), out.input("amount", 1),
                      out.input("radius", 1)));
}

PhShaderPolarNode::PhShaderPolarNode() {
  setName("Polar Coordinates");
  addInput("uv", "float2");
  addInput("center", "float2");
  addOutput("uv", "float2");
}
void PhShaderPolarNode::write(PhShaderWriter &out) const {
  out.set("uv", 2,
          std::format("{}({}, {})",
                      _conversion == Conversion::ToPolar ? "phGraphToPolar"
                                                         : "phGraphFromPolar",
                      out.uv(), out.input("center", 2)));
}

PhShaderMosaicNode::PhShaderMosaicNode() {
  setName("Mosaic");
  addInput("uv", "float2");
  addInput("count", "float");
  addOutput("uv", "float2");
}
void PhShaderMosaicNode::write(PhShaderWriter &out) const {
  out.set(
      "uv", 2,
      std::format("phGraphMosaic({}, {})", out.uv(), out.input("count", 1)));
}

PH_REGISTRATION {
  PhType<PhShaderRotateUvNode>("ShaderRotateUvNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Turns what is read with it about a point.")
      .property("angle", &PhShaderRotateUvNode::angle,
                &PhShaderRotateUvNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "Counterclockwise, as a layer turns.")
      .property("center", &PhShaderRotateUvNode::center,
                &PhShaderRotateUvNode::setCenter);
  PhType<PhShaderTwirlNode>("ShaderTwirlNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Turns what is read with it the most in the middle and less "
                "and less further out: a whirl, a galaxy.")
      .property("angle", &PhShaderTwirlNode::angle,
                &PhShaderTwirlNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "In the middle, counterclockwise.")
      .property("center", &PhShaderTwirlNode::center,
                &PhShaderTwirlNode::setCenter)
      .property("radius", &PhShaderTwirlNode::radius,
                &PhShaderTwirlNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far it reaches, in heights of the layer or the UV map.");
  PhType<PhShaderKaleidoscopeNode>("ShaderKaleidoscopeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Shows a slice of what is read with it over and over around a "
                "point, each beside its mirror image. With one slice it is a "
                "mirror.")
      .property("center", &PhShaderKaleidoscopeNode::center,
                &PhShaderKaleidoscopeNode::setCenter)
      .property("slices", &PhShaderKaleidoscopeNode::slices,
                &PhShaderKaleidoscopeNode::setSlices)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "How often it is there, its image not counted.")
      .property("angle", &PhShaderKaleidoscopeNode::angle,
                &PhShaderKaleidoscopeNode::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Where the slice that is shown begins, counterclockwise from the "
            "right.");
  PhType<PhShaderRippleNode>("ShaderRippleNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Bends what is read with it in rings around a point, as water "
                "does where a stone fell in. Wire a Time into the phase for "
                "them to run outwards.")
      .property("center", &PhShaderRippleNode::center,
                &PhShaderRippleNode::setCenter)
      .property("amount", &PhShaderRippleNode::amount,
                &PhShaderRippleNode::setAmount)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "How far it is moved, in heights of the layer or the UV map.")
      .property("wave", &PhShaderRippleNode::wave, &PhShaderRippleNode::setWave)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far it is from one ring to the next, in the same heights.")
      .property("phase", &PhShaderRippleNode::phase,
                &PhShaderRippleNode::setPhase)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How many rings further out they are.");
  PhType<PhShaderSpherizeNode>("ShaderSpherizeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Makes what is read with it bulge as on a ball, or sink in: a "
                "lens, a drop, a button.")
      .property("amount", &PhShaderSpherizeNode::amount,
                &PhShaderSpherizeNode::setAmount)
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "1 is all of a ball, 0 leaves it as it is, below that it sinks "
            "in.")
      .property("center", &PhShaderSpherizeNode::center,
                &PhShaderSpherizeNode::setCenter)
      .property("radius", &PhShaderSpherizeNode::radius,
                &PhShaderSpherizeNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "The ball's, in heights of the layer or the UV map.");
  PhType<PhShaderPolarNode>("ShaderPolarNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "Bends what is read with it around a point: rings, tunnels, "
                "rays. Or undoes that, after the angle was worked on: a "
                "kaleidoscope.")
      .beginEnum<PhShaderPolarNode::Conversion>("ShaderPolarConversion")
      .value("ToPolar", PhShaderPolarNode::Conversion::ToPolar)
      .value("FromPolar", PhShaderPolarNode::Conversion::FromPolar)
      .endEnum()
      .property("conversion", &PhShaderPolarNode::conversion,
                &PhShaderPolarNode::setConversion)
      .meta(PhMeta::Description,
            "ToPolar gives, as x, the way round the point, 0 to 1 "
            "counterclockwise from its right, and, as y, how far off it is, 1 "
            "being half the height. FromPolar takes those and gives the UV "
            "back.")
      .property("center", &PhShaderPolarNode::center,
                &PhShaderPolarNode::setCenter);
  PhType<PhShaderMosaicNode>("ShaderMosaicNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "UV")
      .typeMeta(PhMeta::Description,
                "The middle of the square the pixel is in: what is read with "
                "it is one colour a square. Wire it into a Blur for the "
                "colour of the whole square rather than of its middle.")
      .property("count", &PhShaderMosaicNode::count,
                &PhShaderMosaicNode::setCount)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description, "Squares from top to bottom.");
}
