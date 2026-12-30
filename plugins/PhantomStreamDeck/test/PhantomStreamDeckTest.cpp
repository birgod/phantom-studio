#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <font/PhFontChoice.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhFontFallback.hpp>
#include <font/PhFontSystem.hpp>
#include <graph/PhGraphPort.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include "PhStreamDeck.hpp"
#include "PhStreamDeckDrawing.hpp"
#include "PhStreamDeckHid.hpp"
#include "PhStreamDeckNodes.hpp"
#include "PhStreamDeckResource.hpp"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;
using Kind = PhStreamDeckEvent::Kind;

constexpr uint16_t kMk2 = 0x0080;
constexpr uint16_t kOriginal = 0x0060;
constexpr uint16_t kMini = 0x0063;
constexpr uint16_t kXl = 0x006C;
constexpr uint16_t kNeo = 0x009A;
constexpr uint16_t kPlus = 0x0084;
constexpr uint16_t kPlusXl = 0x00C6;
constexpr uint16_t kPedal = 0x0086;

const PhStreamDeckModel &modelOf(uint16_t product) {
  const PhStreamDeckModel *model = PhStreamDeckModel::of(product);
  EXPECT_NE(model, nullptr);
  return *model;
}

const PhColor kRed(1.0f, 0.0f, 0.0f);
const PhColor kGreen(0.0f, 1.0f, 0.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f);

bool isLike(const PhColor &a, const PhColor &b) {
  return std::abs(a.r - b.r) < 0.15f && std::abs(a.g - b.g) < 0.15f &&
         std::abs(a.b - b.b) < 0.15f;
}
::testing::AssertionResult looks(const PhImage &image, int x, int y,
                                 const PhColor &color) {
  const PhColor is = image.getPixel(x, y);
  if (isLike(is, color))
    return ::testing::AssertionSuccess();
  return ::testing::AssertionFailure()
         << "(" << x << ", " << y << ") is " << is.toHex();
}

// How many pixels are not of `color`.
int othersThan(const PhImage &image, const PhColor &color) {
  int others = 0;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x)
      others += !isLike(image.getPixel(x, y), color);
  return others;
}

// The file in reports of the current family, checked on the way.
PhByteArray fileIn(const std::vector<Bytes> &reports, uint8_t command,
                   uint8_t index) {
  PhByteArray file;
  for (size_t i = 0; i < reports.size(); ++i) {
    const Bytes &r = reports[i];
    EXPECT_EQ(r.size(), 1024u);
    EXPECT_EQ(r[0], 0x02);
    EXPECT_EQ(r[1], command);
    EXPECT_EQ(r[2], index);
    EXPECT_EQ(r[3], i + 1 == reports.size() ? 1 : 0);
    EXPECT_EQ(r[6] | r[7] << 8, static_cast<int>(i));
    file.append(r.data() + 8, static_cast<size_t>(r[4] | r[5] << 8));
  }
  return file;
}

// A picture with a red corner at the top left, a green one at the top right,
// and blue elsewhere.
PhImage corners(int width, int height) {
  PhImage image(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      image.setPixel(x, y,
                     y >= height / 2 ? kBlue
                     : x < width / 2 ? kRed
                                     : kGreen);
  return image;
}

// Decks that are plugged in, pressed and looked at by the test.
class FakeHid : public PhStreamDeckHid {
public:
  void plug(uint16_t product, const std::string &serial) {
    const std::lock_guard lock(_mutex);
    _infos.push_back({product, serial, "path of " + serial});
  }
  void unplug(const std::string &serial) {
    const std::lock_guard lock(_mutex);
    std::erase_if(_infos,
                  [&](const Info &each) { return each.serial == serial; });
    _heard.notify_all();
  }
  // As the deck says it.
  void say(Bytes report) {
    const std::lock_guard lock(_mutex);
    _said.push_back(std::move(report));
    _heard.notify_all();
  }
  std::string opened() const {
    const std::lock_guard lock(_mutex);
    return _opened;
  }
  std::vector<Bytes> features() const {
    const std::lock_guard lock(_mutex);
    return _features;
  }
  // The last whole picture on a key (0x07) or the strip (0x0B), as it is seen
  // on a deck that turns nothing.
  std::shared_ptr<PhImage> picture(uint8_t command, uint8_t index) const {
    const std::lock_guard lock(_mutex);
    const auto found = _pictures.find({command, index});
    if (found == _pictures.end())
      return nullptr;
    auto image = std::make_shared<PhImage>();
    const PhByteArray file = fileIn(found->second, command, index);
    return PhDecodeImage(file.data(), file.size(), *image, "jpg") ? image
                                                                  : nullptr;
  }
  int pictureCount() const {
    const std::lock_guard lock(_mutex);
    return _count;
  }

  std::vector<Info> list() override {
    const std::lock_guard lock(_mutex);
    return _infos;
  }
  std::unique_ptr<Deck> open(const Info &info, std::string &) override {
    const std::lock_guard lock(_mutex);
    _opened = info.serial;
    _said.clear();
    return std::make_unique<FakeDeck>(*this, info.serial);
  }

private:
  struct FakeDeck : Deck {
    FakeDeck(FakeHid &hid, std::string serial)
        : hid(hid), serial(std::move(serial)) {}
    bool isThere() const {
      return std::ranges::any_of(
          hid._infos, [&](const Info &each) { return each.serial == serial; });
    }
    int read(std::span<uint8_t> out, std::chrono::milliseconds most) override {
      std::unique_lock lock(hid._mutex);
      hid._heard.wait_for(lock, most,
                          [&] { return !hid._said.empty() || !isThere(); });
      if (!isThere())
        return -1;
      if (hid._said.empty())
        return 0;
      const Bytes report = std::move(hid._said.front());
      hid._said.pop_front();
      std::copy(report.begin(), report.end(), out.begin());
      return static_cast<int>(report.size());
    }
    bool write(const Bytes &report) override {
      const std::lock_guard lock(hid._mutex);
      if (!isThere())
        return false;
      const std::pair where{report[1], report[2]};
      if (report[6] == 0 && report[7] == 0)
        hid._coming[where].clear();
      hid._coming[where].push_back(report);
      if (report[3] == 1) {
        hid._pictures[where] = hid._coming[where];
        ++hid._count;
      }
      return true;
    }
    bool sendFeature(const Bytes &report) override {
      const std::lock_guard lock(hid._mutex);
      hid._features.push_back(report);
      return isThere();
    }
    FakeHid &hid;
    std::string serial;
  };

  mutable std::mutex _mutex;
  std::condition_variable _heard;
  std::vector<Info> _infos;
  std::deque<Bytes> _said;
  std::vector<Bytes> _features;
  std::map<std::pair<uint8_t, uint8_t>, std::vector<Bytes>> _coming;
  std::map<std::pair<uint8_t, uint8_t>, std::vector<Bytes>> _pictures;
  int _count = 0;
  std::string _opened;
};

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds timeout = 5s) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (!is()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

// The report of a deck whose keys `down` are held.
Bytes keysReport(uint16_t product, std::vector<int> down) {
  Bytes report(4 + static_cast<size_t>(modelOf(product).keys()), 0);
  report[0] = 0x01;
  report[2] = static_cast<uint8_t>(modelOf(product).keys());
  for (const int key : down)
    report[static_cast<size_t>(3 + key)] = 1;
  return report;
}
Bytes dialReport(uint8_t what, std::vector<int> values) {
  Bytes report{0x01, 0x03, static_cast<uint8_t>(values.size() + 1), 0x00, what};
  for (const int value : values)
    report.push_back(static_cast<uint8_t>(value));
  return report;
}
Bytes touchReport(uint8_t what, int x, int y, int toX = 0, int toY = 0) {
  Bytes report{0x01, 0x02, 0x0A, 0x00, what, 0x00};
  for (const int value : {x, y, toX, toY}) {
    report.push_back(static_cast<uint8_t>(value & 0xFF));
    report.push_back(static_cast<uint8_t>(value >> 8));
  }
  return report;
}

struct Rig {
  std::shared_ptr<FakeHid> hid = std::make_shared<FakeHid>();
  std::shared_ptr<PhStreamDeckResource> deck =
      std::make_shared<PhStreamDeckResource>();
  uint16_t product;

  // A Stream Deck + shows pictures the way they are sent, so that is the one
  // to look at.
  explicit Rig(uint16_t product = kPlus) : product(product) {
    hid->plug(product, "A1");
    deck->setHid(hid);
  }
  ~Rig() {
    while (deck->isEnabled())
      deck->disable();
  }
  void open() {
    deck->enable();
    EXPECT_TRUE(eventually([&] { return deck->isStreaming(); }))
        << deck->status().message;
  }
  void press(std::vector<int> keys) {
    hid->say(keysReport(product, std::move(keys)));
  }
  // The middle of a corner of the key, away from a text and a frame.
  bool shows(int key, const PhColor &color, int x = 14, int y = 14) const {
    const auto image = hid->picture(0x07, static_cast<uint8_t>(key - 1));
    return image && isLike(image->getPixel(x, y), color);
  }
};

int pulses(PhGraphNode &node, const char *name, uint64_t &seen) {
  const uint64_t revision = node.findOutput(name)->revision();
  const int fired = revision != seen;
  seen = revision;
  return fired;
}

} // namespace

// ── What it says ───────────────────────────────────────────────────────────

TEST(PhStreamDeck, EveryModelIsWhole) {
  for (const PhStreamDeckModel &model : PhStreamDeckModel::all()) {
    EXPECT_EQ(PhStreamDeckModel::of(model.product), &model) << model.name;
    EXPECT_GT(model.keys(), 0) << model.name;
    EXPECT_EQ(model.keyWidth > 0, model.pictureKeys() > 0) << model.name;
    if (model.parts() > 0)
      EXPECT_EQ(model.stripWidth % model.parts(), 0) << model.name;
  }
  EXPECT_EQ(PhStreamDeckModel::of(0x1234), nullptr);
}

TEST(PhStreamDeck, KeysAreHeardAsTheyChange) {
  PhStreamDeckReader reader(modelOf(kMk2));
  using Events = std::vector<PhStreamDeckEvent>;
  EXPECT_EQ(reader.read(keysReport(kMk2, {1})), (Events{{Kind::Key, 1, 1}}));
  EXPECT_TRUE(reader.read(keysReport(kMk2, {1})).empty());
  EXPECT_EQ(reader.read(keysReport(kMk2, {15})),
            (Events{{Kind::Key, 1, 0}, {Kind::Key, 15, 1}}));
  EXPECT_EQ(reader.letGo(), (Events{{Kind::Key, 15, 0}}));
  EXPECT_TRUE(reader.letGo().empty());
}

TEST(PhStreamDeck, TheFirstModelCountsFromTheRight) {
  PhStreamDeckReader reader(modelOf(kOriginal));
  Bytes report(17, 0);
  report[0] = 0x01;
  report[1] = 1; // its first key is at the top right
  auto events = reader.read(report);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].number, 5);
  report[1] = 0;
  report[15] = 1; // and its last at the bottom left
  events = reader.read(report);
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[1].number, 11);
}

TEST(PhStreamDeck, AMiniAndAPedalAreHeard) {
  PhStreamDeckReader mini(modelOf(kMini));
  Bytes report(65, 0);
  report[0] = 0x01;
  report[6] = 1;
  auto events = mini.read(report);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].number, 6);

  PhStreamDeckReader pedal(modelOf(kPedal));
  events = pedal.read(keysReport(kPedal, {2}));
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].number, 2);

  // The two below a Neo's strip come after its keys.
  PhStreamDeckReader neo(modelOf(kNeo));
  events = neo.read(keysReport(kNeo, {10}));
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].number, 10);
}

TEST(PhStreamDeck, DialsAndTheStripAreHeard) {
  PhStreamDeckReader reader(modelOf(kPlus));
  using Events = std::vector<PhStreamDeckEvent>;
  EXPECT_EQ(reader.read(dialReport(0x01, {3, 0, 0, -2})),
            (Events{{Kind::DialTurn, 1, 3}, {Kind::DialTurn, 4, -2}}));
  EXPECT_EQ(reader.read(dialReport(0x00, {0, 1, 0, 0})),
            (Events{{Kind::DialPress, 2, 1}}));
  EXPECT_EQ(reader.read(dialReport(0x00, {0, 0, 0, 0})),
            (Events{{Kind::DialPress, 2, 0}}));

  auto events = reader.read(touchReport(0x01, 400, 25));
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, Kind::Tap);
  EXPECT_FLOAT_EQ(events[0].at.x(), 0.5f);
  EXPECT_FLOAT_EQ(events[0].at.y(), 0.25f);
  events = reader.read(touchReport(0x03, 0, 0, 200, 50));
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].kind, Kind::Swipe);
  EXPECT_FLOAT_EQ(events[0].to.x(), 0.25f);
}

TEST(PhStreamDeck, WhatIsCutShortIsNotRead) {
  for (const uint16_t product : {kMk2, kOriginal, kMini, kNeo, kPlus, kPedal})
    for (const Bytes &whole :
         {keysReport(product, {1}), dialReport(0x01, {1, 1, 1, 1}),
          touchReport(0x03, 1, 1, 1, 1), Bytes{0x07, 1, 2, 3}})
      for (size_t size = 0; size <= whole.size(); ++size) {
        // Its own memory, so that a checker sees a read past its end.
        const Bytes report(whole.begin(), whole.begin() + size);
        PhStreamDeckReader(modelOf(product)).read(report);
      }
}

// ── What it is told ────────────────────────────────────────────────────────

TEST(PhStreamDeck, APictureIsTurnedForEachModel) {
  struct Case {
    uint16_t product;
    PhColor topLeft, topRight, bottomLeft, bottomRight;
  };
  // As they lie in the file, from the upright red, green, blue, blue.
  for (const Case &c : {Case{kPlus, kRed, kGreen, kBlue, kBlue},
                        Case{kXl, kBlue, kBlue, kGreen, kRed},
                        Case{kPlusXl, kGreen, kBlue, kRed, kBlue}}) {
    const PhStreamDeckModel &model = modelOf(c.product);
    const PhByteArray file = PhStreamDeckReports::encode(
        model, corners(model.keyWidth, model.keyHeight));
    PhImage image;
    ASSERT_TRUE(PhDecodeImage(file.data(), file.size(), image, "jpg"));
    const int last = image.width() - 9;
    const int bottom = image.height() - 9;
    EXPECT_TRUE(looks(image, 8, 8, c.topLeft)) << model.name;
    EXPECT_TRUE(looks(image, last, 8, c.topRight)) << model.name;
    EXPECT_TRUE(looks(image, 8, bottom, c.bottomLeft)) << model.name;
    EXPECT_TRUE(looks(image, last, bottom, c.bottomRight)) << model.name;
  }
}

TEST(PhStreamDeck, APictureIsCutIntoReports) {
  const PhStreamDeckModel &model = modelOf(kXl);
  PhByteArray file(2500);
  for (size_t i = 0; i < file.size(); ++i)
    file[i] = static_cast<uint8_t>(i * 7);
  const auto reports = PhStreamDeckReports::keyPicture(model, 32, file);
  ASSERT_EQ(reports.size(), 3u);
  const PhByteArray back = fileIn(reports, 0x07, 31);
  ASSERT_EQ(back.size(), file.size());
  EXPECT_TRUE(std::equal(back.data(), back.data() + back.size(), file.data()));

  // One that fills its reports to the brim has no empty one after it.
  EXPECT_EQ(PhStreamDeckReports::keyPicture(model, 1, PhByteArray(2032)).size(),
            2u);
  EXPECT_TRUE(PhStreamDeckReports::keyPicture(model, 33, file).empty());
  EXPECT_TRUE(PhStreamDeckReports::stripPicture(model, file).empty());
}

TEST(PhStreamDeck, TheFirstGenerationsTakeBitmaps) {
  const PhStreamDeckModel &original = modelOf(kOriginal);
  PhByteArray file = PhStreamDeckReports::encode(original, corners(72, 72));
  ASSERT_EQ(file.size(), 54u + 72 * 72 * 3);
  EXPECT_EQ(file[0], 'B');
  EXPECT_EQ(file[1], 'M');
  EXPECT_EQ(file[18], 72);
  EXPECT_EQ(file[28], 24);
  // The bottom row first, in blue, green and red: turned by half, that is the
  // upright top one, from the right.
  EXPECT_EQ(file[54 + 1], 255) << "green";
  EXPECT_EQ(file[54 + 71 * 3 + 2], 255) << "red";

  auto reports = PhStreamDeckReports::keyPicture(original, 1, file);
  ASSERT_EQ(reports.size(), 2u);
  EXPECT_EQ(reports[0].size(), 8191u);
  EXPECT_EQ(Bytes(reports[0].begin(), reports[0].begin() + 6),
            (Bytes{0x02, 0x01, 1, 0, 0, 5}));
  EXPECT_EQ(Bytes(reports[1].begin(), reports[1].begin() + 6),
            (Bytes{0x02, 0x01, 2, 0, 1, 5}));
  EXPECT_EQ(reports[1][16], file[7803]);

  const PhStreamDeckModel &mini = modelOf(kMini);
  file = PhStreamDeckReports::encode(mini, corners(80, 80));
  ASSERT_EQ(file.size(), 54u + 80 * 80 * 3);
  reports = PhStreamDeckReports::keyPicture(mini, 6, file);
  ASSERT_EQ(reports.size(), 20u); // 19254 bytes in pieces of 1008
  EXPECT_EQ(Bytes(reports[0].begin(), reports[0].begin() + 6),
            (Bytes{0x02, 0x01, 0, 0, 0, 6}));
  EXPECT_EQ(Bytes(reports[19].begin(), reports[19].begin() + 6),
            (Bytes{0x02, 0x01, 19, 0, 1, 6}));
}

TEST(PhStreamDeck, FeaturesHaveTheLengthTheFamilyTakes) {
  Bytes report = PhStreamDeckReports::brightness(modelOf(kXl), 40);
  EXPECT_EQ(report.size(), 32u);
  EXPECT_EQ(Bytes(report.begin(), report.begin() + 3), (Bytes{0x03, 0x08, 40}));
  report = PhStreamDeckReports::brightness(modelOf(kMini), 400);
  EXPECT_EQ(report.size(), 17u);
  EXPECT_EQ(Bytes(report.begin(), report.begin() + 6),
            (Bytes{0x05, 0x55, 0xAA, 0xD1, 0x01, 100}));
}

// ── Drawing ────────────────────────────────────────────────────────────────

TEST(PhStreamDeckDrawing, APictureFillsTheKeyOverItsColour) {
  auto wide = std::make_shared<PhImage>(400, 100, PhPixelFormat::RGBA8);
  wide->fill(uint8_t{0}, 255, 0);
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 100; ++x)
      wide->setPixel(x, y, kRed); // off the key
  for (int y = 0; y < 50; ++y)
    for (int x = 100; x < 400; ++x)
      wide->setPixel(x, y, PhColor(0.0f, 0.0f, 0.0f, 0.0f)); // see-through
  PhStreamDeckLook look;
  look.color = kBlue;
  look.image = wide;
  const PhImage key = phDrawStreamDeckLook(look, 72, 72, {});
  EXPECT_TRUE(looks(key, 36, 10, kBlue));
  EXPECT_TRUE(looks(key, 1, 60, kGreen));
  EXPECT_TRUE(looks(key, 70, 60, kGreen));
}

TEST(PhStreamDeckDrawing, ATextIsMadeToFit) {
  const PhFontChoice font{PhPanelPainter::systemFace()};
  if (!font.isReady())
    GTEST_SKIP() << "no font on this machine";
  PhStreamDeckLook look;
  const PhColor black(0.0f, 0.0f, 0.0f);
  for (const char *text :
       {"GO", "Start the show", "One\nTwo",
        "\xE7\x85\xA7\xE6\x98\x8E\xE3\x82\x92\xE3\x81\x99"
        "\xE3\x81\xB9\xE3\x81\xA6\xE6\xB6\x88\xE3\x81\x99"}) {
    look.text = text;
    const PhImage key = phDrawStreamDeckLook(look, 96, 96, font);
    EXPECT_GT(othersThan(key, black), 60) << text;
    // Nothing is cut off at the edge.
    for (int i = 0; i < 96; ++i) {
      EXPECT_TRUE(looks(key, 0, i, black)) << text;
      EXPECT_TRUE(looks(key, 95, i, black)) << text;
      EXPECT_TRUE(looks(key, i, 0, black)) << text;
      EXPECT_TRUE(looks(key, i, 95, black)) << text;
    }
  }
  // One that never fits is cut, and not for ever tried.
  look.text = std::string(3000, 'W');
  phDrawStreamDeckLook(look, 96, 96, font);
  look.text = std::string(3000, '\n') + "\xFF\xC0";
  phDrawStreamDeckLook(look, 96, 96, font);
}

TEST(PhStreamDeckDrawing, LettersTheFontHasNotAreOfAnother) {
  const auto file = PhFontSystem::faceFor("Arial");
  const auto latin = std::make_shared<PhFontFace>();
  const auto japanese = phUsualFace();
  if (!file || !latin->open(file->file, file->index) || !japanese ||
      latin->hasGlyph(U'あ') || !japanese->hasGlyph(U'あ'))
    GTEST_SKIP() << "none of the fonts this goes by on this computer";
  const PhColor black(0.0f, 0.0f, 0.0f);
  const auto key = [&](const char *text, const PhFontChoice &font) {
    PhStreamDeckLook look;
    look.text = text;
    return phDrawStreamDeckLook(look, 96, 96, font);
  };
  const auto differ = [](const PhImage &a, const PhImage &b) {
    int count = 0;
    for (int y = 0; y < 96; ++y)
      for (int x = 0; x < 96; ++x)
        count += !isLike(a.getPixel(x, y), b.getPixel(x, y));
    return count;
  };
  // With none chosen it is of one of the computer's, and no box.
  EXPECT_GT(differ(key("あ", {latin}), key("い", {latin})), 60);
  const PhImage full = key("あ", {latin, japanese});
  EXPECT_GT(othersThan(full, black), 60);
  EXPECT_LT(othersThan(key("あ", {latin, japanese, 0.5f}), black),
            othersThan(full, black) / 2);
  // As far up as it says.
  const auto topOf = [&](const PhImage &image) {
    for (int y = 0; y < 96; ++y)
      for (int x = 0; x < 96; ++x)
        if (!isLike(image.getPixel(x, y), black))
          return y;
    return 96;
  };
  EXPECT_LT(topOf(key("あ", {latin, japanese, 0.5f, 0.3f})),
            topOf(key("あ", {latin, japanese, 0.5f})) - 5);
  // Those of the font stay as they are.
  EXPECT_EQ(differ(key("Go", {latin, japanese, 0.5f}), key("Go", {latin})), 0);
}

// ── The device ─────────────────────────────────────────────────────────────

TEST(PhStreamDeckResource, ShowsWhatTheAssetSays) {
  Rig rig;
  PhStreamDeckKey one;
  one.number = 1;
  one.color = kRed;
  PhStreamDeckKey dial;
  dial.place = PhStreamDeckPlace::Strip;
  dial.number = 2;
  dial.color = kGreen;
  rig.deck->setKeys({one, dial});
  rig.deck->setBrightness(0.4f);
  rig.open();
  // Every key, the others dark over the logo, and the strip.
  ASSERT_TRUE(eventually([&] { return rig.hid->pictureCount() == 9; }));
  EXPECT_TRUE(rig.shows(1, kRed));
  EXPECT_TRUE(rig.shows(8, PhColor(0.0f, 0.0f, 0.0f)));
  const auto strip = rig.hid->picture(0x0B, 0);
  ASSERT_TRUE(strip);
  EXPECT_EQ(strip->width(), 800);
  EXPECT_TRUE(looks(*strip, 100, 50, PhColor(0.0f, 0.0f, 0.0f)));
  EXPECT_TRUE(looks(*strip, 300, 50, kGreen));
  EXPECT_TRUE(looks(*strip, 500, 50, PhColor(0.0f, 0.0f, 0.0f)));
  EXPECT_EQ(rig.hid->features().front(),
            PhStreamDeckReports::brightness(modelOf(kPlus), 40));

  // Only what changed is sent again.
  one.color = kBlue;
  rig.deck->setKeys({one, dial});
  ASSERT_TRUE(eventually([&] { return rig.shows(1, kBlue); }));
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(rig.hid->pictureCount(), 10);

  // Its logo is back when nobody uses it.
  rig.deck->disable();
  EXPECT_EQ(rig.hid->features().back(),
            PhStreamDeckReports::logo(modelOf(kPlus)));
}

TEST(PhStreamDeckResource, ShowsAPictureOfTheProject) {
  const auto file =
      std::filesystem::temp_directory_path() /
      ("PhStreamDeckTest_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()) +
       ".png");
  PhImage red(40, 40, PhPixelFormat::RGB8);
  red.fill(uint8_t{255}, 0, 0);
  ASSERT_TRUE(PhWriteImage(file.string(), red));
  {
    Rig rig;
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setSourcePath(file.string());
    auto handed = std::make_shared<PhImageTextureResource>();
    handed->setImage(PhImage::createSolid(8, 8, kGreen));
    PhStreamDeckKey fromFile;
    fromFile.number = 3;
    fromFile.image = texture;
    PhStreamDeckKey fromPixels;
    fromPixels.number = 4;
    fromPixels.image = handed;
    rig.deck->setKeys({fromFile, fromPixels});
    rig.open();
    EXPECT_TRUE(eventually([&] { return rig.shows(3, kRed); }));
    EXPECT_TRUE(eventually([&] { return rig.shows(4, kGreen); }));
  }
  std::filesystem::remove(file);
}

TEST(PhStreamDeckResource, TheLastToShowSomethingIsSeen) {
  Rig rig;
  PhStreamDeckKey key;
  key.number = 2;
  key.color = kRed;
  rig.deck->setKeys({key});
  rig.open();
  ASSERT_TRUE(eventually([&] { return rig.shows(2, kRed); }));

  const int a = 0;
  const int b = 0;
  const auto show = [&](const void *owner, const PhColor &color) {
    PhStreamDeckShown shown;
    shown.color = color;
    rig.deck->show(owner, PhStreamDeckPlace::Key, 2, shown);
  };
  show(&a, kGreen);
  EXPECT_TRUE(eventually([&] { return rig.shows(2, kGreen); }));
  show(&b, kBlue);
  EXPECT_TRUE(eventually([&] { return rig.shows(2, kBlue); }));
  rig.deck->withdraw(&b);
  EXPECT_TRUE(eventually([&] { return rig.shows(2, kGreen); }));
  rig.deck->withdraw(&a);
  EXPECT_TRUE(eventually([&] { return rig.shows(2, kRed); }));

  rig.deck->setKeyText(2, "Hi");
  rig.deck->setKeyColor(2, kBlue);
  EXPECT_TRUE(eventually([&] { return rig.shows(2, kBlue); }));
  rig.deck->clearKey(2);
  EXPECT_TRUE(eventually([&] { return rig.shows(2, kRed); }));
}

TEST(PhStreamDeckResource, AHeldKeyIsFramed) {
  Rig rig;
  rig.open();
  ASSERT_TRUE(eventually([&] { return rig.hid->pictureCount() == 9; }));
  const PhColor white(1.0f, 1.0f, 1.0f);
  const PhColor black(0.0f, 0.0f, 0.0f);
  rig.press({5});
  EXPECT_TRUE(eventually([&] { return rig.shows(5, white, 2, 60); }));
  EXPECT_TRUE(rig.deck->isHeld(5));
  EXPECT_TRUE(rig.shows(5, black, 60, 60));
  rig.press({});
  EXPECT_TRUE(eventually([&] { return rig.shows(5, black, 2, 60); }));
  EXPECT_EQ(rig.deck->lastEvent(), "Key 5 released");

  rig.deck->setShowsPresses(false);
  std::this_thread::sleep_for(50ms);
  const int before = rig.hid->pictureCount();
  rig.press({5});
  ASSERT_TRUE(eventually([&] { return rig.deck->isHeld(5); }));
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(rig.hid->pictureCount(), before);
}

TEST(PhStreamDeckResource, ANeoLightsItsPlainKeys) {
  Rig rig(kNeo);
  PhStreamDeckKey key;
  key.number = 9;
  key.color = kGreen;
  rig.deck->setKeys({key});
  rig.open();
  EXPECT_TRUE(eventually([&] {
    const auto features = rig.hid->features();
    return std::ranges::find(features, PhStreamDeckReports::plainKeyColor(
                                           9, 0, 255, 0)) != features.end();
  }));
}

TEST(PhStreamDeckResource, GoesOnWhenItIsPluggedInAgain) {
  Rig rig;
  rig.open();
  rig.press({1});
  ASSERT_TRUE(eventually([&] { return rig.deck->isHeld(1); }));
  rig.hid->unplug("A1");
  EXPECT_TRUE(eventually([&] { return !rig.deck->isStreaming(); }));
  EXPECT_TRUE(eventually([&] { return !rig.deck->isHeld(1); }))
      << "a key held as it went away is let go";
  const int before = rig.hid->pictureCount();
  rig.hid->plug(kPlus, "A1");
  EXPECT_TRUE(eventually([&] { return rig.deck->isStreaming(); }));
  EXPECT_TRUE(eventually([&] { return rig.hid->pictureCount() == before + 9; }))
      << "all of it is shown again";
}

TEST(PhStreamDeckResource, IsChosenByItsSerialNumber) {
  Rig rig;
  rig.hid->plug(kXl, "B2");
  EXPECT_EQ(rig.deck->deckOptions(), "Stream Deck + (A1)\nStream Deck XL (B2)");
  rig.deck->setDeck("Stream Deck XL (B2)");
  rig.open();
  EXPECT_EQ(rig.hid->opened(), "B2");
  rig.deck->setDeck("Stream Deck XL (C3)");
  EXPECT_TRUE(eventually([&] {
    return rig.deck->status().message.find("C3) is not plugged in") !=
           std::string::npos;
  })) << rig.deck->status().message;
}

TEST(PhStreamDeckResource, ItsControlsCanBeRead) {
  Rig rig;
  EXPECT_TRUE(rig.deck->hasControl("key3"));
  EXPECT_TRUE(rig.deck->hasControl("dial1"));
  EXPECT_TRUE(rig.deck->hasControl("press4"));
  for (const char *name : {"key", "key0", "key3x", "dial-1", "cc3", ""})
    EXPECT_FALSE(rig.deck->hasControl(name)) << name;
  rig.open();
  EXPECT_FALSE(rig.deck->controlValue("dial2"));
  rig.hid->say(dialReport(0x01, {0, 10, 0, 0}));
  ASSERT_TRUE(
      eventually([&] { return rig.deck->controlValue("dial2").has_value(); }));
  EXPECT_NEAR(*rig.deck->controlValue("dial2"), 0.2, 1e-9);
  EXPECT_EQ(rig.deck->lastMoved().name, "dial2");
  rig.hid->say(dialReport(0x01, {0, -20, 0, 0}));
  EXPECT_TRUE(
      eventually([&] { return *rig.deck->controlValue("dial2") == 0.0; }));
  rig.press({3});
  EXPECT_TRUE(eventually([&] { return rig.deck->lastMoved().name == "key3"; }));
  EXPECT_EQ(rig.deck->controlValue("key3"), 1.0);
}

// ── In a graph ─────────────────────────────────────────────────────────────

TEST(PhStreamDeckNodes, AKeyIsHeardAlsoWhenItIsTapped) {
  Rig rig;
  rig.open();
  PhStreamDeckKeyNode node;
  node.setDevice(rig.deck);
  node.setKey(4);
  node.startNode();
  node.process();
  uint64_t pressed = 0;
  uint64_t released = 0;
  pulses(node, "pressed", pressed);
  pulses(node, "released", released);

  rig.press({4});
  rig.press({});
  rig.press({1});
  ASSERT_TRUE(eventually([&] { return rig.deck->isHeld(1); }));
  node.process();
  EXPECT_EQ(pulses(node, "pressed", pressed), 1);
  EXPECT_EQ(pulses(node, "released", released), 1);
  EXPECT_FALSE(node.findOutput("held")->value().toBool());
  EXPECT_EQ(node.findOutput("number")->value().toInteger(), 4);
  node.process();
  EXPECT_EQ(pulses(node, "pressed", pressed), 0);
  node.stopNode();
}

TEST(PhStreamDeckNodes, AnyKeyIsOneAStepAndIsLearned) {
  Rig rig;
  rig.open();
  PhStreamDeckKeyNode node;
  node.setDevice(rig.deck);
  node.setKey(0);
  node.startNode();
  node.process();
  rig.press({2});
  rig.press({2, 7});
  ASSERT_TRUE(eventually([&] { return rig.deck->isHeld(7); }));
  node.process();
  EXPECT_EQ(node.findOutput("number")->value().toInteger(), 2);
  node.process();
  EXPECT_EQ(node.findOutput("number")->value().toInteger(), 7);

  node.setLearn(true);
  rig.press({2, 7, 3});
  ASSERT_TRUE(eventually([&] { return rig.deck->isHeld(3); }));
  node.process();
  EXPECT_EQ(node.key(), 3);
  EXPECT_FALSE(node.learn());
  node.stopNode();
}

TEST(PhStreamDeckNodes, AKeyShowsWhatIsWiredWhileItPlays) {
  Rig rig;
  PhStreamDeckKey key;
  key.number = 6;
  key.color = kRed;
  rig.deck->setKeys({key});
  rig.open();
  PhStreamDeckKeyNode node;
  node.setDevice(rig.deck);
  node.setKey(6);
  node.startNode();
  node.process();
  ASSERT_TRUE(eventually([&] { return rig.shows(6, kRed); }));

  node.findInput("color")->setValue(PhVariant(std::string("#00ff00")));
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.shows(6, kGreen); }));
  node.findInput("color")->setValue(
      PhVariant(std::make_shared<PhColor>(0.0f, 0.0f, 1.0f)));
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.shows(6, kBlue); }));
  node.findInput("image")->setValue(
      PhVariant(PhImage::createSolid(16, 16, kGreen)));
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.shows(6, kGreen); }));

  // On another key: the first is as it was.
  node.setKey(5);
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.shows(5, kGreen); }));
  EXPECT_TRUE(eventually([&] { return rig.shows(6, kRed); }));
  node.stopNode();
  EXPECT_TRUE(
      eventually([&] { return rig.shows(5, PhColor(0.0f, 0.0f, 0.0f)); }));
}

TEST(PhStreamDeckNodes, ADialTurnsAValue) {
  Rig rig;
  rig.open();
  PhStreamDeckDialNode node;
  node.setDevice(rig.deck);
  node.setDial(2);
  node.setMinimum(10.0);
  node.setMaximum(20.0);
  node.setStep(0.5);
  node.setInitial(15.0);
  node.startNode();
  node.process();
  const auto value = [&] { return node.findOutput("value")->value().toReal(); };
  EXPECT_DOUBLE_EQ(value(), 15.0);
  uint64_t turned = 0;
  pulses(node, "turned", turned);

  const auto turn = [&](int clicks) {
    const auto before = rig.deck->lastMoved().count;
    rig.hid->say(dialReport(0x01, {0, clicks, 0, 0}));
    ASSERT_TRUE(
        eventually([&] { return rig.deck->lastMoved().count > before; }));
    node.process();
  };
  turn(4);
  EXPECT_DOUBLE_EQ(value(), 17.0);
  EXPECT_EQ(node.findOutput("steps")->value().toInteger(), 4);
  EXPECT_EQ(pulses(node, "turned", turned), 1);
  turn(100);
  EXPECT_DOUBLE_EQ(value(), 20.0);
  EXPECT_EQ(pulses(node, "turned", turned), 1);
  node.process();
  EXPECT_EQ(node.findOutput("steps")->value().toInteger(), 0);
  EXPECT_EQ(pulses(node, "turned", turned), 0);

  // Somebody else set it.
  node.findInput("set")->setValue(12.0);
  node.process();
  EXPECT_DOUBLE_EQ(value(), 12.0);
  turn(-2);
  EXPECT_DOUBLE_EQ(value(), 11.0);
  node.stopNode();
}

TEST(PhStreamDeckNodes, TheStripIsTouchedInItsParts) {
  Rig rig;
  rig.open();
  PhStreamDeckStripNode second;
  second.setDevice(rig.deck);
  second.setPart(2);
  second.startNode();
  PhStreamDeckStripNode all;
  all.setDevice(rig.deck);
  all.startNode();
  second.findInput("color")->setValue(PhVariant(std::string("#0000ff")));
  second.process();
  all.process();
  uint64_t tapped = 0;
  uint64_t swiped = 0;
  pulses(second, "tapped", tapped);
  pulses(second, "swiped", swiped);
  EXPECT_TRUE(eventually([&] {
    const auto strip = rig.hid->picture(0x0B, 0);
    return strip && isLike(strip->getPixel(300, 50), kBlue) &&
           !isLike(strip->getPixel(100, 50), kBlue);
  }));

  const auto touch = [&](const Bytes &report, const char *words) {
    rig.hid->say(report);
    ASSERT_TRUE(eventually([&] { return rig.deck->lastEvent() == words; }));
    second.process();
    all.process();
  };
  touch(touchReport(0x01, 250, 50), "Strip tapped");
  EXPECT_EQ(pulses(second, "tapped", tapped), 1);
  EXPECT_NEAR(second.findOutput("x")->value().toReal(), 0.25, 1e-5);
  EXPECT_NEAR(all.findOutput("x")->value().toReal(), 250.0 / 800.0, 1e-5);
  touch(touchReport(0x03, 300, 50, 200, 50), "Strip swiped");
  EXPECT_EQ(pulses(second, "swiped", swiped), 1);
  EXPECT_NEAR(second.findOutput("swipe")->value().toReal(), -0.5, 1e-5);
  touch(touchReport(0x01, 700, 50), "Strip tapped");
  EXPECT_EQ(pulses(second, "tapped", tapped), 0) << "above another dial";
  second.stopNode();
  all.stopNode();
}

// ── The system's ───────────────────────────────────────────────────────────

// Whatever is plugged in, or nothing: only that asking goes well.
TEST(PhStreamDeckHid, TheSystemIsAsked) {
  for (const auto &info : PhStreamDeckHid::ofSystem()->list()) {
    EXPECT_NE(PhStreamDeckModel::of(info.product), nullptr);
    EXPECT_FALSE(info.path.empty());
  }
}
