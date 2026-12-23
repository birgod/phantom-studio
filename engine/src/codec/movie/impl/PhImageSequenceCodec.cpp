#include "codec/movie/impl/PhImageSequenceCodec.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <format>
#include <fstream>
#include <future>
#include <limits>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace {
namespace fs = std::filesystem;

// The run of # in a name: where, and how many digits it stands for.
struct Digits {
  std::string before;
  std::string after;
  int count = 0;
};

Digits digitsOf(const fs::path &path) {
  const std::string name = PhFilePath::toUtf8(path.filename());
  const size_t end = name.find_last_of('#');
  if (end == std::string::npos) {
    const std::string extension = PhFilePath::toUtf8(path.extension());
    return {PhFilePath::toUtf8(path.stem()) + ".", extension, 4};
  }
  size_t begin = end;
  while (begin > 0 && name[begin - 1] == '#')
    --begin;
  return {name.substr(0, begin), name.substr(end + 1),
          static_cast<int>(end + 1 - begin)};
}

// Float samples as they come, which no level clips. The sizes in the header
// are filled in at the end.
class SoundFile {
public:
  bool open(const fs::path &path, const PhMovieFormat &format) {
    _channels = std::max(1, format.channels);
    _file.open(path, std::ios::binary | std::ios::trunc);
    const auto rate = static_cast<uint32_t>(format.sampleRate);
    const auto frame = static_cast<uint16_t>(_channels * sizeof(float));
    tag("RIFF"), put<uint32_t>(0), tag("WAVE");
    tag("fmt "), put<uint32_t>(16), put<uint16_t>(3);
    put(static_cast<uint16_t>(_channels)), put(rate), put(rate * frame);
    put(frame), put<uint16_t>(32);
    tag("data"), put<uint32_t>(0);
    return _file.good();
  }

  bool write(const float *samples, int frames) {
    const auto bytes =
        static_cast<std::streamsize>(frames) * _channels * sizeof(float);
    _file.write(reinterpret_cast<const char *>(samples), bytes);
    _bytes += static_cast<uint64_t>(bytes);
    return _file.good();
  }

  bool close() {
    // Past what the header can say, readers take the rest of the file.
    constexpr uint64_t kMost = std::numeric_limits<uint32_t>::max();
    _file.seekp(4);
    put(static_cast<uint32_t>(std::min(_bytes + 36, kMost)));
    _file.seekp(40);
    put(static_cast<uint32_t>(std::min(_bytes, kMost)));
    _file.close();
    return !_file.fail();
  }

private:
  void tag(const char *name) { _file.write(name, 4); }
  template <typename T> void put(T value) {
    _file.write(reinterpret_cast<const char *>(&value), sizeof(value));
  }

  std::ofstream _file;
  int _channels = 2;
  uint64_t _bytes = 0;
};

class ImageSequenceWriter : public PhMovieWriter {
public:
  ImageSequenceWriter(fs::path path, const PhMovieFormat &format)
      : _path(std::move(path)), _format(format), _number(format.firstFrame) {}

  bool open(std::string &error) {
    if (_sound.open(PhImageSequenceCodec::soundPath(_path), _format))
      return true;
    error = "cannot write " +
            PhFilePath::toUtf8(PhImageSequenceCodec::soundPath(_path));
    return false;
  }

  bool writeFrame(const uint8_t *rgba) override {
    // Compressing is most of the work, and each picture stands alone.
    while (_writing.size() >= std::max(1u, std::thread::hardware_concurrency()))
      settleOne();
    if (!_error.empty())
      return false;
    PhImage image(_format.width, _format.height, PhPixelFormat::RGB8);
    const size_t pixels = static_cast<size_t>(_format.width) *
                          static_cast<size_t>(_format.height);
    uint8_t *out = image.data();
    for (size_t i = 0; i < pixels; ++i, out += 3, rgba += 4)
      std::memcpy(out, rgba, 3);
    const fs::path path = PhImageSequenceCodec::framePath(_path, _number++);
    _writing.push_back(std::async(
        std::launch::async, [path, image = std::move(image)]() -> std::string {
          const std::string name = PhFilePath::toUtf8(path);
          return PhWriteImage(name, image) ? "" : "cannot write " + name;
        }));
    return true;
  }

  bool writeSound(const float *samples, int frames) override {
    if (!_sound.write(samples, frames) && _error.empty())
      _error = "cannot write the sound";
    return _error.empty();
  }

  bool finish() override {
    while (!_writing.empty())
      settleOne();
    if (!_sound.close() && _error.empty())
      _error = "cannot write the sound";
    return _error.empty();
  }

  std::string error() const override { return _error; }

private:
  void settleOne() {
    std::string error = _writing.front().get();
    _writing.pop_front();
    if (_error.empty())
      _error = std::move(error);
  }

  const fs::path _path;
  const PhMovieFormat _format;
  int64_t _number;
  std::deque<std::future<std::string>> _writing;
  SoundFile _sound;
  std::string _error;
};
} // namespace

const std::vector<std::string> &PhImageSequenceCodec::extensions() const {
  static const std::vector<std::string> kExtensions{"png"};
  return kExtensions;
}

fs::path PhImageSequenceCodec::framePath(const fs::path &path, int64_t number) {
  const Digits digits = digitsOf(path);
  return path.parent_path() /
         PhFilePath::fromUtf8(std::format("{}{:0{}}{}", digits.before, number,
                                          digits.count, digits.after));
}

fs::path PhImageSequenceCodec::soundPath(const fs::path &path) {
  std::string name = digitsOf(path).before;
  name.erase(name.find_last_not_of("._- ") + 1);
  return path.parent_path() /
         PhFilePath::fromUtf8((name.empty() ? "sound" : name) + ".wav");
}

std::unique_ptr<PhMovieWriter>
PhImageSequenceCodec::create(const fs::path &path, const PhMovieFormat &format,
                             std::string &error) const {
  auto writer = std::make_unique<ImageSequenceWriter>(path, format);
  if (!writer->open(error))
    return nullptr;
  return writer;
}

PH_REGISTRATION {
  PhType<PhImageSequenceCodec>("ImageSequenceCodec")
      .module("Codec")
      .constructor<>()
      .base<PhMovieCodecInterface>();
}
