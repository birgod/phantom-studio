#include "PhBrowserAddress.hpp"

#include <core/PhString.hpp>
#include <os/PhFilePath.hpp>
#include "PhBrowserSurface.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace fs = std::filesystem;

namespace {

std::string lower(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  });
  return out;
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() && PhString::isAsciiSpace(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && PhString::isAsciiSpace(text.back()))
    text.remove_suffix(1);
  return text;
}

std::string encodedPath(std::string_view path) {
  constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (const char c : path) {
    if (PhString::isAsciiAlnum(c) ||
        std::string_view("/-_.~").find(c) != std::string_view::npos) {
      out += c;
    } else {
      const auto byte = static_cast<unsigned char>(c);
      out += {'%', kHex[byte >> 4], kHex[byte & 15]};
    }
  }
  return out;
}

// Whether `path` is in `folder`, both as they really are.
bool isWithin(const fs::path &path, const fs::path &folder) {
  return !folder.empty() &&
         std::ranges::mismatch(folder, path).in1 == folder.end();
}

PhBrowserAddress ofFile(std::string_view written, std::string_view suffix) {
  std::error_code error;
  const fs::path file =
      fs::weakly_canonical(PhFilePath::resolve(written), error);
  if (error || !fs::is_regular_file(file, error))
    return {.why = "There is no file " + std::string(written) + "."};
  // As much as the project's own pages may want of each other: a script or a
  // font several of them share is often in a folder beside theirs.
  fs::path root = fs::weakly_canonical(PhFilePath::assetsRoot(), error);
  if (error || !isWithin(file, root))
    root = file.parent_path();
  // With the slashes of an address, whatever the system's are.
  const std::u8string path = file.lexically_relative(root).generic_u8string();
  return {.url = kPhBrowserSite +
                 encodedPath({reinterpret_cast<const char *>(path.data()),
                              path.size()}) +
                 std::string(suffix),
          .root = root};
}

// One on this machine or on the network beside it, which rarely has a
// certificate: "localhost:3000", "192.168.0.5/panel".
bool isNearby(std::string_view address) {
  const std::string host =
      lower(address.substr(0, address.find_first_of(":/?#")));
  return host == "localhost" || host.ends_with(".local") ||
         (!host.empty() && std::ranges::all_of(host, [](char c) {
           return c == '.' || PhString::isAsciiDigit(c);
         }));
}

// "show.html", "show.html/": no site is called that, so a file was meant.
bool isNamedAsPage(std::string_view path) {
  const std::string first = lower(path.substr(0, path.find('/')));
  return first.ends_with(".html") || first.ends_with(".htm");
}

} // namespace

PhBrowserAddress PhBrowserAddress::of(std::string_view written) {
  written = trimmed(written);
  if (written.empty())
    return {};

  const std::string low = lower(written);
  for (const std::string_view scheme :
       {"http://", "https://", "data:", "about:"})
    if (low.starts_with(scheme))
      return {.url = std::string(written)};

  // What a page is asked for with: page.html?room=2#start. A file whose name
  // has one of the two is still found.
  const auto isFile = [](std::string_view path) {
    std::error_code error;
    return fs::is_regular_file(PhFilePath::resolve(path), error);
  };
  std::string_view path = written;
  std::string_view suffix;
  if (const auto at = written.find_first_of("?#");
      at != std::string_view::npos && !isFile(written)) {
    path = written.substr(0, at);
    suffix = written.substr(at);
  }
  if (low.starts_with("file://"))
    return ofFile(path.substr(7), suffix);
  if (PhFilePath::hasVirtualPrefix(path) ||
      PhFilePath::fromUtf8(path).is_absolute() || isFile(path))
    return ofFile(path, suffix);
  // As it is called in the assets, without the assets:// before it.
  if (const std::string asset = "assets://" + std::string(path); isFile(asset))
    return ofFile(asset, suffix);
  if (isNamedAsPage(path))
    return ofFile(path, suffix);

  if (low.find("://") != std::string::npos)
    return {.why = "It opens http and https addresses, and HTML files."};
  if (written.find(' ') != std::string_view::npos)
    return {.why = "That is neither an address nor a file."};
  return {.url = (isNearby(written) ? "http://" : "https://") +
                 std::string(written)};
}
