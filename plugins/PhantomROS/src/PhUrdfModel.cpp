#include "PhUrdfModel.hpp"
#include <PhFilePath.hpp>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <locale>
#include <pugixml.hpp>
#include <set>
#include <sstream>
#include <string_view>

namespace {

// Up to `count` whitespace separated numbers. What is missing or unreadable
// keeps the value already there, as urdfdom leaves a default in place.
void readFloats(const char *text, float *values, int count) {
  if (!text)
    return;
  std::istringstream stream(text);
  stream.imbue(std::locale::classic());
  for (int i = 0; i < count; ++i) {
    float value = 0.0f;
    if (!(stream >> value))
      return;
    values[i] = value;
  }
}

PhVector3f readVector(const pugi::xml_node &node, const char *attribute,
                      const PhVector3f &fallback) {
  float values[3] = {fallback.x(), fallback.y(), fallback.z()};
  readFloats(node.attribute(attribute).as_string(nullptr), values, 3);
  return {values[0], values[1], values[2]};
}

float readFloat(const pugi::xml_node &node, const char *attribute,
                float fallback = 0.0f) {
  float value = fallback;
  readFloats(node.attribute(attribute).as_string(nullptr), &value, 1);
  return value;
}

PhUrdfPose readPose(const pugi::xml_node &parent) {
  PhUrdfPose pose;
  if (const pugi::xml_node origin = parent.child("origin")) {
    pose.xyz = readVector(origin, "xyz", pose.xyz);
    pose.rpy = readVector(origin, "rpy", pose.rpy);
  }
  return pose;
}

PhUrdfGeometry readGeometry(const pugi::xml_node &parent) {
  PhUrdfGeometry geometry;
  const pugi::xml_node node = parent.child("geometry");
  if (const pugi::xml_node box = node.child("box")) {
    geometry.type = PhUrdfGeometry::Type::Box;
    geometry.size = readVector(box, "size", geometry.size);
  } else if (const pugi::xml_node cylinder = node.child("cylinder")) {
    geometry.type = PhUrdfGeometry::Type::Cylinder;
    geometry.radius = readFloat(cylinder, "radius");
    geometry.length = readFloat(cylinder, "length");
  } else if (const pugi::xml_node sphere = node.child("sphere")) {
    geometry.type = PhUrdfGeometry::Type::Sphere;
    geometry.radius = readFloat(sphere, "radius");
  } else if (const pugi::xml_node mesh = node.child("mesh")) {
    geometry.type = PhUrdfGeometry::Type::Mesh;
    geometry.filename = mesh.attribute("filename").as_string();
    geometry.scale = readVector(mesh, "scale", geometry.scale);
  }
  return geometry;
}

// A <material> with what it defines; empty name for an anonymous one.
PhUrdfMaterial readMaterial(const pugi::xml_node &node) {
  PhUrdfMaterial material;
  material.name = node.attribute("name").as_string();
  if (const pugi::xml_node color = node.child("color")) {
    float rgba[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    readFloats(color.attribute("rgba").as_string(nullptr), rgba, 4);
    material.color = PhColor(rgba[0], rgba[1], rgba[2], rgba[3]);
  }
  if (const pugi::xml_node texture = node.child("texture"))
    material.texture = texture.attribute("filename").as_string();
  return material;
}

bool definesSomething(const PhUrdfMaterial &material) {
  return material.color || !material.texture.empty();
}

std::optional<PhUrdfJoint::Type> jointType(std::string_view name) {
  using Type = PhUrdfJoint::Type;
  if (name == "fixed")
    return Type::Fixed;
  if (name == "revolute")
    return Type::Revolute;
  if (name == "continuous")
    return Type::Continuous;
  if (name == "prismatic")
    return Type::Prismatic;
  if (name == "floating")
    return Type::Floating;
  if (name == "planar")
    return Type::Planar;
  return std::nullopt;
}

bool fail(std::string *error, std::string reason) {
  if (error)
    *error = std::move(reason);
  return false;
}

} // namespace

const PhUrdfLink *PhUrdfRobot::findLink(const std::string &name) const {
  const auto it = std::ranges::find(links, name, &PhUrdfLink::name);
  return it == links.end() ? nullptr : &*it;
}

const PhUrdfJoint *PhUrdfRobot::parentJoint(const std::string &link) const {
  const auto it = std::ranges::find(joints, link, &PhUrdfJoint::child);
  return it == joints.end() ? nullptr : &*it;
}

std::vector<const PhUrdfLink *> PhUrdfRobot::rootLinks() const {
  std::vector<const PhUrdfLink *> roots;
  for (const auto &link : links)
    if (!parentJoint(link.name))
      roots.push_back(&link);
  return roots;
}

bool parseUrdf(const std::string &xml, PhUrdfRobot &robot,
               std::string *error) {
  pugi::xml_document document;
  const pugi::xml_parse_result parsed = document.load_string(xml.c_str());
  if (!parsed)
    return fail(error, std::string("not XML: ") + parsed.description());
  const pugi::xml_node root = document.child("robot");
  if (!root)
    return fail(error, "not a URDF: the root element is not <robot>");
  // Unexpanded xacro reads as a robot with its macros left out: an empty or
  // partial model that looks like a broken import.
  for (const pugi::xml_node node : root.children())
    if (std::string_view(node.name()).starts_with("xacro:"))
      return fail(error, "this is xacro: expand it to URDF first");

  robot = {};
  robot.name = root.attribute("name").as_string("robot");

  // Materials at the top level come first: a visual may name one defined
  // further down. One a visual defines inline is global too, as urdfdom has
  // it, unless the top level already said what that name means.
  for (const pugi::xml_node node : root.children("material")) {
    PhUrdfMaterial material = readMaterial(node);
    if (!material.name.empty())
      robot.materials[material.name] = std::move(material);
  }

  std::set<std::string> linkNames;
  for (const pugi::xml_node node : root.children("link")) {
    PhUrdfLink link;
    link.name = node.attribute("name").as_string();
    if (link.name.empty())
      return fail(error, "a <link> has no name");
    if (!linkNames.insert(link.name).second)
      return fail(error, "link '" + link.name + "' is defined twice");

    if (const pugi::xml_node inertialNode = node.child("inertial")) {
      PhUrdfInertial inertial;
      inertial.origin = readPose(inertialNode);
      inertial.mass = readFloat(inertialNode.child("mass"), "value");
      const pugi::xml_node tensor = inertialNode.child("inertia");
      inertial.ixx = readFloat(tensor, "ixx");
      inertial.ixy = readFloat(tensor, "ixy");
      inertial.ixz = readFloat(tensor, "ixz");
      inertial.iyy = readFloat(tensor, "iyy");
      inertial.iyz = readFloat(tensor, "iyz");
      inertial.izz = readFloat(tensor, "izz");
      link.inertial = inertial;
    }

    for (const pugi::xml_node visualNode : node.children("visual")) {
      PhUrdfVisual visual;
      visual.name = visualNode.attribute("name").as_string();
      visual.origin = readPose(visualNode);
      visual.geometry = readGeometry(visualNode);
      if (const pugi::xml_node materialNode = visualNode.child("material")) {
        PhUrdfMaterial material = readMaterial(materialNode);
        if (material.name.empty())
          material.name = link.name + "/visual_" +
                          std::to_string(link.visuals.size());
        visual.material = material.name;
        if (definesSomething(material))
          robot.materials.try_emplace(material.name, std::move(material));
      }
      link.visuals.push_back(std::move(visual));
    }

    for (const pugi::xml_node collisionNode : node.children("collision")) {
      PhUrdfCollision collision;
      collision.name = collisionNode.attribute("name").as_string();
      collision.origin = readPose(collisionNode);
      collision.geometry = readGeometry(collisionNode);
      link.collisions.push_back(std::move(collision));
    }
    robot.links.push_back(std::move(link));
  }

  std::set<std::string> childLinks;
  for (const pugi::xml_node node : root.children("joint")) {
    PhUrdfJoint joint;
    joint.name = node.attribute("name").as_string();
    const auto type = jointType(node.attribute("type").as_string());
    if (!type)
      return fail(error, "joint '" + joint.name + "' has unknown type '" +
                             node.attribute("type").as_string() + "'");
    joint.type = *type;
    joint.parent = node.child("parent").attribute("link").as_string();
    joint.child = node.child("child").attribute("link").as_string();
    if (!linkNames.contains(joint.parent) || !linkNames.contains(joint.child))
      return fail(error, "joint '" + joint.name +
                             "' connects a link that is not defined ('" +
                             joint.parent + "' to '" + joint.child + "')");
    if (!childLinks.insert(joint.child).second)
      return fail(error, "link '" + joint.child + "' has two parents");
    joint.origin = readPose(node);
    if (const pugi::xml_node axis = node.child("axis")) {
      const PhVector3f value = readVector(axis, "xyz", joint.axis);
      if (value.length() > 0.0f)
        joint.axis = value.normalized();
    }
    if (const pugi::xml_node limit = node.child("limit")) {
      joint.hasLimit = true;
      joint.lower = readFloat(limit, "lower");
      joint.upper = readFloat(limit, "upper");
      joint.effort = readFloat(limit, "effort");
      joint.velocity = readFloat(limit, "velocity");
    }
    if (const pugi::xml_node dynamics = node.child("dynamics")) {
      joint.damping = readFloat(dynamics, "damping");
      joint.friction = readFloat(dynamics, "friction");
    }
    if (const pugi::xml_node mimic = node.child("mimic")) {
      joint.mimic = mimic.attribute("joint").as_string();
      joint.mimicMultiplier = readFloat(mimic, "multiplier", 1.0f);
      joint.mimicOffset = readFloat(mimic, "offset", 0.0f);
    }
    robot.joints.push_back(std::move(joint));
  }

  if (robot.links.empty())
    return fail(error, "the robot has no links");
  // A loop leaves no link without a parent.
  if (robot.rootLinks().empty())
    return fail(error, "the joints form a loop: no link is the root");
  return true;
}

bool loadUrdfFile(const std::string &path, PhUrdfRobot &robot,
                  std::string *error) {
  std::ifstream file(PhFilePath::fromUtf8(path), std::ios::binary);
  if (!file)
    return fail(error, "cannot open '" + path + "'");
  std::ostringstream text;
  text << file.rdbuf();
  return parseUrdf(text.str(), robot, error);
}

bool looksLikeUrdf(const std::string &path) {
  std::ifstream file(PhFilePath::fromUtf8(path), std::ios::binary);
  if (!file)
    return false;
  std::string head(4096, '\0');
  file.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(file.gcount()));
  // The first element, past the declaration, comments and doctype.
  size_t at = 0;
  while ((at = head.find('<', at)) != std::string::npos) {
    if (head.compare(at, 4, "<!--") == 0) {
      at = head.find("-->", at);
      if (at == std::string::npos)
        return false;
      continue;
    }
    if (head.compare(at, 2, "<?") == 0 || head.compare(at, 2, "<!") == 0) {
      at += 2;
      continue;
    }
    return head.compare(at, 6, "<robot") == 0 &&
           at + 6 < head.size() &&
           std::strchr(" \t\r\n>/", head[at + 6]) != nullptr;
  }
  return false;
}
