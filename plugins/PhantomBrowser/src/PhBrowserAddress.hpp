#pragma once

#include <filesystem>
#include <string>
#include <string_view>

// Where a page is, from what a person writes for it: an address, with or
// without its https://, or an HTML file -- of the project (assets://,
// project://) or anywhere.
struct PhBrowserAddress {
  // What the browser loads; empty when there is nothing to.
  std::string url;
  // For a file: the folder its page may see.
  std::filesystem::path root;
  // Why there is nothing to load, when something was written.
  std::string why;

  static PhBrowserAddress of(std::string_view written);
};
