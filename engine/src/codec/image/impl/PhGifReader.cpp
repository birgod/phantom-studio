#include "codec/image/impl/PhGifReader.hpp"

#include "core/PhString.hpp"
#include "os/PhFile.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>

namespace {
constexpr size_t kHeaderSize = 13;
constexpr int kMostCodes = 4096;
// A few bytes can claim a picture of 65535 by 65535.
constexpr int64_t kMostPixels = int64_t{1} << 26;

bool isGif(const uint8_t *data, size_t size) {
  return size >= 6 && (std::memcmp(data, "GIF87a", 6) == 0 ||
                       std::memcmp(data, "GIF89a", 6) == 0);
}

bool fits(int width, int height) {
  return int64_t{width} * height <= kMostPixels;
}

// The bits of a run of blocks, the lowest first.
class Bits {
public:
  Bits(const std::vector<uint8_t> &file, size_t at) : _file(file), _at(at) {}

  // -1 at the end.
  int take(int count) {
    while (_held < count) {
      if (_left == 0) {
        _left = _at < _file.size() ? _file[_at++] : 0;
        if (_left == 0)
          return -1;
      }
      if (_at >= _file.size())
        return -1;
      _bits |= static_cast<uint32_t>(_file[_at++]) << _held;
      _held += 8;
      --_left;
    }
    const int value = static_cast<int>(_bits & ((1u << count) - 1));
    _bits >>= count;
    _held -= count;
    return value;
  }

private:
  const std::vector<uint8_t> &_file;
  size_t _at;
  int _left = 0; // of the block
  uint32_t _bits = 0;
  int _held = 0;
};

// See-through pixels have no colour of their own, and scaled up, black would
// shine in around what is beside them. They take their neighbours'.
void colorEdges(uint8_t *rgba, int width, int height) {
  const auto stride = static_cast<ptrdiff_t>(width) * 4;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      uint8_t *pixel = rgba + y * stride + static_cast<ptrdiff_t>(x) * 4;
      if (pixel[3] != 0)
        continue;
      int sum[3]{}, count = 0;
      for (int dy = y > 0 ? -1 : 0; dy <= (y + 1 < height ? 1 : 0); ++dy) {
        for (int dx = x > 0 ? -1 : 0; dx <= (x + 1 < width ? 1 : 0); ++dx) {
          const uint8_t *beside = pixel + dy * stride + dx * 4;
          if (beside[3] == 0)
            continue;
          for (int c = 0; c < 3; ++c)
            sum[c] += beside[c];
          ++count;
        }
      }
      for (int c = 0; c < 3 && count > 0; ++c)
        pixel[c] = static_cast<uint8_t>(sum[c] / count);
    }
  }
}
} // namespace

bool PhGifReader::openFile(const std::string &path) {
  constexpr std::string_view kExtension = ".gif";
  if (path.size() < kExtension.size() ||
      !PhString::equalsIgnoreCase(
          std::string_view(path).substr(path.size() - kExtension.size()),
          kExtension))
    return false;
  PhFile file;
  uint8_t head[6]{};
  if (!file.open(path, PhFile::ReadOnly) ||
      !isGif(head, file.read(head, sizeof(head))) || !file.seek(0))
    return false;
  return open(file.readAllBytes());
}

bool PhGifReader::open(std::vector<uint8_t> file) {
  *this = {};
  _file = std::move(file);
  if (!isGif(_file.data(), _file.size()) || _file.size() < kHeaderSize)
    return false;
  _width = wordAt(6);
  _height = wordAt(8);
  findPictures();
  if (_pictures.empty() || _width <= 0 || _height <= 0 ||
      !fits(_width, _height)) {
    *this = {};
    return false;
  }
  return true;
}

size_t PhGifReader::pastBlocks(size_t at) const {
  while (const uint8_t length = byteAt(at))
    at += size_t{length} + 1;
  return at + 1;
}

void PhGifReader::findPictures() {
  const auto paletteSize = [](uint8_t flags) {
    return (flags & 0x80) != 0 ? 2 << (flags & 7) : 0;
  };
  const int sharedCount = paletteSize(byteAt(10));
  size_t at = kHeaderSize + static_cast<size_t>(sharedCount) * 3;

  Picture next;
  int delay = 0;
  while (at < _file.size()) {
    const uint8_t what = _file[at++];
    if (what == 0x21) { // an extension: of these, how the next picture is shown
      if (byteAt(at) == 0xf9 && byteAt(at + 1) >= 4) {
        const uint8_t flags = byteAt(at + 2);
        const int after = flags >> 2 & 7;
        next.after = after == 2   ? After::Goes
                     : after == 3 ? After::GivesBack
                                  : After::Stays;
        delay = wordAt(at + 3);
        next.seeThrough = (flags & 1) != 0 ? byteAt(at + 5) : -1;
      }
      at = pastBlocks(at + 1);
    } else if (what == 0x2c) {
      next.x = wordAt(at);
      next.y = wordAt(at + 2);
      next.width = wordAt(at + 4);
      next.height = wordAt(at + 6);
      const uint8_t flags = byteAt(at + 8);
      at += 9;
      next.interlaced = (flags & 0x40) != 0;
      const int ownCount = paletteSize(flags);
      next.colors = ownCount > 0 ? at : kHeaderSize;
      next.colorCount = ownCount > 0 ? ownCount : sharedCount;
      at += static_cast<size_t>(ownCount) * 3;
      next.data = at;
      if (at >= _file.size())
        break; // it breaks off here
      at = pastBlocks(at + 1);

      // Some leave the size of the whole to the first picture.
      if (_width == 0 || _height == 0) {
        _width = next.x + next.width;
        _height = next.y + next.height;
      }
      next.start = _length;
      _pictures.push_back(next);
      // No time at all is for a player to choose, and browsers show those for
      // a tenth of a second.
      _length += delay > 1 ? delay : 10;
      next = {};
      delay = 0;
    } else if (what != 0) { // the end, or what is no GIF any more
      break;
    }
  }
}

double PhGifReader::duration() const { return _length / 100.0; }

double PhGifReader::startOf(int picture) const {
  return picture >= 0 && picture < pictureCount()
             ? _pictures[static_cast<size_t>(picture)].start / 100.0
             : 0.0;
}

double PhGifReader::seek(double seconds) {
  // A start said in seconds comes back a little less now and then.
  const double at = seconds * 100.0 + 1e-6;
  const auto after =
      std::ranges::upper_bound(_pictures, at, {}, [](const Picture &picture) {
        return static_cast<double>(picture.start);
      });
  _next = std::max(static_cast<int>(after - _pictures.begin()) - 1, 0);
  return startOf(_next);
}

bool PhGifReader::read(uint8_t *rgba, double *start) {
  if (_next >= pictureCount())
    return false;
  if (_drawn < 0 || _drawn > _next) {
    _canvas.assign(static_cast<size_t>(_width) * _height * 4, 0);
    _drawn = -1;
  }
  while (_drawn < _next)
    draw(_pictures[static_cast<size_t>(_drawn + 1)]);

  std::memcpy(rgba, _canvas.data(), _canvas.size());
  colorEdges(rgba, _width, _height);
  if (start)
    *start = startOf(_next);
  ++_next;
  return true;
}

void PhGifReader::draw(const Picture &picture) {
  if (_drawn >= 0) {
    const Picture &last = _pictures[static_cast<size_t>(_drawn)];
    if (last.after == After::Goes)
      clear(last);
    else if (last.after == After::GivesBack)
      _canvas = _before;
  }
  if (picture.after == After::GivesBack)
    _before = _canvas;
  ++_drawn;

  const size_t count = decompress(picture);
  const auto width = static_cast<size_t>(picture.width);
  // Where each pass begins, and how far apart its rows are.
  constexpr std::array<std::pair<int, int>, 4> kPasses{
      {{0, 8}, {4, 8}, {2, 4}, {1, 2}}};
  size_t pass = 0;
  int row = 0;
  for (size_t from = 0; from < count; from += width) {
    if (picture.interlaced)
      while (row >= picture.height && pass + 1 < kPasses.size())
        row = kPasses[++pass].first;
    const int y = picture.y + row;
    row += picture.interlaced ? kPasses[pass].second : 1;
    if (y >= _height || picture.x >= _width)
      continue;
    const size_t filled = std::min(width, count - from);
    const auto shown =
        std::min<int64_t>(static_cast<int64_t>(filled), _width - picture.x);
    uint8_t *to =
        _canvas.data() + (static_cast<size_t>(y) * _width + picture.x) * 4;
    for (int64_t x = 0; x < shown; ++x, to += 4) {
      const int index = _indices[from + static_cast<size_t>(x)];
      if (index == picture.seeThrough)
        continue;
      const bool known = index < picture.colorCount;
      const size_t color = picture.colors + static_cast<size_t>(index) * 3;
      for (size_t c = 0; c < 3; ++c)
        to[c] = known ? byteAt(color + c) : uint8_t{0};
      to[3] = 255;
    }
  }
}

void PhGifReader::clear(const Picture &picture) {
  const int right = std::min(picture.x + picture.width, _width);
  const int bottom = std::min(picture.y + picture.height, _height);
  for (int y = picture.y; y < bottom && picture.x < right; ++y)
    std::memset(_canvas.data() +
                    (static_cast<size_t>(y) * _width + picture.x) * 4,
                0, static_cast<size_t>(right - picture.x) * 4);
}

// LZW: each code stands for a run of pixels, and each but the first after a
// clearing makes a new one of the run before it and its own first pixel.
size_t PhGifReader::decompress(const Picture &picture) {
  const int startBits = byteAt(picture.data);
  if (startBits < 1 || startBits > 8 || !fits(picture.width, picture.height))
    return 0;
  const size_t size = static_cast<size_t>(picture.width) * picture.height;
  _indices.resize(std::max(_indices.size(), size));

  struct Run {
    uint16_t before; // all of it but the last pixel, as a code
    uint8_t first;
    uint8_t last;
    uint16_t length;
  };
  std::array<Run, kMostCodes> runs;
  const int clearing = 1 << startBits;
  for (int i = 0; i < clearing; ++i)
    runs[static_cast<size_t>(i)] = {0, static_cast<uint8_t>(i),
                                    static_cast<uint8_t>(i), 1};

  Bits bits(_file, picture.data + 1);
  int width = startBits + 1;
  int known = clearing + 2;
  int last = -1;
  size_t filled = 0;
  while (filled < size) {
    const int code = bits.take(width);
    if (code < 0 || code == clearing + 1)
      break;
    if (code == clearing) {
      width = startBits + 1;
      known = clearing + 2;
      last = -1;
      continue;
    }
    // One that is only now being made is the run before and its first again.
    if (code > known || (code == known && (last < 0 || known == kMostCodes)) ||
        (last < 0 && code > clearing))
      break;
    if (last >= 0 && known < kMostCodes) {
      const Run &before = runs[static_cast<size_t>(last)];
      const uint8_t pixel =
          code == known ? before.first : runs[static_cast<size_t>(code)].first;
      runs[static_cast<size_t>(known)] = {
          static_cast<uint16_t>(last), before.first, pixel,
          static_cast<uint16_t>(before.length + 1)};
      ++known;
      if (known == 1 << width && width < 12)
        ++width;
    }
    const size_t end = filled + runs[static_cast<size_t>(code)].length;
    int run = code;
    for (size_t at = end; at > filled; --at) {
      if (at <= size)
        _indices[at - 1] = runs[static_cast<size_t>(run)].last;
      run = runs[static_cast<size_t>(run)].before;
    }
    filled = std::min(end, size);
    last = code;
  }
  return filled;
}
