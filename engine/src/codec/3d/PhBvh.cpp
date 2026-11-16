#include "codec/3d/PhBvh.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <functional>
#include <numbers>
#include <optional>

#include <Eigen/Geometry>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

constexpr double kDegree = std::numbers::pi / 180.0;

enum class Channel : uint8_t { PX, PY, PZ, RX, RY, RZ };

std::optional<Channel> channelOf(std::string_view word) {
  std::string lower(word);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  if (lower == "xposition")
    return Channel::PX;
  if (lower == "yposition")
    return Channel::PY;
  if (lower == "zposition")
    return Channel::PZ;
  if (lower == "xrotation")
    return Channel::RX;
  if (lower == "yrotation")
    return Channel::RY;
  if (lower == "zrotation")
    return Channel::RZ;
  return std::nullopt;
}

// A right handed file <-> the engine's left handed frame: the mirror through
// depth every importer uses (ph3dMirrorDepth).
PhVector3f toEngine(const Vec3 &p, double unit) {
  return PhVector3f(static_cast<float>(p.x() * unit),
                    static_cast<float>(p.y() * unit),
                    static_cast<float>(-p.z() * unit));
}
PhQuaternionf toEngine(const Quat &q) {
  return PhQuaternionf(static_cast<float>(q.w()), static_cast<float>(-q.x()),
                       static_cast<float>(-q.y()), static_cast<float>(q.z()));
}
Vec3 toFile(const PhVector3f &p, double unit) {
  return Vec3(p.x(), p.y(), -p.z()) / unit;
}
Quat toFile(const PhQuaternionf &q) {
  return Quat(q.w(), -q.x(), -q.y(), q.z());
}

class Tokens {
public:
  explicit Tokens(std::string_view text) : _text(text) {}

  std::string_view next() {
    while (_at < _text.size() &&
           std::isspace(static_cast<unsigned char>(_text[_at])))
      ++_at;
    const size_t start = _at;
    while (_at < _text.size() &&
           !std::isspace(static_cast<unsigned char>(_text[_at])))
      ++_at;
    return _text.substr(start, _at - start);
  }
  // What is left of the current line, trimmed.
  std::string_view restOfLine() {
    while (_at < _text.size() && (_text[_at] == ' ' || _text[_at] == '\t'))
      ++_at;
    const size_t start = _at;
    while (_at < _text.size() && _text[_at] != '\n' && _text[_at] != '\r')
      ++_at;
    std::string_view line = _text.substr(start, _at - start);
    while (!line.empty() &&
           std::isspace(static_cast<unsigned char>(line.back())))
      line.remove_suffix(1);
    return line;
  }
  bool number(double &out) {
    const std::string_view word = next();
    if (word.empty())
      return false;
    const char *begin = word.data();
    if (*begin == '+')
      ++begin;
    const auto result = std::from_chars(begin, word.data() + word.size(), out);
    return result.ec == std::errc() && result.ptr == word.data() + word.size();
  }
  bool done() {
    while (_at < _text.size() &&
           std::isspace(static_cast<unsigned char>(_text[_at])))
      ++_at;
    return _at >= _text.size();
  }

private:
  std::string_view _text;
  size_t _at = 0;
};

bool equalsWord(std::string_view a, std::string_view b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

struct ParsedJoint {
  std::string name;
  int parent = -1;
  Vec3 offset = Vec3::Zero();
  bool endSite = false;
  std::vector<Channel> channels;
};

Quat axisTurn(Channel channel, double degrees) {
  const Vec3 axis = channel == Channel::RX   ? Vec3::UnitX()
                    : channel == Channel::RY ? Vec3::UnitY()
                                             : Vec3::UnitZ();
  return Quat(Eigen::AngleAxisd(degrees * kDegree, axis));
}

// R = Rz(a) Rx(b) Ry(c), right handed, as the two solutions that make it.
std::array<Vec3, 2> zxyAngles(const Quat &q) {
  const Eigen::Matrix3d r = q.normalized().toRotationMatrix();
  const double b = std::asin(std::clamp(r(2, 1), -1.0, 1.0));
  double a, c;
  if (std::abs(r(2, 1)) < 1.0 - 1e-9) {
    a = std::atan2(-r(0, 1), r(1, 1));
    c = std::atan2(-r(2, 0), r(2, 2));
  } else {
    // Looking straight along X: only a - c (or a + c) is defined.
    a = std::atan2(r(1, 0), r(0, 0));
    c = 0.0;
  }
  return {Vec3(a, b, c), Vec3(a + std::numbers::pi, std::numbers::pi - b,
                              c + std::numbers::pi)};
}

double nearestTurn(double angle, double near) {
  const double turn = 2.0 * std::numbers::pi;
  return angle + turn * std::round((near - angle) / turn);
}

} // namespace

bool phDecodeBvh(std::string_view text, PhBvhTake &out, double unitScale,
                 std::string *error) {
  const auto fail = [&](std::string why) {
    if (error)
      *error = std::move(why);
    return false;
  };
  out = {};
  Tokens tokens(text);
  if (!equalsWord(tokens.next(), "HIERARCHY"))
    return fail("not a BVH: it does not begin with HIERARCHY");

  std::vector<ParsedJoint> joints;
  std::vector<int> open; // joints whose braces are open
  std::string_view word = tokens.next();
  while (!word.empty() && !equalsWord(word, "MOTION")) {
    if (equalsWord(word, "ROOT") || equalsWord(word, "JOINT") ||
        equalsWord(word, "End")) {
      ParsedJoint joint;
      joint.parent = open.empty() ? -1 : open.back();
      if (equalsWord(word, "End")) {
        tokens.next(); // "Site"
        joint.endSite = true;
        joint.name =
            (joint.parent >= 0 ? joints[joint.parent].name : "Root") + "_End";
      } else {
        if (!equalsWord(word, "ROOT") && open.empty())
          return fail("a JOINT outside any ROOT");
        std::string name(tokens.restOfLine());
        // A brace on the same line as the name.
        if (const size_t brace = name.find('{'); brace != std::string::npos) {
          name.erase(brace);
          while (!name.empty() &&
                 std::isspace(static_cast<unsigned char>(name.back())))
            name.pop_back();
          joint.name = name;
          joints.push_back(std::move(joint));
          open.push_back(static_cast<int>(joints.size()) - 1);
          word = tokens.next();
          continue;
        }
        joint.name = name;
      }
      if (tokens.next() != "{")
        return fail(std::format("'{}' is not followed by '{{'", joint.name));
      joints.push_back(std::move(joint));
      open.push_back(static_cast<int>(joints.size()) - 1);
    } else if (equalsWord(word, "OFFSET")) {
      if (open.empty())
        return fail("an OFFSET outside any joint");
      Vec3 &offset = joints[open.back()].offset;
      if (!tokens.number(offset.x()) || !tokens.number(offset.y()) ||
          !tokens.number(offset.z()))
        return fail(
            std::format("'{}' has a broken OFFSET", joints[open.back()].name));
    } else if (equalsWord(word, "CHANNELS")) {
      if (open.empty())
        return fail("CHANNELS outside any joint");
      double count = 0;
      if (!tokens.number(count) || count < 0 || count > 6)
        return fail(std::format("'{}' has a broken CHANNELS",
                                joints[open.back()].name));
      for (int c = 0; c < static_cast<int>(count); ++c) {
        const auto channel = channelOf(tokens.next());
        if (!channel)
          return fail(std::format("'{}' has a channel BVH does not have",
                                  joints[open.back()].name));
        joints[open.back()].channels.push_back(*channel);
      }
    } else if (word == "}") {
      if (open.empty())
        return fail("a '}' with nothing open");
      open.pop_back();
    } else {
      return fail(std::format("'{}' is not part of a BVH hierarchy", word));
    }
    word = tokens.next();
  }
  if (joints.empty())
    return fail("the BVH has no joints");
  if (!open.empty())
    return fail("the hierarchy ends with a joint still open");

  double frames = 0.0, frameTime = 0.0;
  if (equalsWord(word, "MOTION")) {
    if (!equalsWord(tokens.next(), "Frames:") || !tokens.number(frames) ||
        frames < 0)
      return fail("MOTION does not say how many frames");
    if (!equalsWord(tokens.next(), "Frame") ||
        !equalsWord(tokens.next(), "Time:") || !tokens.number(frameTime))
      return fail("MOTION does not say its frame time");
  }

  if (unitScale <= 0.0) {
    Vec3 low = Vec3::Constant(1e30), high = Vec3::Constant(-1e30);
    std::vector<Vec3> at(joints.size());
    for (size_t j = 0; j < joints.size(); ++j) {
      at[j] = joints[j].offset +
              (joints[j].parent >= 0 ? at[joints[j].parent] : Vec3::Zero());
      low = low.cwiseMin(at[j]);
      high = high.cwiseMax(at[j]);
    }
    const double across = (high - low).maxCoeff();
    unitScale = across < 3.0 ? 1.0 : across < 300.0 ? 0.01 : 0.001;
  }

  out.frameTime = frameTime > 0.0 ? frameTime : 1.0 / 30.0;
  for (const ParsedJoint &joint : joints) {
    PhBvhJoint j;
    j.name = joint.name;
    j.parent = joint.parent;
    j.offset = toEngine(joint.offset, unitScale);
    j.endSite = joint.endSite;
    j.positions = std::any_of(joint.channels.begin(), joint.channels.end(),
                              [](Channel c) { return c <= Channel::PZ; });
    out.joints.push_back(std::move(j));
  }

  const size_t frameCount = static_cast<size_t>(frames);
  out.rotations.reserve(frameCount);
  out.positions.reserve(frameCount);
  for (size_t f = 0; f < frameCount; ++f) {
    std::vector<PhQuaternionf> rotations(joints.size(),
                                         PhQuaternionf::Identity());
    std::vector<PhVector3f> positions(joints.size());
    for (size_t j = 0; j < joints.size(); ++j) {
      Vec3 position = joints[j].offset;
      Quat rotation = Quat::Identity();
      for (Channel channel : joints[j].channels) {
        double value = 0.0;
        if (!tokens.number(value))
          return fail(
              std::format("frame {} of {} is cut short", f + 1, frameCount));
        switch (channel) {
        case Channel::PX:
          position.x() = value;
          break;
        case Channel::PY:
          position.y() = value;
          break;
        case Channel::PZ:
          position.z() = value;
          break;
        default:
          // Each channel turns within the one before it.
          rotation = rotation * axisTurn(channel, value);
          break;
        }
      }
      rotations[j] = toEngine(rotation.normalized());
      positions[j] = toEngine(position, unitScale);
    }
    out.rotations.push_back(std::move(rotations));
    out.positions.push_back(std::move(positions));
  }
  return true;
}

std::string phEncodeBvh(const PhBvhTake &take, double unitScale) {
  if (unitScale <= 0.0)
    unitScale = 0.01;
  const size_t count = take.joints.size();
  std::vector<std::vector<size_t>> children(count);
  std::vector<size_t> roots;
  for (size_t j = 0; j < count; ++j) {
    const int parent = take.joints[j].parent;
    if (parent >= 0 && static_cast<size_t>(parent) < j)
      children[parent].push_back(j);
    else
      roots.push_back(j);
  }
  const auto movesBy = [&](size_t j) {
    return take.joints[j].parent < 0 || take.joints[j].positions;
  };

  std::string text = "HIERARCHY\n";
  std::vector<size_t> order; // joints with channels, as written
  const std::function<void(size_t, int)> write = [&](size_t j, int depth) {
    const std::string indent(static_cast<size_t>(depth), '\t');
    const PhBvhJoint &joint = take.joints[j];
    const Vec3 offset = toFile(joint.offset, unitScale);
    if (joint.endSite) {
      text += std::format("{}End Site\n{}{{\n{}\tOFFSET {:.6f} {:.6f} {:.6f}\n"
                          "{}}}\n",
                          indent, indent, indent, offset.x(), offset.y(),
                          offset.z(), indent);
      return;
    }
    text +=
        std::format("{}{} {}\n{}{{\n", indent,
                    joint.parent < 0 ? "ROOT" : "JOINT", joint.name, indent);
    text += std::format("{}\tOFFSET {:.6f} {:.6f} {:.6f}\n", indent, offset.x(),
                        offset.y(), offset.z());
    text += movesBy(j)
                ? std::format("{}\tCHANNELS 6 Xposition Yposition "
                              "Zposition Zrotation Xrotation Yrotation\n",
                              indent)
                : std::format("{}\tCHANNELS 3 Zrotation Xrotation "
                              "Yrotation\n",
                              indent);
    order.push_back(j);
    for (size_t child : children[j])
      write(child, depth + 1);
    // Every chain ends somewhere: a joint with nothing under it gets an end.
    if (children[j].empty())
      text +=
          std::format("{}\tEnd Site\n{}\t{{\n{}\t\tOFFSET 0.000000 0.000000 "
                      "0.000000\n{}\t}}\n",
                      indent, indent, indent, indent);
    text += std::format("{}}}\n", indent);
  };
  for (size_t root : roots)
    if (!take.joints[root].endSite)
      write(root, 0);

  text += std::format("MOTION\nFrames: {}\nFrame Time: {:.6f}\n",
                      take.frameCount(), take.frameTime);
  std::vector<Vec3> previous(count, Vec3::Zero());
  for (size_t f = 0; f < take.frameCount(); ++f) {
    std::string line;
    for (size_t j : order) {
      if (movesBy(j)) {
        const PhVector3f p =
            f < take.positions.size() && j < take.positions[f].size()
                ? take.positions[f][j]
                : take.joints[j].offset;
        const Vec3 at = toFile(p, unitScale);
        line += std::format("{:.6f} {:.6f} {:.6f} ", at.x(), at.y(), at.z());
      }
      const PhQuaternionf q = j < take.rotations[f].size()
                                  ? take.rotations[f][j]
                                  : PhQuaternionf::Identity();
      // Of the two angle sets, the one nearest the last frame's.
      Vec3 best;
      double bestDistance = 1e300;
      for (const Vec3 &angles : zxyAngles(toFile(q))) {
        Vec3 near;
        for (int i = 0; i < 3; ++i)
          near[i] = nearestTurn(angles[i], previous[j][i]);
        const double distance = (near - previous[j]).squaredNorm();
        if (distance < bestDistance) {
          bestDistance = distance;
          best = near;
        }
      }
      previous[j] = best;
      line += std::format("{:.6f} {:.6f} {:.6f} ", best.x() / kDegree,
                          best.y() / kDegree, best.z() / kDegree);
    }
    if (!line.empty())
      line.back() = '\n';
    text += line;
  }
  return text;
}
