#include "PhDmxRecording.hpp"

#include "PhDmxInputResource.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

// phantom_msgs, since ROS has no message for lights.
class DmxCodec final : public PhSensorRecordingCodecOf<PhDmxFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/DmxUniverse";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "int32 universe\n"
                                                "bool live\n"
                                                "uint8[] levels\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }

  // A light stays as it was told.
  bool holds() const override { return true; }
  std::optional<PhRecordedSample> standing(const PhSensor &sensor,
                                           const std::string &frameId,
                                           int64_t timeNs) const override {
    if (sensor.kind() != PhDmxFrame::kKind)
      return std::nullopt;
    const auto frame = static_cast<const PhDmxSensor &>(sensor).latest();
    if (!frame)
      return std::nullopt;
    PhRecordedSample sample;
    sample.timeNs = timeNs;
    sample.sequence = frame->stamp.sequence;
    sample.data = encode(*frame, PhRosHeader{timeNs, frameId});
    return sample;
  }

  // Nobody sends it any more, and it stays as it was left: a show that ended
  // does not leave the stage dark.
  void rest(PhSensor &sensor) const override {
    if (sensor.kind() != PhDmxFrame::kKind)
      return;
    auto &typed = static_cast<PhDmxSensor &>(sensor);
    if (const auto last = typed.latest(); last && last->live) {
      PhDmxFrame frame = *last;
      frame.stamp = {};
      frame.live = false;
      typed.publish(std::move(frame));
    }
  }

protected:
  std::vector<std::byte> encode(const PhDmxFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(static_cast<int32_t>(frame.universe));
    cdr.write(static_cast<uint8_t>(frame.live));
    cdr.writeSequence(std::span<const uint8_t>(frame.levels));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhDmxFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    frame.universe = cdr.read<int32_t>();
    frame.live = cdr.read<uint8_t>() != 0;
    const auto levels = cdr.readSequence<uint8_t>();
    if (!cdr.ok() || levels.size() > frame.levels.size())
      return false;
    std::ranges::copy(levels, frame.levels.begin());
    return true;
  }
};

} // namespace

std::shared_ptr<const PhSensorRecordingCodec> phDmxRecordingCodec() {
  return std::make_shared<DmxCodec>();
}
