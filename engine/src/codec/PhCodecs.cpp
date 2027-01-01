#include "codec/PhCodecs.hpp"

#include "codec/image/PhCookedPicture.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhString.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <vector>

namespace {

struct CodecRegistries {
  std::mutex mutex;
  std::vector<PhCodecRegistryBase *> all;
};

// Never destroyed: a registry made before this one (a function-local static
// reached first) unregisters itself here at exit, after this would be gone.
CodecRegistries &codecRegistries() {
  static auto *registries = new CodecRegistries;
  return *registries;
}

} // namespace

PhCodecRegistryBase::PhCodecRegistryBase() {
  auto &registries = codecRegistries();
  const std::lock_guard lock(registries.mutex);
  registries.all.push_back(this);
}

PhCodecRegistryBase::~PhCodecRegistryBase() {
  auto &registries = codecRegistries();
  const std::lock_guard lock(registries.mutex);
  std::erase(registries.all, this);
}

PhCodecRegistry<PhImageCodecInterface> &PhImageCodecs() {
  static PhCodecRegistry<PhImageCodecInterface> registry("ImageCodecInterface");
  return registry;
}

PhCodecRegistry<Ph3dCodecInterface> &Ph3dCodecs() {
  static PhCodecRegistry<Ph3dCodecInterface> registry("Ph3dCodecInterface");
  return registry;
}

PhCodecRegistry<PhPointCloudCodecInterface> &PhPointCloudCodecs() {
  static PhCodecRegistry<PhPointCloudCodecInterface> registry(
      "PointCloudCodecInterface");
  return registry;
}

PhCodecRegistry<PhSplatCodecInterface> &PhSplatCodecs() {
  static PhCodecRegistry<PhSplatCodecInterface> registry("SplatCodecInterface");
  return registry;
}

PhCodecRegistry<PhVolumeCodecInterface> &PhVolumeCodecs() {
  static PhCodecRegistry<PhVolumeCodecInterface> registry(
      "VolumeCodecInterface");
  return registry;
}

PhSplatCodecInterface *PhSplatCodecFor(const std::string &path) {
  std::string ext = std::filesystem::path(path).extension().string();
  if (!ext.empty() && ext.front() == '.')
    ext.erase(ext.begin());
  std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
    return PhString::toAsciiLower(c);
  });
  // A PLY's header names its properties within its first few kilobytes.
  std::string head(4096, '\0');
  std::ifstream in(PhFilePath::resolve(path), std::ios::binary);
  in.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(std::max<std::streamsize>(in.gcount(), 0)));
  return PhSplatCodecs().findIf([&](const PhSplatCodecInterface &codec) {
    return codec.canDecode(ext, head);
  });
}

PhCodecRegistry<PhVideoCodecInterface> &PhVideoCodecs() {
  static PhCodecRegistry<PhVideoCodecInterface> registry("VideoCodecInterface");
  return registry;
}

PhCodecRegistry<PhAudioCodecInterface> &PhAudioCodecs() {
  static PhCodecRegistry<PhAudioCodecInterface> registry("AudioCodecInterface");
  return registry;
}

PhCodecRegistry<PhDocumentCodecInterface> &PhDocumentCodecs() {
  static PhCodecRegistry<PhDocumentCodecInterface> registry(
      "DocumentCodecInterface");
  return registry;
}

PhCodecRegistry<PhMovieCodecInterface> &PhMovieCodecs() {
  static PhCodecRegistry<PhMovieCodecInterface> registry("MovieCodecInterface");
  return registry;
}

PhCodecRegistry<PhColorLutCodecInterface> &PhColorLutCodecs() {
  static PhCodecRegistry<PhColorLutCodecInterface> registry(
      "ColorLutCodecInterface");
  return registry;
}

namespace {
std::string extensionKey(std::string_view extension) {
  if (extension.starts_with('.'))
    extension.remove_prefix(1);
  std::string key(extension);
  key = PhString::toLower(key);
  return key;
}
} // namespace

Ph3dCodecInterface *Ph3dCodecForExtension(std::string_view extension) {
  const std::string key = extensionKey(extension);
  return Ph3dCodecs().findIf([&key](const Ph3dCodecInterface &codec) {
    return std::ranges::find(codec.extensions(), key) !=
           codec.extensions().end();
  });
}

PhMovieCodecInterface *PhMovieCodecFor(std::string_view extension) {
  const std::string key = extensionKey(extension);
  return PhMovieCodecs().findIf([&key](const PhMovieCodecInterface &codec) {
    return std::ranges::find(codec.extensions(), key) !=
           codec.extensions().end();
  });
}

PhAudioCodecInterface *PhAudioCodecFor(const uint8_t *header, size_t headerSize,
                                       std::string_view extension) {
  const std::string key = extensionKey(extension);
  const char *ext = key.empty() ? nullptr : key.c_str();
  headerSize = std::min<size_t>(header ? headerSize : 0, 16);
  return PhAudioCodecs().findIf([&](const PhAudioCodecInterface &codec) {
    return codec.canDecode(header, headerSize, ext);
  });
}

bool PhDecodeAudio(const uint8_t *data, size_t size, PhAudioDecodeResult &out,
                   std::string_view extension, std::string *error) {
  out = {};
  auto *codec = PhAudioCodecFor(data, size, extension);
  if (!codec) {
    if (error)
      *error = "no audio codec reads this format";
    return false;
  }
  return codec->decode(data, size, out, error);
}

bool PhEncodeAudio(const PhAudioEncodeInput &in, std::string_view extension,
                   PhByteArray &out) {
  const std::string key = extensionKey(extension);
  auto *codec = PhAudioCodecs().findIf(
      [&](const PhAudioCodecInterface &c) { return c.canEncode(key.c_str()); });
  return codec && codec->encode(in, out);
}

namespace {
std::string pathExtension(const std::string &path) {
  const auto dot = path.find_last_of('.');
  const auto slash = path.find_last_of("/\\");
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
    return {};
  return extensionKey(std::string_view(path).substr(dot));
}
} // namespace

bool PhDecodeImage(const uint8_t *data, size_t size, PhImage &out,
                   std::string_view extension,
                   const PhImageDecodeParams &params) {
  if (!data || size == 0)
    return false;
  // Under the name its file had, in an exported project.
  if (phIsCookedPicture(data, size)) {
    auto picture = phReadCookedPicture(data, size);
    if (!picture)
      return false;
    out = std::move(*picture);
    return true;
  }
  const std::string ext = extensionKey(extension);
  auto *codec = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(data, std::min<size_t>(size, 16),
                       ext.empty() ? nullptr : ext.c_str());
  });
  PhImageDecodeResult result;
  if (!codec || !codec->decode(data, size, result, params))
    return false;

  PhPixelFormat format = result.format;
  if (format == PhPixelFormat::Unknown) {
    switch (result.channels) {
    case 1:
      format = PhPixelFormat::R8;
      break;
    case 3:
      format = PhPixelFormat::RGB8;
      break;
    case 4:
      format = PhPixelFormat::RGBA8;
      break;
    default:
      return false;
    }
  }
  PhImage image(std::move(result.data), result.width, result.height, format);
  if (!image.isValid())
    return false;
  image.setColorSpace(result.colorSpace);
  out = std::move(image);
  return true;
}

bool PhEncodeImage(const PhImage &image, std::string_view extension,
                   PhByteArray &out, const PhImageEncodeParams &params) {
  // Encoders take 8-bit channels in RGB order.
  const PhPixelFormat format = image.format();
  if (format == PhPixelFormat::BGR8 || format == PhPixelFormat::BGRA8) {
    const auto ordered = PhImageOps::convert(
        image, format == PhPixelFormat::BGR8 ? PhPixelFormat::RGB8
                                             : PhPixelFormat::RGBA8);
    return ordered && PhEncodeImage(*ordered, extension, out, params);
  }
  const int channels = phChannelCount(format);
  if (!image.isValid() || phBytesPerChannel(format) != 1 ||
      (channels != 1 && channels != 3 && channels != 4))
    return false;

  const std::string ext = extensionKey(extension);
  auto *codec = PhImageCodecs().findIf(
      [&](const PhImageCodecInterface &c) { return c.canEncode(ext.c_str()); });
  if (!codec)
    return false;
  PhImageEncodeInput in;
  in.data = image.data();
  in.width = image.width();
  in.height = image.height();
  in.channels = channels;
  return codec->encode(in, out, params);
}

bool PhReadImage(const std::string &path, PhImage &out,
                 const PhImageDecodeParams &params) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly))
    return false;
  const auto bytes = file.readAllBytes();
  return PhDecodeImage(bytes.data(), bytes.size(), out, pathExtension(path),
                       params);
}

bool PhWriteImage(const std::string &path, const PhImage &image,
                  const PhImageEncodeParams &params) {
  PhByteArray encoded;
  if (!PhEncodeImage(image, pathExtension(path), encoded, params))
    return false;
  PhFile file(path);
  return file.open(PhFile::WriteOnly) &&
         file.write(encoded.data(), encoded.size());
}

bool PhReadPointCloud(const std::string &path, PhPointCloud &out,
                      std::string *error) {
  const std::string ext = pathExtension(path);
  auto *codec =
      PhPointCloudCodecs().findIf([&](const PhPointCloudCodecInterface &c) {
        return c.canDecode(ext.empty() ? nullptr : ext.c_str());
      });
  if (!codec) {
    if (error)
      *error = "no point cloud codec reads '" + ext + "'";
    return false;
  }
  if (!codec->decode(PhFilePath::resolveString(path), out)) {
    if (error)
      *error = "could not read " + path;
    return false;
  }
  return true;
}

bool PhWritePointCloud(const std::string &path, const PhPointCloud &cloud,
                       std::string *error) {
  const std::string ext = pathExtension(path);
  auto *codec =
      PhPointCloudCodecs().findIf([&](const PhPointCloudCodecInterface &c) {
        return c.canEncode(ext.empty() ? nullptr : ext.c_str());
      });
  if (!codec) {
    if (error)
      *error = "no point cloud codec writes '" + ext + "'";
    return false;
  }
  const std::filesystem::path file = PhFilePath::resolve(path);
  if (file.has_parent_path()) {
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
  }
  if (!codec->encode(file.string(), cloud)) {
    if (error)
      *error = "could not write " + path;
    return false;
  }
  return true;
}

PhVolumeCodecInterface *PhVolumeCodecFor(const std::string &path) {
  const std::string key = pathExtension(path);
  return PhVolumeCodecs().findIf([&key](const PhVolumeCodecInterface &codec) {
    return std::ranges::find(codec.extensions(), key) !=
           codec.extensions().end();
  });
}

bool PhDecodeDocument(const uint8_t *data, size_t size, PhDocumentText &out,
                      std::string_view extension, std::string *error) {
  const std::string ext = extensionKey(extension);
  auto *codec =
      PhDocumentCodecs().findIf([&](const PhDocumentCodecInterface &c) {
        return c.canDecode(data, std::min<size_t>(size, 16),
                           ext.empty() ? nullptr : ext.c_str());
      });
  if (!codec) {
    if (error)
      *error = ext.empty() ? "not a kind of document read here"
                           : "no document codec reads '" + ext + "'";
    return false;
  }
  return codec->decode(data, size, out, error);
}

bool PhReadDocument(const std::string &path, PhDocumentText &out,
                    std::string *error) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly)) {
    if (error)
      *error = "could not open " + path;
    return false;
  }
  const auto bytes = file.readAllBytes();
  return PhDecodeDocument(bytes.data(), bytes.size(), out, pathExtension(path),
                          error);
}

PhColorLutCodecInterface *PhDecodeColorLut(const uint8_t *data, size_t size,
                                           PhColorLut &out,
                                           std::string_view extension,
                                           std::string *error) {
  const std::string ext = extensionKey(extension);
  std::string reasons;
  auto *codec =
      PhColorLutCodecs().findIf([&](const PhColorLutCodecInterface &each) {
        if (std::ranges::find(each.extensions(), ext) ==
            each.extensions().end())
          return false;
        std::string reason;
        if (data && size > 0 && each.decode(data, size, ext, out, reason))
          return true;
        if (!reason.empty())
          reasons += (reasons.empty() ? "" : "; ") + reason;
        return false;
      });
  if (!codec && error) {
    if (!reasons.empty())
      *error = std::move(reasons);
    else if (!data || size == 0)
      *error = "the file is empty";
    else
      *error = "no lookup table codec reads '" + ext + "'";
  }
  return codec;
}

std::vector<std::string> PhCodecExtensions(std::string_view interfaceName) {
  std::vector<std::string> extensions;
  if (interfaceName == "Ph3dCodecInterface")
    for (const auto &codec : Ph3dCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  else if (interfaceName == "ImageCodecInterface")
    for (const auto &codec : PhImageCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  else if (interfaceName == "AudioCodecInterface")
    for (const auto &codec : PhAudioCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  else if (interfaceName == "DocumentCodecInterface")
    for (const auto &codec : PhDocumentCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  else if (interfaceName == "MovieCodecInterface")
    for (const auto &codec : PhMovieCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  else if (interfaceName == "VolumeCodecInterface")
    for (const auto &codec : PhVolumeCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  else if (interfaceName == "ColorLutCodecInterface")
    for (const auto &codec : PhColorLutCodecs().all())
      extensions.insert(extensions.end(), codec->extensions().begin(),
                        codec->extensions().end());
  std::ranges::sort(extensions);
  const auto [first, last] = std::ranges::unique(extensions);
  extensions.erase(first, last);
  return extensions;
}

std::string PhCodecPatterns(std::string_view interfaceName) {
  std::string patterns;
  for (const std::string &extension : PhCodecExtensions(interfaceName)) {
    if (!patterns.empty())
      patterns += ' ';
    patterns += "*." + extension;
  }
  return patterns;
}

void PhRefreshCodecs() {
  std::vector<PhCodecRegistryBase *> all;
  {
    auto &registries = codecRegistries();
    const std::lock_guard lock(registries.mutex);
    all = registries.all;
  }
  for (PhCodecRegistryBase *registry : all)
    registry->refresh();
}
