#include <core/PhHostClock.hpp>
#include <graph/PhGraphPort.hpp>
#include <scene/PhTimecodeChase.hpp>
#include "PhMidi.hpp"
#include "PhMidiDeviceResource.hpp"
#include "PhMidiNodes.hpp"
#include "PhMidiPorts.hpp"
#include "PhMidiTimecode.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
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
      std::lock_guard lock(ports._mutex);
      ports._sent.push_back(bytes);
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

// ── The nodes ──────────────────────────────────────────────────────────────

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
