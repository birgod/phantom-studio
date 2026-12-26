#include "PhRttrpm.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace {

constexpr uint16_t kIntegersBig = 0x4154, kIntegersLittle = 0x5441;
constexpr uint16_t kMotionBig = 0x4334, kMotionLittle = 0x3443;
constexpr uint16_t kLightingBig = 0x4434, kLightingLittle = 0x3444;
constexpr size_t kHeaderSize = 18;
constexpr size_t kModuleHeaderSize = 3; // its type and its size

enum Module : uint8_t {
  kTrackable = 0x01,
  kCentroid = 0x02,
  kQuaternion = 0x03,
  kEuler = 0x04,
  kPoint = 0x06,
  kCentroidMotion = 0x20,
  kPointMotion = 0x21,
  kZones = 0x22,
  kTrackableWithTime = 0x51,
};

// The bytes of a module or of the datagram, read one after the other. Past the
// end there are zeros, and it is not ok any more.
class Reader {
public:
  Reader(std::string_view data, bool bigIntegers, bool bigFractions)
      : _data(data), _bigIntegers(bigIntegers), _bigFractions(bigFractions) {}

  bool ok() const { return _ok; }
  size_t left() const { return _data.size() - _at; }

  template <typename T> T integer() { return read<T>(_bigIntegers); }
  template <typename T> T fraction() { return read<T>(_bigFractions); }
  std::string_view text(size_t size) {
    if (size > left()) {
      _ok = false;
      _at = _data.size();
      return {};
    }
    const std::string_view text = _data.substr(_at, size);
    _at += size;
    return text;
  }
  Reader part(size_t size) { return {text(size), _bigIntegers, _bigFractions}; }

  template <typename T> PhVector3d vector() {
    const T x = fraction<T>(), y = fraction<T>(), z = fraction<T>();
    return {static_cast<double>(x), static_cast<double>(y),
            static_cast<double>(z)};
  }

private:
  template <typename T> T read(bool isBig) {
    std::array<char, sizeof(T)> bytes{};
    const std::string_view from = text(sizeof(T));
    std::ranges::copy(from, bytes.begin());
    if (isBig != (std::endian::native == std::endian::big))
      std::ranges::reverse(bytes);
    return std::bit_cast<T>(bytes);
  }

  std::string_view _data;
  size_t _at = 0;
  bool _bigIntegers;
  bool _bigFractions;
  bool _ok = true;
};

bool isFinite(const PhVector3d &v) {
  return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}

// Numbers that are none are as good as not sent.
std::optional<PhVector3d> finite(const PhVector3d &v) {
  return isFinite(v) ? std::optional(v) : std::nullopt;
}

PhRttrpmPoint &pointOf(PhRttrpmTrackable &trackable, int index) {
  for (PhRttrpmPoint &point : trackable.points)
    if (point.index == index)
      return point;
  trackable.points.push_back({index, {}, {}, {}});
  return trackable.points.back();
}

// The next module: its type, and what is in it. Nothing when it is cut short.
struct Part {
  uint8_t type = 0;
  Reader in;
};
std::optional<Part> nextModule(Reader &from) {
  const auto type = from.integer<uint8_t>();
  const auto size = from.integer<uint16_t>();
  if (!from.ok() || size < kModuleHeaderSize)
    return std::nullopt;
  Part part{type, from.part(size - kModuleHeaderSize)};
  return from.ok() ? std::optional(part) : std::nullopt;
}

// False when it is shorter than it has to be.
bool readModule(Part &part, PhRttrpmTrackable &out) {
  Reader &in = part.in;
  switch (part.type) {
  case kCentroid: {
    const int latency = in.integer<uint16_t>();
    const PhVector3d position = in.vector<double>();
    if (!in.ok())
      return false;
    out.latencyMs = latency;
    out.position = finite(position);
    return true;
  }
  case kPoint: {
    const int latency = in.integer<uint16_t>();
    const PhVector3d position = in.vector<double>();
    const int index = in.integer<uint8_t>();
    if (!in.ok())
      return false;
    PhRttrpmPoint &point = pointOf(out, index);
    point.latencyMs = latency;
    point.position = finite(position);
    return true;
  }
  case kQuaternion: {
    in.integer<uint16_t>(); // its latency
    const PhVector3d v = in.vector<double>();
    const auto w = in.fraction<double>();
    if (!in.ok())
      return false;
    const double length =
        std::sqrt(v.x() * v.x() + v.y() * v.y() + v.z() * v.z() + w * w);
    if (std::isfinite(length) && length > 1e-6)
      out.rotation = PhQuaterniond(w / length, v.x() / length, v.y() / length,
                                   v.z() / length);
    return true;
  }
  case kEuler: {
    in.integer<uint16_t>(); // its latency
    const int order = in.integer<uint16_t>();
    const PhVector3d turns = in.vector<double>();
    if (!in.ok())
      return false;
    // A quaternion says it better, when there is one too.
    if (!out.rotation && isFinite(turns))
      out.rotation = phRttrpmRotation(order, turns.x(), turns.y(), turns.z());
    return true;
  }
  case kCentroidMotion:
  case kPointMotion: {
    const PhVector3d position = in.vector<double>();
    in.vector<float>(); // the acceleration
    const PhVector3d velocity = in.vector<float>();
    const int index =
        part.type == kPointMotion ? int{in.integer<uint8_t>()} : 0;
    if (!in.ok())
      return false;
    if (part.type == kPointMotion) {
      PhRttrpmPoint &point = pointOf(out, index);
      if (!point.position)
        point.position = finite(position);
      point.velocity = finite(velocity);
    } else {
      if (!out.position)
        out.position = finite(position);
      out.velocity = finite(velocity);
    }
    return true;
  }
  case kZones: {
    // Before version 2.4.2 this was written another way: what cannot be read
    // is left out, and the rest of the trackable is as good.
    const int count = in.integer<uint8_t>();
    std::vector<std::string> zones;
    for (int i = 0; i < count; ++i) {
      const size_t size = in.integer<uint8_t>();
      if (size < 2)
        return true;
      Reader zone = in.part(size - 1);
      const std::string_view name = zone.text(zone.integer<uint8_t>());
      if (!in.ok() || !zone.ok())
        return true;
      zones.emplace_back(name);
    }
    out.zones = std::move(zones);
    return true;
  }
  default:
    return true;
  }
}

std::optional<PhRttrpmTrackable> readTrackable(Part &part) {
  Reader &in = part.in;
  PhRttrpmTrackable out;
  std::string_view name = in.text(in.integer<uint8_t>());
  // Some fill a name up with zeros.
  name = name.substr(0, name.find('\0'));
  out.name = name;
  if (part.type == kTrackableWithTime)
    out.frame = in.integer<uint32_t>();
  const int modules = in.integer<uint8_t>();
  if (!in.ok())
    return std::nullopt;
  for (int i = 0; i < modules; ++i) {
    auto module = nextModule(in);
    if (!module || !readModule(*module, out))
      return std::nullopt;
  }
  std::ranges::sort(out.points, {}, &PhRttrpmPoint::index);
  return out;
}

} // namespace

std::optional<PhRttrpmPacket> phRttrpmRead(std::string_view datagram) {
  if (datagram.size() < kHeaderSize)
    return std::nullopt;
  Reader signatures(datagram.substr(0, 4), true, true);
  const auto integers = signatures.integer<uint16_t>();
  const auto fractions = signatures.integer<uint16_t>();
  if (integers != kIntegersBig && integers != kIntegersLittle)
    return std::nullopt;
  PhRttrpmPacket packet;
  if (fractions == kLightingBig || fractions == kLightingLittle)
    packet.kind = PhRttrpmPacket::Kind::Lighting;
  else if (fractions != kMotionBig && fractions != kMotionLittle)
    return std::nullopt;

  Reader in(datagram.substr(4), integers == kIntegersBig,
            fractions == kMotionBig);
  in.integer<uint16_t>(); // the header's version
  packet.id = in.integer<uint32_t>();
  const auto format = in.integer<uint8_t>();
  const size_t size = in.integer<uint16_t>();
  in.integer<uint32_t>(); // whatever the sender wants
  const int modules = in.integer<uint8_t>();
  if (packet.kind == PhRttrpmPacket::Kind::Lighting)
    return packet;
  if (format != 0) {
    packet.kind = PhRttrpmPacket::Kind::Foreign;
    return packet;
  }
  if (size > datagram.size())
    return std::nullopt;
  for (int i = 0; i < modules; ++i) {
    auto module = nextModule(in);
    if (!module)
      return std::nullopt;
    if (module->type != kTrackable && module->type != kTrackableWithTime)
      continue;
    auto trackable = readTrackable(*module);
    if (!trackable)
      return std::nullopt;
    packet.trackables.push_back(std::move(*trackable));
  }
  return packet;
}

std::optional<PhQuaterniond> phRttrpmRotation(int order, double first,
                                              double second, double third) {
  if (order < 0 || order > 0xFFF)
    return std::nullopt;
  const std::array<double, 3> angles = {first, second, third};
  PhQuaterniond rotation = PhQuaterniond::Identity();
  for (int i = 0; i < 3; ++i) {
    const int axis = (order >> (4 * (2 - i))) & 0xF;
    if (axis < 1 || axis > 3)
      return std::nullopt;
    const double c = std::cos(angles[i] / 2), s = std::sin(angles[i] / 2);
    rotation =
        rotation * PhQuaterniond(c, axis == 1 ? s : 0.0, axis == 2 ? s : 0.0,
                                 axis == 3 ? s : 0.0);
  }
  return rotation;
}

PhVector3d PhRttrpmSpace::along(const PhVector3d &of) const {
  const bool up = axes == PhRttrpmAxes::YUp;
  const double depth = up ? of.z() : of.y();
  return {mirrorsX ? -of.x() : of.x(), up ? of.y() : of.z(),
          mirrorsDepth ? -depth : depth};
}

bool PhRttrpmSpace::isMirrored() const {
  // Two axes changed for one another are a mirror as well.
  return (axes == PhRttrpmAxes::ZUp) != (mirrorsX != mirrorsDepth);
}

PhVector3f PhRttrpmSpace::place(const PhVector3d &of) const {
  const PhVector3d p = along(of);
  return {static_cast<float>(p.x() * scale), static_cast<float>(p.y() * scale),
          static_cast<float>(p.z() * scale)};
}

PhQuaternionf PhRttrpmSpace::turn(const PhQuaterniond &of) const {
  // The axis goes with the others; seen in a mirror, a turn goes the other way.
  const PhVector3d axis = along({of.x(), of.y(), of.z()});
  const double way = isMirrored() ? -1.0 : 1.0;
  return {static_cast<float>(of.w()), static_cast<float>(axis.x() * way),
          static_cast<float>(axis.y() * way),
          static_cast<float>(axis.z() * way)};
}
