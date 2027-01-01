#pragma once

#include "codec/movie/PhMovieCodec.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

// Where each thing is in the pictures of a movie, as what learns to find things
// reads it: a file in the form of the COCO data set, a category for each name
// and a box for each thing in each picture. What is behind another has the box
// of what is seen of it.
class PH_API PhThingBoxes {
public:
  // One more picture, `file` its name. A point is a thing's where it is that
  // for at least half of the frame.
  void add(const std::string &file, int64_t frame, int width, int height,
           const PhMoviePasses &passes);
  // Why not; empty when it is written.
  std::string write(const std::filesystem::path &file) const;

  // Beside the movie or the pictures: "Room_boxes.json".
  static std::filesystem::path fileFor(const std::filesystem::path &movie);

private:
  std::map<std::string, int> _categories;
  PhArchive _images = PhArchive::array();
  PhArchive _boxes = PhArchive::array();
};
