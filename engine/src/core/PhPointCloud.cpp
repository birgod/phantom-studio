#include "core/PhPointCloud.hpp"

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
  std::memcpy(static_cast<void *>(&out), data.data() + offset, sizeof(T));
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
  indexAttributes();
}

void PhPointCloud::indexAttributes() {
  auto indexOf = [&](const char *name) {
    for (size_t i = 0; i < _attributes.size(); ++i)
      if (_attributes[i].name == name)
        return static_cast<int>(i);
    return -1;
  };
  _positionIndex = indexOf(POSITION_ATTR);
  _colorIndex = indexOf(COLOR_ATTR);
  _intensityIndex = indexOf(INTENSITY_ATTR);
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
  indexAttributes();

  const size_t expectedSize =
      static_cast<size_t>(_pointCount) * static_cast<size_t>(_pointStride);
  if (_pointStride == 0 || _pointData.size() < expectedSize) {
    _pointCount = 0;
  }
  recomputeBounds();
}

void PhPointCloud::setPoints(const std::vector<Point> &points) {
  PhByteArray data(points.size() * sizeof(PackedPoint));
  auto *dst = reinterpret_cast<PackedPoint *>(data.data());
  for (size_t i = 0; i < points.size(); ++i) {
    dst[i].position = points[i].position;
    dst[i].color[0] = PhColor::floatToByte(points[i].color.r);
    dst[i].color[1] = PhColor::floatToByte(points[i].color.g);
    dst[i].color[2] = PhColor::floatToByte(points[i].color.b);
    dst[i].color[3] = PhColor::floatToByte(points[i].color.a);
    dst[i].intensity = points[i].intensity;
  }
  setPackedPoints(std::move(data), static_cast<uint32_t>(points.size()));
}

void PhPointCloud::setPackedPoints(PhByteArray data, uint32_t pointCount) {
  const size_t used = static_cast<size_t>(pointCount) * sizeof(PackedPoint);
  if (data.size() < used)
    pointCount = 0;
  else if (data.size() > used)
    data.resize(used);
  std::vector<Attribute> attrs{
      {POSITION_ATTR, PhPointCloudAttributeFormat::Float32x3,
       static_cast<uint32_t>(offsetof(PackedPoint, position))},
      {COLOR_ATTR, PhPointCloudAttributeFormat::UInt8x4Norm,
       static_cast<uint32_t>(offsetof(PackedPoint, color))},
      {INTENSITY_ATTR, PhPointCloudAttributeFormat::Float32,
       static_cast<uint32_t>(offsetof(PackedPoint, intensity))},
  };
  setPointData(std::move(data), pointCount, sizeof(PackedPoint),
               std::move(attrs));
}

bool PhPointCloud::isPacked() const {
  if (_pointStride != sizeof(PackedPoint))
    return false;
  const Attribute *position = findAttribute(POSITION_ATTR);
  const Attribute *color = findAttribute(COLOR_ATTR);
  const Attribute *intensity = findAttribute(INTENSITY_ATTR);
  return position && color && intensity &&
         position->format == PhPointCloudAttributeFormat::Float32x3 &&
         position->offset == offsetof(PackedPoint, position) &&
         color->format == PhPointCloudAttributeFormat::UInt8x4Norm &&
         color->offset == offsetof(PackedPoint, color) &&
         intensity->format == PhPointCloudAttributeFormat::Float32 &&
         intensity->offset == offsetof(PackedPoint, intensity);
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
  // The common case read straight through: per-point readPosition() looks the
  // attribute up by name each time, which is most of the cost on a cloud of a
  // few hundred thousand points arriving every frame.
  const Attribute *attr = findAttribute(POSITION_ATTR);
  if (attr && attr->format == PhPointCloudAttributeFormat::Float32x3 &&
      _pointCount > 0) {
    const uint8_t *at = _pointData.data() + attr->offset;
    float lo[3], hi[3];
    std::memcpy(lo, at, sizeof(lo));
    std::memcpy(hi, at, sizeof(hi));
    for (uint32_t i = 1; i < _pointCount; ++i) {
      float p[3];
      std::memcpy(p, at + static_cast<size_t>(i) * _pointStride, sizeof(p));
      for (int k = 0; k < 3; ++k) {
        lo[k] = std::min(lo[k], p[k]);
        hi[k] = std::max(hi[k], p[k]);
      }
    }
    _bounds.expand(PhVector3f(lo[0], lo[1], lo[2]));
    _bounds.expand(PhVector3f(hi[0], hi[1], hi[2]));
    return;
  }
  PhVector3f position;
  for (uint32_t i = 0; i < _pointCount; ++i) {
    if (readPosition(i, position)) {
      _bounds.expand(position);
    }
  }
}

bool PhPointCloud::readPosition(uint32_t index, PhVector3f &out) const {
  const Attribute *attr =
      _positionIndex >= 0 ? &_attributes[_positionIndex] : nullptr;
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
  const Attribute *attr =
      _colorIndex >= 0 ? &_attributes[_colorIndex] : nullptr;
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
  const Attribute *attr =
      _intensityIndex >= 0 ? &_attributes[_intensityIndex] : nullptr;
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
