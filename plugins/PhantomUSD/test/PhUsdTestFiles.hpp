#pragma once

#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// A folder of its own for the files a test writes, gone with it.
class PhUsdTestFiles {
public:
  PhUsdTestFiles()
      : _root(std::filesystem::temp_directory_path() /
              ("ph-usd-test-" + std::to_string(std::chrono::steady_clock::now()
                                                   .time_since_epoch()
                                                   .count()))) {
    std::filesystem::create_directories(_root);
  }
  ~PhUsdTestFiles() {
    std::error_code error;
    std::filesystem::remove_all(_root, error);
  }
  PhUsdTestFiles(const PhUsdTestFiles &) = delete;
  PhUsdTestFiles &operator=(const PhUsdTestFiles &) = delete;

  const std::filesystem::path &root() const { return _root; }

  // `text` without the first line every .usda starts with.
  std::string usda(const std::string &name, const std::string &text) {
    const auto path = _root / name;
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << "#usda 1.0\n" << text;
    return path.generic_string();
  }

  // One pixel of these channels.
  std::string png(const std::string &name, std::vector<uint8_t> pixel) {
    const auto path = _root / name;
    std::filesystem::create_directories(path.parent_path());
    const PhPixelFormat format = pixel.size() == 1   ? PhPixelFormat::R8
                                 : pixel.size() == 3 ? PhPixelFormat::RGB8
                                                     : PhPixelFormat::RGBA8;
    const PhImage image(PhByteArray(pixel.data(), pixel.size()), 1, 1, format);
    return PhWriteImage(path.string(), image) ? path.generic_string() : "";
  }

private:
  std::filesystem::path _root;
};
