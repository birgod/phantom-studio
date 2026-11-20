#include "codec/pointcloud/impl/PhPcdCodec.hpp"

#include "codec/pointcloud/impl/PhPointFields.hpp"
#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "os/PhAtomicFile.hpp"
#include "reflection/PhReflection.hpp"

#include <bit>
#include <cstring>
#include <optional>
#include <string_view>

using namespace PhPointFields;

namespace {

enum class Data { Ascii, Binary, Compressed };

struct Header {
  std::vector<Field> fields;
  // Values per field; only the first is read, the rest are stepped over.
  std::vector<uint32_t> counts;
  size_t points = 0;
  Data data = Data::Ascii;
  size_t bodyStart = 0;

  uint32_t recordSize() const {
    uint32_t size = 0;
    for (size_t i = 0; i < fields.size(); ++i)
      size += sizeOf(fields[i].type) * counts[i];
    return size;
  }
};

std::optional<Scalar> scalarOf(char type, int size) {
  switch (type) {
  case 'I':
    return size == 1   ? std::optional(Scalar::Int8)
           : size == 2 ? std::optional(Scalar::Int16)
           : size == 4 ? std::optional(Scalar::Int32)
                       : std::nullopt;
  case 'U':
    return size == 1   ? std::optional(Scalar::UInt8)
           : size == 2 ? std::optional(Scalar::UInt16)
           : size == 4 ? std::optional(Scalar::UInt32)
                       : std::nullopt;
  case 'F':
    return size == 4   ? std::optional(Scalar::Float32)
           : size == 8 ? std::optional(Scalar::Float64)
                       : std::nullopt;
  default:
    return std::nullopt;
  }
}

size_t number(std::string_view word) {
  double value = 0;
  PhString::parseDouble(word, value);
  return value > 0 ? static_cast<size_t>(value) : 0;
}

bool parseHeader(std::string_view text, Header &header, std::string &error) {
  std::vector<std::string_view> names, sizes, types, counts;
  size_t width = 0, height = 1;
  bool hasPoints = false;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string_view::npos)
      end = text.size();
    const std::string_view line = PhString::trim(text.substr(at, end - at));
    at = std::min(end + 1, text.size());
    std::vector<std::string_view> words = PhString::split(line, ' ');
    if (words.empty() || words[0].starts_with('#'))
      continue;
    const std::string_view key = words[0];
    words.erase(words.begin());
    if (key == "FIELDS")
      names = words;
    else if (key == "SIZE")
      sizes = words;
    else if (key == "TYPE")
      types = words;
    else if (key == "COUNT")
      counts = words;
    else if (key == "WIDTH" && !words.empty())
      width = number(words[0]);
    else if (key == "HEIGHT" && !words.empty())
      height = number(words[0]);
    else if (key == "POINTS" && !words.empty()) {
      header.points = number(words[0]);
      hasPoints = true;
    } else if (key == "DATA" && !words.empty()) {
      if (words[0] == "ascii")
        header.data = Data::Ascii;
      else if (words[0] == "binary")
        header.data = Data::Binary;
      else if (words[0] == "binary_compressed")
        header.data = Data::Compressed;
      else {
        error = "unknown DATA " + std::string(words[0]);
        return false;
      }
      header.bodyStart = at;
      break;
    }
  }
  if (header.bodyStart == 0) {
    error = "no DATA line";
    return false;
  }
  if (names.empty() || sizes.size() != names.size() ||
      types.size() != names.size()) {
    error = "FIELDS, SIZE and TYPE do not match";
    return false;
  }
  if (!hasPoints)
    header.points = width * height;
  for (size_t i = 0; i < names.size(); ++i) {
    const auto type = scalarOf(types[i].empty() ? '?' : types[i][0],
                               static_cast<int>(number(sizes[i])));
    if (!type) {
      error = "unsupported field type for " + std::string(names[i]);
      return false;
    }
    header.fields.push_back({std::string(names[i]), *type, 0});
    header.counts.push_back(
        i < counts.size() ? std::max<uint32_t>(1, number(counts[i])) : 1);
  }
  uint32_t offset = 0;
  for (size_t i = 0; i < header.fields.size(); ++i) {
    header.fields[i].offset = offset;
    offset += sizeOf(header.fields[i].type) * header.counts[i];
  }
  return true;
}

// LZF as PCL writes it (liblzf's format).
bool lzfDecompress(const uint8_t *in, size_t inSize, uint8_t *out,
                   size_t outSize) {
  const uint8_t *ip = in;
  const uint8_t *inEnd = in + inSize;
  uint8_t *op = out;
  uint8_t *outEnd = out + outSize;
  while (ip < inEnd) {
    size_t ctrl = *ip++;
    if (ctrl < 32) {
      const size_t length = ctrl + 1;
      if (op + length > outEnd || ip + length > inEnd)
        return false;
      std::memcpy(op, ip, length);
      op += length;
      ip += length;
    } else {
      size_t length = ctrl >> 5;
      if (length == 7) {
        if (ip >= inEnd)
          return false;
        length += *ip++;
      }
      if (ip >= inEnd)
        return false;
      const size_t back = ((ctrl & 0x1f) << 8) + *ip++ + 1;
      length += 2;
      if (back > static_cast<size_t>(op - out) || op + length > outEnd)
        return false;
      // Byte by byte: the run may overlap what it writes.
      const uint8_t *ref = op - back;
      for (size_t i = 0; i < length; ++i)
        *op++ = *ref++;
    }
  }
  return op == outEnd;
}

bool decodeBinary(const Header &header, const uint8_t *body, size_t size,
                  bool fieldMajor, PhPointCloud &out, std::string &error) {
  const uint32_t record = header.recordSize();
  if (static_cast<size_t>(record) * header.points > size) {
    error = "the file is shorter than its points";
    return false;
  }
  const Layout layout = layoutOf(header.fields);
  if (!layout.hasPosition()) {
    error = "no x, y, z";
    return false;
  }
  const bool swap = std::endian::native == std::endian::big;
  // Field-major (binary_compressed): each field's values follow one another.
  auto at = [&](size_t point, int i) {
    const Field &field = header.fields[i];
    if (!fieldMajor)
      return body + point * record + field.offset;
    const size_t step = sizeOf(field.type) * header.counts[i];
    return body + header.points * field.offset + point * step;
  };
  Builder builder(header.points);
  for (size_t point = 0; point < header.points; ++point)
    builder.add(
        header.fields, layout,
        [&](int i) { return read(at(point, i), header.fields[i].type, swap); },
        [&](int i) {
          return readBits(at(point, i), header.fields[i].type, swap);
        });
  out = builder.finish();
  return true;
}

bool decodeAscii(const Header &header, std::string_view body, PhPointCloud &out,
                 std::string &error) {
  const Layout layout = layoutOf(header.fields);
  if (!layout.hasPosition()) {
    error = "no x, y, z";
    return false;
  }
  Words words(body);
  std::vector<double> values(header.fields.size());
  Builder builder(header.points);
  for (size_t point = 0; point < header.points; ++point) {
    for (size_t i = 0; i < header.fields.size(); ++i)
      for (uint32_t n = 0; n < header.counts[i]; ++n) {
        double value = 0;
        if (!words.nextNumber(value)) {
          error = "the text ends before its points";
          return false;
        }
        if (n == 0)
          values[i] = value;
      }
    builder.add(
        header.fields, layout, [&](int i) { return values[i]; },
        [&](int i) { return textBits(values[i], header.fields[i].type); });
  }
  out = builder.finish();
  return true;
}

} // namespace

bool PhPcdCodec::canDecode(const char *ext) const {
  return ext && std::string_view(ext) == "pcd";
}

bool PhPcdCodec::decode(const std::string &filepath, PhPointCloud &out,
                        const PhPointCloudCodecParams &) const {
  std::string error;
  const std::vector<uint8_t> bytes = readFile(filepath, error);
  const std::string_view text(reinterpret_cast<const char *>(bytes.data()),
                              bytes.size());
  Header header;
  bool ok = !bytes.empty() && parseHeader(text, header, error);
  if (ok) {
    const uint8_t *body = bytes.data() + header.bodyStart;
    const size_t size = bytes.size() - header.bodyStart;
    switch (header.data) {
    case Data::Ascii:
      ok = decodeAscii(header, text.substr(header.bodyStart), out, error);
      break;
    case Data::Binary:
      ok = decodeBinary(header, body, size, false, out, error);
      break;
    case Data::Compressed: {
      uint32_t packed = 0, unpacked = 0;
      ok = size >= 8;
      if (ok) {
        std::memcpy(&packed, body, 4);
        std::memcpy(&unpacked, body + 4, 4);
        ok = packed <= size - 8;
      }
      std::vector<uint8_t> fields(unpacked);
      if (ok)
        ok = lzfDecompress(body + 8, packed, fields.data(), fields.size());
      if (!ok)
        error = "the compressed points do not unpack";
      else
        ok = decodeBinary(header, fields.data(), fields.size(), true, out,
                          error);
      break;
    }
    }
  }
  if (!ok)
    PH_LOG_WARN("Cannot read {}: {}", filepath, error);
  return ok;
}

bool PhPcdCodec::canEncode(const char *ext) const { return canDecode(ext); }

bool PhPcdCodec::encode(const std::string &filepath, const PhPointCloud &cloud,
                        const PhPointCloudCodecParams &) const {
  static_assert(std::endian::native == std::endian::little,
                "the body is written in this machine's byte order");
  const uint32_t count = cloud.getPointCount();
  std::string file = "# .PCD v0.7 - Point Cloud Data file format\n"
                     "VERSION 0.7\nFIELDS x y z rgba intensity\n"
                     "SIZE 4 4 4 4 4\nTYPE F F F U F\nCOUNT 1 1 1 1 1\n"
                     "WIDTH " +
                     std::to_string(count) +
                     "\nHEIGHT 1\nVIEWPOINT 0 0 0 1 0 0 0\nPOINTS " +
                     std::to_string(count) + "\nDATA binary\n";
  const size_t bodyStart = file.size();
  constexpr size_t record = 20;
  file.resize(bodyStart + count * record);
  char *body = file.data() + bodyStart;
  for (uint32_t i = 0; i < count; ++i) {
    PhVector3f position;
    PhColor color = PhColor::White;
    float intensity = 0.0f;
    cloud.readPosition(i, position);
    cloud.readColor(i, color);
    cloud.readIntensity(i, intensity);
    // PCL's packed colour is 0xAARRGGBB as a number.
    const uint32_t rgba = (uint32_t(PhColor::floatToByte(color.a)) << 24) |
                          (uint32_t(PhColor::floatToByte(color.r)) << 16) |
                          (uint32_t(PhColor::floatToByte(color.g)) << 8) |
                          uint32_t(PhColor::floatToByte(color.b));
    char *at = body + i * record;
    std::memcpy(at, position.data(), 12);
    std::memcpy(at + 12, &rgba, 4);
    std::memcpy(at + 16, &intensity, 4);
  }
  return phWriteFileAtomically(filepath, file);
}

PH_REGISTRATION {
  PhType<PhPcdCodec>("PcdCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhPointCloudCodecInterface>();
}
