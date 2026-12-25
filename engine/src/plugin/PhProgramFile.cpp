#include "plugin/PhProgramFile.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winver.h>
#endif

namespace {

constexpr int kIconSizes[] = {16, 24, 32, 48, 64, 128, 256};

template <typename T> void append(std::vector<uint8_t> &out, T value) {
  for (size_t i = 0; i < sizeof(T); ++i)
    out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

uint32_t little(const std::vector<uint8_t> &bytes, size_t at, int count) {
  uint32_t value = 0;
  for (int i = 0; i < count; ++i)
    value |= static_cast<uint32_t>(bytes[at + i]) << (8 * i);
  return value;
}

// The pictures of an .ico file, as they are in it.
std::vector<PhProgramIcon> iconsOfIco(const std::vector<uint8_t> &file) {
  constexpr size_t kHeader = 6, kEntry = 16;
  std::vector<PhProgramIcon> icons;
  if (file.size() < kHeader || little(file, 0, 2) != 0 ||
      little(file, 2, 2) != 1)
    return icons;
  const size_t count = little(file, 4, 2);
  if (file.size() < kHeader + count * kEntry)
    return icons;
  for (size_t i = 0; i < count; ++i) {
    const size_t entry = kHeader + i * kEntry;
    const size_t bytes = little(file, entry + 8, 4);
    const size_t offset = little(file, entry + 12, 4);
    if (offset > file.size() || bytes > file.size() - offset)
      return {};
    PhProgramIcon icon;
    icon.size = file[entry] == 0 ? 256 : file[entry];
    icon.bytes.assign(file.begin() + static_cast<ptrdiff_t>(offset),
                      file.begin() + static_cast<ptrdiff_t>(offset + bytes));
    icons.push_back(std::move(icon));
  }
  return icons;
}

// `source` (RGBA8) fitted into the middle of a square: each pixel the average
// of what it covers, so that a large picture is still one at 16 pixels.
PhImage squareOf(const PhImage &source, int size) {
  PhImage icon(size, size, PhPixelFormat::RGBA8);
  const int width = source.width(), height = source.height();
  const double step = static_cast<double>(std::max(width, height)) / size;
  const double left = (width - step * size) / 2.0;
  const double top = (height - step * size) / 2.0;
  const auto overlap = [](int pixel, double from, double to) {
    return std::max(0.0, std::min(to, pixel + 1.0) -
                             std::max(from, static_cast<double>(pixel)));
  };
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      const double x0 = left + x * step, x1 = x0 + step;
      const double y0 = top + y * step, y1 = y0 + step;
      double color[3] = {}, alpha = 0.0;
      for (int sy = std::max(0, static_cast<int>(std::floor(y0)));
           sy < std::min<double>(height, y1); ++sy)
        for (int sx = std::max(0, static_cast<int>(std::floor(x0)));
             sx < std::min<double>(width, x1); ++sx) {
          const uint8_t *pixel =
              source.data() + (static_cast<size_t>(sy) * width + sx) * 4;
          const double weight =
              overlap(sx, x0, x1) * overlap(sy, y0, y1) * pixel[3];
          for (int c = 0; c < 3; ++c)
            color[c] += weight * pixel[c];
          alpha += weight;
        }
      uint8_t *out = icon.data() + (static_cast<size_t>(y) * size + x) * 4;
      if (alpha > 0.0)
        for (int c = 0; c < 3; ++c)
          out[c] = static_cast<uint8_t>(std::lround(color[c] / alpha));
      out[3] = static_cast<uint8_t>(
          std::clamp(std::lround(alpha / (step * step)), 0L, 255L));
    }
  return icon;
}

// Changes the bytes of a program, all of them read at once. `change` says why
// it cannot. A virus scanner may have a new program open for a moment.
std::string
rewrite(const std::string &path,
        const std::function<std::string(std::vector<uint8_t> &)> &change) {
  constexpr int kAttempts = 10;
  constexpr auto kPause = std::chrono::milliseconds(200);
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly))
    return file.errorString();
  std::vector<uint8_t> bytes = file.readAllBytes();
  file.close();
  if (std::string reason = change(bytes); !reason.empty())
    return reason;
  for (int attempt = 0; !file.open(path, PhFile::WriteOnly | PhFile::Truncate);
       ++attempt) {
    if (attempt == kAttempts)
      return file.errorString();
    std::this_thread::sleep_for(kPause);
  }
  if (!file.write(bytes.data(), bytes.size()))
    return file.errorString();
  return {};
}

#ifdef _WIN32

constexpr WORD kEnglish = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
constexpr WORD kUnicode = 1200;

// What the resources are written with; a reason on the way out.
std::string systemReason() {
  return std::format("Windows error {}", GetLastError());
}

std::vector<uint8_t> wide(const std::string &text) {
  const std::wstring words = PhFilePath::fromUtf8(text).wstring();
  std::vector<uint8_t> bytes((words.size() + 1) * sizeof(wchar_t));
  std::memcpy(bytes.data(), words.c_str(), bytes.size());
  return bytes;
}

void align(std::vector<uint8_t> &out) {
  while (out.size() % 4 != 0)
    out.push_back(0);
}

// One block of a version resource: its length, what it holds, its key, then
// the value and the blocks inside, each on a 4-byte boundary.
void versionBlock(std::vector<uint8_t> &out, const char *key, bool text,
                  const std::vector<uint8_t> &value,
                  const std::function<void()> &inside = {}) {
  align(out);
  const size_t start = out.size();
  append<uint16_t>(out, 0);
  append<uint16_t>(out,
                   static_cast<uint16_t>(text ? value.size() / sizeof(wchar_t)
                                              : value.size()));
  append<uint16_t>(out, text ? 1 : 0);
  const auto name = wide(key);
  out.insert(out.end(), name.begin(), name.end());
  align(out);
  out.insert(out.end(), value.begin(), value.end());
  if (inside)
    inside();
  const auto length = static_cast<uint16_t>(out.size() - start);
  std::memcpy(out.data() + start, &length, sizeof(length));
}

// "1.2.3" as the four numbers a version is to Windows; what is no number
// there is 0.
std::array<uint16_t, 4> versionNumbers(const std::string &version) {
  std::array<uint16_t, 4> numbers{};
  size_t at = 0;
  for (auto &number : numbers) {
    uint32_t value = 0;
    while (at < version.size() && version[at] >= '0' && version[at] <= '9')
      value = std::min<uint32_t>(value * 10 + (version[at++] - '0'), 0xFFFF);
    number = static_cast<uint16_t>(value);
    if (at >= version.size() || version[at] != '.')
      break;
    ++at;
  }
  return numbers;
}

std::vector<uint8_t> versionResource(const PhProgramLook &look,
                                     const std::string &fileName) {
  const auto numbers = versionNumbers(look.version);
  VS_FIXEDFILEINFO fixed{};
  fixed.dwSignature = VS_FFI_SIGNATURE;
  fixed.dwStrucVersion = VS_FFI_STRUCVERSION;
  fixed.dwFileVersionMS = MAKELONG(numbers[1], numbers[0]);
  fixed.dwFileVersionLS = MAKELONG(numbers[3], numbers[2]);
  fixed.dwProductVersionMS = fixed.dwFileVersionMS;
  fixed.dwProductVersionLS = fixed.dwFileVersionLS;
  fixed.dwFileFlagsMask = VS_FFI_FILEFLAGSMASK;
  fixed.dwFileOS = VOS_NT_WINDOWS32;
  fixed.dwFileType = VFT_APP;
  std::vector<uint8_t> value(sizeof(fixed));
  std::memcpy(value.data(), &fixed, sizeof(fixed));

  std::vector<uint8_t> out;
  versionBlock(out, "VS_VERSION_INFO", false, value, [&] {
    versionBlock(out, "StringFileInfo", true, {}, [&] {
      versionBlock(out, "040904B0", true, {}, [&] {
        const auto say = [&](const char *key, const std::string &text) {
          if (!text.empty())
            versionBlock(out, key, true, wide(text));
        };
        say("CompanyName", look.company);
        say("FileDescription", look.name);
        say("FileVersion", look.version);
        say("InternalName", look.name);
        say("OriginalFilename", fileName);
        say("ProductName", look.name);
        say("ProductVersion", look.version);
      });
    });
    versionBlock(out, "VarFileInfo", true, {}, [&] {
      std::vector<uint8_t> translation;
      append<uint16_t>(translation, kEnglish);
      append<uint16_t>(translation, kUnicode);
      versionBlock(out, "Translation", false, translation);
    });
  });
  return out;
}

// One attempt: the resources are written into a new file that takes the old
// one's place, which fails while a virus scanner has that open.
std::string writeResources(const std::wstring &file, const PhProgramLook &look,
                           const std::vector<uint8_t> &version) {
  const HANDLE update = BeginUpdateResourceW(file.c_str(), FALSE);
  if (!update)
    return systemReason();
  // RT_ICON and the others are of the ANSI kind in this build.
  constexpr WORD kIcon = 3, kIconGroup = 14, kVersion = 16;
  const auto put = [&](WORD type, WORD id, const std::vector<uint8_t> &it) {
    return UpdateResourceW(update, MAKEINTRESOURCEW(type), MAKEINTRESOURCEW(id),
                           kEnglish, const_cast<uint8_t *>(it.data()),
                           static_cast<DWORD>(it.size())) != FALSE;
  };
  bool fine = put(kVersion, VS_VERSION_INFO, version);
  if (!look.icon.empty()) {
    std::vector<uint8_t> group;
    append<uint16_t>(group, 0);
    append<uint16_t>(group, 1);
    append<uint16_t>(group, static_cast<uint16_t>(look.icon.size()));
    WORD id = 0;
    for (const PhProgramIcon &icon : look.icon) {
      fine = fine && put(kIcon, ++id, icon.bytes);
      const auto side = static_cast<uint8_t>(icon.size >= 256 ? 0 : icon.size);
      append<uint8_t>(group, side);
      append<uint8_t>(group, side);
      append<uint16_t>(group, 0);
      append<uint16_t>(group, 1);
      append<uint16_t>(group, 32);
      append<uint32_t>(group, static_cast<uint32_t>(icon.bytes.size()));
      append<uint16_t>(group, id);
    }
    // The runtime's own (branding/dist/windows/Program.rc.in).
    fine = fine && put(kIconGroup, 1, group);
  }
  const std::string reason = fine ? std::string() : systemReason();
  if (!EndUpdateResourceW(update, !fine) && fine)
    return systemReason();
  return reason;
}

// In the header of a program is whether Windows opens a console for it.
std::string withoutConsole(const std::string &path) {
  constexpr size_t kPeOffset = 0x3C, kSubsystem = 24 + 68;
  return rewrite(path, [](std::vector<uint8_t> &bytes) -> std::string {
    if (bytes.size() < kPeOffset + 4)
      return "it is not a program";
    const size_t header = little(bytes, kPeOffset, 4);
    if (header + kSubsystem + 2 > bytes.size() ||
        std::memcmp(bytes.data() + header, "PE\0\0", 4) != 0)
      return "it is not a program";
    bytes[header + kSubsystem] = IMAGE_SUBSYSTEM_WINDOWS_GUI;
    bytes[header + kSubsystem + 1] = 0;
    return {};
  });
}

#endif

} // namespace

std::vector<PhProgramIcon> phReadProgramIcon(const std::string &path,
                                             std::string &error) {
  const std::string name =
      PhFilePath::toUtf8(PhFilePath::resolve(path).filename());
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly)) {
    error = std::format("The icon {} could not be opened", name);
    return {};
  }
  const std::vector<uint8_t> bytes = file.readAllBytes();
  std::vector<PhProgramIcon> icons = iconsOfIco(bytes);
  if (!icons.empty())
    return icons;

  PhImage picture;
  std::shared_ptr<PhImage> pixels;
  if (PhDecodeImage(bytes.data(), bytes.size(), picture,
                    PhFilePath::toUtf8(PhFilePath::fromUtf8(name).extension())))
    pixels = PhImageOps::convert(picture, PhPixelFormat::RGBA8);
  if (!pixels || !pixels->isValid()) {
    error = std::format("The icon {} is not a picture that can be read", name);
    return {};
  }
  const int side = std::max(pixels->width(), pixels->height());
  for (const int size : kIconSizes) {
    // Not larger than it is, which adds nothing.
    if (size > side && !icons.empty())
      break;
    PhProgramIcon icon;
    icon.size = size;
    PhByteArray png;
    if (!PhEncodeImage(squareOf(*pixels, size), "png", png)) {
      error = std::format("The icon {} could not be made", name);
      return {};
    }
    icon.bytes.assign(png.data(), png.data() + png.size());
    icons.push_back(std::move(icon));
  }
  return icons;
}

std::string phDressProgram([[maybe_unused]] const std::string &file,
                           [[maybe_unused]] const PhProgramLook &look) {
#ifdef _WIN32
  const std::filesystem::path path = PhFilePath::fromUtf8(file);
  const std::vector<uint8_t> version =
      versionResource(look, PhFilePath::toUtf8(path.filename()));
  constexpr int kAttempts = 10;
  std::string reason;
  for (int attempt = 0; attempt < kAttempts; ++attempt) {
    if (attempt > 0)
      Sleep(200);
    reason = writeResources(path.wstring(), look, version);
    if (reason.empty())
      return withoutConsole(file);
  }
  return reason;
#else
  return {};
#endif
}

std::string phPutKeyInProgram(const std::string &file, const PhPackKey &key) {
  const auto mask = PhPackKey::make();
  const auto noise = PhPackKey::make();
  if (!mask || !noise)
    return "there are no random numbers";
  PhProgramKeySlot filled;
  std::copy_n(noise->bytes.begin(), std::size(filled.mark), filled.mark);
  for (size_t i = 0; i < key.bytes.size(); ++i) {
    filled.mask[i] = mask->bytes[i];
    filled.key[i] = static_cast<uint8_t>(key.bytes[i] ^ mask->bytes[i]);
  }
  static_assert(sizeof(PhProgramKeySlot) == 80);
  std::string reason =
      rewrite(file, [&](std::vector<uint8_t> &bytes) -> std::string {
        const PhProgramKeySlot empty;
        const auto *from = reinterpret_cast<const uint8_t *>(&empty);
        const auto slot =
            std::search(bytes.begin(), bytes.end(), from, from + sizeof(empty));
        if (slot == bytes.end())
          return "it has no place for a key";
        std::memcpy(&*slot, &filled, sizeof(filled));
        return {};
      });
#ifdef __APPLE__
  // What was changed no longer fits the signature the linker gave it, and
  // macOS ends such a program as it starts.
  if (reason.empty()) {
    PhProcess codesign;
    if (!codesign.start("/usr/bin/codesign", {"--force", "--sign", "-", file}))
      return "codesign did not start";
    codesign.closeStdin();
    for (std::string line; codesign.readLine(line);)
      ;
    if (codesign.wait() != 0)
      return "codesign could not sign it";
  }
#endif
  return reason;
}
