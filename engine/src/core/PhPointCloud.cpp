#include "PhPointCloud.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>

uint32_t phPointCloudAttributeSize(PhPointCloudAttributeFormat format) {
  switch (format) {
  case PhPointCloudAttributeFormat::Float32:
    return 4;
  case PhPointCloudAttributeFormat::Float32x2:
    return 8;
  case PhPointCloudAttributeFormat::Float32x3:
    return 12;
  case PhPointCloudAttributeFormat::Float32x4:
    return 16;
  case PhPointCloudAttributeFormat::Float64:
    return 8;
  case PhPointCloudAttributeFormat::Float64x3:
    return 24;
  case PhPointCloudAttributeFormat::UInt8x4Norm:
    return 4;
  case PhPointCloudAttributeFormat::UInt16:
    return 2;
  case PhPointCloudAttributeFormat::UInt32:
    return 4;
  default:
    return 0;
  }
}

namespace {

constexpr const char *POSITION_ATTR = "position";
constexpr const char *COLOR_ATTR = "color";
constexpr const char *INTENSITY_ATTR = "intensity";

template <typename T>
bool readValue(const PhByteArray &data, size_t offset, T &out) {
  if (offset + sizeof(T) > data.size()) {
    return false;
  }
  std::memcpy(&out, data.data() + offset, sizeof(T));
  return true;
}

} // namespace

PhPointCloud::PhPointCloud() = default;
PhPointCloud::~PhPointCloud() = default;
PhPointCloud::PhPointCloud(const PhPointCloud &) = default;
PhPointCloud &PhPointCloud::operator=(const PhPointCloud &) = default;
PhPointCloud::PhPointCloud(PhPointCloud &&) noexcept = default;
PhPointCloud &PhPointCloud::operator=(PhPointCloud &&) noexcept = default;

void PhPointCloud::clear() {
  _timestampNs = 0;
  _frameId.clear();
  _sensorToLocal = PhMatrix4f::Identity();
  _pointData.clear();
  _pointCount = 0;
  _pointStride = 0;
  _attributes.clear();
  _bounds = PhAABB{};
}

bool PhPointCloud::isValid() const {
  return _pointCount > 0 && _pointStride > 0 && !_pointData.empty() &&
         hasAttribute(POSITION_ATTR);
}

void PhPointCloud::setPointData(PhByteArray data, uint32_t pointCount,
                                uint32_t pointStride,
                                std::vector<Attribute> attributes) {
  _pointData = std::move(data);
  _pointCount = pointCount;
  _pointStride = pointStride;
  _attributes = std::move(attributes);

  const size_t expectedSize =
      static_cast<size_t>(_pointCount) * static_cast<size_t>(_pointStride);
  if (_pointStride == 0 || _pointData.size() < expectedSize) {
    _pointCount = 0;
  }
  recomputeBounds();
}

void PhPointCloud::setPoints(const std::vector<Point> &points) {
  struct PackedPoint {
    PhVector3f position;
    PhColor color;
    float intensity = 0.0f;
  };
  static_assert(sizeof(PackedPoint) == 32);

  PhByteArray data(points.size() * sizeof(PackedPoint));
  auto *dst = reinterpret_cast<PackedPoint *>(data.data());
  for (size_t i = 0; i < points.size(); ++i) {
    dst[i].position = points[i].position;
    dst[i].color = points[i].color;
    dst[i].intensity = points[i].intensity;
  }

  std::vector<Attribute> attrs{
      {POSITION_ATTR, PhPointCloudAttributeFormat::Float32x3,
       static_cast<uint32_t>(offsetof(PackedPoint, position))},
      {COLOR_ATTR, PhPointCloudAttributeFormat::Float32x4,
       static_cast<uint32_t>(offsetof(PackedPoint, color))},
      {INTENSITY_ATTR, PhPointCloudAttributeFormat::Float32,
       static_cast<uint32_t>(offsetof(PackedPoint, intensity))},
  };

  setPointData(std::move(data), static_cast<uint32_t>(points.size()),
               sizeof(PackedPoint), std::move(attrs));
}

const PhByteArray &PhPointCloud::getPointData() const { return _pointData; }

uint32_t PhPointCloud::getPointCount() const { return _pointCount; }

uint32_t PhPointCloud::getPointStride() const { return _pointStride; }

const std::vector<PhPointCloud::Attribute> &
PhPointCloud::getAttributes() const {
  return _attributes;
}

const PhPointCloud::Attribute *
PhPointCloud::findAttribute(const std::string &name) const {
  auto it = std::find_if(_attributes.begin(), _attributes.end(),
                         [&](const Attribute &a) { return a.name == name; });
  return it == _attributes.end() ? nullptr : &*it;
}

bool PhPointCloud::hasAttribute(const std::string &name) const {
  return findAttribute(name) != nullptr;
}

const PhAABB &PhPointCloud::getBounds() const { return _bounds; }

void PhPointCloud::recomputeBounds() {
  _bounds = PhAABB{};
  PhVector3f position;
  for (uint32_t i = 0; i < _pointCount; ++i) {
    if (readPosition(i, position)) {
      _bounds.expand(position);
    }
  }
}

bool PhPointCloud::readPosition(uint32_t index, PhVector3f &out) const {
  const Attribute *attr = findAttribute(POSITION_ATTR);
  if (!attr || index >= _pointCount) {
    return false;
  }
  const size_t offset =
      static_cast<size_t>(index) * _pointStride + attr->offset;
  switch (attr->format) {
  case PhPointCloudAttributeFormat::Float32x3:
    return readValue(_pointData, offset, out);
  case PhPointCloudAttributeFormat::Float64x3: {
    double v[3];
    if (!readValue(_pointData, offset, v)) {
      return false;
    }
    out = PhVector3f(static_cast<float>(v[0]), static_cast<float>(v[1]),
                     static_cast<float>(v[2]));
    return true;
  }
  default:
    return false;
  }
}

bool PhPointCloud::readColor(uint32_t index, PhColor &out) const {
  const Attribute *attr = findAttribute(COLOR_ATTR);
  if (!attr || index >= _pointCount) {
    return false;
  }
  const size_t offset =
      static_cast<size_t>(index) * _pointStride + attr->offset;
  switch (attr->format) {
  case PhPointCloudAttributeFormat::Float32x4:
    return readValue(_pointData, offset, out);
  case PhPointCloudAttributeFormat::UInt8x4Norm: {
    uint8_t rgba[4];
    if (!readValue(_pointData, offset, rgba)) {
      return false;
    }
    out = PhColor(rgba[0], rgba[1], rgba[2], rgba[3]);
    return true;
  }
  default:
    return false;
  }
}

bool PhPointCloud::readIntensity(uint32_t index, float &out) const {
  const Attribute *attr = findAttribute(INTENSITY_ATTR);
  if (!attr || index >= _pointCount) {
    return false;
  }
  const size_t offset =
      static_cast<size_t>(index) * _pointStride + attr->offset;
  switch (attr->format) {
  case PhPointCloudAttributeFormat::Float32:
    return readValue(_pointData, offset, out);
  case PhPointCloudAttributeFormat::UInt16: {
    uint16_t v = 0;
    if (!readValue(_pointData, offset, v)) {
      return false;
    }
    out = static_cast<float>(v);
    return true;
  }
  case PhPointCloudAttributeFormat::UInt32: {
    uint32_t v = 0;
    if (!readValue(_pointData, offset, v)) {
      return false;
    }
    out = static_cast<float>(v);
    return true;
  }
  default:
    return false;
  }
}

void PhPointCloud::setTimestampNs(uint64_t timestampNs) {
  _timestampNs = timestampNs;
}

uint64_t PhPointCloud::getTimestampNs() const { return _timestampNs; }

void PhPointCloud::setFrameId(std::string frameId) {
  _frameId = std::move(frameId);
}

const std::string &PhPointCloud::getFrameId() const { return _frameId; }

void PhPointCloud::setSensorToLocal(const PhMatrix4f &sensorToLocal) {
  _sensorToLocal = sensorToLocal;
}

const PhMatrix4f &PhPointCloud::getSensorToLocal() const {
  return _sensorToLocal;
}
