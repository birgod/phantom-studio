#include "codec/image/PhPictureStore.hpp"

#include "codec/image/PhCookedPicture.hpp"
#include "core/PhFingerprint.hpp"
#include "os/PhDiskCache.hpp"

#include <format>

namespace {

const PhDiskCache &cache() {
  // ⚠️ Another number once phCompressPicture makes others of a picture, a codec
  // reads other pixels from a file, or PhCookedPicture writes another way.
  static const PhDiskCache kept("cache://pictures/v1", uintmax_t{4} << 30);
  return kept;
}

std::string keyOf(PhFingerprint print, size_t size, PhPictureUse use) {
  // A cooked picture names its format by number: with one more before these, it
  // is another picture.
  print.add(static_cast<uint32_t>(PhPixelFormat::BC7_RGBA));
  return std::format("{:016x}-{:x}-{}", print.value(), size,
                     static_cast<int>(use));
}

} // namespace

std::string phPictureKey(const void *file, size_t size, PhPictureUse use) {
  PhFingerprint print;
  print.add(file, size);
  return keyOf(print, size, use);
}

std::string phPictureKey(const PhImage &pixels, PhPictureUse use) {
  PhFingerprint print;
  print.add(static_cast<uint32_t>(pixels.format()));
  print.add(pixels.width());
  print.add(pixels.height());
  print.add(pixels.data(), pixels.totalBytes());
  return keyOf(print, pixels.totalBytes(), use);
}

std::shared_ptr<PhImage> phReadKeptPicture(const std::string &key) {
  const auto bytes = cache().read(key);
  return bytes ? phReadCookedPicture(
                     reinterpret_cast<const uint8_t *>(bytes->data()),
                     bytes->size())
               : nullptr;
}

void phKeepPicture(const std::string &key, const PhImage &picture) {
  const auto bytes = phWriteCookedPicture(picture);
  cache().keep(key,
               {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
}
