#pragma once

#include "PhAABB.hpp"
#include "PhApi.hpp"
#include "PhByteArray.hpp"
#include "PhColor.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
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

private:
  uint64_t _timestampNs = 0;
  std::string _frameId;
  PhMatrix4f _sensorToLocal = PhMatrix4f::Identity();
  PhByteArray _pointData;
  uint32_t _pointCount = 0;
  uint32_t _pointStride = 0;
  std::vector<Attribute> _attributes;
  PhAABB _bounds;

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
