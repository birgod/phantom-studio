#include "codec/splat/impl/PhSplatCodecs.hpp"

#include "codec/pointcloud/impl/PhPointFields.hpp"
#include "core/PhString.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <optional>

using namespace PhPointFields;

namespace {

// The spherical harmonics' constant term: colour = 0.5 + kC0 * f_dc.
constexpr float kC0 = 0.28209479177387814f;

bool readFile(const std::string &path, std::string &bytes, std::string &error) {
  std::ifstream in(PhFilePath::resolve(path), std::ios::binary);
  if (!in) {
    error = "Cannot open " + path + ".";
    return false;
  }
  bytes.assign(std::istreambuf_iterator<char>(in), {});
  return true;
}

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

float sigmoid(float x) { return 1.0f / (1.0f + std::exp(-x)); }

void writeFloat(std::string &out, float value) {
  char bytes[4];
  std::memcpy(bytes, &value, 4);
  out.append(bytes, 4);
}

} // namespace

bool PhSplatPlyCodec::canDecode(std::string_view ext,
                                std::string_view head) const {
  // A PLY of splats names its spherical harmonics in its header.
  return ext == "ply" && head.starts_with("ply") &&
         head.find("f_dc_0") != std::string_view::npos;
}

bool PhSplatPlyCodec::decode(const std::string &path, PhGaussianSplats &out,
                             std::string &error) const {
  std::string bytes;
  if (!readFile(path, bytes, error))
    return false;
  const size_t headerEnd = bytes.find("end_header\n");
  if (headerEnd == std::string::npos) {
    error = "Not a PLY: no end_header.";
    return false;
  }
  // The vertex element's properties; another element before it is not one
  // a splat file has.
  std::vector<Field> fields;
  size_t count = 0;
  uint32_t stride = 0;
  bool inVertex = false, binary = false;
  for (const auto line :
       PhString::split(std::string_view(bytes).substr(0, headerEnd), '\n')) {
    const auto words = PhString::split(PhString::trim(line), ' ');
    if (words.empty())
      continue;
    if (words[0] == "format") {
      binary = words.size() > 1 && words[1] == "binary_little_endian";
    } else if (words[0] == "element") {
      inVertex = words.size() > 2 && words[1] == "vertex";
      if (inVertex)
        count = std::stoull(std::string(words[2]));
      else if (count == 0) {
        error = "The PLY has another element before its splats.";
        return false;
      }
    } else if (words[0] == "property" && inVertex) {
      const auto type = words.size() > 2 ? scalarNamed(words[1]) : std::nullopt;
      if (!type) {
        error = "A splat PLY's properties are plain numbers, not lists.";
        return false;
      }
      fields.push_back({std::string(words[2]), *type, stride});
      stride += sizeOf(*type);
    }
  }
  if (!binary) {
    error = "Only binary little endian splat PLYs are read.";
    return false;
  }
  const size_t body = headerEnd + std::strlen("end_header\n");
  if (bytes.size() < body + count * stride) {
    error = "The PLY ends before its splats do.";
    return false;
  }
  std::map<std::string, const Field *, std::less<>> named;
  for (const Field &field : fields)
    named[field.name] = &field;
  for (const char *needed :
       {"x", "y", "z", "f_dc_0", "f_dc_1", "f_dc_2", "opacity", "scale_0",
        "scale_1", "scale_2", "rot_0", "rot_1", "rot_2", "rot_3"})
    if (!named.contains(needed)) {
      error = std::format("The splat PLY has no {}.", needed);
      return false;
    }
  int rest = 0;
  while (named.contains(std::format("f_rest_{}", rest)))
    ++rest;
  // Coefficients a channel: 3, 8 or 15 are degrees 1 to 3.
  int degree = 0;
  for (int d = 1; d <= 3; ++d)
    if (rest == 3 * PhGaussianSplats::restCoefficients(d))
      degree = d;
  const int perChannel = PhGaussianSplats::restCoefficients(degree);
  std::vector<const Field *> restFields(3 * perChannel);
  for (int i = 0; i < 3 * perChannel; ++i)
    restFields[i] = named.at(std::format("f_rest_{}", i));

  const auto *data = reinterpret_cast<const uint8_t *>(bytes.data() + body);
  const auto at = [&](const uint8_t *record, const char *name) {
    const Field *field = named.at(name);
    return static_cast<float>(read(record + field->offset, field->type, false));
  };
  out.splats.resize(count);
  out.shDegree = degree;
  out.sh.assign(count * perChannel * 3, 0.0f);
  for (size_t i = 0; i < count; ++i) {
    const uint8_t *record = data + i * stride;
    PhGaussianSplat &splat = out.splats[i];
    splat.position =
        PhVector3f(at(record, "x"), at(record, "y"), at(record, "z"));
    splat.scale = PhVector3f(std::exp(at(record, "scale_0")),
                             std::exp(at(record, "scale_1")),
                             std::exp(at(record, "scale_2")));
    splat.rotation = PhQuaternionf(at(record, "rot_0"), at(record, "rot_1"),
                                   at(record, "rot_2"), at(record, "rot_3"))
                         .normalized();
    splat.color = PhColor(
        0.5f + kC0 * at(record, "f_dc_0"), 0.5f + kC0 * at(record, "f_dc_1"),
        0.5f + kC0 * at(record, "f_dc_2"), sigmoid(at(record, "opacity")));
    // f_rest is channel by channel; kept coefficient by coefficient.
    float *sh = out.sh.data() + i * perChannel * 3;
    for (int c = 0; c < 3; ++c)
      for (int k = 0; k < perChannel; ++k) {
        const Field *field = restFields[c * perChannel + k];
        sh[k * 3 + c] = static_cast<float>(
            read(record + field->offset, field->type, false));
      }
  }
  out.mirrorDepth();
  return true;
}

bool PhSplatPlyCodec::canEncode(std::string_view ext) const {
  return ext == "ply";
}

bool PhSplatPlyCodec::encode(const std::string &path,
                             const PhGaussianSplats &splats,
                             std::string &error) const {
  // Back into the file's right-handed axes: mirroring is its own inverse.
  PhGaussianSplats file = splats;
  file.mirrorDepth();
  const int perChannel = PhGaussianSplats::restCoefficients(file.shDegree);
  std::string out = std::format("ply\nformat binary_little_endian 1.0\n"
                                "element vertex {}\n",
                                file.size());
  for (const char *name :
       {"x", "y", "z", "nx", "ny", "nz", "f_dc_0", "f_dc_1", "f_dc_2"})
    out += std::format("property float {}\n", name);
  for (int i = 0; i < 3 * perChannel; ++i)
    out += std::format("property float f_rest_{}\n", i);
  for (const char *name : {"opacity", "scale_0", "scale_1", "scale_2", "rot_0",
                           "rot_1", "rot_2", "rot_3"})
    out += std::format("property float {}\n", name);
  out += "end_header\n";
  for (size_t i = 0; i < file.size(); ++i) {
    const PhGaussianSplat &splat = file.splats[i];
    for (const float v :
         {splat.position.x(), splat.position.y(), splat.position.z(), 0.0f,
          0.0f, 0.0f, (splat.color.r - 0.5f) / kC0,
          (splat.color.g - 0.5f) / kC0, (splat.color.b - 0.5f) / kC0})
      writeFloat(out, v);
    const float *sh = file.sh.data() + i * perChannel * 3;
    for (int c = 0; c < 3; ++c)
      for (int k = 0; k < perChannel; ++k)
        writeFloat(out, sh[k * 3 + c]);
    const float a = std::clamp(splat.color.a, 1e-6f, 1.0f - 1e-6f);
    writeFloat(out, std::log(a / (1.0f - a)));
    for (int axis = 0; axis < 3; ++axis)
      writeFloat(out, std::log(std::max(splat.scale[axis], 1e-12f)));
    for (const float v : {splat.rotation.w(), splat.rotation.x(),
                          splat.rotation.y(), splat.rotation.z()})
      writeFloat(out, v);
  }
  if (!phWriteFileAtomically(path, out)) {
    error = "Cannot write " + path + ".";
    return false;
  }
  return true;
}

bool PhSplatFileCodec::canDecode(std::string_view ext, std::string_view) const {
  return ext == "splat";
}

bool PhSplatFileCodec::decode(const std::string &path, PhGaussianSplats &out,
                              std::string &error) const {
  std::string bytes;
  if (!readFile(path, bytes, error))
    return false;
  if (bytes.size() % 32 != 0) {
    error = "A .splat is 32 bytes a splat; this one is not.";
    return false;
  }
  const size_t count = bytes.size() / 32;
  out.splats.resize(count);
  out.shDegree = 0;
  out.sh.clear();
  for (size_t i = 0; i < count; ++i) {
    const char *record = bytes.data() + i * 32;
    float f[6];
    std::memcpy(f, record, sizeof(f));
    const auto *u = reinterpret_cast<const uint8_t *>(record + 24);
    PhGaussianSplat &splat = out.splats[i];
    splat.position = PhVector3f(f[0], f[1], f[2]);
    splat.scale = PhVector3f(f[3], f[4], f[5]);
    splat.color =
        PhColor(u[0] / 255.0f, u[1] / 255.0f, u[2] / 255.0f, u[3] / 255.0f);
    splat.rotation = PhQuaternionf((u[4] - 128) / 128.0f, (u[5] - 128) / 128.0f,
                                   (u[6] - 128) / 128.0f, (u[7] - 128) / 128.0f)
                         .normalized();
  }
  out.mirrorDepth();
  return true;
}

bool PhSplatFileCodec::canEncode(std::string_view ext) const {
  return ext == "splat";
}

bool PhSplatFileCodec::encode(const std::string &path,
                              const PhGaussianSplats &splats,
                              std::string &error) const {
  PhGaussianSplats file;
  file.splats = splats.splats;
  file.mirrorDepth();
  std::string out(file.size() * 32, '\0');
  const auto byte = [](float v) {
    return static_cast<uint8_t>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
  };
  const auto turn = [](float v) {
    return static_cast<uint8_t>(
        std::clamp(std::lround(v * 128.0f + 128.0f), 0L, 255L));
  };
  for (size_t i = 0; i < file.size(); ++i) {
    const PhGaussianSplat &splat = file.splats[i];
    char *record = out.data() + i * 32;
    const float f[6] = {splat.position.x(), splat.position.y(),
                        splat.position.z(), splat.scale.x(),
                        splat.scale.y(),    splat.scale.z()};
    std::memcpy(record, f, sizeof(f));
    const PhQuaternionf q = splat.rotation.normalized();
    const uint8_t u[8] = {byte(splat.color.r), byte(splat.color.g),
                          byte(splat.color.b), byte(splat.color.a),
                          turn(q.w()),         turn(q.x()),
                          turn(q.y()),         turn(q.z())};
    std::memcpy(record + 24, u, sizeof(u));
  }
  if (!phWriteFileAtomically(path, out)) {
    error = "Cannot write " + path + ".";
    return false;
  }
  return true;
}

PH_REGISTRATION {
  PhType<PhSplatPlyCodec>("SplatPlyCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhSplatCodecInterface>();
  PhType<PhSplatFileCodec>("SplatFileCodec")
      .module("Codec")
      .constructor<>()
      .base_class<PhSplatCodecInterface>();
}
