#include "PhShaderSolidShapeNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>
#include <string>

namespace {

std::string placeOf(PhShaderWriter &out) {
  return out.wired("position") ? out.input("position", 3) : "at.position";
}

// With no shape wired in there is none.
std::string distanceOf(PhShaderWriter &out) {
  return out.wired("distance") ? out.input("distance", 1) : "1e6";
}

} // namespace

PhShaderSolidCapsuleNode::PhShaderSolidCapsuleNode() {
  setName("Capsule");
  addInput("position", "float3");
  addInput("height", "float");
  addInput("radius", "float");
  addOutput("distance", "float");
}
void PhShaderSolidCapsuleNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidCapsule({}, {}, {})", placeOf(out),
                      out.input("height", 1), out.input("radius", 1)));
}

PhShaderSolidCylinderNode::PhShaderSolidCylinderNode() {
  setName("Cylinder");
  addInput("position", "float3");
  addInput("height", "float");
  addInput("radius", "float");
  addInput("rounding", "float");
  addOutput("distance", "float");
}
void PhShaderSolidCylinderNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidCylinder({}, {}, {}, {})", placeOf(out),
                      out.input("height", 1), out.input("radius", 1),
                      out.input("rounding", 1)));
}

PhShaderSolidTorusNode::PhShaderSolidTorusNode() {
  setName("Torus");
  addInput("position", "float3");
  addInput("radius", "float");
  addInput("thickness", "float");
  addOutput("distance", "float");
}
void PhShaderSolidTorusNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidTorus({}, {}, {})", placeOf(out),
                      out.input("radius", 1), out.input("thickness", 1)));
}

PhShaderSolidPlaneNode::PhShaderSolidPlaneNode() {
  setName("Plane");
  addInput("position", "float3");
  addInput("up", "float3");
  addInput("height", "float");
  addOutput("distance", "float");
}
void PhShaderSolidPlaneNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidPlane({}, {}, {})", placeOf(out),
                      out.input("up", 3), out.input("height", 1)));
}

PhShaderSolidGyroidNode::PhShaderSolidGyroidNode() {
  setName("Gyroid");
  addInput("position", "float3");
  addInput("size", "float");
  addInput("thickness", "float");
  addOutput("distance", "float");
}
void PhShaderSolidGyroidNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("phSolidGyroid({}, {}, {})", placeOf(out),
                      out.input("size", 1), out.input("thickness", 1)));
}

PhShaderSolidFractalNode::PhShaderSolidFractalNode() {
  setName("Fractal");
  addInput("position", "float3");
  addInput("radius", "float");
  addInput("power", "float");
  addInput("detail", "float");
  addOutput("distance", "float");
  addOutput("amount", "float");
}
void PhShaderSolidFractalNode::write(PhShaderWriter &out) const {
  const std::string bulb = out.local("bulb");
  out.line(std::format("const float2 {} = phSolidBulb({}, {}, {}, {});", bulb,
                       placeOf(out), out.input("radius", 1),
                       out.input("power", 1), out.input("detail", 1)));
  out.set("distance", 1, bulb + ".x");
  out.set("amount", 1, bulb + ".y");
}

PhShaderSolidGrowNode::PhShaderSolidGrowNode() {
  setName("Grow Solid");
  addInput("distance", "float");
  addInput("amount", "float");
  addOutput("distance", "float");
}
void PhShaderSolidGrowNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("({}) - ({})", distanceOf(out), out.input("amount", 1)));
}

PhShaderSolidShellNode::PhShaderSolidShellNode() {
  setName("Hollow Solid");
  addInput("distance", "float");
  addInput("thickness", "float");
  addOutput("distance", "float");
}
void PhShaderSolidShellNode::write(PhShaderWriter &out) const {
  out.set("distance", 1,
          std::format("abs({}) - ({}) * 0.5", distanceOf(out),
                      out.input("thickness", 1)));
}

PhShaderSolidMoveNode::PhShaderSolidMoveNode() {
  setName("Move Solid");
  addInput("position", "float3");
  addInput("move", "float3");
  addInput("turn", "float3");
  addInput("scale", "float");
  addOutput("position", "float3");
  addOutput("scale", "float");
}
void PhShaderSolidMoveNode::write(PhShaderWriter &out) const {
  const std::string scale = out.local("scale");
  out.line(std::format("const float {} = max({}, 1e-4);", scale,
                       out.input("scale", 1)));
  out.set("position", 3,
          std::format("phSolidUnplace({}, {}, {}, {})", placeOf(out),
                      out.input("move", 3), out.input("turn", 3), scale));
  out.set("scale", 1, scale);
}

PhShaderSolidRepeatNode::PhShaderSolidRepeatNode() {
  setName("Repeat Solid");
  addInput("position", "float3");
  addInput("spacing", "float3");
  addInput("count", "float3");
  addOutput("position", "float3");
  addOutput("copy", "float3");
}
void PhShaderSolidRepeatNode::write(PhShaderWriter &out) const {
  const std::string at = out.local("at"), spacing = out.local("spacing"),
                    count = out.local("count");
  out.line(std::format("const float3 {} = {};", at, placeOf(out)));
  out.line(
      std::format("const float3 {} = {};", spacing, out.input("spacing", 3)));
  out.line(std::format("const float3 {} = floor({});", count,
                       out.input("count", 3)));
  std::string copies, places;
  for (const char axis : {'x', 'y', 'z'})
    copies += std::format("{}phSolidCopy({}.{}, {}.{}, {}.{})",
                          axis == 'x' ? "" : ", ", at, axis, spacing, axis,
                          count, axis);
  const std::string copy = out.local("copy");
  out.line(std::format("const float3 {} = float3({});", copy, copies));
  for (const char axis : {'x', 'y', 'z'})
    places += std::format("{}phSolidInCopy({}.{}, {}.{}, {}.{}, {}.{})",
                          axis == 'x' ? "" : ", ", at, axis, copy, axis,
                          spacing, axis, count, axis);
  out.set("position", 3, std::format("float3({})", places));
  out.set("copy", 3, copy);
}

PhShaderSolidMirrorNode::PhShaderSolidMirrorNode() {
  setName("Mirror Solid");
  addInput("position", "float3");
  addOutput("position", "float3");
}
void PhShaderSolidMirrorNode::write(PhShaderWriter &out) const {
  const std::string at = out.local("at");
  out.line(std::format("const float3 {} = {};", at, placeOf(out)));
  const auto side = [&at](bool mirrored, char axis) {
    return std::format("{}({}.{})", mirrored ? "abs" : "", at, axis);
  };
  out.set("position", 3,
          std::format("float3({}, {}, {})", side(_x, 'x'), side(_y, 'y'),
                      side(_z, 'z')));
}

PhShaderSolidTwistNode::PhShaderSolidTwistNode() {
  setName("Twist Solid");
  addInput("position", "float3");
  addInput("angle", "float");
  addOutput("position", "float3");
}
void PhShaderSolidTwistNode::write(PhShaderWriter &out) const {
  const std::string at = out.local("at");
  out.line(std::format("const float3 {} = {};", at, placeOf(out)));
  out.set("position", 3,
          std::format("phSolidUnturnY({}, {}.y * ({}))", at, at,
                      out.input("angle", 1)));
}

PhShaderSolidBendNode::PhShaderSolidBendNode() {
  setName("Bend Solid");
  addInput("position", "float3");
  addInput("angle", "float");
  addOutput("position", "float3");
}
void PhShaderSolidBendNode::write(PhShaderWriter &out) const {
  const std::string at = out.local("at");
  out.line(std::format("const float3 {} = {};", at, placeOf(out)));
  out.set("position", 3,
          std::format("phSolidUnturnZ({}, {}.x * ({}))", at, at,
                      out.input("angle", 1)));
}

PH_REGISTRATION {
  PhType<PhShaderSolidCapsuleNode>("ShaderSolidCapsuleNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description, "An upright bar with round ends: how far "
                                     "the place is from it, below 0 inside.")
      .property("height", &PhShaderSolidCapsuleNode::height,
                &PhShaderSolidCapsuleNode::setHeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "From end to end, the round ones too.")
      .property("radius", &PhShaderSolidCapsuleNode::radius,
                &PhShaderSolidCapsuleNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m");

  PhType<PhShaderSolidCylinderNode>("ShaderSolidCylinderNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(
          PhMeta::Description,
          "An upright cylinder: how far the place is from it, below 0 inside.")
      .property("height", &PhShaderSolidCylinderNode::height,
                &PhShaderSolidCylinderNode::setHeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .property("radius", &PhShaderSolidCylinderNode::radius,
                &PhShaderSolidCylinderNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .property("rounding", &PhShaderSolidCylinderNode::rounding,
                &PhShaderSolidCylinderNode::setRounding)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The radius of its edges. It is as large as without.");

  PhType<PhShaderSolidTorusNode>("ShaderSolidTorusNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description, "A ring that lies flat: how far the place "
                                     "is from it, below 0 inside.")
      .property("radius", &PhShaderSolidTorusNode::radius,
                &PhShaderSolidTorusNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "To the middle of the ring.")
      .property("thickness", &PhShaderSolidTorusNode::thickness,
                &PhShaderSolidTorusNode::setThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Of the ring, across.");

  PhType<PhShaderSolidPlaneNode>("ShaderSolidPlaneNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "All that is below a level, as a floor or to cut with: how far "
                "the place is from it, below 0 under it.")
      .property("up", &PhShaderSolidPlaneNode::up,
                &PhShaderSolidPlaneNode::setUp)
      .meta(PhMeta::Description, "The way out of it, of any length.")
      .property("height", &PhShaderSolidPlaneNode::height,
                &PhShaderSolidPlaneNode::setHeight)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far that way it is from the middle.");

  PhType<PhShaderSolidGyroidNode>("ShaderSolidGyroidNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "A curved sheet that winds through all of space with no end: "
                "intersect it with another shape to see it in that.")
      .property("size", &PhShaderSolidGyroidNode::size,
                &PhShaderSolidGyroidNode::setSize)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far on it is the same again.")
      .property("thickness", &PhShaderSolidGyroidNode::thickness,
                &PhShaderSolidGyroidNode::setThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "About how thick the sheet is.");

  PhType<PhShaderSolidFractalNode>("ShaderSolidFractalNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "The Mandelbulb, with ever smaller buds on its buds. Slow: a "
                "pixel works it out at every step. Amount goes from 0 to 1 "
                "over it, to colour it by.")
      .property("radius", &PhShaderSolidFractalNode::radius,
                &PhShaderSolidFractalNode::setRadius)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "About how large it is; the buds reach a little further.")
      .property("power", &PhShaderSolidFractalNode::power,
                &PhShaderSolidFractalNode::setPower)
      .meta(PhMeta::Min, 3.0)
      .meta(PhMeta::Max, 16.0)
      .meta(PhMeta::Step, 0.1)
      .meta(
          PhMeta::Description,
          "How many buds there are round it; move it to have it change shape.")
      .property("detail", &PhShaderSolidFractalNode::detail,
                &PhShaderSolidFractalNode::setDetail)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 16.0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "How many times over buds have buds.");

  PhType<PhShaderSolidGrowNode>("ShaderSolidGrowNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(PhMeta::Description,
                "The same shape larger by so much all round, its edges round "
                "with it; below 0, smaller.")
      .property("amount", &PhShaderSolidGrowNode::amount,
                &PhShaderSolidGrowNode::setAmount)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m");

  PhType<PhShaderSolidShellNode>("ShaderSolidShellNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Shape")
      .typeMeta(
          PhMeta::Description,
          "Only the skin of a shape: cut it open with another to see inside.")
      .property("thickness", &PhShaderSolidShellNode::thickness,
                &PhShaderSolidShellNode::setThickness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Half of it within the shape, half without.");

  PhType<PhShaderSolidMoveNode>("ShaderSolidMoveNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Place")
      .typeMeta(
          PhMeta::Description,
          "Moves, turns and scales what its position is wired into. After a "
          "scale, multiply that shape's distance by Scale, or rays go past it.")
      .property("move", &PhShaderSolidMoveNode::move,
                &PhShaderSolidMoveNode::setMove)
      .meta(PhMeta::Unit, "m")
      .property("turn", &PhShaderSolidMoveNode::turn,
                &PhShaderSolidMoveNode::setTurn)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "As a node's rotation.")
      .property("scale", &PhShaderSolidMoveNode::scale,
                &PhShaderSolidMoveNode::setScale)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Step, 0.05);

  PhType<PhShaderSolidRepeatNode>("ShaderSolidRepeatNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Place")
      .typeMeta(
          PhMeta::Description,
          "The shape its position is wired into again and again, a spacing "
          "apart. One that is larger than the spacing is cut off. Copy says "
          "which one a place is of, for each to be another.")
      .property("spacing", &PhShaderSolidRepeatNode::spacing,
                &PhShaderSolidRepeatNode::setSpacing)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Along each axis; 0 leaves that one alone.")
      .property("count", &PhShaderSolidRepeatNode::count,
                &PhShaderSolidRepeatNode::setCount)
      .meta(PhMeta::Description,
            "How many along each axis, round the middle; 0 is without end.");

  PhType<PhShaderSolidMirrorNode>("ShaderSolidMirrorNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Place")
      .typeMeta(PhMeta::Description,
                "The half of the shape on the + side on the other side as "
                "well, for each axis chosen.")
      .property("x", &PhShaderSolidMirrorNode::x,
                &PhShaderSolidMirrorNode::setX)
      .meta(PhMeta::Description, "Left and right alike.")
      .property("y", &PhShaderSolidMirrorNode::y,
                &PhShaderSolidMirrorNode::setY)
      .property("z", &PhShaderSolidMirrorNode::z,
                &PhShaderSolidMirrorNode::setZ);

  PhType<PhShaderSolidTwistNode>("ShaderSolidTwistNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Place")
      .typeMeta(
          PhMeta::Description,
          "Turns the shape round its upright axis, more the higher up. It "
          "tears far from the axis: lower the component's Stride there.")
      .property("angle", &PhShaderSolidTwistNode::angle,
                &PhShaderSolidTwistNode::setAngle)
      .meta(PhMeta::Step, 5.0)
      .meta(PhMeta::Unit, "deg/m");

  PhType<PhShaderSolidBendNode>("ShaderSolidBendNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhGeometryGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Place")
      .typeMeta(
          PhMeta::Description,
          "Bends a shape that is long along x, both ends up; below 0, down. It "
          "tears where it bends much: lower the component's Stride there.")
      .property("angle", &PhShaderSolidBendNode::angle,
                &PhShaderSolidBendNode::setAngle)
      .meta(PhMeta::Step, 5.0)
      .meta(PhMeta::Unit, "deg/m");
}
