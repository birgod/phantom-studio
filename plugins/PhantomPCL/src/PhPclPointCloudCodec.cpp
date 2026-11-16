#include "PhPclPointCloudCodec.hpp"

#include <core/PhColor.hpp>
#include <core/PhPointCloud.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>

#include <pcl/PCLPointCloud2.h>
#include <pcl/PCLPointField.h>
#include <pcl/io/pcd_io.h>
#include <pcl/io/ply_io.h>

namespace {

std::string extensionOf(const std::string &path) {
  std::filesystem::path fsPath(path);
  std::string ext = fsPath.extension().string();
  if (!ext.empty() && ext.front() == '.') {
    ext.erase(ext.begin());
  }
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return ext;
}

bool isSupportedExt(const char *ext) {
  if (!ext) {
    return false;
  }
  return std::string(ext) == "pcd" || std::string(ext) == "ply";
}

const pcl::PCLPointField *findField(const pcl::PCLPointCloud2 &cloud,
                                    const char *name) {
  auto it = std::find_if(
      cloud.fields.begin(), cloud.fields.end(),
      [name](const pcl::PCLPointField &field) { return field.name == name; });
  return it == cloud.fields.end() ? nullptr : &*it;
}

bool readRaw(const pcl::PCLPointCloud2 &cloud, size_t pointIndex,
             const pcl::PCLPointField &field, void *dst, size_t size) {
  const size_t offset =
      pointIndex * static_cast<size_t>(cloud.point_step) + field.offset;
  if (offset + size > cloud.data.size()) {
    return false;
  }
  std::memcpy(dst, cloud.data.data() + offset, size);
  return true;
}

bool readScalar(const pcl::PCLPointCloud2 &cloud, size_t pointIndex,
                const pcl::PCLPointField &field, double &out) {
  switch (field.datatype) {
  case pcl::PCLPointField::INT8: {
    int8_t v = 0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::UINT8: {
    uint8_t v = 0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::INT16: {
    int16_t v = 0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::UINT16: {
    uint16_t v = 0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::INT32: {
    int32_t v = 0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::UINT32: {
    uint32_t v = 0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::FLOAT32: {
    float v = 0.0f;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  case pcl::PCLPointField::FLOAT64: {
    double v = 0.0;
    if (!readRaw(cloud, pointIndex, field, &v, sizeof(v)))
      return false;
    out = v;
    return true;
  }
  default:
    return false;
  }
}

uint8_t scalarToByte(double v) {
  if (v <= 1.0) {
    v *= 255.0;
  }
  v = std::clamp(v, 0.0, 255.0);
  return static_cast<uint8_t>(std::round(v));
}

bool readColorPacked(const pcl::PCLPointCloud2 &cloud, size_t pointIndex,
                     const pcl::PCLPointField &field, PhColor &out) {
  uint32_t packed = 0;
  if (field.datatype == pcl::PCLPointField::FLOAT32 ||
      field.datatype == pcl::PCLPointField::UINT32 ||
      field.datatype == pcl::PCLPointField::INT32) {
    if (!readRaw(cloud, pointIndex, field, &packed, sizeof(packed))) {
      return false;
    }
  } else {
    return false;
  }

  const uint8_t r = static_cast<uint8_t>((packed >> 16) & 0xFF);
  const uint8_t g = static_cast<uint8_t>((packed >> 8) & 0xFF);
  const uint8_t b = static_cast<uint8_t>(packed & 0xFF);
  uint8_t a = static_cast<uint8_t>((packed >> 24) & 0xFF);
  if (field.name == "rgb") {
    a = 255;
  }
  out = PhColor(r, g, b, a);
  return true;
}

bool readSeparateColor(const pcl::PCLPointCloud2 &cloud, size_t pointIndex,
                       PhColor &out) {
  const auto *rField = findField(cloud, "r");
  const auto *gField = findField(cloud, "g");
  const auto *bField = findField(cloud, "b");
  if (!rField || !gField || !bField) {
    return false;
  }

  double r = 0.0;
  double g = 0.0;
  double b = 0.0;
  double a = 255.0;
  if (!readScalar(cloud, pointIndex, *rField, r) ||
      !readScalar(cloud, pointIndex, *gField, g) ||
      !readScalar(cloud, pointIndex, *bField, b)) {
    return false;
  }
  if (const auto *aField = findField(cloud, "a")) {
    readScalar(cloud, pointIndex, *aField, a);
  }
  out = PhColor(scalarToByte(r), scalarToByte(g), scalarToByte(b),
                scalarToByte(a));
  return true;
}

bool readPointColor(const pcl::PCLPointCloud2 &cloud, size_t pointIndex,
                    PhColor &out) {
  if (const auto *rgba = findField(cloud, "rgba")) {
    return readColorPacked(cloud, pointIndex, *rgba, out);
  }
  if (const auto *rgb = findField(cloud, "rgb")) {
    return readColorPacked(cloud, pointIndex, *rgb, out);
  }
  return readSeparateColor(cloud, pointIndex, out);
}

uint32_t packRgba(const PhColor &color) {
  const uint8_t r = PhColor::floatToByte(color.r);
  const uint8_t g = PhColor::floatToByte(color.g);
  const uint8_t b = PhColor::floatToByte(color.b);
  const uint8_t a = PhColor::floatToByte(color.a);
  return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
         (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

void writeBytes(std::vector<uint8_t> &data, size_t offset, const void *src,
                size_t size) {
  std::memcpy(data.data() + offset, src, size);
}

bool toPhPointCloud(const pcl::PCLPointCloud2 &src, PhPointCloud &out) {
  const auto *xField = findField(src, "x");
  const auto *yField = findField(src, "y");
  const auto *zField = findField(src, "z");
  if (!xField || !yField || !zField || src.point_step == 0) {
    return false;
  }

  const size_t pointCount =
      src.width > 0 && src.height > 0
          ? static_cast<size_t>(src.width) * static_cast<size_t>(src.height)
          : src.data.size() / static_cast<size_t>(src.point_step);

  const auto *intensityField = findField(src, "intensity");
  std::vector<PhPointCloud::Point> points;
  points.reserve(pointCount);

  for (size_t i = 0; i < pointCount; ++i) {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    if (!readScalar(src, i, *xField, x) || !readScalar(src, i, *yField, y) ||
        !readScalar(src, i, *zField, z)) {
      continue;
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
      continue;
    }

    PhPointCloud::Point point;
    point.position = PhVector3f(static_cast<float>(x), static_cast<float>(y),
                                static_cast<float>(z));
    if (!readPointColor(src, i, point.color)) {
      point.color = PhColor::White;
    }
    if (intensityField) {
      double intensity = 0.0;
      if (readScalar(src, i, *intensityField, intensity)) {
        point.intensity = static_cast<float>(intensity);
      }
    }
    points.push_back(point);
  }

  out.setPoints(points);
  return out.isValid();
}

pcl::PCLPointCloud2 toPclPointCloud(const PhPointCloud &src) {
  pcl::PCLPointCloud2 out;
  out.width = src.getPointCount();
  out.height = src.getPointCount() > 0 ? 1u : 0u;
  out.is_dense = true;
  out.is_bigendian = false;
  out.point_step = 20;
  out.row_step = out.width * out.point_step;

  auto makeField = [](const std::string &name, uint32_t offset,
                      uint8_t datatype) {
    pcl::PCLPointField field;
    field.name = name;
    field.offset = offset;
    field.datatype = datatype;
    field.count = 1;
    return field;
  };
  out.fields.push_back(makeField("x", 0, pcl::PCLPointField::FLOAT32));
  out.fields.push_back(makeField("y", 4, pcl::PCLPointField::FLOAT32));
  out.fields.push_back(makeField("z", 8, pcl::PCLPointField::FLOAT32));
  out.fields.push_back(makeField("rgba", 12, pcl::PCLPointField::UINT32));
  out.fields.push_back(makeField("intensity", 16, pcl::PCLPointField::FLOAT32));

  out.data.resize(static_cast<size_t>(out.row_step) * out.height);
  for (uint32_t i = 0; i < src.getPointCount(); ++i) {
    PhVector3f position;
    PhColor color = PhColor::White;
    float intensity = 0.0f;
    src.readPosition(i, position);
    src.readColor(i, color);
    src.readIntensity(i, intensity);

    const size_t base = static_cast<size_t>(i) * out.point_step;
    const float x = position.x();
    const float y = position.y();
    const float z = position.z();
    const uint32_t rgba = packRgba(color);
    writeBytes(out.data, base + 0, &x, sizeof(x));
    writeBytes(out.data, base + 4, &y, sizeof(y));
    writeBytes(out.data, base + 8, &z, sizeof(z));
    writeBytes(out.data, base + 12, &rgba, sizeof(rgba));
    writeBytes(out.data, base + 16, &intensity, sizeof(intensity));
  }
  return out;
}

} // namespace

const char *PhPclPointCloudCodec::name() const { return CodecName; }

bool PhPclPointCloudCodec::canDecode(const char *ext) const {
  return isSupportedExt(ext);
}

bool PhPclPointCloudCodec::decode(const std::string &filepath,
                                  PhPointCloud &out,
                                  const PhPointCloudCodecParams &params) const {
  (void)params;
  const std::string ext = extensionOf(filepath);
  if (!canDecode(ext.c_str())) {
    return false;
  }

  pcl::PCLPointCloud2 cloud;
  int result = -1;
  if (ext == "pcd") {
    result = pcl::io::loadPCDFile(filepath, cloud);
  } else if (ext == "ply") {
    result = pcl::io::loadPLYFile(filepath, cloud);
  }
  if (result < 0) {
    return false;
  }
  return toPhPointCloud(cloud, out);
}

bool PhPclPointCloudCodec::canEncode(const char *ext) const {
  return isSupportedExt(ext);
}

bool PhPclPointCloudCodec::encode(const std::string &filepath,
                                  const PhPointCloud &cloud,
                                  const PhPointCloudCodecParams &params) const {
  (void)params;
  const std::string ext = extensionOf(filepath);
  if (!canEncode(ext.c_str()) || !cloud.isValid()) {
    return false;
  }

  pcl::PCLPointCloud2 pclCloud = toPclPointCloud(cloud);
  if (ext == "pcd") {
    pcl::PCDWriter writer;
    return writer.writeBinary(filepath, pclCloud) == 0;
  }
  if (ext == "ply") {
    pcl::PLYWriter writer;
    return writer.writeBinary(filepath, pclCloud) == 0;
  }
  return false;
}

PH_REGISTRATION {
  PhType<PhPclPointCloudCodec>("PclPointCloudCodec")
      .module("PCL")
      .constructor<>()
      .base_class<PhPointCloudCodecInterface>();
}
