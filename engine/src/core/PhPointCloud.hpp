#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhColor.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

enum class PhPointCloudAttributeFormat : uint8_t {
  Unknown = 0,
  Float32,
  Float32x2,
  Float32x3,
  Float32x4,
  Float64,
  Float64x3,
  UInt8x4Norm,
  UInt16,
  UInt32,
};

PH_API uint32_t phPointCloudAttributeSize(PhPointCloudAttributeFormat format);

class PH_API PhPointCloud {
public:
  struct Attribute {
    std::string name;
    PhPointCloudAttributeFormat format = PhPointCloudAttributeFormat::Unknown;
    uint32_t offset = 0;
  };

  struct Point {
    PhVector3f position;
    PhColor color = PhColor::White;
    float intensity = 0.0f;
  };

  // The layout setPoints() writes: 20 bytes, colour as 8-bit RGBA. It is also
  // the GPU vertex layout (PhPointCloudResource), so a cloud in it goes to the
  // GPU as its bytes are -- no per-point repacking on every frame of a live
  // sensor. A producer that makes millions of points a second fills these
  // directly and hands them over with setPackedPoints().
  struct PackedPoint {
    PhVector3f position;
    uint8_t color[4] = {255, 255, 255, 255};
    float intensity = 0.0f;
  };

  // Whether the cloud is laid out as PackedPoint, whoever filled it.
  bool isPacked() const;

private:
  uint64_t _timestampNs = 0;
  std::string _frameId;
  PhMatrix4f _sensorToLocal = PhMatrix4f::Identity();
  PhByteArray _pointData;
  uint32_t _pointCount = 0;
  uint32_t _pointStride = 0;
  std::vector<Attribute> _attributes;
  PhAABB _bounds;
  // Where the standard attributes are in _attributes (-1: absent), looked up
  // once per layout rather than by name on every point read.
  int _positionIndex = -1;
  int _colorIndex = -1;
  int _intensityIndex = -1;

  void indexAttributes();

public:
  PhPointCloud();
  ~PhPointCloud();

  PhPointCloud(const PhPointCloud &);
  PhPointCloud &operator=(const PhPointCloud &);
  PhPointCloud(PhPointCloud &&) noexcept;
  PhPointCloud &operator=(PhPointCloud &&) noexcept;

  void clear();
  bool isValid() const;

  void setPointData(PhByteArray data, uint32_t pointCount, uint32_t pointStride,
                    std::vector<Attribute> attributes);
  void setPoints(const std::vector<Point> &points);
  // `data` holds at least `pointCount` PackedPoints; anything past them is
  // dropped.
  void setPackedPoints(PhByteArray data, uint32_t pointCount);

  const PhByteArray &getPointData() const;
  uint32_t getPointCount() const;
  uint32_t getPointStride() const;
  const std::vector<Attribute> &getAttributes() const;

  const Attribute *findAttribute(const std::string &name) const;
  bool hasAttribute(const std::string &name) const;

  const PhAABB &getBounds() const;
  void recomputeBounds();

  bool readPosition(uint32_t index, PhVector3f &out) const;
  bool readColor(uint32_t index, PhColor &out) const;
  bool readIntensity(uint32_t index, float &out) const;

  void setTimestampNs(uint64_t timestampNs);
  uint64_t getTimestampNs() const;

  void setFrameId(std::string frameId);
  const std::string &getFrameId() const;

  void setSensorToLocal(const PhMatrix4f &sensorToLocal);
  const PhMatrix4f &getSensorToLocal() const;
};
