#include "PhMidiRecording.hpp"

#include "PhMidi.hpp"

#include <set>
#include <span>
#include <string>
#include <utility>

namespace {

// As many as a MIDI Device keeps, and more: what is held down is looked for
// among them when the take ends.
constexpr size_t kHistory = 8192;
constexpr size_t kBytesHistory = 64;

// phantom_msgs, since ROS has no message for instruments.
class MidiCodec final : public PhSensorRecordingCodecOf<PhMidiFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/MidiMessage";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "uint8 NOTE_OFF=0\n"
                                                "uint8 NOTE_ON=1\n"
                                                "uint8 POLY_PRESSURE=2\n"
                                                "uint8 CONTROL=3\n"
                                                "uint8 PROGRAM=4\n"
                                                "uint8 CHANNEL_PRESSURE=5\n"
                                                "uint8 PITCH_BEND=6\n"
                                                "uint8 CONTROL_14=7\n"
                                                "uint8 REGISTERED=8\n"
                                                "uint8 NON_REGISTERED=9\n"
                                                "uint8 type\n"
                                                "uint8 channel\n"
                                                "uint16 number\n"
                                                "uint16 value\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhMidiSensor>(name, kHistory);
  }

  // The keys held down as the take ends are let go of: nobody else will.
  void rest(PhSensor &sensor) const override {
    if (sensor.kind() != PhMidiFrame::kKind)
      return;
    auto &typed = static_cast<PhMidiSensor &>(sensor);
    std::set<std::pair<int, int>> down;
    for (const auto &frame : typed.since(0)) {
      const PhMidiMessage &m = frame->message;
      if (m.type == PhMidiType::NoteOn)
        down.emplace(m.channel, m.number);
      else if (m.type == PhMidiType::NoteOff)
        down.erase({m.channel, m.number});
    }
    for (const auto &[channel, number] : down)
      typed.publish({{}, {PhMidiType::NoteOff, channel, number, 0}});
  }

protected:
  std::vector<std::byte> encode(const PhMidiFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(static_cast<uint8_t>(frame.message.type));
    cdr.write(static_cast<uint8_t>(frame.message.channel));
    cdr.write(static_cast<uint16_t>(frame.message.number));
    cdr.write(static_cast<uint16_t>(frame.message.value));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhMidiFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    const auto type = cdr.read<uint8_t>();
    frame.message.type = static_cast<PhMidiType>(type);
    frame.message.channel = cdr.read<uint8_t>();
    frame.message.number = cdr.read<uint16_t>();
    frame.message.value = cdr.read<uint16_t>();
    return cdr.ok() &&
           type <= static_cast<uint8_t>(PhMidiType::NonRegistered) &&
           frame.message.channel >= 1 && frame.message.channel <= 16;
  }
};

class MidiBytesCodec final : public PhSensorRecordingCodecOf<PhMidiBytesFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/MidiBytes";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "uint8[] bytes\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhMidiBytesSensor>(name, kBytesHistory);
  }

protected:
  std::vector<std::byte> encode(const PhMidiBytesFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.writeSequence(std::span<const uint8_t>(frame.bytes));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhMidiBytesFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    frame.bytes = cdr.readSequence<uint8_t>();
    return cdr.ok();
  }
};

} // namespace

std::vector<std::shared_ptr<const PhSensorRecordingCodec>>
phMidiRecordingCodecs() {
  return {std::make_shared<MidiCodec>(), std::make_shared<MidiBytesCodec>()};
}
