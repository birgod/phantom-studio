#pragma once

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "include/cef_scheme.h"

// The pages of a project, given to the browser as a site of their own rather
// than as file:// -- which lets a page load neither a module script nor data
// beside it.
//
// A page sees one folder, and nothing that is not in it. What it was given is
// remembered, so that it can be loaded anew when one of the files changes.
class PhProjectFiles {
public:
  static CefRefPtr<CefSchemeHandlerFactory> factory();

  // The folder a browser's page is in; none lets it see nothing.
  static void setRoot(int browserId, const std::filesystem::path &root);
  static void forget(int browserId);

  // Whether a file the page was given has changed since. Starts over when it
  // says so.
  static bool changed(int browserId);

  // The file an address of the site names, if it is in the folder.
  static std::optional<std::filesystem::path>
  find(const std::filesystem::path &root, const std::string &url);

  // "bytes=a-b" of a file of `size` bytes, as first and last; nothing when it
  // asks for none of them.
  struct Range {
    int64_t first = 0;
    int64_t last = 0;
  };
  static std::optional<Range> parseRange(const std::string &header,
                                         int64_t size);
};
