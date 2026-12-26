#include "device/sensor/PhPictureSensorCodecs.hpp"

#include "codec/PhCodecs.hpp"
#include "codec/pointcloud/impl/PhPointFields.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhPointCloud.hpp"
#include "device/range/PhRange.hpp"
#include "device/sensor/PhSensorRecording.hpp"
#include "graph/nodes/network/PhEncodePointCloudNode.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

// Wider or higher than any picture, and more fields than any point has: a
// length that is none.
constexpr uint32_t kMostPixels = 65536;
constexpr uint32_t kMostFields = 1024;

// ── Camera ─────────────────────────────────────────────────────────────────

// The lens, for which sensor_msgs/CompressedImage has no place. It follows the
// end of the picture's file, where whoever shows the picture does not look.
struct LensRecord {
  std::array<char, 8> mark = {'P', 'h', 'L', 'e', 'n', 's', '0', '1'};
  int32_t width = 0;
  int32_t height = 0;
  float fx = 0.0f;
  float fy = 0.0f;
  float cx = 0.0f;
  float cy = 0.0f;
  uint32_t distortion = 0;
  std::array<float, 8> coeffs{};
};
static_assert(sizeof(LensRecord) == 68);

void appendLens(PhByteArray &file, const PhCameraIntrinsics &k) {
  if (k.width <= 0 || k.height <= 0)
    return;
  LensRecord lens;
  lens.width = k.width;
  lens.height = k.height;
  lens.fx = k.fx;
  lens.fy = k.fy;
  lens.cx = k.cx;
  lens.cy = k.cy;
  lens.distortion = static_cast<uint32_t>(k.distortion);
  lens.coeffs = k.coeffs;
  const size_t at = file.size();
  file.resize(at + sizeof lens);
  std::memcpy(file.data() + at, &lens, sizeof lens);
}

// Takes it off `file` again. False when there is none.
bool takeLens(std::span<const uint8_t> &file, PhCameraIntrinsics &k) {
  LensRecord lens;
  if (file.size() < sizeof lens)
    return false;
  const auto mark = lens.mark;
  std::memcpy(&lens, file.data() + file.size() - sizeof lens, sizeof lens);
  if (lens.mark != mark ||
      lens.distortion > static_cast<uint32_t>(PhLensDistortion::KannalaBrandt4))
    return false;
  file = file.first(file.size() - sizeof lens);
  k.width = lens.width;
  k.height = lens.height;
  k.fx = lens.fx;
  k.fy = lens.fy;
  k.cx = lens.cx;
  k.cy = lens.cy;
  k.distortion = static_cast<PhLensDistortion>(lens.distortion);
  k.coeffs = lens.coeffs;
  return true;
}

bool isOpaque(const PhImage &image) {
  const uint8_t *pixels = image.data();
  const size_t count = static_cast<size_t>(image.width()) * image.height();
  for (size_t i = 0; i < count; ++i)
    if (pixels[i * 4 + 3] != 255)
      return false;
  return true;
}

// Whether next to every pixel is as the one before it: labels or a matte, where
// a value half way between two is wrong, and not what a lens saw.
bool isFlat(const PhImage &image) {
  constexpr int kEachRow = 8;
  const int width = image.width();
  size_t same = 0, all = 0;
  for (int y = 0; y < image.height(); y += kEachRow) {
    const uint8_t *row = image.data() + static_cast<size_t>(y) * width;
    for (int x = 1; x < width; ++x)
      same += row[x] == row[x - 1];
    all += static_cast<size_t>(width - 1);
  }
  return same * 10 >= all * 9;
}

// What pictures of numbers are called, as ROS calls them.
struct Numbers {
  PhPixelFormat format;
  std::string_view name;
};
constexpr Numbers kNumbers[] = {{PhPixelFormat::R16F, "16FC1"},
                                {PhPixelFormat::R32F, "32FC1"},
                                {PhPixelFormat::RG32F, "32FC2"}};

// sensor_msgs/CompressedImage: JPEG, or PNG where JPEG would spoil it. Raw, a
// minute of one camera would be gigabytes. Numbers (an optical flow's) are
// written as they are, which only this reads.
class CameraCodec final : public PhSensorRecordingCodecOf<PhCameraFrame> {
public:
  const char *schemaName() const override {
    return "sensor_msgs/msg/CompressedImage";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "string format\n"
                                                "uint8[] data\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }

  bool isHeavy() const override { return true; }

protected:
  std::vector<std::byte> encode(const PhCameraFrame &frame,
                                const PhRosHeader &header) const override {
    std::string format;
    PhByteArray data;
    if (frame.image && frame.image->isValid())
      write(*frame.image, format, data);
    if (!data.empty())
      appendLens(data, frame.intrinsics);
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.writeString(format);
    cdr.writeSequence(std::span<const uint8_t>(data.data(), data.size()));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhCameraFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    const std::string format = cdr.readString();
    const auto bytes = cdr.readSequence<uint8_t>();
    if (!cdr.ok() || bytes.empty())
      return false;
    std::span<const uint8_t> file(bytes);
    const bool hasLens = takeLens(file, frame.intrinsics);
    auto image = std::make_shared<PhImage>();
    if (!readNumbers(format, file, *image) &&
        !PhDecodeImage(file.data(), file.size(), *image))
      return false;
    if (!hasLens) {
      frame.intrinsics.width = image->width();
      frame.intrinsics.height = image->height();
    }
    frame.image = std::move(image);
    return true;
  }

private:
  static void write(const PhImage &image, std::string &format,
                    PhByteArray &out) {
    for (const Numbers &numbers : kNumbers)
      if (image.format() == numbers.format) {
        format = std::format("{} {}x{}", numbers.name, image.width(),
                             image.height());
        out.resize(image.totalBytes());
        std::memcpy(out.data(), image.data(), image.totalBytes());
        return;
      }
    const PhImage *picture = &image;
    std::shared_ptr<PhImage> converted;
    const auto convert = [&](PhPixelFormat to) {
      converted = PhImageOps::convert(*picture, to);
      picture = converted.get();
    };
    const PhPixelFormat is = image.format();
    if (image.lightCurve() ||
        (is != PhPixelFormat::R8 && is != PhPixelFormat::RGB8 &&
         is != PhPixelFormat::BGR8 && is != PhPixelFormat::RGBA8 &&
         is != PhPixelFormat::BGRA8))
      convert(PhPixelFormat::RGB8);
    if (!picture)
      return;
    bool isExact = false;
    if (phHasAlpha(picture->format())) {
      isExact = !isOpaque(*picture);
      if (!isExact)
        convert(PhPixelFormat::RGB8);
    } else if (picture->format() == PhPixelFormat::R8) {
      isExact = isFlat(*picture);
    }
    if (!picture)
      return;
    if (isExact ? PhEncodeImage(*picture, "png", out, {{"compression", 1}})
                : PhEncodeImage(*picture, "jpg", out, {{"quality", 90}}))
      format = isExact ? "png" : "jpeg";
    else
      out.clear();
  }

  static bool readNumbers(std::string_view format,
                          std::span<const uint8_t> file, PhImage &out) {
    for (const Numbers &numbers : kNumbers) {
      if (!format.starts_with(numbers.name))
        continue;
      format.remove_prefix(numbers.name.size());
      const char *end = format.data() + format.size();
      uint32_t width = 0, height = 0;
      if (!format.starts_with(' '))
        return false;
      const auto first = std::from_chars(format.data() + 1, end, width);
      if (first.ec != std::errc() || first.ptr == end || *first.ptr != 'x')
        return false;
      const auto second = std::from_chars(first.ptr + 1, end, height);
      if (second.ec != std::errc() || !width || !height ||
          width > kMostPixels || height > kMostPixels ||
          file.size() != phImageByteSize(static_cast<int>(width),
                                         static_cast<int>(height),
                                         numbers.format))
        return false;
      out = PhImage(static_cast<int>(width), static_cast<int>(height),
                    numbers.format);
      std::memcpy(out.data(), file.data(), file.size());
      return true;
    }
    return false;
  }
};

// ── PointCloud ─────────────────────────────────────────────────────────────

// sensor_msgs/PointCloud2, in the cloud's own frame. The message has no place
// for the working range, so the returns outside it, which are noise, are left
// out.
class PointCloudCodec final
    : public PhSensorRecordingCodecOf<PhPointCloudFrame> {
public:
  const char *schemaName() const override {
    return "sensor_msgs/msg/PointCloud2";
  }
  const char *schemaText() const override {
    static const std::string text = "std_msgs/Header header\n"
                                    "uint32 height\n"
                                    "uint32 width\n"
                                    "sensor_msgs/PointField[] fields\n"
                                    "bool is_bigendian\n"
                                    "uint32 point_step\n"
                                    "uint32 row_step\n"
                                    "uint8[] data\n"
                                    "bool is_dense\n" +
                                    std::string(80, '=') +
                                    "\nMSG: sensor_msgs/PointField\n"
                                    "uint8 INT8=1\n"
                                    "uint8 UINT8=2\n"
                                    "uint8 INT16=3\n"
                                    "uint8 UINT16=4\n"
                                    "uint8 INT32=5\n"
                                    "uint8 UINT32=6\n"
                                    "uint8 FLOAT32=7\n"
                                    "uint8 FLOAT64=8\n"
                                    "string name\n"
                                    "uint32 offset\n"
                                    "uint8 datatype\n"
                                    "uint32 count\n" +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  PhMatrix4f defaultToDevice() const override {
    return phSensorScannerToOptical();
  }

  bool isHeavy() const override { return true; }

protected:
  std::vector<std::byte> encode(const PhPointCloudFrame &frame,
                                const PhRosHeader &header) const override {
    static const PhPointCloud none;
    const PhPointCloud &cloud = frame.points ? *frame.points : none;
    const bool colors = cloud.hasAttribute("color");
    const bool intensities = cloud.hasAttribute("intensity");
    PhPointCloud inRange;
    const bool isCut = cut(frame, cloud, inRange);
    return phEncodePointCloud2(isCut ? inRange : cloud, header, colors,
                               intensities);
  }

  bool decode(std::span<const std::byte> data,
              PhPointCloudFrame &frame) const override {
    PhCdrReader cdr(data);
    const PhRosHeader header = phReadRosHeader(cdr);
    frame.stamp.deviceTimeNs = header.timeNs;
    const uint64_t height = cdr.read<uint32_t>();
    const uint64_t width = cdr.read<uint32_t>();
    const auto fieldCount = cdr.read<uint32_t>();
    if (!cdr.ok() || fieldCount > kMostFields)
      return false;
    std::vector<PhPointFields::Field> fields;
    uint32_t end = 0; // of the last field
    for (uint32_t i = 0; i < fieldCount; ++i) {
      PhPointFields::Field field;
      field.name = cdr.readString();
      field.offset = cdr.read<uint32_t>();
      const auto type = cdr.read<uint8_t>();
      cdr.read<uint32_t>(); // count
      if (!cdr.ok() || field.offset > kMostPixels)
        return false;
      if (type < 1 || type > 8)
        continue; // of a type there is none of
      field.type = static_cast<PhPointFields::Scalar>(type - 1);
      end = std::max(end, field.offset + PhPointFields::sizeOf(field.type));
      fields.push_back(std::move(field));
    }
    const bool isSwapped = cdr.read<uint8_t>() != 0;
    const uint64_t step = cdr.read<uint32_t>();
    const uint64_t rowStep = cdr.read<uint32_t>();
    const auto bytes = cdr.readSequence<uint8_t>();
    const auto layout = PhPointFields::layoutOf(fields);
    const uint64_t count = width * height;
    if (!cdr.ok())
      return false;
    if (count > 0 &&
        (!layout.hasPosition() || step < end || width > bytes.size() / step ||
         (height > 1 &&
          (rowStep < width * step || height - 1 > bytes.size() / rowStep)) ||
         (height - 1) * rowStep + width * step > bytes.size()))
      return false;

    PhPointFields::Builder builder(count);
    for (uint64_t y = 0; y < height; ++y)
      for (uint64_t x = 0; x < width; ++x) {
        const uint8_t *at = bytes.data() + y * rowStep + x * step;
        builder.add(
            fields, layout,
            [&](int i) {
              return PhPointFields::read(at + fields[i].offset, fields[i].type,
                                         isSwapped);
            },
            [&](int i) {
              return PhPointFields::readBits(at + fields[i].offset,
                                             fields[i].type, isSwapped);
            });
      }
    auto cloud = std::make_shared<PhPointCloud>(builder.finish());
    // What it did not say is not there, rather than white or 0.
    const bool hasColors =
        layout.packedColor >= 0 ||
        (layout.red >= 0 && layout.green >= 0 && layout.blue >= 0);
    if (!hasColors || layout.intensity < 0) {
      auto attributes = cloud->attributes();
      std::erase_if(attributes, [&](const PhPointCloud::Attribute &each) {
        return (each.name == "color" && !hasColors) ||
               (each.name == "intensity" && layout.intensity < 0);
      });
      cloud->setPointData(cloud->pointData(), cloud->pointCount(),
                          cloud->pointStride(), std::move(attributes));
    }
    cloud->setTimestampNs(
        static_cast<uint64_t>(std::max<int64_t>(header.timeNs, 0)));
    cloud->setFrameId(header.frameId);
    frame.points = std::move(cloud);
    return true;
  }

private:
  // Whether anything of `cloud` is out of range; `out` is then what is not.
  static bool cut(const PhPointCloudFrame &frame, const PhPointCloud &cloud,
                  PhPointCloud &out) {
    if (frame.minRange <= 0.0f && frame.maxRange <= 0.0f)
      return false;
    const auto isIn = [&](uint32_t i) {
      PhVector3f p;
      if (!cloud.readPosition(i, p))
        return false;
      const float distance = p.norm();
      return distance >= frame.minRange &&
             (frame.maxRange <= 0.0f || distance <= frame.maxRange);
    };
    const uint32_t count = cloud.pointCount();
    uint32_t first = 0;
    while (first < count && isIn(first))
      ++first;
    if (first == count)
      return false;
    const size_t stride = cloud.pointStride();
    PhByteArray kept;
    kept.resize(count * stride);
    std::memcpy(kept.data(), cloud.pointData().data(), first * stride);
    uint32_t in = first;
    for (uint32_t i = first + 1; i < count; ++i)
      if (isIn(i))
        std::memcpy(kept.data() + stride * in++,
                    cloud.pointData().data() + stride * i, stride);
    kept.resize(in * stride);
    out.setPointData(std::move(kept), in, cloud.pointStride(),
                     cloud.attributes());
    return true;
  }
};

} // namespace

std::vector<std::shared_ptr<const PhSensorRecordingCodec>>
phPictureSensorCodecs() {
  return {std::make_shared<CameraCodec>(), std::make_shared<PointCloudCodec>()};
}
