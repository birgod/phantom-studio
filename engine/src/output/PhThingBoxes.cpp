#include "output/PhThingBoxes.hpp"

#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <limits>
#include <vector>

void PhThingBoxes::add(const std::string &file, int64_t frame, int width,
                       int height, const PhMoviePasses &passes) {
  const auto image = static_cast<int64_t>(_images.size()) + 1;
  _images.push(PhArchive::object({{"id", image},
                                  {"file_name", file},
                                  {"frame", frame},
                                  {"width", width},
                                  {"height", height}}));
  if (!passes.shares || !passes.names)
    return;
  struct Box {
    int left = std::numeric_limits<int>::max();
    int top = std::numeric_limits<int>::max();
    int right = 0;
    int bottom = 0;
    int64_t area = 0;
  };
  std::vector<Box> boxes(passes.names->size());
  const PhMoviePasses::Share *shares = passes.shares;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x, shares += PhMoviePasses::MostThings)
      for (int i = 0; i < PhMoviePasses::MostThings; ++i) {
        const auto &[thing, samples] = shares[i];
        // The longest there comes first.
        if (thing == 0 || thing > boxes.size() || samples * 2 < passes.samples)
          break;
        Box &box = boxes[thing - 1];
        box.left = std::min(box.left, x);
        box.top = std::min(box.top, y);
        box.right = std::max(box.right, x + 1);
        box.bottom = std::max(box.bottom, y + 1);
        ++box.area;
      }
  for (size_t i = 0; i < boxes.size(); ++i) {
    const Box &box = boxes[i];
    if (box.area == 0)
      continue;
    const int category =
        _categories
            .try_emplace((*passes.names)[i],
                         static_cast<int>(_categories.size()) + 1)
            .first->second;
    _boxes.push(PhArchive::object(
        {{"id", static_cast<int64_t>(_boxes.size()) + 1},
         {"image_id", image},
         {"category_id", category},
         {"bbox", PhArchive::array({box.left, box.top, box.right - box.left,
                                    box.bottom - box.top})},
         {"area", box.area},
         {"iscrowd", 0}}));
  }
}

std::string PhThingBoxes::write(const std::filesystem::path &file) const {
  std::vector<const std::pair<const std::string, int> *> byNumber;
  for (const auto &category : _categories)
    byNumber.push_back(&category);
  std::ranges::sort(byNumber, {},
                    [](const auto *each) { return each->second; });
  PhArchive categories = PhArchive::array();
  for (const auto *category : byNumber)
    categories.push(PhArchive::object(
        {{"id", category->second}, {"name", category->first}}));
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out << PhArchive::object({{"images", _images},
                            {"annotations", _boxes},
                            {"categories", std::move(categories)}})
             .toJson();
  out.close();
  return out.fail() ? "could not write " + PhFilePath::toUtf8(file) : "";
}

std::filesystem::path
PhThingBoxes::fileFor(const std::filesystem::path &movie) {
  std::string name = PhFilePath::toUtf8(movie.filename());
  if (const size_t digits = name.find('#'); digits != std::string::npos) {
    name.resize(digits);
    name.resize(name.find_last_not_of("._-") + 1);
  } else
    name = PhFilePath::toUtf8(movie.stem());
  return movie.parent_path() / PhFilePath::fromUtf8(name + "_boxes.json");
}
