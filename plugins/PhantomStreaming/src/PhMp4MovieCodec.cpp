#include "PhMp4MovieCodec.hpp"

#include <reflection/PhReflection.hpp>
#include "PhCanvasEncoder.hpp"
#include "PhMovieFile.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

namespace {
// Of a frame, encoded, a pixel: plenty for H.264 at these rates.
constexpr double kBitsPerPixel = 0.2;
constexpr int kLeastBitrate = 2'000'000;
// An encoder that gives nothing back for this long is not going to.
constexpr auto kEncoderPatience = std::chrono::seconds(60);

int bitrateFor(const PhMovieFormat &format) {
  if (format.bitrate > 0)
    return format.bitrate;
  const double pixels = static_cast<double>(format.width) * format.height *
                        format.frameRate.toFps();
  return std::max(kLeastBitrate, static_cast<int>(pixels * kBitsPerPixel));
}

PhCanvasEncoder::Settings settingsFor(const PhMovieFormat &format) {
  PhCanvasEncoder::Settings settings;
  settings.width = format.width;
  settings.height = format.height;
  settings.frameRate = format.frameRate.toFps();
  settings.bitrate = bitrateFor(format);
  settings.audioBitrate = 256'000;
  settings.keyframeInterval = 1.0;
  settings.color = format.color;
  settings.hdr = format.hdr;
  return settings;
}

class Mp4Writer : public PhMovieWriter, private PhMovieFile::Host {
public:
  explicit Mp4Writer(const PhMovieFormat &format)
      : _format(format), _file(*this, {.waits = true}),
        _encoder(settingsFor(format), _file) {}

  bool open(const std::filesystem::path &path, std::string &error) {
    return _file.open(path, error);
  }

  bool writeFrame(const uint8_t *pixels) override {
    const auto until = std::chrono::steady_clock::now() + kEncoderPatience;
    while (!_encoder.takesFrame()) {
      if (std::chrono::steady_clock::now() >= until)
        return fail("the encoder stopped");
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    if (!_encoder.sendVideo(pixels, _format.width * 4, time(_frames)))
      return fail(_encoder.lastError());
    ++_frames;
    return check();
  }

  bool writeSound(const float *samples, int frames) override {
    _encoder.sendAudio(samples, frames, _format.channels, _format.sampleRate);
    return check();
  }

  bool finish() override {
    _encoder.finish();
    const bool whole = _file.close();
    check();
    if (_frames > 0 && !_file.hasPicture())
      fail("the encoder gave no picture");
    return whole && _error.empty();
  }

  std::string error() const override { return _error; }

private:
  // Where the last picture ends.
  double now() const override { return time(_frames); }

  double time(int64_t frame) const {
    return static_cast<double>(frame * _format.frameRate.denominator) /
           _format.frameRate.numerator;
  }

  bool check() {
    const std::string error = _file.error();
    return error.empty() || fail(error);
  }

  bool fail(const std::string &why) {
    if (_error.empty())
      _error = why;
    return false;
  }

  const PhMovieFormat _format;
  int64_t _frames = 0;
  std::string _error;
  PhMovieFile _file;
  PhCanvasEncoder _encoder;
};
} // namespace

const std::vector<std::string> &PhMp4MovieCodec::extensions() const {
  static const std::vector<std::string> kExtensions{"mp4"};
  return kExtensions;
}

bool PhMp4MovieCodec::accept(const std::filesystem::path &,
                             PhMovieFormat &format, std::string &error) const {
  if (format.alpha)
    error = "an MP4 holds nothing see-through; .mov, .png and .exr do";
  else if (format.width % 2 != 0 || format.height % 2 != 0)
    error = "an MP4's width and height are even numbers";
  else if (std::string why;
           format.color.isHdr() &&
           !PhCanvasEncoder::canEncodeHdr(format.width, format.height, &why))
    error = "this machine cannot encode HDR (HEVC Main 10): " + why;
  return error.empty();
}

std::unique_ptr<PhMovieWriter>
PhMp4MovieCodec::create(const std::filesystem::path &path,
                        const PhMovieFormat &format, std::string &error) const {
  auto writer = std::make_unique<Mp4Writer>(format);
  if (!writer->open(path, error))
    return nullptr;
  return writer;
}

PH_REGISTRATION {
  PhType<PhMp4MovieCodec>("Mp4MovieCodec")
      .module("Codec")
      .constructor<>()
      .base<PhMovieCodecInterface>();
}
