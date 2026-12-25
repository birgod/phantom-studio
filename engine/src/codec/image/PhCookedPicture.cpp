#include "codec/image/PhCookedPicture.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <type_traits>
#include <utility>

namespace {

constexpr std::array<char, 8> kMagic{'P', 'H', 'C', 'P', 'I', 'C', '0', '1'};
constexpr int kLargestSide = 1 << 16;
constexpr uint32_t kMostLevels = 17;

// All of it is written and read as it is in memory.
struct Header {
  std::array<char, 8> magic = kMagic;
  uint32_t format = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t levels = 0; // with the picture itself
  uint32_t primaries = 0;
  uint32_t transfer = 0;
};
static_assert(std::is_trivially_copyable_v<Header>);

} // namespace

std::vector<uint8_t> phWriteCookedPicture(const PhImage &picture) {
  Header header;
  header.format = static_cast<uint32_t>(picture.format());
  header.width = static_cast<uint32_t>(picture.width());
  header.height = static_cast<uint32_t>(picture.height());
  header.levels = static_cast<uint32_t>(picture.mipmaps().size() + 1);
  header.primaries = static_cast<uint32_t>(picture.colorSpace().primaries);
  header.transfer = static_cast<uint32_t>(picture.colorSpace().transfer);
  std::vector<uint8_t> bytes(sizeof(header));
  std::memcpy(bytes.data(), &header, sizeof(header));
  const auto add = [&](const PhImage &level) {
    bytes.insert(bytes.end(), level.data(), level.data() + level.totalBytes());
  };
  add(picture);
  for (const auto &level : picture.mipmaps())
    add(*level);
  return bytes;
}

bool phIsCookedPicture(const uint8_t *data, size_t size) {
  return data && size >= sizeof(Header) &&
         std::memcmp(data, kMagic.data(), kMagic.size()) == 0;
}

std::shared_ptr<PhImage> phReadCookedPicture(const uint8_t *data, size_t size) {
  if (!phIsCookedPicture(data, size))
    return nullptr;
  Header header;
  std::memcpy(&header, data, sizeof(header));
  if (header.format > static_cast<uint32_t>(PhPixelFormat::BC7_RGBA) ||
      header.width == 0 || header.width > kLargestSide || header.height == 0 ||
      header.height > kLargestSide || header.levels == 0 ||
      header.levels > kMostLevels)
    return nullptr;
  const auto format = static_cast<PhPixelFormat>(header.format);
  const PhColorSpace space{static_cast<PhColorPrimaries>(header.primaries),
                           static_cast<PhColorTransfer>(header.transfer)};
  size_t at = sizeof(header);
  std::shared_ptr<PhImage> picture;
  std::vector<std::shared_ptr<const PhImage>> mipmaps;
  for (uint32_t level = 0; level < header.levels; ++level) {
    const int width = std::max(1, static_cast<int>(header.width >> level));
    const int height = std::max(1, static_cast<int>(header.height >> level));
    const size_t bytes = phImageByteSize(width, height, format);
    if (bytes == 0 || bytes > size - at)
      return nullptr;
    auto image = std::make_shared<PhImage>(PhByteArray(data + at, bytes), width,
                                           height, format);
    if (!image->isValid())
      return nullptr;
    image->setColorSpace(space);
    at += bytes;
    if (level == 0)
      picture = std::move(image);
    else
      mipmaps.push_back(std::move(image));
  }
  if (at != size)
    return nullptr;
  picture->setMipmaps(std::move(mipmaps));
  return picture;
}
