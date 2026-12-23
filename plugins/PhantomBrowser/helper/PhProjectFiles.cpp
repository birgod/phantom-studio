#include "PhProjectFiles.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <system_error>

#include "../src/PhBrowserSurface.hpp"
#include "include/cef_parser.h"

namespace fs = std::filesystem;

namespace {

struct Page {
  fs::path root;
  std::map<fs::path, fs::file_time_type> given;
};

std::mutex pagesMutex;
std::map<int, Page> pages;

fs::path pathOf(const std::string &utf8) {
  return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

// One file, or the part of it that was asked for: a video is read piece by
// piece, and cannot be moved about in without.
class FileHandler : public CefResourceHandler {
public:
  explicit FileHandler(std::optional<fs::path> file) : _path(std::move(file)) {}

  bool Open(CefRefPtr<CefRequest> request, bool &handled,
            CefRefPtr<CefCallback>) override {
    handled = true;
    if (!_path)
      return true;
    _file.open(*_path, std::ios::binary | std::ios::ate);
    if (!_file)
      return true;
    _size = static_cast<int64_t>(_file.tellg());
    _status = 200;
    _left = _size;
    int64_t first = 0;
    const std::string range = request->GetHeaderByName("Range").ToString();
    if (!range.empty()) {
      if (const auto part = PhProjectFiles::parseRange(range, _size)) {
        _status = 206;
        first = part->first;
        _left = part->last - part->first + 1;
        _part = "bytes " + std::to_string(part->first) + "-" +
                std::to_string(part->last) + "/" + std::to_string(_size);
      } else {
        _status = 416;
        _left = 0;
        _part = "bytes */" + std::to_string(_size);
      }
    }
    _file.seekg(first);
    return true;
  }

  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t &length,
                          CefString &) override {
    response->SetStatus(_status);
    if (_status == 404) {
      response->SetMimeType("text/plain");
      length = 0;
      return;
    }
    std::string extension;
    if (const auto dot = _path->extension().u8string(); dot.size() > 1)
      extension.assign(dot.begin() + 1, dot.end());
    std::string type = CefGetMimeType(extension).ToString();
    if (type.empty())
      type =
          extension == "mjs" ? "text/javascript" : "application/octet-stream";
    response->SetMimeType(type);
    if (type.starts_with("text/") || type.ends_with("json") ||
        type.ends_with("javascript"))
      response->SetCharset("utf-8");
    response->SetHeaderByName("Accept-Ranges", "bytes", true);
    // They are being worked on.
    response->SetHeaderByName("Cache-Control", "no-store", true);
    if (!_part.empty())
      response->SetHeaderByName("Content-Range", _part, true);
    length = _left;
  }

  // To where the range begins, which is where Open() has it already.
  bool Skip(int64_t wanted, int64_t &skipped,
            CefRefPtr<CefResourceSkipCallback>) override {
    skipped = wanted;
    return true;
  }

  bool Read(void *out, int wanted, int &got,
            CefRefPtr<CefResourceReadCallback>) override {
    got = 0;
    const int64_t count = std::min<int64_t>(wanted, _left);
    if (count <= 0)
      return false;
    _file.read(static_cast<char *>(out), count);
    got = static_cast<int>(_file.gcount());
    _left -= got;
    return got > 0;
  }

  void Cancel() override {}

private:
  std::optional<fs::path> _path;
  std::ifstream _file;
  int _status = 404;
  int64_t _size = 0;
  int64_t _left = 0;
  std::string _part;

  IMPLEMENT_REFCOUNTING(FileHandler);
};

class Factory : public CefSchemeHandlerFactory {
public:
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame>, const CefString &,
                                       CefRefPtr<CefRequest> request) override {
    std::optional<fs::path> file;
    // Only for a page of the project: one from the internet has no business
    // with its files, not even to find out which there are.
    const bool ours =
        browser && (request->GetResourceType() == RT_MAIN_FRAME ||
                    browser->GetMainFrame()->GetURL().ToString().starts_with(
                        kPhBrowserSite));
    if (ours) {
      std::lock_guard lock(pagesMutex);
      const auto page = pages.find(browser->GetIdentifier());
      if (page != pages.end() && !page->second.root.empty()) {
        file = PhProjectFiles::find(page->second.root,
                                    request->GetURL().ToString());
        std::error_code error;
        if (file)
          page->second.given[*file] = fs::last_write_time(*file, error);
      }
    }
    return new FileHandler(std::move(file));
  }

private:
  IMPLEMENT_REFCOUNTING(Factory);
};

} // namespace

CefRefPtr<CefSchemeHandlerFactory> PhProjectFiles::factory() {
  return new Factory;
}

void PhProjectFiles::setRoot(int browserId, const fs::path &root) {
  std::lock_guard lock(pagesMutex);
  pages[browserId] = Page{root, {}};
}

void PhProjectFiles::forget(int browserId) {
  std::lock_guard lock(pagesMutex);
  pages.erase(browserId);
}

bool PhProjectFiles::changed(int browserId) {
  std::lock_guard lock(pagesMutex);
  const auto page = pages.find(browserId);
  if (page == pages.end())
    return false;
  for (const auto &[file, time] : page->second.given) {
    std::error_code error;
    const auto now = fs::last_write_time(file, error);
    // Gone for a moment is how many editors save.
    if (!error && now != time) {
      page->second.given.clear();
      return true;
    }
  }
  return false;
}

std::optional<fs::path> PhProjectFiles::find(const fs::path &root,
                                             const std::string &url) {
  CefURLParts parts;
  if (!CefParseURL(url, parts))
    return std::nullopt;
  std::string path =
      CefURIDecode(CefString(&parts.path), true,
                   static_cast<cef_uri_unescape_rule_t>(
                       UU_SPACES | UU_PATH_SEPARATORS |
                       UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS))
          .ToString();
  path.erase(0, path.find_first_not_of('/'));
  if (path.empty() || path.ends_with('/'))
    path += "index.html";

  std::error_code error;
  const fs::path base = fs::weakly_canonical(root, error);
  if (error)
    return std::nullopt;
  const fs::path file = fs::weakly_canonical(base / pathOf(path), error);
  if (error || !fs::is_regular_file(file, error))
    return std::nullopt;
  // Links and .. followed, it still has to be in the folder.
  const auto [end, unused] =
      std::mismatch(base.begin(), base.end(), file.begin(), file.end());
  if (end != base.end())
    return std::nullopt;
  return file;
}

std::optional<PhProjectFiles::Range>
PhProjectFiles::parseRange(const std::string &header, int64_t size) {
  constexpr std::string_view kUnit = "bytes=";
  if (!header.starts_with(kUnit) || size <= 0)
    return std::nullopt;
  const char *at = header.data() + kUnit.size();
  const char *end = header.data() + header.size();
  Range range{0, size - 1};
  if (at != end && *at == '-') { // the last so many
    int64_t count = 0;
    if (std::from_chars(at + 1, end, count).ec != std::errc{} || count <= 0)
      return std::nullopt;
    range.first = std::max<int64_t>(0, size - count);
    return range;
  }
  const auto first = std::from_chars(at, end, range.first);
  if (first.ec != std::errc{} || first.ptr == end || *first.ptr != '-' ||
      range.first < 0 || range.first >= size)
    return std::nullopt;
  int64_t last = 0;
  if (std::from_chars(first.ptr + 1, end, last).ec == std::errc{}) {
    if (last < range.first)
      return std::nullopt;
    range.last = std::min(last, size - 1);
  }
  return range;
}
