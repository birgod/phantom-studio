#include "codec/movie/impl/PhQuickTimeFile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace {
constexpr int kSampleBytes = 3;

// The boxes a movie is described by, one within another.
class Boxes {
public:
  template <typename T> void put(T value) {
    for (int shift = static_cast<int>(sizeof(T)) * 8 - 8; shift >= 0;
         shift -= 8)
      _bytes.push_back(static_cast<uint8_t>(value >> shift));
  }
  template <typename... T> void put32(T... values) {
    (put(static_cast<uint32_t>(values)), ...);
  }
  template <typename... T> void put16(T... values) {
    (put(static_cast<uint16_t>(values)), ...);
  }
  void tag(const std::string &name) {
    for (size_t i = 0; i < 4; ++i)
      _bytes.push_back(static_cast<uint8_t>(i < name.size() ? name[i] : ' '));
  }
  // Its length first, in a room of so many bytes; 0 for no more than it needs.
  void text(const std::string &text, size_t room) {
    const size_t length =
        std::min<size_t>(text.size(), room > 0 ? room - 1 : 255);
    _bytes.push_back(static_cast<uint8_t>(length));
    _bytes.insert(_bytes.end(), text.begin(),
                  text.begin() + static_cast<ptrdiff_t>(length));
    for (size_t i = length + 1; i < room; ++i)
      _bytes.push_back(0);
  }
  void zeros(size_t count) { _bytes.insert(_bytes.end(), count, uint8_t{0}); }
  // No turning and no scaling.
  void matrix() { put32(0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000); }

  template <typename Inside> void box(const std::string &name, Inside inside) {
    const size_t start = _bytes.size();
    zeros(4);
    tag(name);
    inside();
    const auto size = static_cast<uint32_t>(_bytes.size() - start);
    for (size_t i = 0; i < 4; ++i)
      _bytes[start + i] = static_cast<uint8_t>(size >> (24 - 8 * i));
  }
  const std::vector<uint8_t> &bytes() const { return _bytes; }

private:
  std::vector<uint8_t> _bytes;
};

uint32_t fits(uint64_t value) {
  return static_cast<uint32_t>(
      std::min<uint64_t>(value, std::numeric_limits<uint32_t>::max()));
}
} // namespace

bool PhQuickTimeFile::open(const std::filesystem::path &path,
                           const PhMovieFormat &format, Pictures pictures) {
  _format = format;
  _format.channels = std::max(1, format.channels);
  _pictures = std::move(pictures);
  _file.open(path, std::ios::binary | std::ios::trunc);
  Boxes boxes;
  boxes.box("ftyp", [&] {
    boxes.tag("qt");
    boxes.put32(0x200);
    boxes.tag("qt");
  });
  // What follows is the pictures and the sound, its length in 64 bits.
  boxes.put32(1);
  boxes.tag("mdat");
  boxes.put<uint64_t>(0);
  _at = boxes.bytes().size();
  _file.write(reinterpret_cast<const char *>(boxes.bytes().data()),
              static_cast<std::streamsize>(_at));
  return _file.good();
}

bool PhQuickTimeFile::writePicture(const std::vector<uint8_t> &bytes) {
  _pictureAt.push_back(_at);
  _pictureSizes.push_back(static_cast<uint32_t>(bytes.size()));
  _file.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  _at += bytes.size();
  return _file.good();
}

bool PhQuickTimeFile::writeSound(const float *samples, int frames) {
  if (frames <= 0)
    return _file.good();
  constexpr float kFull = 8388607.0f;
  const size_t count =
      static_cast<size_t>(frames) * static_cast<size_t>(_format.channels);
  _buffer.resize(count * kSampleBytes);
  for (size_t i = 0; i < count; ++i) {
    const float value = std::isnan(samples[i]) ? 0.0f : samples[i];
    const auto whole = static_cast<uint32_t>(static_cast<int32_t>(
        std::lround(std::clamp(value, -1.0f, 1.0f) * kFull)));
    for (size_t b = 0; b < kSampleBytes; ++b)
      _buffer[i * kSampleBytes + b] = static_cast<uint8_t>(whole >> (8 * b));
  }
  _soundAt.push_back(_at);
  if (_soundRuns.empty() ||
      _soundRuns.back().frames != static_cast<uint32_t>(frames))
    _soundRuns.push_back({static_cast<uint32_t>(_soundAt.size()),
                          static_cast<uint32_t>(frames)});
  _soundFrames += static_cast<uint64_t>(frames);
  _file.write(reinterpret_cast<const char *>(_buffer.data()),
              static_cast<std::streamsize>(_buffer.size()));
  _at += _buffer.size();
  return _file.good();
}

bool PhQuickTimeFile::close() {
  // A rate of 30 has the movie in ticks of 1/600, so that the sound's length
  // is told finely enough.
  const uint32_t finer = std::max(
      1u, (600u + static_cast<uint32_t>(_format.frameRate.numerator) - 1u) /
              static_cast<uint32_t>(_format.frameRate.numerator));
  const uint32_t ticks =
      static_cast<uint32_t>(_format.frameRate.numerator) * finer;
  const uint32_t perPicture =
      static_cast<uint32_t>(_format.frameRate.denominator) * finer;
  const auto rate = static_cast<uint32_t>(_format.sampleRate);
  const auto pictures = static_cast<uint32_t>(_pictureSizes.size());
  const uint32_t pictureTicks = fits(uint64_t{pictures} * perPicture);
  const uint32_t soundTicks =
      rate > 0 ? fits((_soundFrames * ticks + rate / 2) / rate) : 0;
  const bool hasSound = _soundFrames > 0;
  const auto width = static_cast<uint32_t>(_format.width);
  const auto height = static_cast<uint32_t>(_format.height);

  Boxes b;
  const auto header = [&](uint32_t track, uint32_t length, bool isSound) {
    b.box("tkhd", [&] {
      b.put32(0xf, 0, 0, track, 0, length, 0, 0); // on, in the movie
      b.put16(0, isSound ? 1 : 0, isSound ? 0x100 : 0, 0);
      b.matrix();
      b.put32(isSound ? 0 : width << 16, isSound ? 0 : height << 16);
    });
  };
  const auto handler = [&](const char *kind, const char *what,
                           const char *name) {
    b.box("hdlr", [&] {
      b.put32(0);
      b.tag(kind);
      b.tag(what);
      b.zeros(12);
      b.text(name, 0);
    });
  };
  const auto timing = [&](uint32_t scale, uint64_t length) {
    b.box("mdhd", [&] {
      b.put32(0, 0, 0, scale, fits(length));
      b.put16(0x7fff, 0); // no language is told
    });
  };
  const auto inThisFile = [&] {
    handler("dhlr", "url", "Data Handler");
    b.box("dinf", [&] {
      b.box("dref", [&] {
        b.put32(0, 1);
        b.box("url ", [&] { b.put32(1); });
      });
    });
  };
  const auto places = [&](const std::vector<uint64_t> &all) {
    b.box("co64", [&] {
      b.put32(0, all.size());
      for (const uint64_t at : all)
        b.put(at);
    });
  };

  const auto describePicture = [&] {
    b.box(_pictures.code, [&] {
      b.zeros(6);
      b.put16(1); // where it is: this file
      b.put16(0, 0);
      b.tag("phst");
      b.put32(0, 1023); // as good as it gets
      b.put16(width, height);
      b.put32(72 << 16, 72 << 16, 0);
      b.put16(1); // picture a sample
      b.text(_pictures.name, 32);
      b.put16(_format.alpha ? 32 : 24, 0xffff);
      const PhMovieColorCodes codes = phMovieColorCodes(_format.color);
      b.box("colr", [&] {
        b.tag("nclc");
        b.put16(codes.primaries, codes.transfer, codes.matrix);
      });
      b.box("fiel", [&] { b.put16(0x100); }); // not interlaced
      b.box("pasp", [&] { b.put32(1, 1); });
      if (_format.color.transfer != PhColorTransfer::Pq)
        return;
      const PhHdrMetadata &hdr = _format.hdr;
      const auto primaries = phHdrMasteringPrimaries(hdr.masteringDisplay);
      b.box("mdcv", [&] {
        for (const PhChromaticity &c :
             {primaries.green, primaries.blue, primaries.red, primaries.white})
          b.put16(std::lround(c.x * 50000.0), std::lround(c.y * 50000.0));
        b.put32(std::llround(hdr.maxMasteringLuminance * 10000.0),
                std::llround(hdr.minMasteringLuminance * 10000.0));
      });
      if (hdr.maxContentLightLevel > 0.0f)
        b.box("clli", [&] {
          b.put16(std::lround(hdr.maxContentLightLevel),
                  std::lround(hdr.maxFrameAverageLightLevel));
        });
    });
  };
  const auto channels = static_cast<uint32_t>(_format.channels);
  const uint32_t soundFrame = channels * kSampleBytes;
  const auto describeSound = [&] {
    // The description that has no limit on rates and channels.
    b.box("lpcm", [&] {
      b.zeros(6);
      b.put16(1, 2, 0); // this file; version 2
      b.put32(0);
      b.put16(3, 16, 0xfffe, 0);
      b.put32(0x10000, 72);
      b.put(std::bit_cast<uint64_t>(static_cast<double>(rate)));
      b.put32(channels, 0x7f000000, kSampleBytes * 8,
              0xc, // whole numbers with a sign, packed, the low byte first
              soundFrame, 1);
    });
  };

  b.box("moov", [&] {
    b.box("mvhd", [&] {
      b.put32(0, 0, 0, ticks, std::max(pictureTicks, soundTicks), 0x10000);
      b.put16(0x100);
      b.zeros(10);
      b.matrix();
      b.zeros(24);
      b.put32(hasSound ? 3 : 2);
    });
    b.box("trak", [&] {
      header(1, pictureTicks, false);
      b.box("mdia", [&] {
        timing(ticks, uint64_t{pictures} * perPicture);
        handler("mhlr", "vide", "Video Handler");
        b.box("minf", [&] {
          b.box("vmhd", [&] {
            b.put32(1);
            // The alpha, which the colour is not scaled by, or a plain copy.
            b.put16(_format.alpha ? 0x100 : 0x40, 0x8000, 0x8000, 0x8000);
          });
          inThisFile();
          b.box("stbl", [&] {
            b.box("stsd", [&] {
              b.put32(0, 1);
              describePicture();
            });
            b.box("stts", [&] { b.put32(0, 1, pictures, perPicture); });
            b.box("stsc", [&] { b.put32(0, 1, 1, 1, 1); });
            b.box("stsz", [&] {
              b.put32(0, 0, pictures);
              for (const uint32_t size : _pictureSizes)
                b.put(size);
            });
            places(_pictureAt);
          });
        });
      });
    });
    if (!hasSound)
      return;
    b.box("trak", [&] {
      header(2, soundTicks, true);
      b.box("mdia", [&] {
        timing(rate, _soundFrames);
        handler("mhlr", "soun", "Sound Handler");
        b.box("minf", [&] {
          b.box("smhd", [&] { b.put32(0, 0); });
          inThisFile();
          b.box("stbl", [&] {
            b.box("stsd", [&] {
              b.put32(0, 1);
              describeSound();
            });
            b.box("stts", [&] { b.put32(0, 1, fits(_soundFrames), 1); });
            b.box("stsc", [&] {
              b.put32(0, _soundRuns.size());
              for (const Run &run : _soundRuns)
                b.put32(run.firstChunk, run.frames, 1);
            });
            b.box("stsz", [&] { b.put32(0, soundFrame, fits(_soundFrames)); });
            places(_soundAt);
          });
        });
      });
    });
  });
  _file.write(reinterpret_cast<const char *>(b.bytes().data()),
              static_cast<std::streamsize>(b.bytes().size()));

  constexpr uint64_t kBegin = 20; // where the pictures' box is
  Boxes size;
  size.put<uint64_t>(_at - kBegin);
  _file.seekp(kBegin + 8);
  _file.write(reinterpret_cast<const char *>(size.bytes().data()), 8);
  _file.close();
  return !_file.fail();
}
