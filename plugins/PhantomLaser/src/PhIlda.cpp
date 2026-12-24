#include "PhIlda.hpp"

#include <math/PhPolyline.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <utility>

namespace {

constexpr std::string_view kMagic = "ILDA";
constexpr size_t kHeader = 32;

// How far a line may be off, in the square: a laser shows no less.
constexpr float kOff = 0.0005f;
// Where the light becomes another one on a way longer than this, it does so
// here, and not little by little on the way.
constexpr float kChange = 0.004f;

using Light = std::array<uint8_t, 3>;
using Palette = std::vector<Light>;

// Of files that bring none (Appendix A of the format).
const Palette &usualPalette() {
  static const Palette palette = [] {
    Palette all;
    const auto add = [&](int r, int g, int b) {
      all.push_back({static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                     static_cast<uint8_t>(b)});
    };
    for (int i = 0; i < 16; ++i) // red to yellow
      add(255, i * 16, 0);
    add(255, 255, 0);
    for (int i = 1; i < 8; ++i) // to green
      add(256 - i * 32, 255, 0);
    for (const int blue : {0, 36, 73, 109, 146, 182, 219, 255}) // to cyan
      add(0, 255, blue);
    for (const int green : {227, 198, 170, 142, 113, 85, 56, 28, 0}) // to blue
      add(0, green, 255);
    for (int i = 1; i < 8; ++i) // to magenta
      add(i * 32, 0, 255);
    add(255, 0, 255);
    for (int i = 1; i < 8; ++i) // to white
      add(255, i * 32, 255);
    add(255, 255, 255);
    for (int i = 1; i < 8; ++i) // and back towards red
      add(255, 256 - i * 32, 256 - i * 32);
    return all;
  }();
  return palette;
}

// How many bytes a record takes, 0 for a kind there is not.
size_t recordSize(int format) {
  switch (format) {
  case 0: // x, y, z, status, index
    return 8;
  case 1: // x, y, status, index
    return 6;
  case 2: // red, green, blue
    return 3;
  case 4: // x, y, z, status, blue, green, red
    return 10;
  case 5: // x, y, status, blue, green, red
    return 8;
  default:
    return 0;
  }
}

PhVector2f placeOf(const PhIldaFile::Point &point) {
  const auto side = [](int16_t value) {
    return std::max(static_cast<float>(value) / 32767.0f, -1.0f);
  };
  return {side(point.x), side(point.y)};
}
float distance(const PhVector2f &a, const PhVector2f &b) {
  return std::hypot(b.x() - a.x(), b.y() - a.y());
}

// Along places in a row, each but the first with the light of the way to it.
void addLine(PhLaserLines &out, const std::vector<PhIldaFile::Point> &way) {
  struct Place {
    PhVector2f at;
    PhColor light;
  };
  const auto place = [](const PhIldaFile::Point &p) {
    constexpr float kMost = 255.0f;
    return Place{placeOf(p), PhColor(static_cast<float>(p.r) / kMost,
                                     static_cast<float>(p.g) / kMost,
                                     static_cast<float>(p.b) / kMost, 1.0f)};
  };
  // Near a corner a beam slows down: places so close say nothing of where the
  // line goes.
  std::vector<Place> places = {place(way.front())};
  for (size_t i = 1; i < way.size(); ++i) {
    const Place next = place(way[i]);
    if (distance(places.back().at, next.at) > kOff)
      places.push_back(next);
    else if (i + 1 == way.size() && places.size() > 1)
      places.back().at = next.at;
  }
  if (places.size() == 1) {
    out.push_back({{places.front().at}, {places.front().light}, false});
    return;
  }

  PhLaserLine line;
  const auto add = [&](const PhVector2f &at, const PhColor &light) {
    line.points.push_back(at);
    line.colors.push_back(light);
  };
  add(places[0].at, places[1].light);
  bool isOneLight = true;
  for (size_t from = 0; from + 1 < places.size();) {
    // As far as it stays the same light.
    const PhColor light = places[from + 1].light;
    PhPolyline::Points points = {places[from].at};
    size_t to = from + 1;
    for (; to < places.size() && places[to].light == light; ++to)
      points.push_back(places[to].at);
    points = PhPolyline::simplified(points, false, kOff);
    if (from > 0) {
      isOneLight = false;
      const PhVector2f &a = points[0], &b = points[1];
      if (const float length = distance(a, b); length > kChange * 2.0f)
        add({a.x() + (b.x() - a.x()) * kChange / length,
             a.y() + (b.y() - a.y()) * kChange / length},
            light);
    }
    for (size_t i = 1; i < points.size(); ++i)
      add(points[i], light);
    from = to - 1;
  }
  if (isOneLight) {
    line.colors.resize(1);
    line.closed = line.points.size() > 3 && way.front().isAt(way.back());
    if (line.closed)
      line.points.pop_back();
  }
  out.push_back(std::move(line));
}

} // namespace

std::vector<int> PhIldaFile::projectors() const {
  std::set<int> all;
  for (const Frame &frame : frames)
    all.insert(frame.projector);
  return {all.begin(), all.end()};
}

std::vector<size_t> PhIldaFile::framesOf(int projector) const {
  std::vector<size_t> own;
  for (size_t i = 0; i < frames.size(); ++i)
    if (frames[i].projector == projector)
      own.push_back(i);
  return own;
}

PhLaserLines PhIldaFile::lines(size_t frame) const {
  PhLaserLines out;
  if (frame >= frames.size())
    return out;
  std::vector<Point> way;
  const auto end = [&] {
    if (!way.empty())
      addLine(out, way);
    way.clear();
  };
  const Frame &one = frames[frame];
  for (size_t i = 0; i < one.count; ++i) {
    const Point &point = points[one.first + i];
    if (!point.isLit()) {
      end();
      continue;
    }
    if (way.empty() && i > 0) {
      // It is lit from where it was. A frame's first point has no such place:
      // what comes before it is another frame.
      way.push_back(points[one.first + i - 1]);
      way.back().r = point.r;
      way.back().g = point.g;
      way.back().b = point.b;
    }
    // While it waits, the last light is that of the dot.
    if (way.size() == 1 && way.front().isAt(point))
      way.front() = point;
    else if (way.empty() || !way.back().isAt(point))
      way.push_back(point);
  }
  end();
  return out;
}

PhIldaRead phReadIlda(std::string_view bytes) {
  if (!bytes.starts_with(kMagic))
    return {nullptr, "It is not an ILDA file.", {}};
  const auto byte = [&](size_t at) { return static_cast<uint8_t>(bytes[at]); };
  const auto word = [&](size_t at) {
    return static_cast<uint16_t>(byte(at) << 8 | byte(at + 1));
  };

  auto file = std::make_shared<PhIldaFile>();
  std::map<uint8_t, Palette> palettes; // of each projector
  size_t unknown = 0;
  bool isCut = false;
  // A part of no records is the end, which some leave out, and some have files
  // follow one another in one: so it is read for as long as there are parts.
  for (size_t at = 0; at != std::string_view::npos;) {
    if (at + kHeader > bytes.size()) {
      isCut = true;
      break;
    }
    const int format = byte(at + 7);
    size_t count = word(at + 24);
    const uint8_t projector = byte(at + 30);
    at += kHeader;
    const size_t size = recordSize(format);
    if (size == 0) {
      ++unknown;
      at = bytes.find(kMagic, at);
      continue;
    }
    if (count * size > bytes.size() - at) {
      isCut = true;
      count = (bytes.size() - at) / size;
    }
    if (format == 2 && count > 0) {
      Palette &palette = palettes[projector];
      palette.clear();
      for (size_t i = 0; i < count; ++i)
        palette.push_back(
            {byte(at + i * 3), byte(at + i * 3 + 1), byte(at + i * 3 + 2)});
    } else if (count > 0) {
      const auto own = palettes.find(projector);
      const Palette &palette =
          own != palettes.end() ? own->second : usualPalette();
      const bool hasDepth = format == 0 || format == 4;
      const bool hasIndex = format == 0 || format == 1;
      file->frames.push_back({projector, file->points.size(), count});
      for (size_t i = 0; i < count; ++i) {
        const size_t record = at + i * size;
        const size_t status = record + (hasDepth ? 6 : 4);
        PhIldaFile::Point point;
        point.x = static_cast<int16_t>(word(record));
        point.y = static_cast<int16_t>(word(record + 2));
        constexpr uint8_t kDark = 0x40; // whatever its colour
        if ((byte(status) & kDark) == 0) {
          if (hasIndex) {
            const size_t index = byte(status + 1);
            const Light light =
                index < palette.size() ? palette[index] : Light{255, 255, 255};
            point.r = light[0];
            point.g = light[1];
            point.b = light[2];
          } else {
            point.b = byte(status + 1);
            point.g = byte(status + 2);
            point.r = byte(status + 3);
          }
        }
        file->points.push_back(point);
      }
    }
    at = bytes.find(kMagic, at + count * size);
  }
  if (file->frames.empty())
    return {nullptr, "There is no picture in it.", {}};

  PhIldaRead read{std::move(file), {}, {}};
  if (isCut)
    read.leftOut = "The file ends before it is over.";
  if (unknown > 0)
    read.leftOut +=
        std::format("{}{} of its parts {} of a kind that is not in the format.",
                    isCut ? " " : "", unknown, unknown == 1 ? "is" : "are");
  return read;
}
