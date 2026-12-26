#include <PhEngine.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <audio/dsp/PhAudioNotes.hpp>
#include <core/PhHostClock.hpp>
#include <graph/PhGraphPort.hpp>
#include <resource/device/PhSensorPlaybackResource.hpp>
#include <resource/device/PhSensorRecorderResource.hpp>
#include <scene/PhTimecodeChase.hpp>
#include "PhMidi.hpp"
#include "PhMidiClock.hpp"
#include "PhMidiDeviceResource.hpp"
#include "PhMidiNodes.hpp"
#include "PhMidiNoteNodes.hpp"
#include "PhMidiPorts.hpp"
#include "PhMidiRecording.hpp"
#include "PhMidiTimecode.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <RtMidi.h>
#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;

// Ports that are plugged in, played on and listened to by the test.
class FakePorts : public PhMidiPorts {
public:
  void plug(const std::string &name) {
    std::lock_guard lock(_mutex);
    _names.push_back(name);
  }
  void unplug(const std::string &name) {
    std::lock_guard lock(_mutex);
    std::erase(_names, name);
  }
  // As the instrument sends it.
  bool play(const Bytes &bytes) {
    Receive receive;
    {
      std::lock_guard lock(_mutex);
      receive = _receive;
    }
    if (receive)
      receive(bytes.data(), bytes.size());
    return receive != nullptr;
  }
  std::vector<Bytes> sent() const {
    std::lock_guard lock(_mutex);
    return _sent;
  }
  // When the mix clock had each of those sent: the test itself may look late.
  std::vector<double> sentAt() const {
    std::lock_guard lock(_mutex);
    return _sentAt;
  }

  std::vector<std::string> inputs() override {
    std::lock_guard lock(_mutex);
    return _names;
  }
  std::vector<std::string> outputs() override { return inputs(); }
  std::unique_ptr<Input> openInput(const std::string &name, Receive receive,
                                   std::string &why) override {
    if (!isThere(name, why))
      return nullptr;
    std::lock_guard lock(_mutex);
    _receive = std::move(receive);
    return std::make_unique<FakeInput>(*this);
  }
  std::unique_ptr<Output> openOutput(const std::string &name,
                                     std::string &why) override {
    if (!isThere(name, why))
      return nullptr;
    return std::make_unique<FakeOutput>(*this);
  }

private:
  struct FakeInput : Input {
    explicit FakeInput(FakePorts &ports) : ports(ports) {}
    ~FakeInput() override {
      std::lock_guard lock(ports._mutex);
      ports._receive = nullptr;
    }
    FakePorts &ports;
  };
  struct FakeOutput : Output {
    explicit FakeOutput(FakePorts &ports) : ports(ports) {}
    bool send(const Bytes &bytes, std::string &) override {
      const auto *mix = PhEngine::instance().findSubsystem<PhAudioServer>();
      std::lock_guard lock(ports._mutex);
      ports._sent.push_back(bytes);
      ports._sentAt.push_back(mix ? mix->mixTime() : 0.0);
      return true;
    }
    FakePorts &ports;
  };
  bool isThere(const std::string &name, std::string &why) {
    const auto names = inputs();
    if (std::find(names.begin(), names.end(), name) != names.end())
      return true;
    why = "'" + name + "' is not plugged in.";
    return false;
  }

  mutable std::mutex _mutex;
  std::vector<std::string> _names;
  Receive _receive;
  std::vector<Bytes> _sent;
  std::vector<double> _sentAt;
};

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds timeout = 3s) {
  const auto end = std::chrono::steady_clock::now() + timeout;
  while (!is()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

struct Rig {
  std::shared_ptr<FakePorts> ports = std::make_shared<FakePorts>();
  std::shared_ptr<PhMidiDeviceResource> device =
      std::make_shared<PhMidiDeviceResource>();

  explicit Rig(bool open = true) {
    ports->plug("Keys");
    device->setPorts(ports);
    device->setInput("Keys");
    device->setOutput("Keys");
    if (open) {
      device->enable();
      EXPECT_TRUE(eventually([&] { return device->isStreaming(); }))
          << device->status().message;
    }
  }
  ~Rig() { device->disable(); }
};

// The pieces of a label, as a sequencer that runs forwards sends them.
std::vector<Bytes> piecesOf(int rate, int h, int m, int s, int f) {
  const int parts[8] = {f & 15, f >> 4, s & 15, s >> 4,
                        m & 15, m >> 4, h & 15, h >> 4 | rate << 1};
  std::vector<Bytes> out;
  for (int i = 0; i < 8; ++i)
    out.push_back({0xF1, static_cast<uint8_t>(i << 4 | parts[i])});
  return out;
}

int pulses(PhGraphNode &node, const char *name, uint64_t &seen) {
  const uint64_t revision = node.findOutput(name)->revision();
  const int fired = revision != seen;
  seen = revision;
  return fired;
}

} // namespace

// ── Messages ───────────────────────────────────────────────────────────────

TEST(PhMidi, MessagesAreReadAndWritten) {
  const std::map<Bytes, PhMidiMessage> cases = {
      {{0x80, 60, 40}, {PhMidiType::NoteOff, 1, 60, 40}},
      {{0x9F, 60, 100}, {PhMidiType::NoteOn, 16, 60, 100}},
      {{0xA0, 60, 5}, {PhMidiType::PolyPressure, 1, 60, 5}},
      {{0xB2, 7, 127}, {PhMidiType::Control, 3, 7, 127}},
      {{0xC0, 12}, {PhMidiType::Program, 1, 12, 0}},
      {{0xD0, 99}, {PhMidiType::ChannelPressure, 1, 0, 99}},
      {{0xE0, 0x00, 0x40}, {PhMidiType::PitchBend, 1, 0, 8192}},
      {{0xE0, 0x7F, 0x7F}, {PhMidiType::PitchBend, 1, 0, 16383}}};
  for (const auto &[bytes, message] : cases) {
    EXPECT_EQ(phMidiParse(bytes.data(), bytes.size()), message)
        << message.toString();
    EXPECT_EQ(phMidiEncode(message), bytes) << message.toString();
  }
  // A note-on of nothing is a note-off.
  const Bytes off = {0x90, 60, 0};
  EXPECT_EQ(phMidiParse(off.data(), 3)->type, PhMidiType::NoteOff);
  for (const Bytes &bad : {Bytes{}, Bytes{0x90, 60}, Bytes{0xF8},
                           Bytes{60, 60, 60}, Bytes{0x90, 200, 1}})
    EXPECT_FALSE(phMidiParse(bad.data(), bad.size()));
}

TEST(PhMidi, LevelsReachBothEndsAndRest) {
  for (int v = 0; v < 128; ++v)
    EXPECT_EQ(PhMidiMessage::valueOf(
                  PhMidiType::Control,
                  PhMidiMessage{PhMidiType::Control, 1, 1, v}.level()),
              v);
  for (int v : {0, 1, 8191, 8192, 8193, 16383})
    EXPECT_EQ(PhMidiMessage::valueOf(
                  PhMidiType::PitchBend,
                  PhMidiMessage{PhMidiType::PitchBend, 1, 0, v}.level()),
              v);
  EXPECT_EQ((PhMidiMessage{PhMidiType::PitchBend, 1, 0, 8192}.level()), 0.5f);
  EXPECT_EQ(PhMidiMessage::valueOf(PhMidiType::Control, std::nanf("")), 0);
}

#if !defined(_WIN32) && !defined(__APPLE__)
TEST(PhMidiPorts, NamesDoNotChangeWithThePort) {
  EXPECT_EQ(PhMidiPorts::stableNames({"Launchpad:Launchpad MIDI 1 24:0",
                                      "Launchpad:Launchpad MIDI 1 28:0",
                                      "Midi Through:Midi Through Port-0 14:0"}),
            (std::vector<std::string>{"Launchpad:Launchpad MIDI 1",
                                      "Launchpad:Launchpad MIDI 1 (2)",
                                      "Midi Through:Midi Through Port-0"}));
}
#endif

// ── Timecode ───────────────────────────────────────────────────────────────

TEST(PhMidiTimecode, PiecesMakeALabel) {
  PhMidiTimecodeReader reader;
  int64_t now = 1000;
  const auto feed = [&](std::vector<Bytes> pieces) {
    std::optional<PhMidiTimecodeReader::Reading> last;
    for (const auto &piece : pieces)
      if (auto reading = reader.quarterFrame(piece[1], now += 10))
        last = reading;
    return last;
  };
  auto reading = feed(piecesOf(1, 23, 59, 58, 24));
  ASSERT_TRUE(reading);
  EXPECT_EQ(reading->timecode.toString(), "23:59:58:24");
  EXPECT_EQ(reading->timecode.rate(), PhFrameRate::Fps_25);
  EXPECT_EQ(reading->timeNs, 1010) << "the label is of its first piece";
  EXPECT_FALSE(reading->reversed);

  // The next set follows on; one with a piece lost says nothing.
  EXPECT_TRUE(feed(piecesOf(1, 0, 0, 0, 1)));
  auto torn = piecesOf(1, 0, 0, 0, 3);
  torn.erase(torn.begin() + 3);
  EXPECT_FALSE(feed(torn));
  EXPECT_TRUE(feed(piecesOf(1, 0, 0, 0, 5)));

  auto back = piecesOf(2, 1, 0, 0, 4);
  std::reverse(back.begin(), back.end());
  feed(back); // it turns round in here
  back = piecesOf(2, 1, 0, 0, 2);
  std::reverse(back.begin(), back.end());
  reading = feed(back);
  ASSERT_TRUE(reading);
  EXPECT_TRUE(reading->reversed);
  EXPECT_EQ(reading->timecode.toString(), "01:00:00;02");
  EXPECT_EQ(reading->timeNs, now);
}

TEST(PhMidiTimecode, ALocateIsOneMessage) {
  const Bytes full = {0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x61, 2, 3, 4, 0xF7};
  const auto label = PhMidiTimecodeReader::fullFrame(full.data(), full.size());
  ASSERT_TRUE(label);
  EXPECT_EQ(label->toString(), "01:02:03:04");
  EXPECT_EQ(label->rate(), PhFrameRate::Fps_30);
  Bytes bad = full;
  bad[7] = 75;
  EXPECT_FALSE(PhMidiTimecodeReader::fullFrame(bad.data(), bad.size()));
  EXPECT_FALSE(PhMidiTimecodeReader::fullFrame(full.data(), 9));
}

// ── The device ─────────────────────────────────────────────────────────────

TEST(PhMidiDevice, KeepsWhereAKnobWasLeft) {
  Rig rig;
  EXPECT_EQ(rig.device->inputOptions(), "Keys");
  EXPECT_TRUE(std::isnan(rig.device->control(0, 21)));
  rig.ports->play({0xB2, 21, 127});
  EXPECT_EQ(rig.device->control(3, 21), 1.0f);
  EXPECT_EQ(rig.device->control(0, 21), 1.0f);
  EXPECT_TRUE(std::isnan(rig.device->control(1, 21)));
  EXPECT_EQ(rig.device->lastMessage(), "Control 21 on channel 3: 127");
  EXPECT_EQ(rig.device->find<PhMidiSensor>()->latest()->message.value, 127);
}

// Each by the name an expression reads it by.
TEST(PhMidiDevice, ItsControlsHaveNames) {
  Rig rig;
  EXPECT_TRUE(rig.device->hasControl("cc21"));
  EXPECT_TRUE(rig.device->hasControl("bend_ch16"));
  for (const char *none : {"cc", "cc128", "cc21_ch0", "cc21_ch17", "cc21_ch",
                           "cc-1", "bend2", "note60x", "knob", ""})
    EXPECT_FALSE(rig.device->hasControl(none)) << none;
  EXPECT_FALSE(rig.device->controlValue("cc21"));
  EXPECT_EQ(rig.device->lastMoved().name, "");

  rig.ports->play({0xB2, 21, 127});
  EXPECT_EQ(rig.device->lastMoved().name, "cc21_ch3");
  EXPECT_DOUBLE_EQ(rig.device->controlValue("cc21").value(), 1.0);
  EXPECT_DOUBLE_EQ(rig.device->controlValue("cc21_ch3").value(), 1.0);
  EXPECT_FALSE(rig.device->controlValue("cc21_ch1"));

  // A key is down as hard as it was struck; to let it go is to move nothing.
  rig.ports->play({0x90, 60, 127});
  const auto struck = rig.device->lastMoved();
  EXPECT_EQ(struck.name, "note60_ch1");
  EXPECT_DOUBLE_EQ(rig.device->controlValue("note60").value(), 1.0);
  rig.ports->play({0x80, 60, 0});
  EXPECT_DOUBLE_EQ(rig.device->controlValue("note60_ch1").value(), 0.0);
  EXPECT_EQ(rig.device->lastMoved().count, struck.count);

  // A parameter by its number, and not by the controllers it is sent as.
  for (const Bytes &bytes : {Bytes{0xB0, 99, 2}, Bytes{0xB0, 98, 44},
                             Bytes{0xB0, 6, 127}, Bytes{0xB0, 38, 127}})
    rig.ports->play(bytes);
  EXPECT_EQ(rig.device->lastMoved().name, "nrpn300_ch1");
  EXPECT_DOUBLE_EQ(rig.device->controlValue("nrpn300").value(), 1.0);
}

TEST(PhMidiDevice, PlaysInOrder) {
  Rig rig;
  EXPECT_TRUE(rig.device->sendNote(1, 60, 0.001f));
  EXPECT_TRUE(rig.device->sendControl(2, 7, 0.5f));
  EXPECT_TRUE(rig.device->sendProgram(3, 5));
  EXPECT_FALSE(rig.device->sendNote(0, 60, 1.0f));
  EXPECT_FALSE(rig.device->sendControl(1, 128, 1.0f));
  ASSERT_TRUE(eventually([&] { return rig.ports->sent().size() == 3; }));
  EXPECT_EQ(rig.ports->sent()[0], (Bytes{0x90, 60, 1})); // soft, not off
  EXPECT_EQ(rig.ports->sent()[1], (Bytes{0xB1, 7, 64}));
  EXPECT_EQ(rig.ports->sent()[2], (Bytes{0xC2, 5}));
  // Nobody lets go of the note but the device, as it closes.
  rig.device->disable();
  ASSERT_EQ(rig.ports->sent().size(), 4u);
  EXPECT_EQ(rig.ports->sent()[3], (Bytes{0x80, 60, 0}));
  EXPECT_FALSE(rig.device->sendNote(1, 60, 1.0f));
  rig.device->enable();
}

TEST(PhMidiDevice, ComesBackWhenItIsPluggedInAgain) {
  Rig rig;
  rig.ports->play({0x90, 60, 100});
  rig.ports->unplug("Keys");
  ASSERT_TRUE(eventually([&] { return !rig.device->isStreaming(); }));
  EXPECT_TRUE(eventually([&] {
    return rig.device->status().message == "'Keys' is not plugged in.";
  })) << rig.device->status().message;
  // The key that was held is let go.
  EXPECT_EQ(rig.device->find<PhMidiSensor>()->latest()->message.type,
            PhMidiType::NoteOff);
  rig.ports->plug("Keys");
  ASSERT_TRUE(eventually([&] { return rig.device->isStreaming(); }));
  EXPECT_TRUE(rig.ports->play({0xB0, 1, 1}));
}

TEST(PhMidiDevice, WithNoPortItAsksForOne) {
  auto device = std::make_shared<PhMidiDeviceResource>();
  device->setPorts(std::make_shared<FakePorts>());
  device->enable();
  EXPECT_TRUE(eventually([&] {
    return device->status().message.find("Choose the port") == 0;
  })) << device->status().message;
  EXPECT_EQ(device->status().severity, PhSeverity::Info);
  device->disable();
}

// Two seconds at 25 frames, in real time, as a chasing timeline sees it.
TEST(PhMidiDevice, ItsTimecodeCanBeChased) {
  Rig rig;
  const auto sensor = rig.device->find<PhTimecodeSensor>();
  ASSERT_TRUE(sensor);
  const auto start = std::chrono::steady_clock::now();
  int piece = 0;
  for (int frame = 0; frame < 50; frame += 2)
    for (const auto &bytes : piecesOf(1, 10, 0, frame / 25, frame % 25)) {
      std::this_thread::sleep_until(start + piece++ * 10ms);
      rig.ports->play(bytes);
    }
  const auto frame = sensor->latest();
  ASSERT_TRUE(frame);
  EXPECT_TRUE(frame->running);
  EXPECT_EQ(frame->speed, 1.0);
  EXPECT_EQ(frame->timecode.toString(), "10:00:01:23");
  EXPECT_EQ(rig.device->timecode(), "10:00:01:23");
  // When it says that label was: 1.92 s after the first.
  const double behind =
      double(PhHostClock::now() - frame->stamp.hostTimeNs) * 1e-9;
  const double sinceStart =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  EXPECT_NEAR(sinceStart - behind, 1.92, 0.02);
  EXPECT_TRUE(phTimecodeChase(rig.device.get(), "10:00:00:00"));

  EXPECT_TRUE(eventually([&] { return !sensor->latest()->running; }, 1s));
  EXPECT_EQ(sensor->latest()->speed, 0.0);
  rig.ports->play({0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x22, 0, 0, 0, 0xF7});
  EXPECT_EQ(sensor->latest()->timecode.toString(), "02:00:00:00");
  EXPECT_FALSE(sensor->latest()->running);
}

// ── Finer than seven bits ──────────────────────────────────────────────────

TEST(PhMidi, SeveralControllersMakeOneThatIsFiner) {
  const std::vector<PhMidiMessage> all = {
      {PhMidiType::Control14, 2, 1, 12345},
      {PhMidiType::Registered, 1, 0, 6144},
      {PhMidiType::NonRegistered, 16, 5000, 16383}};
  for (const PhMidiMessage &message : all) {
    PhMidiParameters parameters;
    std::optional<PhMidiMessage> last;
    for (const Bytes &bytes : phMidiMessages(message)) {
      const auto part = phMidiParse(bytes.data(), bytes.size());
      ASSERT_TRUE(part);
      last = parameters.take(*part);
    }
    ASSERT_TRUE(last) << message.toString();
    EXPECT_EQ(*last, message) << last->toString();
  }
  // A value that belongs to nothing, and one after "none" is chosen.
  PhMidiParameters parameters;
  EXPECT_FALSE(parameters.take({PhMidiType::Control, 1, 6, 5}));
  EXPECT_FALSE(parameters.take({PhMidiType::Control, 1, 33, 5}));
  parameters.take({PhMidiType::Control, 1, 101, 0});
  parameters.take({PhMidiType::Control, 1, 100, 1});
  EXPECT_TRUE(parameters.take({PhMidiType::Control, 1, 6, 5}));
  parameters.take({PhMidiType::Control, 1, 101, 127});
  parameters.take({PhMidiType::Control, 1, 100, 127});
  EXPECT_FALSE(parameters.take({PhMidiType::Control, 1, 6, 5}));
}

TEST(PhMidi, HexadecimalAsManualsWriteIt) {
  EXPECT_EQ(phMidiFromHex("F0 7e,7F 0601F7"),
            (Bytes{0xF0, 0x7E, 0x7F, 6, 1, 0xF7}));
  EXPECT_EQ(phMidiHex({0xF0, 1, 0xF7}), "F0 01 F7");
  EXPECT_EQ(phMidiFromHex(""), Bytes{});
  for (const char *bad : {"F", "F 0", "0x7F", "F0 7"})
    EXPECT_FALSE(phMidiFromHex(bad)) << bad;
}

TEST(PhMidiDevice, ParametersAndPressuresAreKept) {
  Rig rig;
  for (const Bytes &bytes :
       phMidiMessages({PhMidiType::NonRegistered, 3, 1000, 16383}))
    rig.ports->play(bytes);
  EXPECT_EQ(rig.device->heard(PhMidiType::NonRegistered, 3, 1000), 1.0f);
  EXPECT_EQ(rig.device->heard(PhMidiType::NonRegistered, 0, 1000), 1.0f);
  EXPECT_FALSE(rig.device->heard(PhMidiType::Registered, 3, 1000));
  EXPECT_EQ(rig.device->lastMessage(), "NRPN 1000 on channel 3: 16383");
  rig.ports->play({0xA0, 60, 127});
  EXPECT_EQ(rig.device->heard(PhMidiType::PolyPressure, 1, 60), 1.0f);

  EXPECT_TRUE(rig.device->send({PhMidiType::Control14, 1, 7, 129}));
  ASSERT_TRUE(eventually([&] { return rig.ports->sent().size() == 2; }));
  EXPECT_EQ(rig.ports->sent(),
            (std::vector<Bytes>{{0xB0, 7, 1}, {0xB0, 39, 1}}));
}

TEST(PhMidiDevice, AnyMessageAsHexadecimal) {
  Rig rig;
  for (const char *bad : {"", "12", "F0 01", "F0 90 F7", "90 60", "F8 F8",
                          "90 3C 40 F7", "hello"})
    EXPECT_FALSE(rig.device->sendBytes(bad)) << bad;
  EXPECT_TRUE(rig.device->sendBytes("F0 7E 7F 06 01 F7"));
  EXPECT_TRUE(rig.device->sendBytes("90 3C 40"));
  EXPECT_TRUE(rig.device->sendBytes("F6"));
  rig.device->disable(); // the note is let go like any other
  EXPECT_EQ(rig.ports->sent(),
            (std::vector<Bytes>{{0xF0, 0x7E, 0x7F, 6, 1, 0xF7},
                                {0x90, 60, 64},
                                {0xF6},
                                {0x80, 60, 0}}));
  rig.device->enable();
}

// ── The clock ──────────────────────────────────────────────────────────────

TEST(PhMidiClock, WhatIsSaidIsHeard) {
  PhMidiClockWriter writer;
  PhMidiClockReader reader;
  std::optional<PhMidiClockReader::Reading> last;
  std::vector<Bytes> all;
  // At 90, from the second bar, looked at every millisecond.
  const auto run = [&](double from, double seconds, int64_t beginNs) {
    for (int ms = 0; ms < seconds * 1000; ++ms)
      for (const Bytes &bytes : writer.update(true, from + ms * 0.0015)) {
        all.push_back(bytes);
        if (auto reading = reader.take(bytes.data(), bytes.size(),
                                       beginNs + ms * 1'000'000ll))
          last = reading;
      }
  };
  run(4.0, 4.0, 0);
  ASSERT_GE(all.size(), 3u);
  EXPECT_EQ(all[0], (Bytes{0xF2, 16, 0}));
  EXPECT_EQ(all[1], (Bytes{0xFB}));
  EXPECT_EQ(all[2], (Bytes{0xF8}));
  ASSERT_TRUE(last);
  EXPECT_NEAR(last->tempo, 90.0, 0.5);
  EXPECT_NEAR(last->quarter, 4.0 + double(last->timeNs) * 1.5e-9, 0.01);
  // Six quarters of 24, and the first tick.
  EXPECT_EQ(std::count(all.begin(), all.end(), Bytes{0xF8}), 144);

  // Gone to another place it is stopped, told where, and started.
  all.clear();
  run(0.0, 0.1, 4'000'000'000);
  EXPECT_EQ(all[0], (Bytes{0xFC}));
  EXPECT_EQ(all[1], (Bytes{0xFA}));
  EXPECT_EQ(writer.update(false, 0.2), (std::vector<Bytes>{{0xFC}}));
  EXPECT_TRUE(writer.update(false, 0.2).empty());
}

TEST(PhMidiTimecode, WhatIsSentIsRead) {
  for (const PhTimecodeRate rate :
       {PhTimecodeRate::Fps_24, PhTimecodeRate::Fps_25,
        PhTimecodeRate::Fps_2997_Drop, PhTimecodeRate::Fps_30}) {
    const auto start = PhTimecode::fromString(
        "10:00:59:11", phTimecodeFrameRate(rate), phTimecodeDropFrame(rate));
    const double fps = start.ratio().toFps();
    PhMidiTimecodeWriter writer;
    PhMidiTimecodeReader reader;
    int readings = 0;
    for (int64_t ms = 0; ms < 3000; ++ms) {
      const int64_t now = ms * 1'000'000;
      if (ms % 16 == 0) // as a graph tells it
        writer.follow(start.plusFrames(int64_t(ms * 0.001 * fps)), true, now);
      for (const Bytes &bytes : writer.update(now)) {
        if (bytes[0] == 0xF0) {
          EXPECT_EQ(ms, 0) << "located while it ran on";
          EXPECT_EQ(PhMidiTimecodeReader::fullFrame(bytes.data(), bytes.size())
                        ->toString(),
                    start.toString());
          continue;
        }
        if (const auto reading = reader.quarterFrame(bytes[1], now)) {
          ++readings;
          EXPECT_NEAR(double(reading->timecode.framesSince(start)),
                      double(reading->timeNs) * 1e-9 * fps, 0.1);
        }
      }
    }
    EXPECT_GE(readings, int(fps) - 1);
    writer.follow(start, false, 3'000'000'000);
    EXPECT_EQ(writer.update(3'001'000'000).size(), 1u);
    EXPECT_TRUE(writer.update(4'000'000'000).empty());
  }
}

// ── In the mix ─────────────────────────────────────────────────────────────

namespace {

// An engine whose mix goes in real time, for what is timed by it.
class PhMidiMixTest : public testing::Test {
protected:
  static void SetUpTestSuite() { PhEngine::instance().initialize(); }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_TRUE(server);
    // The mix is rendered here alone: on a device that does nothing by itself,
    // for a clock that plays opens the one that is chosen.
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    running = true;
    mixer = std::thread([this] {
      std::vector<float> out(480 * 2);
      auto next = std::chrono::steady_clock::now();
      while (running) {
        server->renderMix(out.data(), 480, 2);
        next +=
            std::chrono::microseconds(480 * 1'000'000ll / server->sampleRate());
        std::this_thread::sleep_until(next);
      }
    });
    server->music().stop();
    server->music().seek(0.0);
    server->music().setTempo(120.0);
  }
  void TearDown() override {
    if (server)
      server->music().stop();
    running = false;
    if (mixer.joinable())
      mixer.join();
  }

  PhAudioServer *server = nullptr;
  std::atomic<bool> running{false};
  std::thread mixer;
};

} // namespace

TEST_F(PhMidiMixTest, KeysAreNotesWithNames) {
  Rig rig;
  const auto log = rig.device->played();
  uint64_t place = log->end();
  rig.ports->play({0x90, 60, 127});
  rig.ports->play({0x90, 60, 64}); // again, with no end between
  rig.ports->play({0xA0, 60, 127});
  rig.ports->play({0x80, 60, 0});
  rig.ports->play({0x80, 61, 0}); // never began
  rig.ports->play({0xE1, 0x7F, 0x7F});
  std::vector<PhAudioEvent> events;
  std::vector<int64_t> frames;
  PhAudioEvent event;
  int64_t frame = 0;
  while (log->read(place, event, frame)) {
    events.push_back(event);
    frames.push_back(frame);
  }
  using Type = PhAudioEventType;
  ASSERT_EQ(events.size(), 6u);
  const Type types[] = {Type::NoteOn,   Type::NoteOff, Type::NoteOn,
                        Type::Pressure, Type::NoteOff, Type::PitchBend};
  for (size_t i = 0; i < events.size(); ++i)
    EXPECT_EQ(events[i].type, types[i]) << i;
  EXPECT_EQ(events[0].note, events[1].note);
  EXPECT_NE(events[0].note, events[2].note);
  EXPECT_EQ(events[2].note, events[3].note);
  EXPECT_EQ(events[2].note, events[4].note);
  EXPECT_EQ(events[5].value, 1.0f);
  EXPECT_EQ(events[5].channel, 2);
  EXPECT_TRUE(std::is_sorted(frames.begin(), frames.end()));
}

TEST_F(PhMidiMixTest, AScoreIsPlayedAsItIsHeard) {
  Rig rig;
  auto log = std::make_shared<PhAudioEventLog>();
  rig.device->addScore(log, 3);
  PhAudioEvent event;
  event.note = phNextNote();
  event.value = 1.0f;
  const int64_t due = server->mixFrame() + server->sampleRate() / 5;
  log->add(event, due);
  ASSERT_TRUE(eventually([&] { return !rig.ports->sent().empty(); }));
  EXPECT_NEAR(rig.ports->sentAt()[0], double(due) / server->sampleRate(), 0.05);
  EXPECT_EQ(rig.ports->sent()[0], (Bytes{0x92, 60, 127}));
  // Taken away, it lets go of what it holds.
  rig.device->removeScore(log);
  EXPECT_TRUE(eventually([&] { return rig.ports->sent().size() == 2; }));
  EXPECT_EQ(rig.ports->sent().back(), (Bytes{0x82, 60, 0}));
}

// What Expressive Notes says, as it is on the wire.
TEST_F(PhMidiMixTest, AnExpressiveScoreKeepsItsChannels) {
  Rig rig;
  auto log = std::make_shared<PhAudioEventLog>();
  rig.device->addScore(log);
  PhAudioEvent event;
  event.type = PhAudioEventType::Control;
  event.number = 6;
  event.value = 15.0f / 127.0f; // how many channels there are for notes
  log->add(event, 0);
  event.type = PhAudioEventType::PitchBend;
  event.number = 0;
  event.channel = 3;
  event.value = 0.5f;
  log->add(event, 0);
  event.type = PhAudioEventType::Pressure;
  log->add(event, 0);
  event.type = PhAudioEventType::NoteOn;
  event.number = 60;
  event.note = phNextNote();
  event.value = 1.0f;
  log->add(event, 0);
  ASSERT_TRUE(eventually([&] { return rig.ports->sent().size() == 4; }));
  EXPECT_EQ(rig.ports->sent()[0], (Bytes{0xB0, 6, 15}));
  EXPECT_EQ(rig.ports->sent()[1], (Bytes{0xE2, 0, 96}));
  EXPECT_EQ(rig.ports->sent()[2], (Bytes{0xD2, 64}));
  EXPECT_EQ(rig.ports->sent()[3], (Bytes{0x92, 60, 127}));
  rig.device->removeScore(log);
}

TEST_F(PhMidiMixTest, TheMusicGoesAsTheClockThatIsHeard) {
  Rig rig;
  rig.device->setFollowsClock(true);
  auto &music = server->music();
  const auto begin = std::chrono::steady_clock::now();
  rig.ports->play({0xFA});
  // 150 in a minute: a tick is a sixtieth of a second.
  const auto tick = std::chrono::nanoseconds(1'000'000'000 / 60);
  int sent = 0;
  for (; sent < 150; ++sent) {
    std::this_thread::sleep_until(begin + sent * tick);
    rig.ports->play({0xF8});
  }
  EXPECT_TRUE(music.isPlaying());
  EXPECT_NEAR(music.tempo(), 150.0, 6.0);
  const double passed =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - begin)
          .count();
  EXPECT_NEAR(music.position(), passed * 2.5, 0.1);
  rig.ports->play({0xFC});
  EXPECT_FALSE(music.isPlaying());
  rig.ports->play({0xF2, 8, 0});
  EXPECT_NEAR(music.position(), 2.0, 1e-9);
}

TEST_F(PhMidiMixTest, TheClockIsSent) {
  Rig rig;
  rig.device->setSendsClock(true);
  server->music().play();
  // The start, and a quarter of them.
  ASSERT_TRUE(eventually([&] { return rig.ports->sent().size() >= 25; }));
  const auto sent = rig.ports->sent();
  EXPECT_EQ(sent[0], (Bytes{0xFA}));
  EXPECT_EQ(std::count(sent.begin(), sent.begin() + 25, Bytes{0xF8}), 24);
  EXPECT_NEAR(server->music().positionAt(rig.ports->sentAt()[24]), 1.0, 0.1);
  server->music().stop();
  EXPECT_TRUE(
      eventually([&] { return rig.ports->sent().back() == Bytes{0xFC}; }));
}

// ── The nodes ──────────────────────────────────────────────────────────────

namespace {

// Runs a node's processor by hand, as a chain would.
struct Played {
  std::unique_ptr<PhAudioProcessor> processor;
  std::shared_ptr<const PhAudioParameters> parameters;
  int64_t frame;

  Played(const PhSignalGraphNode &node, int64_t frame)
      : processor(node.createProcessor({})), parameters(node.parameters()),
        frame(frame) {
    processor->prepare({});
  }
  std::vector<std::pair<int64_t, PhAudioEvent>> run(int frames) {
    std::vector<std::pair<int64_t, PhAudioEvent>> all;
    for (const int64_t end = frame + frames; frame < end; frame += 128) {
      PhAudioEventList out;
      PhAudioEventList *outs[] = {&out};
      PhAudioProcessBlock block;
      block.frames = 128;
      std::vector<float> values(parameters->count());
      parameters->read(values.data(), values.size());
      block.params = values.data();
      block.paramCount = static_cast<int>(values.size());
      block.transport.frame = frame;
      block.eventOutputs = outs;
      block.eventOutputCount = 1;
      processor->process(block);
      for (const PhAudioEvent &event : out)
        all.emplace_back(frame + event.offset, event);
    }
    return all;
  }
};

} // namespace

TEST_F(PhMidiMixTest, NotesComeOnTheirSample) {
  Rig rig;
  PhMidiToNotesNode node;
  EXPECT_EQ(node.processorSignature(), 0u);
  node.setDevice(PhRef<PhMidiDeviceResource>(rig.device));
  EXPECT_NE(node.processorSignature(), 0u);
  node.setChannel(1);
  const auto log = rig.device->played();
  uint64_t place = log->end();
  Played played(node, server->mixFrame());
  rig.ports->play({0x90, 60, 100});
  rig.ports->play({0x91, 72, 100}); // another channel
  std::this_thread::sleep_for(5ms);
  rig.ports->play({0x80, 60, 0});
  const auto events = played.run(48000);
  ASSERT_EQ(events.size(), 2u);
  PhAudioEvent event;
  int64_t frame = 0;
  ASSERT_TRUE(log->read(place, event, frame));
  EXPECT_EQ(events[0].first, frame);
  EXPECT_EQ(events[1].second.type, PhAudioEventType::NoteOff);
  EXPECT_GT(events[1].first, events[0].first);
}

TEST_F(PhMidiMixTest, AnExpressiveInstrumentBendsItsNotes) {
  Rig rig;
  PhMidiToNotesNode node;
  node.setDevice(PhRef<PhMidiDeviceResource>(rig.device));
  node.setExpressive(true);
  Played played(node, server->mixFrame());
  rig.ports->play({0xE2, 0x7F, 0x7F}); // one note, all the way
  auto events = played.run(4800);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].second.channel, 3);
  EXPECT_FLOAT_EQ(events[0].second.value, 1.0f);
  rig.ports->play({0xE0, 0x00, 0x00}); // the whole, two semitones down
  events = played.run(4800);
  ASSERT_EQ(events.size(), 15u);
  for (const auto &[at, event] : events)
    EXPECT_FLOAT_EQ(event.value,
                    (event.channel == 3 ? 1.0f : 0.0f) - 2.0f / 48.0f);

  rig.ports->play({0xB0, 64, 127}); // its pedal is that of every note
  events = played.run(4800);
  ASSERT_EQ(events.size(), 16u);
  for (const auto &[at, event] : events)
    EXPECT_EQ(event.number, 64);
  rig.ports->play({0xD2, 64}); // the pressure of one is its own
  EXPECT_EQ(played.run(4800).size(), 1u);
}

TEST(PhMidiExclusiveNode, IsHeardAndSent) {
  Rig rig;
  PhMidiExclusiveNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(rig.device));
  node.setMatch("F0 7E");
  node.setMessage("F0 7E 7F 06 01 F7");
  node.startNode();
  uint64_t seen = node.findOutput("received")->revision();
  node.process();
  rig.ports->play({0xF0, 0x41, 1, 0xF7});
  rig.ports->play({0xF0, 0x7E, 1, 0xF7});
  rig.ports->play({0xF0, 0x7E, 2, 0xF7});
  node.process();
  EXPECT_TRUE(pulses(node, "received", seen));
  EXPECT_EQ(node.findOutput("bytes")->value().toString(), "F0 7E 01 F7");
  node.process();
  EXPECT_TRUE(pulses(node, "received", seen));
  EXPECT_EQ(node.findOutput("bytes")->value().toString(), "F0 7E 02 F7");
  node.process();
  EXPECT_FALSE(pulses(node, "received", seen));
  EXPECT_TRUE(rig.ports->sent().empty());
  node.findInput("send")->setValue(PhVariant(1));
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.ports->sent().size() == 1; }));
}

TEST(PhMidiTimecodeNode, SendsWhereACodeIs) {
  Rig rig;
  PhMidiTimecodeNode node;
  node.setDevice(PhRef<PhMidiDeviceResource>(rig.device));
  node.setRate(PhTimecodeRate::Fps_25);
  node.startNode();
  node.findInput("running")->setValue(PhVariant(true));
  node.findInput("timecode")->setValue(PhVariant(std::string("01:00:00:00")));
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.ports->sent().size() >= 9; }));
  EXPECT_EQ(rig.ports->sent()[0],
            (Bytes{0xF0, 0x7F, 0x7F, 1, 1, 0x21, 0, 0, 0, 0xF7}));
  EXPECT_EQ(rig.ports->sent()[1][0], 0xF1);
  node.stopNode();
  EXPECT_TRUE(eventually([&] { return rig.ports->sent().back()[0] == 0xF0; }));
}

TEST(PhMidiControlNode, FollowsAKnob) {
  Rig rig;
  PhMidiControlNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(rig.device));
  node.setNumber(21);
  node.setMinimum(-1.0f);
  node.setInitial(0.25f);
  node.startNode();
  uint64_t seen = node.findOutput("changed")->revision();
  node.process();
  EXPECT_FLOAT_EQ(node.findOutput("value")->value().toFloat(), 0.25f);
  rig.ports->play({0xB0, 22, 127}); // another
  node.process();
  EXPECT_FLOAT_EQ(node.findOutput("value")->value().toFloat(), 0.25f);
  EXPECT_FALSE(pulses(node, "changed", seen));
  rig.ports->play({0xB4, 21, 127});
  rig.ports->play({0xB4, 21, 0});
  node.process();
  EXPECT_FLOAT_EQ(node.findOutput("value")->value().toFloat(), -1.0f);
  EXPECT_TRUE(pulses(node, "changed", seen));

  // One that starts later knows where it was left.
  PhMidiControlNode late;
  late.setDevice(PhRef<PhSensorSourceResource>(rig.device));
  late.setNumber(22);
  late.startNode();
  uint64_t lateSeen = late.findOutput("changed")->revision();
  late.process();
  EXPECT_FLOAT_EQ(late.findOutput("value")->value().toFloat(), 1.0f);
  EXPECT_FALSE(pulses(late, "changed", lateSeen));

  // And one that is taught takes on what moves next, a key aside.
  late.setLearn(true);
  rig.ports->play({0x90, 60, 100});
  rig.ports->play({0xE2, 0x00, 0x40});
  late.process();
  EXPECT_FALSE(late.learn());
  EXPECT_EQ(late.kind(), PhMidiControlKind::PitchBend);
  EXPECT_EQ(late.channel(), 3);
  EXPECT_FLOAT_EQ(late.findOutput("value")->value().toFloat(), 0.5f);
}

TEST(PhMidiRecording, WhatWasPlayedIsPlayedAgain) {
  for (auto &codec : phMidiRecordingCodecs())
    phRegisterSensorRecordingCodec(codec);
  const auto file =
      std::filesystem::temp_directory_path() / "phantom midi take.mcap";
  {
    Rig rig;
    PhSensorRecorderResource recorder;
    recorder.setDevice(PhRef<PhSensorSourceResource>(rig.device));
    recorder.setPath(file.string());
    recorder.startRecording();
    rig.ports->play({0xB4, 21, 127});
    rig.ports->play({0x90, 60, 100});
    rig.ports->play({0x80, 60, 0});
    rig.ports->play({0x90, 62, 127}); // and held
    rig.ports->play({0xE2, 0x00, 0x40});
    rig.ports->play({0xF0, 0x7E, 1, 0xF7});
    std::this_thread::sleep_for(30ms);
    recorder.stopRecording();
  }

  auto take = std::make_shared<PhSensorPlaybackResource>();
  take->setPath(file.string());
  take->setRepeat(false);
  const PhRef<PhSensorSourceResource> device(take);
  PhMidiControlNode knob, bend;
  knob.setDevice(device);
  knob.setNumber(21);
  knob.setInitial(0.25f);
  bend.setDevice(device);
  bend.setKind(PhMidiControlKind::PitchBend);
  PhMidiNoteNode key;
  key.setDevice(device);
  key.setNote(62);
  PhMidiExclusiveNode exclusive;
  exclusive.setDevice(device);
  for (PhGraphNode *node :
       std::initializer_list<PhGraphNode *>{&knob, &bend, &key, &exclusive})
    node->startNode();
  knob.process();
  EXPECT_FLOAT_EQ(knob.findOutput("value")->value().toFloat(), 0.25f);
  uint64_t pressed = key.findOutput("pressed")->revision();
  uint64_t released = key.findOutput("released")->revision();
  int presses = 0, releases = 0;
  take->enable();
  EXPECT_TRUE(eventually([&] {
    for (PhGraphNode *node :
         std::initializer_list<PhGraphNode *>{&knob, &bend, &key, &exclusive})
      node->process();
    presses += pulses(key, "pressed", pressed);
    releases += pulses(key, "released", released);
    return releases == 1;
  })) << "the held key was not let go";
  EXPECT_EQ(presses, 1);
  EXPECT_FALSE(key.findOutput("on")->value().toBool());
  EXPECT_FLOAT_EQ(knob.findOutput("value")->value().toFloat(), 1.0f);
  EXPECT_FLOAT_EQ(bend.findOutput("value")->value().toFloat(), 0.5f);
  EXPECT_EQ(exclusive.findOutput("bytes")->value().toString(), "F0 7E 01 F7");
  take->disable();
  std::error_code ignored;
  std::filesystem::remove(file, ignored);
  phUnregisterSensorRecordingCodec(PhMidiFrame::kKind);
  phUnregisterSensorRecordingCodec(PhMidiBytesFrame::kKind);
}

TEST(PhMidiNoteNode, ATapBetweenTwoStepsIsBothEdges) {
  Rig rig;
  rig.ports->play({0x90, 36, 100}); // before the show
  PhMidiNoteNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(rig.device));
  node.setNote(36);
  node.startNode();
  uint64_t pressed = node.findOutput("pressed")->revision();
  uint64_t released = node.findOutput("released")->revision();
  node.process();
  EXPECT_FALSE(pulses(node, "pressed", pressed));

  rig.ports->play({0x90, 36, 127});
  rig.ports->play({0x90, 36, 0});
  node.process();
  EXPECT_TRUE(pulses(node, "pressed", pressed));
  EXPECT_TRUE(pulses(node, "released", released));
  EXPECT_FALSE(node.findOutput("on")->value().toBool());
  EXPECT_FLOAT_EQ(node.findOutput("velocity")->value().toFloat(), 1.0f);
  node.process();
  EXPECT_FALSE(pulses(node, "pressed", pressed));

  node.setLearn(true);
  rig.ports->play({0x93, 48, 64});
  node.process();
  EXPECT_EQ(node.note(), 48);
  EXPECT_EQ(node.channel(), 4);
  EXPECT_TRUE(node.findOutput("on")->value().toBool());
}

TEST(PhMidiNoteNode, AChordIsEachOfItsNotes) {
  Rig rig;
  PhMidiNoteNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(rig.device));
  node.startNode();
  node.process();
  for (uint8_t note : {60, 64, 67})
    rig.ports->play({0x90, note, 100});
  uint64_t pressed = node.findOutput("pressed")->revision();
  std::vector<int> heard;
  for (int i = 0; i < 5; ++i) {
    node.process();
    if (pulses(node, "pressed", pressed))
      heard.push_back(node.findOutput("number")->value().toInt32());
  }
  EXPECT_EQ(heard, (std::vector<int>{60, 64, 67}));
}

TEST(PhMidiSendNode, PlaysChangesAndLetsGo) {
  Rig rig;
  PhMidiSendNode node;
  node.setDevice(PhRef<PhMidiDeviceResource>(rig.device));
  node.setKind(PhMidiSendKind::Note);
  node.setNumber(60);
  node.startNode();
  const auto step = [&](float value) {
    node.findInput("value")->setValue(PhVariant(value));
    node.process();
  };
  node.process(); // no value yet
  step(0.0f);
  step(1.0f);
  step(0.5f); // held: not struck again
  node.findInput("number")->setValue(PhVariant(62));
  node.process(); // another key: the first is let go
  step(0.0f);
  step(1.0f);
  node.stopNode();
  const std::vector<Bytes> expected = {{0x90, 60, 127}, {0x80, 60, 0},
                                       {0x90, 62, 64},  {0x80, 62, 0},
                                       {0x90, 62, 127}, {0x80, 62, 0}};
  EXPECT_TRUE(eventually([&] { return rig.ports->sent().size() >= 6; }));
  EXPECT_EQ(rig.ports->sent(), expected);
}

TEST(PhMidiSendNode, WhatThePortMissedIsToldWhenItOpens) {
  Rig rig(false);
  PhMidiSendNode node;
  node.setDevice(PhRef<PhMidiDeviceResource>(rig.device));
  node.setNumber(7);
  node.startNode();
  node.findInput("value")->setValue(PhVariant(1.0f));
  node.process();
  rig.device->enable();
  ASSERT_TRUE(eventually([&] { return rig.device->isStreaming(); }));
  node.process();
  node.process();
  EXPECT_TRUE(eventually([&] { return rig.ports->sent().size() >= 1; }));
  EXPECT_EQ(rig.ports->sent(), (std::vector<Bytes>{{0xB0, 7, 127}}));
  node.stopNode();
}

// ── The system's ports ─────────────────────────────────────────────────────

// Out by one port and in by another, through the system: Linux has a port that
// hands on what it is played. Skipped where there is none.
TEST(PhMidiPorts, ThroughTheSystem) {
  const auto ports = PhMidiPorts::ofSystem();
  std::string through;
  for (const auto &name : ports->outputs())
    if (name.find("Midi Through") == 0)
      through = name;
  if (through.empty())
    GTEST_SKIP() << "no Midi Through port";
  auto device = std::make_shared<PhMidiDeviceResource>();
  device->setInput(through);
  device->setOutput(through);
  device->enable();
  ASSERT_TRUE(eventually([&] { return device->isStreaming(); }))
      << device->status().message;
  EXPECT_EQ(device->inputOptions().find("Phantom Studio"), std::string::npos);
  EXPECT_TRUE(device->sendControl(16, 119, 1.0f));
  EXPECT_TRUE(eventually([&] { return device->control(16, 119) == 1.0f; }));
  EXPECT_TRUE(device->send({PhMidiType::PitchBend, 16, 0, 12345}));
  EXPECT_TRUE(eventually([&] {
    return device->lastMessage() == "Pitch bend on channel 16: 12345";
  })) << device->lastMessage();
  device->disable();

  std::string why;
  EXPECT_FALSE(ports->openOutput("Nothing", why));
  EXPECT_EQ(why, "'Nothing' is not plugged in.");
}

#if !defined(_WIN32)
// An instrument the system lists while it lives: a real unplugging, with no
// instrument. (Windows has no such ports.)
TEST(PhMidiPorts, AnInstrumentIsUnpluggedAndComesBack) {
  // Its own name, for tests that run side by side.
  const std::string name =
      "Keys" + std::to_string(PhHostClock::now() % 1'000'000'000);
  std::mutex mutex;
  std::vector<Bytes> heard;
  struct Instrument {
    RtMidiOut keys;
    RtMidiIn sound;
    Instrument(const std::string &name, RtMidiIn::RtMidiCallback hear,
               void *self)
        : keys(RtMidi::UNSPECIFIED, name), sound(RtMidi::UNSPECIFIED, name) {
      sound.setCallback(hear, self);
      keys.openVirtualPort(name);
      sound.openVirtualPort(name);
    }
  };
  std::pair<std::mutex &, std::vector<Bytes> &> into{mutex, heard};
  const auto plug = [&] {
    return std::make_unique<Instrument>(
        name,
        [](double, Bytes *bytes, void *self) {
          auto &[m, all] = *static_cast<decltype(into) *>(self);
          std::lock_guard lock(m);
          all.push_back(*bytes);
        },
        &into);
  };
  const auto hears = [&](const Bytes &bytes) {
    return eventually([&] {
      std::lock_guard lock(mutex);
      return std::find(heard.begin(), heard.end(), bytes) != heard.end();
    });
  };

  std::unique_ptr<Instrument> instrument;
  try {
    instrument = plug();
  } catch (const RtMidiError &e) {
    GTEST_SKIP() << "no MIDI on this system: " << e.getMessage();
  }
  const auto ports = PhMidiPorts::ofSystem();
  const auto portOf = [&](const std::vector<std::string> &names) {
    for (const auto &each : names)
      if (each.find(name) != std::string::npos)
        return each;
    return std::string();
  };
  auto device = std::make_shared<PhMidiDeviceResource>();
  device->setInput(portOf(ports->inputs()));
  device->setOutput(portOf(ports->outputs()));
  ASSERT_FALSE(device->input().empty());
  ASSERT_FALSE(device->output().empty());
  device->enable();
  ASSERT_TRUE(eventually([&] { return device->isStreaming(); }))
      << device->status().message;

  for (int time = 1; time <= 2; ++time) {
    const auto n = static_cast<uint8_t>(time);
    const Bytes knob = {0xB0, n, 127};
    instrument->keys.sendMessage(&knob);
    EXPECT_TRUE(eventually([&] { return device->control(1, n) == 1.0f; }));
    const Bytes locate = {0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x22, n, 0, 0, 0xF7};
    instrument->keys.sendMessage(&locate);
    EXPECT_TRUE(eventually([&] {
      return device->timecode() == "02:0" + std::to_string(time) + ":00:00";
    })) << device->timecode();
    EXPECT_TRUE(device->sendNote(1, 60 + time, 1.0f));
    EXPECT_TRUE(hears({0x90, static_cast<uint8_t>(60 + time), 127}));
    if (time == 1) {
      instrument.reset();
      ASSERT_TRUE(eventually([&] { return !device->isStreaming(); }));
      instrument = plug();
      ASSERT_TRUE(eventually([&] { return device->isStreaming(); }))
          << device->status().message;
    }
  }
  device->disable();
  EXPECT_TRUE(hears({0x80, 62, 0})) << "the held note was not let go";
}
#endif
