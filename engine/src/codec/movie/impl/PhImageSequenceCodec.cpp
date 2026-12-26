#include "codec/movie/impl/PhImageSequenceCodec.hpp"

#include "codec/PhCodecs.hpp"
#include "codec/image/impl/PhCryptomatte.hpp"
#include "codec/image/impl/PhExrWriter.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhString.hpp"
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

// All there is of a frame.
struct Frame {
  std::vector<uint8_t> pixels;
  std::vector<float> distances;
  std::vector<uint16_t> normals;
  std::vector<PhMoviePasses::Share> shares;
  std::vector<std::string> names;
  int samples = 1;

  size_t bytes() const {
    return pixels.size() + distances.size() * sizeof(float) +
           normals.size() * sizeof(uint16_t) +
           shares.size() * sizeof(PhMoviePasses::Share);
  }
};

// Whatever the picture is written as, on a thread of its own: empty, or why it
// was not.
std::string writePng(const std::string &name, const PhMovieFormat &format,
                     const Frame &frame) {
  const std::vector<uint8_t> &pixels = frame.pixels;
  const size_t count = pixels.size() / 4;
  PhImage image(format.width, format.height,
                format.alpha ? PhPixelFormat::RGBA8 : PhPixelFormat::RGB8);
  const uint8_t *in = pixels.data();
  uint8_t *out = image.data();
  if (format.alpha) {
    for (size_t i = 0; i < count; ++i, in += 4, out += 4) {
      const int alpha = in[3];
      for (int c = 0; c < 3; ++c)
        out[c] = static_cast<uint8_t>(
            alpha == 0 ? 0 : std::min(255, (in[c] * 255 + alpha / 2) / alpha));
      out[3] = in[3];
    }
  } else {
    for (size_t i = 0; i < count; ++i, in += 4, out += 3)
      std::memcpy(out, in, 3);
  }
  return PhWriteImage(name, image) ? "" : "cannot write " + name;
}

std::string writeExr(const std::string &name, const PhMovieFormat &format,
                     const Frame &frame) {
  PhExrPicture picture{frame.pixels.data(), format.width, format.height,
                       format.alpha, format.frameRate};
  // Named as compositing programs name them.
  constexpr const char *kDistances[] = {"Z", "backward.u", "backward.v"};
  constexpr const char *kNormals[] = {"N.X", "N.Y", "N.Z"};
  for (size_t i = 0; i < 3; ++i) {
    if (!frame.distances.empty())
      picture.others.push_back(
          {kDistances[i], true,
           reinterpret_cast<const uint8_t *>(frame.distances.data() + i), 16});
    if (!frame.normals.empty())
      picture.others.push_back(
          {kNormals[i], false,
           reinterpret_cast<const uint8_t *>(frame.normals.data() + i), 8});
  }
  std::vector<float> ids{0.0f};
  std::vector<float> parts;
  if (!frame.shares.empty()) {
    for (const std::string &thing : frame.names)
      ids.push_back(phCryptomatteId(thing));
    for (int i = 0; i <= frame.samples; ++i)
      parts.push_back(static_cast<float>(i) /
                      static_cast<float>(frame.samples));
    for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
      const PhMoviePasses::Share *share = frame.shares.data() + rank;
      constexpr size_t kPoint =
          PhMoviePasses::MostThings * sizeof(PhMoviePasses::Share);
      picture.others.push_back(
          {phCryptomatteChannel(rank, false), true,
           reinterpret_cast<const uint8_t *>(&share->thing), kPoint,
           ids.data()});
      picture.others.push_back(
          {phCryptomatteChannel(rank, true), true,
           reinterpret_cast<const uint8_t *>(&share->samples), kPoint,
           parts.data()});
    }
    picture.texts = phCryptomatteTexts(frame.names);
  }
  const PhByteArray bytes = phEncodeExr(picture);
  std::ofstream file(PhFilePath::fromUtf8(name),
                     std::ios::binary | std::ios::trunc);
  file.write(reinterpret_cast<const char *>(bytes.data()),
             static_cast<std::streamsize>(bytes.size()));
  file.close();
  return bytes.size() > 0 && !file.fail() ? "" : "cannot write " + name;
}

bool isExr(const fs::path &path) {
  return PhString::equalsIgnoreCase(PhFilePath::toUtf8(path.extension()),
                                    ".exr");
}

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

  bool writeFrame(const uint8_t *pixels) override {
    const size_t size = static_cast<size_t>(_format.width) *
                        static_cast<size_t>(_format.height) *
                        static_cast<size_t>(phMovieBytesPerPixel(_format));
    Frame frame = std::exchange(_next, {});
    frame.pixels.assign(pixels, pixels + size);
    // Compressing is most of the work, and each picture stands alone. Large
    // ones would fill the memory, so many at once.
    constexpr size_t kMostBytes = size_t{2} << 30;
    const size_t bytes = frame.bytes();
    while (!_writing.empty() &&
           (_writing.size() >= std::thread::hardware_concurrency() ||
            _held + bytes > kMostBytes))
      settleOne();
    if (!_error.empty())
      return false;
    std::string name =
        PhFilePath::toUtf8(PhImageSequenceCodec::framePath(_path, _number++));
    _writing.push_back(
        {std::async(std::launch::async, isExr(_path) ? writeExr : writePng,
                    std::move(name), _format, std::move(frame)),
         bytes});
    _held += bytes;
    return true;
  }

  void givePasses(const PhMoviePasses &passes) override {
    if (!isExr(_path))
      return;
    const size_t count = static_cast<size_t>(_format.width) *
                         static_cast<size_t>(_format.height) * 4;
    if (passes.distances)
      _next.distances.assign(passes.distances, passes.distances + count);
    if (passes.normals)
      _next.normals.assign(passes.normals, passes.normals + count);
    if (passes.shares && passes.names) {
      _next.shares.assign(
          passes.shares, passes.shares + count / 4 * PhMoviePasses::MostThings);
      _next.names = *passes.names;
      _next.samples = std::max(1, passes.samples);
    }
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
    std::string error = _writing.front().error.get();
    _held -= _writing.front().bytes;
    _writing.pop_front();
    if (_error.empty())
      _error = std::move(error);
  }

  const fs::path _path;
  const PhMovieFormat _format;
  int64_t _number;
  struct Writing {
    std::future<std::string> error;
    size_t bytes = 0;
  };
  std::deque<Writing> _writing;
  size_t _held = 0; // by all of them
  SoundFile _sound;
  Frame _next;
  std::string _error;
};
} // namespace

const std::vector<std::string> &PhImageSequenceCodec::extensions() const {
  static const std::vector<std::string> kExtensions{"png", "exr"};
  return kExtensions;
}

bool PhImageSequenceCodec::accept(const fs::path &path, PhMovieFormat &format,
                                  std::string &error) const {
  if (format.color.isHdr()) {
    error = isExr(path) ? "an .exr holds light, not a PQ or HLG signal"
                        : "a .png is SDR; .exr holds light brighter than white";
    return false;
  }
  if (isExr(path))
    format.color = {PhColorPrimaries::BT709, PhColorTransfer::Linear};
  return true;
}

bool PhImageSequenceCodec::takesPasses(const fs::path &path) const {
  return isExr(path);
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
