#include "codec/movie/impl/PhProResCodec.hpp"

#include "codec/movie/impl/PhProResEncoder.hpp"
#include "codec/movie/impl/PhQuickTimeFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <cstring>

namespace {
namespace fs = std::filesystem;

class ProResWriter : public PhMovieWriter {
public:
  explicit ProResWriter(const PhMovieFormat &format)
      : _format(format), _encoder(format),
        _pixels(static_cast<size_t>(format.width) *
                static_cast<size_t>(format.height) * 4) {}

  bool open(const fs::path &path) {
    _name = PhFilePath::toUtf8(path);
    return check(_file.open(
        path, _format,
        _format.alpha ? PhQuickTimeFile::Pictures{"ap4h", "ProRes 4444"}
                      : PhQuickTimeFile::Pictures{"apch", "ProRes 422 HQ"}));
  }
  bool writeFrame(const uint8_t *pixels) override {
    std::memcpy(_pixels.data(), pixels, _pixels.size() * sizeof(uint16_t));
    return check(_file.writePicture(_encoder.encode(_pixels.data())));
  }
  bool writeSound(const float *samples, int frames) override {
    return check(_file.writeSound(samples, frames));
  }
  bool finish() override { return check(_file.close()); }
  std::string error() const override { return _error; }

private:
  bool check(bool isWritten) {
    if (!isWritten && _error.empty())
      _error = "cannot write " + _name;
    return _error.empty();
  }

  const PhMovieFormat _format;
  PhProResEncoder _encoder;
  PhQuickTimeFile _file;
  std::vector<uint16_t> _pixels;
  std::string _name;
  std::string _error;
};
} // namespace

const std::vector<std::string> &PhProResCodec::extensions() const {
  static const std::vector<std::string> kExtensions{"mov"};
  return kExtensions;
}

bool PhProResCodec::accept(const fs::path &, PhMovieFormat &format,
                           std::string &error) const {
  if (format.color.isHdr() && format.alpha) {
    error = "a see-through .mov is SDR; .exr holds light brighter than white";
    return false;
  }
  if (format.width > 0xffff || format.height > 0xffff) {
    error = "the picture is too large for a .mov";
    return false;
  }
  format.halfFloats = true;
  return true;
}

std::unique_ptr<PhMovieWriter>
PhProResCodec::create(const fs::path &path, const PhMovieFormat &format,
                      std::string &error) const {
  auto writer = std::make_unique<ProResWriter>(format);
  if (!writer->open(path)) {
    error = writer->error();
    return nullptr;
  }
  return writer;
}

PH_REGISTRATION {
  PhType<PhProResCodec>("ProResCodec")
      .module("Codec")
      .constructor<>()
      .base<PhMovieCodecInterface>();
}
