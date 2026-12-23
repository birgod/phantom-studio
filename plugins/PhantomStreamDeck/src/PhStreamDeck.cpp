#include "PhStreamDeck.hpp"

#include <codec/image/impl/PhJpegCodec.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace {

using Family = PhStreamDeckFamily;
using Turn = PhStreamDeckTurn;
using Kind = PhStreamDeckEvent::Kind;

constexpr PhStreamDeckModel kModels[] = {
    {0x0060, "Stream Deck (2017)", Family::Original, Turn::Half, 5, 3, 72, 72},
    {0x006D, "Stream Deck (2019)", Family::Current, Turn::Half, 5, 3, 72, 72},
    {0x0080, "Stream Deck MK.2", Family::Current, Turn::Half, 5, 3, 72, 72},
    {0x00A5, "Stream Deck MK.2", Family::Current, Turn::Half, 5, 3, 72, 72},
    {0x00B9, "Stream Deck Module 15", Family::Current, Turn::Half, 5, 3, 72,
     72},
    {0x0063, "Stream Deck Mini", Family::Mini, Turn::Transposed, 3, 2, 80, 80},
    {0x0090, "Stream Deck Mini", Family::Mini, Turn::Transposed, 3, 2, 80, 80},
    {0x00B3, "Stream Deck Mini", Family::Mini, Turn::Transposed, 3, 2, 80, 80},
    {0x00B8, "Stream Deck Module 6", Family::Mini, Turn::Transposed, 3, 2, 80,
     80},
    {0x006C, "Stream Deck XL", Family::Current, Turn::Half, 8, 4, 96, 96},
    {0x008F, "Stream Deck XL", Family::Current, Turn::Half, 8, 4, 96, 96},
    {0x00BA, "Stream Deck Module 32", Family::Current, Turn::Half, 8, 4, 96,
     96},
    {0x009A, "Stream Deck Neo", Family::Current, Turn::Half, 4, 2, 96, 96, 2, 0,
     248, 58},
    {0x0084, "Stream Deck +", Family::Current, Turn::None, 4, 2, 120, 120, 0, 4,
     800, 100},
    {0x00C6, "Stream Deck + XL", Family::Current, Turn::Left, 9, 4, 112, 112, 0,
     6, 1200, 100},
    {0x0086, "Stream Deck Pedal", Family::Current, Turn::None, 3, 1},
};

// Longest report, with its id. The first model's pictures come in two halves.
constexpr size_t kReport = 1024;
constexpr size_t kOriginalReport = 8191;
constexpr size_t kFeature = 32;
constexpr size_t kOldFeature = 17;

uint8_t low(size_t value) { return static_cast<uint8_t>(value & 0xFF); }
uint8_t high(size_t value) { return static_cast<uint8_t>(value >> 8 & 0xFF); }

// The first model counts each row from the right.
size_t asTheDeckCounts(const PhStreamDeckModel &model, size_t index) {
  if (model.family != Family::Original)
    return index;
  const auto columns = static_cast<size_t>(model.columns);
  return index / columns * columns + (columns - 1 - index % columns);
}

// `picture` as it has to lie.
PhImage turned(const PhImage &picture, Turn turn) {
  const int width = picture.width();
  const int height = picture.height();
  const bool sideways = turn == Turn::Left || turn == Turn::Transposed;
  PhImage out(sideways ? height : width, sideways ? width : height,
              PhPixelFormat::RGB8);
  const uint8_t *from = picture.data();
  uint8_t *to = out.data();
  for (int y = 0; y < out.height(); ++y)
    for (int x = 0; x < out.width(); ++x) {
      int sx = x;
      int sy = y;
      switch (turn) {
      case Turn::None:
        break;
      case Turn::Half:
        sx = width - 1 - x;
        sy = height - 1 - y;
        break;
      case Turn::Left:
        sx = width - 1 - y;
        sy = x;
        break;
      case Turn::Transposed:
        sx = y;
        sy = x;
        break;
      }
      std::memcpy(to, from + (static_cast<size_t>(sy) * width + sx) * 3, 3);
      to += 3;
    }
  return out;
}

// 24 bits a pixel, from the bottom row up.
PhByteArray bitmap(const PhImage &picture) {
  constexpr size_t kHeader = 54;
  const auto width = static_cast<size_t>(picture.width());
  const auto height = static_cast<size_t>(picture.height());
  const size_t row = (width * 3 + 3) / 4 * 4;
  PhByteArray file;
  file.resize(kHeader + row * height);
  auto *out = reinterpret_cast<uint8_t *>(file.data());
  std::memset(out, 0, file.size());
  const auto put32 = [&](size_t at, size_t value) {
    for (size_t i = 0; i < 4; ++i)
      out[at + i] = static_cast<uint8_t>(value >> (8 * i) & 0xFF);
  };
  out[0] = 'B';
  out[1] = 'M';
  put32(2, file.size());
  put32(10, kHeader);
  put32(14, 40);
  put32(18, width);
  put32(22, height);
  out[26] = 1;
  out[28] = 24;
  put32(34, row * height);
  const uint8_t *in = picture.data();
  for (size_t y = 0; y < height; ++y)
    for (size_t x = 0; x < width; ++x) {
      const uint8_t *pixel = in + (y * width + x) * 3;
      uint8_t *to = out + kHeader + (height - 1 - y) * row + x * 3;
      to[0] = pixel[2];
      to[1] = pixel[1];
      to[2] = pixel[0];
    }
  return file;
}

// The file cut into reports of `size` bytes, `head` making the first bytes of
// each from its number, what it holds and whether it is the last.
template <typename Head>
std::vector<std::vector<uint8_t>> cut(const PhByteArray &file, size_t size,
                                      size_t header, size_t piece, Head head) {
  std::vector<std::vector<uint8_t>> reports;
  const auto *bytes = reinterpret_cast<const uint8_t *>(file.data());
  for (size_t at = 0; at < file.size(); at += piece) {
    const size_t length = std::min(piece, file.size() - at);
    std::vector<uint8_t> report(size, 0);
    head(report, reports.size(), length, at + length == file.size());
    std::copy_n(bytes + at, length, report.begin() + header);
    reports.push_back(std::move(report));
  }
  return reports;
}

std::vector<std::vector<uint8_t>> currentPicture(uint8_t command, uint8_t index,
                                                 const PhByteArray &file) {
  constexpr size_t kHeader = 8;
  return cut(file, kReport, kHeader, kReport - kHeader,
             [&](std::vector<uint8_t> &report, size_t number, size_t length,
                 bool last) {
               const uint8_t head[kHeader] = {
                   0x02,        command,      index,       uint8_t(last),
                   low(length), high(length), low(number), high(number)};
               std::copy_n(head, kHeader, report.begin());
             });
}

} // namespace

std::span<const PhStreamDeckModel> PhStreamDeckModel::all() { return kModels; }

const PhStreamDeckModel *PhStreamDeckModel::of(uint16_t product) {
  const auto found =
      std::ranges::find(kModels, product, &PhStreamDeckModel::product);
  return found == std::end(kModels) ? nullptr : found;
}

// ── What it says ───────────────────────────────────────────────────────────

PhStreamDeckReader::PhStreamDeckReader(const PhStreamDeckModel &model)
    : _model(model), _keys(static_cast<size_t>(model.keys())),
      _dials(static_cast<size_t>(model.dials)) {}

void PhStreamDeckReader::take(Kind kind, std::vector<bool> &was, size_t index,
                              bool down,
                              std::vector<PhStreamDeckEvent> &events) {
  if (was[index] == down)
    return;
  was[index] = down;
  events.push_back({kind, static_cast<int>(index) + 1, down ? 1 : 0});
}

std::vector<PhStreamDeckEvent>
PhStreamDeckReader::read(std::span<const uint8_t> report) {
  std::vector<PhStreamDeckEvent> events;
  if (report.empty() || report[0] != 0x01)
    return events;
  const bool current = _model.family == Family::Current;
  const uint8_t command = current && report.size() > 1 ? report[1] : 0x00;
  const size_t start = current ? 4 : 1;
  const auto word = [&](size_t at) {
    return static_cast<float>(report[at] | report[at + 1] << 8);
  };

  if (command == 0x00) {
    if (report.size() < start + _keys.size())
      return events;
    for (size_t i = 0; i < _keys.size(); ++i)
      take(Kind::Key, _keys, i, report[start + asTheDeckCounts(_model, i)] != 0,
           events);
  } else if (command == 0x03 && !_dials.empty()) {
    if (report.size() < start + 1 + _dials.size())
      return events;
    for (size_t i = 0; i < _dials.size(); ++i) {
      const uint8_t value = report[start + 1 + i];
      if (report[start] == 0x00)
        take(Kind::DialPress, _dials, i, value != 0, events);
      else if (report[start] == 0x01 && value != 0)
        events.push_back({Kind::DialTurn, static_cast<int>(i) + 1,
                          static_cast<int8_t>(value)});
    }
  } else if (command == 0x02 && _model.stripWidth > 0) {
    const auto place = [&](size_t at) {
      return PhVector2f(
          std::clamp(word(at) / static_cast<float>(_model.stripWidth), 0.0f,
                     1.0f),
          std::clamp(word(at + 2) / static_cast<float>(_model.stripHeight),
                     0.0f, 1.0f));
    };
    if (report.size() < 10)
      return events;
    PhStreamDeckEvent event;
    event.at = event.to = place(6);
    if (report[4] == 0x01)
      event.kind = Kind::Tap;
    else if (report[4] == 0x02)
      event.kind = Kind::Hold;
    else if (report[4] == 0x03 && report.size() >= 14) {
      event.kind = Kind::Swipe;
      event.to = place(10);
    } else
      return events;
    events.push_back(event);
  }
  return events;
}

std::vector<PhStreamDeckEvent> PhStreamDeckReader::letGo() {
  std::vector<PhStreamDeckEvent> events;
  for (size_t i = 0; i < _keys.size(); ++i)
    take(Kind::Key, _keys, i, false, events);
  for (size_t i = 0; i < _dials.size(); ++i)
    take(Kind::DialPress, _dials, i, false, events);
  return events;
}

// ── What it is told ────────────────────────────────────────────────────────

namespace PhStreamDeckReports {

PhByteArray encode(const PhStreamDeckModel &model, const PhImage &picture) {
  if (!picture.isValid() || picture.format() != PhPixelFormat::RGB8)
    return {};
  const PhImage lying = turned(picture, model.turn);
  if (model.family != Family::Current)
    return bitmap(lying);
  PhByteArray file;
  if (!PhJpegCodec().encode({lying.data(), lying.width(), lying.height(), 3},
                            file, {{"quality", PhVariant(92)}}))
    return {};
  return file;
}

std::vector<std::vector<uint8_t>> keyPicture(const PhStreamDeckModel &model,
                                             int key, const PhByteArray &file) {
  if (key < 1 || key > model.pictureKeys() || file.empty())
    return {};
  const auto index = static_cast<uint8_t>(
      asTheDeckCounts(model, static_cast<size_t>(key - 1)));
  if (model.family == Family::Current)
    return currentPicture(0x07, index, file);

  constexpr size_t kHeader = 16;
  const bool original = model.family == Family::Original;
  const size_t size = original ? kOriginalReport : kReport;
  // The first model takes two halves and no other number of pieces.
  const size_t piece = original ? (file.size() + 1) / 2 : size - kHeader;
  if (piece > size - kHeader)
    return {};
  return cut(
      file, size, kHeader, piece,
      [&](std::vector<uint8_t> &report, size_t number, size_t, bool last) {
        report[0] = 0x02;
        report[1] = 0x01;
        report[2] = low(number + (original ? 1 : 0));
        report[4] = last ? 1 : 0;
        report[5] = static_cast<uint8_t>(index + 1);
      });
}

std::vector<std::vector<uint8_t>> stripPicture(const PhStreamDeckModel &model,
                                               const PhByteArray &file) {
  if (model.stripWidth == 0 || file.empty())
    return {};
  return currentPicture(0x0B, 0, file);
}

std::vector<uint8_t> brightness(const PhStreamDeckModel &model, int percent) {
  const auto level = static_cast<uint8_t>(std::clamp(percent, 0, 100));
  std::vector<uint8_t> report;
  if (model.family == Family::Current) {
    report = {0x03, 0x08, level};
    report.resize(kFeature, 0);
  } else {
    report = {0x05, 0x55, 0xAA, 0xD1, 0x01, level};
    report.resize(kOldFeature, 0);
  }
  return report;
}

std::vector<uint8_t> plainKeyColor(int key, uint8_t r, uint8_t g, uint8_t b) {
  std::vector<uint8_t> report{0x03, 0x06, static_cast<uint8_t>(key - 1),
                              r,    g,    b};
  report.resize(kFeature, 0);
  return report;
}

std::vector<uint8_t> logo(const PhStreamDeckModel &model) {
  const bool current = model.family == Family::Current;
  std::vector<uint8_t> report = current ? std::vector<uint8_t>{0x03, 0x02}
                                        : std::vector<uint8_t>{0x0B, 0x63};
  report.resize(current ? kFeature : kOldFeature, 0);
  return report;
}

} // namespace PhStreamDeckReports

PhSensorFields phSensorFields(const PhStreamDeckFrame &frame) {
  static constexpr const char *kNames[] = {"key", "dial press", "dial turn",
                                           "tap", "hold",       "swipe"};
  const PhStreamDeckEvent &event = frame.event;
  return {{"what", std::string(kNames[static_cast<size_t>(event.kind)])},
          {"number", int64_t(event.number)},
          {"value", int64_t(event.value)},
          {"x", double(event.at.x())},
          {"y", double(event.at.y())},
          {"toX", double(event.to.x())},
          {"toY", double(event.to.y())}};
}
