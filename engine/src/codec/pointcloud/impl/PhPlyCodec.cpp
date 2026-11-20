#include "codec/pointcloud/impl/PhPlyCodec.hpp"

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

enum class Format { Ascii, BinaryLittle, BinaryBig };

struct Property {
  Field field;
  bool list = false;
  Scalar countType = Scalar::UInt8;
};

struct Element {
  std::string name;
  size_t count = 0;
  std::vector<Property> properties;

  bool hasLists() const {
    return std::ranges::any_of(properties,
                               [](const Property &p) { return p.list; });
  }
};

struct Header {
  Format format = Format::Ascii;
  std::vector<Element> elements;
  size_t bodyStart = 0;
};

std::optional<Scalar> scalarNamed(std::string_view name) {
  if (name == "char" || name == "int8")
    return Scalar::Int8;
  if (name == "uchar" || name == "uint8")
    return Scalar::UInt8;
  if (name == "short" || name == "int16")
    return Scalar::Int16;
  if (name == "ushort" || name == "uint16")
    return Scalar::UInt16;
  if (name == "int" || name == "int32")
    return Scalar::Int32;
  if (name == "uint" || name == "uint32")
    return Scalar::UInt32;
  if (name == "float" || name == "float32")
    return Scalar::Float32;
  if (name == "double" || name == "float64")
    return Scalar::Float64;
  return std::nullopt;
}

bool parseHeader(std::string_view text, Header &header, std::string &error) {
  size_t at = 0;
  bool first = true;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string_view::npos) {
      error = "no end_header";
      return false;
    }
    const std::string_view line = PhString::trim(text.substr(at, end - at));
    at = end + 1;
    if (first) {
      if (line != "ply") {
        error = "not a PLY file";
        return false;
      }
      first = false;
      continue;
    }
    std::vector<std::string_view> words = PhString::split(line, ' ');
    if (words.empty() || words[0] == "comment" || words[0] == "obj_info")
      continue;
    if (words[0] == "end_header") {
      header.bodyStart = at;
      return true;
    }
    if (words[0] == "format" && words.size() >= 2) {
      if (words[1] == "ascii")
        header.format = Format::Ascii;
      else if (words[1] == "binary_little_endian")
        header.format = Format::BinaryLittle;
      else if (words[1] == "binary_big_endian")
        header.format = Format::BinaryBig;
      else {
        error = "unknown format " + std::string(words[1]);
        return false;
      }
    } else if (words[0] == "element" && words.size() >= 3) {
      Element element;
      element.name = words[1];
      double count = 0;
      PhString::parseDouble(words[2], count);
      element.count = static_cast<size_t>(count);
      header.elements.push_back(std::move(element));
    } else if (words[0] == "property" && !header.elements.empty()) {
      Property property;
      if (words.size() >= 5 && words[1] == "list") {
        const auto count = scalarNamed(words[2]);
        const auto item = scalarNamed(words[3]);
        if (!count || !item) {
          error = "unknown property type";
          return false;
        }
        property.list = true;
        property.countType = *count;
        property.field = {std::string(words[4]), *item, 0};
      } else if (words.size() >= 3) {
        const auto type = scalarNamed(words[1]);
        if (!type) {
          error = "unknown property type " + std::string(words[1]);
          return false;
        }
        property.field = {std::string(words[2]), *type, 0};
      } else {
        continue;
      }
      header.elements.back().properties.push_back(std::move(property));
    }
  }
  error = "no end_header";
  return false;
}

// The scalar fields of an element in record order, with their offsets when no
// list comes before them.
std::vector<Field> scalarFields(const Element &element) {
  std::vector<Field> fields;
  uint32_t offset = 0;
  for (const Property &property : element.properties) {
    if (property.list)
      continue;
    Field field = property.field;
    field.offset = offset;
    offset += sizeOf(field.type);
    fields.push_back(std::move(field));
  }
  return fields;
}

bool decodeBinary(const Header &header, const uint8_t *data, size_t size,
                  PhPointCloud &out, std::string &error) {
  const bool swap = (header.format == Format::BinaryBig) !=
                    (std::endian::native == std::endian::big);
  const uint8_t *at = data + header.bodyStart;
  const uint8_t *end = data + size;
  for (const Element &element : header.elements) {
    const bool isVertex = element.name == "vertex";
    std::vector<Field> fields = scalarFields(element);
    const Layout layout = layoutOf(fields);
    if (isVertex && !layout.hasPosition()) {
      error = "the vertices have no x, y, z";
      return false;
    }
    Builder builder(isVertex ? element.count : 0);
    std::vector<const uint8_t *> where(fields.size());
    for (size_t record = 0; record < element.count; ++record) {
      size_t scalar = 0;
      for (const Property &property : element.properties) {
        if (property.list) {
          if (at + sizeOf(property.countType) > end)
            break;
          const auto count =
              static_cast<size_t>(read(at, property.countType, swap));
          at +=
              sizeOf(property.countType) + count * sizeOf(property.field.type);
        } else {
          where[scalar++] = at;
          at += sizeOf(property.field.type);
        }
      }
      if (at > end) {
        error = "the file ends inside element " + element.name;
        return false;
      }
      if (isVertex)
        builder.add(
            fields, layout,
            [&](int i) { return read(where[i], fields[i].type, swap); },
            [&](int i) { return readBits(where[i], fields[i].type, swap); });
    }
    if (isVertex) {
      out = builder.finish();
      return true;
    }
  }
  error = "no vertex element";
  return false;
}

bool decodeAscii(const Header &header, const uint8_t *data, size_t size,
                 PhPointCloud &out, std::string &error) {
  Words words(std::string_view(reinterpret_cast<const char *>(data), size)
                  .substr(header.bodyStart));
  for (const Element &element : header.elements) {
    const bool isVertex = element.name == "vertex";
    const std::vector<Field> fields = scalarFields(element);
    const Layout layout = layoutOf(fields);
    if (isVertex && !layout.hasPosition()) {
      error = "the vertices have no x, y, z";
      return false;
    }
    Builder builder(isVertex ? element.count : 0);
    std::vector<double> values(fields.size());
    for (size_t record = 0; record < element.count; ++record) {
      size_t scalar = 0;
      for (const Property &property : element.properties) {
        double value = 0;
        if (!words.nextNumber(value)) {
          error = "the text ends inside element " + element.name;
          return false;
        }
        if (property.list) {
          for (auto n = static_cast<size_t>(value); n > 0; --n)
            if (!words.nextNumber(value)) {
              error = "the text ends inside element " + element.name;
              return false;
            }
        } else {
          values[scalar++] = value;
        }
      }
      if (isVertex)
        builder.add(
            fields, layout, [&](int i) { return values[i]; },
            [&](int i) { return textBits(values[i], fields[i].type); });
    }
    if (isVertex) {
      out = builder.finish();
      return true;
    }
  }
  error = "no vertex element";
  return false;
}

} // namespace

bool PhPlyCodec::canDecode(const char *ext) const {
  return ext && std::string_view(ext) == "ply";
}

bool PhPlyCodec::decode(const std::string &filepath, PhPointCloud &out,
                        const PhPointCloudCodecParams &) const {
  std::string error;
  const std::vector<uint8_t> bytes = readFile(filepath, error);
  Header header;
  const std::string_view text(reinterpret_cast<const char *>(bytes.data()),
                              bytes.size());
  bool ok = !bytes.empty() && parseHeader(text, header, error);
  if (ok)
    ok = header.format == Format::Ascii
             ? decodeAscii(header, bytes.data(), bytes.size(), out, error)
             : decodeBinary(header, bytes.data(), bytes.size(), out, error);
  if (!ok)
    PH_LOG_WARN("Cannot read {}: {}", filepath, error);
  return ok;
}

bool PhPlyCodec::canEncode(const char *ext) const { return canDecode(ext); }

bool PhPlyCodec::encode(const std::string &filepath, const PhPointCloud &cloud,
                        const PhPointCloudCodecParams &) const {
  static_assert(std::endian::native == std::endian::little,
                "the body is the points' bytes as they are");
  const uint32_t count = cloud.getPointCount();
  std::string file = "ply\nformat binary_little_endian 1.0\n"
                     "element vertex " +
                     std::to_string(count) +
                     "\nproperty float x\nproperty float y\nproperty float z\n"
                     "property uchar red\nproperty uchar green\n"
                     "property uchar blue\nproperty uchar alpha\n"
                     "property float intensity\nend_header\n";
  const size_t bodyStart = file.size();
  file.resize(bodyStart + count * sizeof(PhPointCloud::PackedPoint));
  char *body = file.data() + bodyStart;
  if (cloud.isPacked()) {
    std::memcpy(body, cloud.getPointData().data(),
                count * sizeof(PhPointCloud::PackedPoint));
  } else {
    for (uint32_t i = 0; i < count; ++i) {
      PhPointCloud::PackedPoint point;
      PhColor color = PhColor::White;
      cloud.readPosition(i, point.position);
      cloud.readColor(i, color);
      cloud.readIntensity(i, point.intensity);
      point.color[0] = PhColor::floatToByte(color.r);
      point.color[1] = PhColor::floatToByte(color.g);
      point.color[2] = PhColor::floatToByte(color.b);
      point.color[3] = PhColor::floatToByte(color.a);
      std::memcpy(body + i * sizeof(point), &point, sizeof(point));
    }
  }
  return phWriteFileAtomically(filepath, file);
}

PH_REGISTRATION {
  PhType<PhPlyCodec>("PlyCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhPointCloudCodecInterface>();
}
