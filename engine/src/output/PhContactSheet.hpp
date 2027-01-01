#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// A picture of a contact sheet, and what is written under it.
struct PhContactPicture {
  std::shared_ptr<PhImage> image; // null: there is none, and its place is dark
  std::string title;
  std::vector<std::string> lines;
};

// Many pictures on one, each with its words under it: `across` of them in a
// row, or for 0 as suits their number. They are all shown as large as each
// other, and smaller the more there are. Null when there are none.
PH_API std::shared_ptr<PhImage>
phContactSheet(const std::vector<PhContactPicture> &pictures, int across = 0);
