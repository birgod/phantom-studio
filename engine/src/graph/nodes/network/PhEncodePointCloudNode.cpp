#include "graph/nodes/network/PhEncodePointCloudNode.hpp"

#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <utility>

namespace {

// sensor_msgs/PointField datatypes.
constexpr uint8_t kRosUint32 = 6;
constexpr uint8_t kRosFloat32 = 7;

uint8_t byteOf(float channel) {
  return static_cast<uint8_t>(
      std::lround(std::clamp(channel, 0.0f, 1.0f) * 255.0f));
}

template <typename T> void append(std::string &out, T value) {
  // Little endian on every platform this builds for.
  char bytes[sizeof(T)];
  std::memcpy(bytes, &value, sizeof(T));
  out.append(bytes, sizeof(T));
}

struct Layout {
  uint32_t stride = 12;
  bool colors = false;
  bool intensities = false;
};

// The points one after another: x y z, then colour, then intensity. `packed`
// writes colour the way PCL and RViz do, one uint32 0xAARRGGBB, rather than
// r g b a in order.
std::string pointBytes(const PhPointCloud &cloud, const Layout &layout,
                       bool packed,
                       const PhMatrix4f &transform = PhMatrix4f::Identity()) {
  std::string out;
  const uint32_t count = cloud.pointCount();
  out.reserve(static_cast<size_t>(count) * layout.stride);
  const bool moved = !transform.isIdentity();
  if (cloud.isPacked() && !moved && packed && layout.colors &&
      layout.intensities) {
    // As they are but for the order of the colour: every live sensor's.
    using Point = PhPointCloud::PackedPoint;
    static_assert(sizeof(Point) == 20);
    out.assign(reinterpret_cast<const char *>(cloud.pointData().data()),
               static_cast<size_t>(count) * sizeof(Point));
    for (uint32_t i = 0; i < count; ++i) {
      char *color = out.data() + i * sizeof(Point) + offsetof(Point, color);
      std::swap(color[0], color[2]);
    }
    return out;
  }
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f p(0.0f, 0.0f, 0.0f);
    cloud.readPosition(i, p);
    if (moved) {
      const auto q = transform * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
      p = PhVector3f(q(0), q(1), q(2));
    }
    append(out, p.x());
    append(out, p.y());
    append(out, p.z());
    if (layout.colors) {
      PhColor c = PhColor::White;
      cloud.readColor(i, c);
      const uint8_t r = byteOf(c.r), g = byteOf(c.g), b = byteOf(c.b),
                    a = byteOf(c.a);
      if (packed) {
        append(out, static_cast<uint32_t>(a) << 24 |
                        static_cast<uint32_t>(r) << 16 |
                        static_cast<uint32_t>(g) << 8 | b);
      } else {
        const char rgba[4] = {static_cast<char>(r), static_cast<char>(g),
                              static_cast<char>(b), static_cast<char>(a)};
        out.append(rgba, 4);
      }
    }
    if (layout.intensities) {
      float intensity = 0.0f;
      cloud.readIntensity(i, intensity);
      append(out, intensity);
    }
  }
  return out;
}

} // namespace

std::vector<std::byte> phEncodePointCloud2(const PhPointCloud &cloud,
                                           const PhRosHeader &header,
                                           bool colors, bool intensities,
                                           const PhMatrix4f &transform) {
  Layout layout;
  layout.colors = colors;
  layout.intensities = intensities;
  layout.stride = 12 + (colors ? 4 : 0) + (intensities ? 4 : 0);
  const uint32_t count = cloud.pointCount();
  PhCdrWriter cdr;
  phWriteRosHeader(cdr, header);
  cdr.write(static_cast<uint32_t>(1));     // height
  cdr.write(static_cast<uint32_t>(count)); // width
  struct Field {
    const char *name;
    uint32_t offset;
    uint8_t type;
  };
  std::vector<Field> fields = {
      {"x", 0, kRosFloat32}, {"y", 4, kRosFloat32}, {"z", 8, kRosFloat32}};
  uint32_t offset = 12;
  if (colors) {
    fields.push_back({"rgb", offset, kRosUint32});
    offset += 4;
  }
  if (intensities)
    fields.push_back({"intensity", offset, kRosFloat32});
  cdr.write(static_cast<uint32_t>(fields.size()));
  for (const Field &field : fields) {
    cdr.writeString(field.name);
    cdr.write(field.offset);
    cdr.write(field.type);
    cdr.write(static_cast<uint32_t>(1)); // count
  }
  cdr.write(false); // is_bigendian
  cdr.write(layout.stride);
  cdr.write(layout.stride * count); // row_step
  const std::string points = pointBytes(cloud, layout, true, transform);
  cdr.writeSequence(std::span(reinterpret_cast<const uint8_t *>(points.data()),
                              points.size()));
  cdr.write(true); // is_dense: no point is left out
  return cdr.take();
}

std::string phEncodePointCloud(const PhPointCloud &cloud,
                               PhPointCloudEncoding encoding, bool colors,
                               bool intensities, const std::string &frameId) {
  Layout layout;
  layout.colors = colors;
  layout.intensities = intensities;
  layout.stride = 12 + (colors ? 4 : 0) + (intensities ? 4 : 0);
  const uint32_t count = cloud.pointCount();

  switch (encoding) {
  case PhPointCloudEncoding::PointCloud2: {
    PhRosHeader header;
    header.timeNs = static_cast<int64_t>(cloud.timestampNs());
    header.frameId = !frameId.empty() ? frameId : cloud.frameId();
    const std::vector<std::byte> bytes =
        phEncodePointCloud2(cloud, header, colors, intensities);
    return std::string(reinterpret_cast<const char *>(bytes.data()),
                       bytes.size());
  }
  case PhPointCloudEncoding::Pcd: {
    std::string fields = "x y z", sizes = "4 4 4", types = "F F F",
                counts = "1 1 1";
    if (colors) {
      fields += " rgba";
      sizes += " 4";
      types += " U";
      counts += " 1";
    }
    if (intensities) {
      fields += " intensity";
      sizes += " 4";
      types += " F";
      counts += " 1";
    }
    std::string out = std::format(
        "# .PCD v0.7 - Point Cloud Data file format\nVERSION 0.7\n"
        "FIELDS {}\nSIZE {}\nTYPE {}\nCOUNT {}\nWIDTH {}\nHEIGHT 1\n"
        "VIEWPOINT 0 0 0 1 0 0 0\nPOINTS {}\nDATA binary\n",
        fields, sizes, types, counts, count, count);
    out += pointBytes(cloud, layout, true);
    return out;
  }
  case PhPointCloudEncoding::Raw:
  default: {
    std::string out;
    append(out, count);
    append(out, layout.stride);
    out += pointBytes(cloud, layout, false);
    return out;
  }
  }
}

struct PhEncodePointCloudNode::Impl {
  PhPointCloudEncoding encoding = PhPointCloudEncoding::Raw;
  bool colors = false;
  bool intensities = false;
  std::string frameId;
};

PhEncodePointCloudNode::PhEncodePointCloudNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Encode Point Cloud");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("pointCloud", "pointCloud");
  addOutput("data", "string");
  addOutput("size", "number");
  addOutput("count", "number");
  addExecOutput("encoded");
}

PhEncodePointCloudNode::~PhEncodePointCloudNode() = default;

#define PH_ENCODE_FIELD(Type, Name, SetType, member, property)                 \
  Type PhEncodePointCloudNode::member() const { return _impl->member; }        \
  void PhEncodePointCloudNode::set##Name(SetType given) {                      \
    _impl->member = given;                                                     \
    notifyPropertyChanged(property);                                           \
  }
PH_ENCODE_FIELD(PhPointCloudEncoding, Encoding, PhPointCloudEncoding, encoding,
                "encoding")
PH_ENCODE_FIELD(bool, Colors, bool, colors, "colors")
PH_ENCODE_FIELD(bool, Intensities, bool, intensities, "intensities")
PH_ENCODE_FIELD(const std::string &, FrameId, const std::string &, frameId,
                "frameId")
#undef PH_ENCODE_FIELD

void PhEncodePointCloudNode::process() {
  const auto cloud = findInput("pointCloud")->value().getAs<PhPointCloud>();
  if (!cloud)
    return;
  std::string bytes = phEncodePointCloud(*cloud, _impl->encoding, _impl->colors,
                                         _impl->intensities, _impl->frameId);
  findOutput("size")->setValue(static_cast<double>(bytes.size()));
  findOutput("count")->setValue(static_cast<double>(cloud->pointCount()));
  findOutput("data")->setValue(std::move(bytes));
  trigger("encoded");
}

PH_REGISTRATION {
  PhEnum<PhPointCloudEncoding>("PointCloudEncoding")
      .module("Graph")
      .value("Raw", PhPointCloudEncoding::Raw)
      .value("PointCloud2", PhPointCloudEncoding::PointCloud2)
      .value("Pcd", PhPointCloudEncoding::Pcd);

  using N = PhEncodePointCloudNode;
  PhType<N>("EncodePointCloudNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Label, "Encode Point Cloud")
      .property("encoding", &N::encoding, &N::setEncoding)
      .meta(PhMeta::Description,
            "Raw: uint32 count, uint32 bytes a point, then the points. "
            "PointCloud2: the ROS 2 message (CDR). Pcd: a binary PCD file.")
      .property("colors", &N::colors, &N::setColors)
      .meta(PhMeta::Description, "A colour with each point.")
      .property("intensities", &N::intensities, &N::setIntensities)
      .meta(PhMeta::Description, "An intensity with each point.")
      .property("frameId", &N::frameId, &N::setFrameId)
      .meta(PhMeta::Description,
            "PointCloud2's frame_id; empty for the cloud's own.");
}
