#include "device/sensor/PhCommonSensorCodecs.hpp"

#include "device/range/PhRange.hpp"
#include "device/sensor/PhSensorRecording.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <utility>

namespace {

// More joints, expressions or letters than anything has: a length that is
// none.
constexpr size_t kMost = 65536;

// What a kind that is steady writes of now: what it said last.
template <typename Frame>
std::shared_ptr<const Frame> lastOf(const PhSensor &sensor) {
  return sensor.kind() == Frame::kKind
             ? static_cast<const PhSensorOf<Frame> &>(sensor).latest()
             : nullptr;
}

void writeStrings(PhCdrWriter &cdr, const std::vector<std::string> &texts) {
  cdr.write(static_cast<uint32_t>(texts.size()));
  for (const std::string &text : texts)
    cdr.writeString(text);
}
bool readStrings(PhCdrReader &cdr, std::vector<std::string> &texts) {
  const auto count = cdr.read<uint32_t>();
  if (!cdr.ok() || count > kMost)
    return false;
  texts.resize(count);
  for (std::string &text : texts)
    text = cdr.readString();
  return cdr.ok();
}

// Vectors and rotations one after the other, as numbers.
std::vector<float> flat(std::span<const PhVector3f> points) {
  std::vector<float> out;
  out.reserve(points.size() * 3);
  for (const PhVector3f &p : points)
    out.insert(out.end(), {p.x(), p.y(), p.z()});
  return out;
}
std::vector<float> flat(std::span<const PhQuaternionf> turns) {
  std::vector<float> out;
  out.reserve(turns.size() * 4);
  for (const PhQuaternionf &q : turns)
    out.insert(out.end(), {q.x(), q.y(), q.z(), q.w()});
  return out;
}
std::vector<PhVector3f> pointsOf(const std::vector<float> &numbers) {
  std::vector<PhVector3f> out;
  for (size_t i = 0; i + 2 < numbers.size(); i += 3)
    out.emplace_back(numbers[i], numbers[i + 1], numbers[i + 2]);
  return out;
}
std::vector<PhQuaternionf> turnsOf(const std::vector<float> &numbers) {
  std::vector<PhQuaternionf> out;
  for (size_t i = 0; i + 3 < numbers.size(); i += 4)
    out.emplace_back(numbers[i + 3], numbers[i], numbers[i + 1],
                     numbers[i + 2]);
  return out;
}

// ── Pose ───────────────────────────────────────────────────────────────────

// geometry_msgs/PoseStamped, in ROS's axes (x forward, y left, z up, right
// handed). A pose here is in a scene's (x right, y up, z forward, left
// handed): a mirror between them, so an axis to turn about is negated as it is
// moved.
class PoseCodec final : public PhSensorRecordingCodecOf<PhPoseFrame> {
public:
  const char *schemaName() const override {
    return "geometry_msgs/msg/PoseStamped";
  }
  const char *schemaText() const override {
    static const std::string line(80, '=');
    static const std::string text = "std_msgs/Header header\n"
                                    "geometry_msgs/Pose pose\n" +
                                    line +
                                    "\nMSG: geometry_msgs/Pose\n"
                                    "geometry_msgs/Point position\n"
                                    "geometry_msgs/Quaternion orientation\n" +
                                    line +
                                    "\nMSG: geometry_msgs/Point\n"
                                    "float64 x\n"
                                    "float64 y\n"
                                    "float64 z\n" +
                                    line +
                                    "\nMSG: geometry_msgs/Quaternion\n"
                                    "float64 x\n"
                                    "float64 y\n"
                                    "float64 z\n"
                                    "float64 w\n" +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhPoseSensor>(name, 64);
  }
  // Said where a node would be, not where a lens looks.
  PhMatrix4f defaultToDevice() const override {
    return phSensorOpticalToScene();
  }

protected:
  std::vector<std::byte> encode(const PhPoseFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    const PhVector3f &p = frame.position;
    const PhQuaternionf &q = frame.rotation;
    for (const float each :
         {p.z(), -p.x(), p.y(), -q.z(), q.x(), -q.y(), q.w()})
      cdr.write(static_cast<double>(each));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhPoseFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    float v[7];
    for (float &each : v)
      each = static_cast<float>(cdr.read<double>());
    frame.position = PhVector3f(-v[1], v[2], v[0]);
    frame.rotation = PhQuaternionf(v[6], v[4], -v[5], -v[3]);
    return cdr.ok();
  }
};

// ── Range ──────────────────────────────────────────────────────────────────

class RangeCodec final : public PhSensorRecordingCodecOf<PhRangeFrame> {
public:
  const char *schemaName() const override { return "sensor_msgs/msg/Range"; }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "uint8 ULTRASOUND=0\n"
                                                "uint8 INFRARED=1\n"
                                                "uint8 radiation_type\n"
                                                "float32 field_of_view\n"
                                                "float32 min_range\n"
                                                "float32 max_range\n"
                                                "float32 range\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhRangeSensor>(name, 64);
  }

protected:
  std::vector<std::byte> encode(const PhRangeFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    // Which it is and how wide it sees, a frame does not say.
    cdr.write(uint8_t{1});
    for (const float each : {0.0f, frame.minRange, frame.maxRange, frame.range})
      cdr.write(each);
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhRangeFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    cdr.read<uint8_t>();
    cdr.read<float>();
    frame.minRange = cdr.read<float>();
    frame.maxRange = cdr.read<float>();
    frame.range = cdr.read<float>();
    return cdr.ok();
  }
};

// ── Lens encoder ───────────────────────────────────────────────────────────

class LensCodec final : public PhSensorRecordingCodecOf<PhLensEncoderFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/LensEncoder";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "float32 zoom\n"
                                                "float32 focus\n"
                                                "float32 iris\n"
                                                "bool has_iris\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhLensEncoderSensor>(name, 64);
  }

  // Rings stay where they were turned to.
  bool holds() const override { return true; }
  std::optional<PhRecordedSample> standing(const PhSensor &sensor,
                                           const std::string &frameId,
                                           int64_t timeNs) const override {
    const auto frame = lastOf<PhLensEncoderFrame>(sensor);
    if (!frame)
      return std::nullopt;
    return PhRecordedSample{encode(*frame, PhRosHeader{timeNs, frameId}),
                            timeNs, frame->stamp.sequence};
  }

protected:
  std::vector<std::byte> encode(const PhLensEncoderFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(frame.zoom);
    cdr.write(frame.focus);
    cdr.write(frame.iris);
    cdr.write(static_cast<uint8_t>(frame.hasIris));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhLensEncoderFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    frame.zoom = cdr.read<float>();
    frame.focus = cdr.read<float>();
    frame.iris = cdr.read<float>();
    frame.hasIris = cdr.read<uint8_t>() != 0;
    return cdr.ok();
  }
};

// ── Timecode ───────────────────────────────────────────────────────────────

// The rate as the ratio it is: 30000/1001, or thousandths of one of its own.
class TimecodeCodec final : public PhSensorRecordingCodecOf<PhTimecodeFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/Timecode";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "int32 hours\n"
                                                "int32 minutes\n"
                                                "int32 seconds\n"
                                                "int32 frames\n"
                                                "int32 rate_numerator\n"
                                                "int32 rate_denominator\n"
                                                "bool drop_frame\n"
                                                "uint32 user_bits\n"
                                                "float64 speed\n"
                                                "bool running\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhTimecodeSensor>(name, 64);
  }

  // Whoever reads it counts on by itself: the clock stops where the take does.
  void rest(PhSensor &sensor) const override {
    if (const auto last = lastOf<PhTimecodeFrame>(sensor);
        last && last->running) {
      PhTimecodeFrame frame = *last;
      frame.stamp = {};
      frame.running = false;
      static_cast<PhTimecodeSensor &>(sensor).publish(std::move(frame));
    }
  }

protected:
  std::vector<std::byte> encode(const PhTimecodeFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    const PhTimecode &code = frame.timecode;
    const PhFrameRatio ratio = code.ratio();
    for (const int each : {code.hours(), code.minutes(), code.seconds(),
                           code.frames(), ratio.numerator, ratio.denominator})
      cdr.write(static_cast<int32_t>(each));
    cdr.write(static_cast<uint8_t>(code.dropFrame()));
    cdr.write(code.userBits());
    cdr.write(frame.speed);
    cdr.write(static_cast<uint8_t>(frame.running));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhTimecodeFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    int32_t v[6];
    for (int32_t &each : v)
      each = cdr.read<int32_t>();
    const bool drops = cdr.read<uint8_t>() != 0;
    const auto bits = cdr.read<uint32_t>();
    frame.speed = cdr.read<double>();
    frame.running = cdr.read<uint8_t>() != 0;
    if (!cdr.ok() || v[4] <= 0 || v[5] <= 0)
      return false;
    PhTimecode code(v[0], v[1], v[2], v[3], PhFrameRate::Fps_Custom, drops);
    code.setCustomFps(static_cast<float>(PhFrameRatio{v[4], v[5]}.toFps()));
    for (int i = 0; i < static_cast<int>(PhFrameRate::Fps_Custom); ++i) {
      const auto rate = static_cast<PhFrameRate>(i);
      const PhFrameRatio ratio = phFrameRateToRatio(rate, 0.0f);
      if (int64_t{ratio.numerator} * v[5] == int64_t{v[4]} * ratio.denominator)
        code.setRate(rate);
    }
    code.setUserBits(bits);
    frame.timecode = code;
    return true;
  }
};

// ── Tag ────────────────────────────────────────────────────────────────────

class TagCodec final : public PhSensorRecordingCodecOf<PhTagFrame> {
public:
  const char *schemaName() const override { return "phantom_msgs/msg/Tag"; }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "uint8 UNKNOWN=0\n"
                                                "uint8 ISO14443A=1\n"
                                                "uint8 ISO14443B=2\n"
                                                "uint8 ISO15693=3\n"
                                                "uint8 FELICA=4\n"
                                                "uint8 LOW_FREQUENCY=5\n"
                                                "bool present\n"
                                                "string uid\n"
                                                "uint8 technology\n"
                                                "string card_type\n"
                                                "int32 block_count\n"
                                                "int32 block_size\n"
                                                "int32 blocks_per_sector\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhTagSensor>(name, 64);
  }

  // A card lies there until it is taken away.
  bool holds() const override { return true; }
  std::optional<PhRecordedSample> standing(const PhSensor &sensor,
                                           const std::string &frameId,
                                           int64_t timeNs) const override {
    const auto frame = lastOf<PhTagFrame>(sensor);
    if (!frame || !frame->present)
      return std::nullopt;
    return PhRecordedSample{encode(*frame, PhRosHeader{timeNs, frameId}),
                            timeNs, frame->stamp.sequence};
  }
  void rest(PhSensor &sensor) const override {
    if (const auto last = lastOf<PhTagFrame>(sensor); last && last->present) {
      PhTagFrame frame = *last;
      frame.stamp = {};
      frame.present = false;
      static_cast<PhTagSensor &>(sensor).publish(std::move(frame));
    }
  }

protected:
  std::vector<std::byte> encode(const PhTagFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    cdr.write(static_cast<uint8_t>(frame.present));
    cdr.writeString(frame.tag.uid);
    cdr.write(static_cast<uint8_t>(frame.tag.technology));
    cdr.writeString(frame.tag.cardType);
    cdr.write(static_cast<int32_t>(frame.tag.layout.blockCount));
    cdr.write(static_cast<int32_t>(frame.tag.layout.blockSize));
    cdr.write(static_cast<int32_t>(frame.tag.layout.blocksPerSector));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhTagFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    frame.present = cdr.read<uint8_t>() != 0;
    frame.tag.uid = cdr.readString();
    const auto technology = cdr.read<uint8_t>();
    if (technology > static_cast<uint8_t>(PhRfidTechnology::LowFrequency))
      return false;
    frame.tag.technology = static_cast<PhRfidTechnology>(technology);
    frame.tag.cardType = cdr.readString();
    frame.tag.layout.blockCount = cdr.read<int32_t>();
    frame.tag.layout.blockSize = cdr.read<int32_t>();
    frame.tag.layout.blocksPerSector = cdr.read<int32_t>();
    return cdr.ok();
  }
};

// ── Expressions ────────────────────────────────────────────────────────────

class ExpressionsCodec final
    : public PhSensorRecordingCodecOf<PhExpressionFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/Expressions";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "string[] name\n"
                                                "float32[] weight\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }

protected:
  std::vector<std::byte> encode(const PhExpressionFrame &frame,
                                const PhRosHeader &header) const override {
    std::vector<std::string> names;
    std::vector<float> weights;
    for (const auto &[name, weight] : frame.weights) {
      names.push_back(name);
      weights.push_back(weight);
    }
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    writeStrings(cdr, names);
    cdr.writeSequence(std::span<const float>(weights));
    return cdr.take();
  }
  bool decode(std::span<const std::byte> data,
              PhExpressionFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    std::vector<std::string> names;
    if (!readStrings(cdr, names))
      return false;
    const auto weights = cdr.readSequence<float>();
    if (!cdr.ok() || weights.size() != names.size())
      return false;
    for (size_t i = 0; i < names.size(); ++i)
      frame.weights[names[i]] = weights[i];
    return true;
  }
};

// ── Skeleton ───────────────────────────────────────────────────────────────

// The skeleton with every sample, so that a take can be read from anywhere in
// it; one after the other alike, they are next to nothing once compressed.
class SkeletonCodec final : public PhSensorRecordingCodecOf<PhSkeletonFrame> {
public:
  const char *schemaName() const override {
    return "phantom_msgs/msg/Skeleton";
  }
  const char *schemaText() const override {
    static const std::string text =
        std::string("# x right, y up, z forward, left handed, metres\n"
                    "std_msgs/Header header\n"
                    "string[] name\n"
                    "int32[] parent\n"
                    "float32[] rest_position # x y z of each\n"
                    "float32[] rest_rotation # x y z w of each\n"
                    "float32[] position # x y z of each\n"
                    "float32[] rotation # x y z w of each, or none\n"
                    "float32[] confidence # of each, or none\n") +
        phRosHeaderSchema();
    return text.c_str();
  }

  // Said where a node would be, not where a lens looks.
  PhMatrix4f defaultToDevice() const override {
    return phSensorOpticalToScene();
  }

  // The same skeleton is the same object from one sample to the next, by which
  // a retarget knows that it has not to look at it again.
  bool play(PhSensor &sensor, std::span<const std::byte> data,
            uint64_t sequence, uint32_t) const override {
    const auto last = lastOf<PhSkeletonFrame>(sensor);
    PhSkeletonFrame frame;
    if (sensor.kind() != PhSkeletonFrame::kKind || !decode(data, frame))
      return false;
    if (last && last->joints &&
        std::ranges::equal(*last->joints, *frame.joints, isSame))
      frame.joints = last->joints;
    frame.stamp.sequence = sequence;
    frame.stamp.hostTimeNs = 0; // the time it is played
    static_cast<PhSkeletonSensor &>(sensor).publish(std::move(frame));
    return true;
  }

protected:
  std::vector<std::byte> encode(const PhSkeletonFrame &frame,
                                const PhRosHeader &header) const override {
    std::vector<std::string> names;
    std::vector<int32_t> parents;
    std::vector<PhVector3f> positions;
    std::vector<PhQuaternionf> rotations;
    if (frame.joints)
      for (const PhSkeletonJoint &joint : *frame.joints) {
        names.push_back(joint.name);
        parents.push_back(joint.parent);
        positions.push_back(joint.restPosition);
        rotations.push_back(joint.restRotation);
      }
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    writeStrings(cdr, names);
    cdr.writeSequence(std::span<const int32_t>(parents));
    for (const std::vector<float> &each :
         {flat(positions), flat(rotations), flat(frame.positions),
          flat(frame.rotations), frame.confidence})
      cdr.writeSequence(std::span<const float>(each));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhSkeletonFrame &frame) const override {
    PhCdrReader cdr(data);
    frame.stamp.deviceTimeNs = phReadRosHeader(cdr).timeNs;
    std::vector<std::string> names;
    if (!readStrings(cdr, names))
      return false;
    const auto parents = cdr.readSequence<int32_t>();
    const auto restPositions = pointsOf(cdr.readSequence<float>());
    const auto restRotations = turnsOf(cdr.readSequence<float>());
    frame.positions = pointsOf(cdr.readSequence<float>());
    frame.rotations = turnsOf(cdr.readSequence<float>());
    frame.confidence = cdr.readSequence<float>();
    const size_t count = names.size();
    const auto fits = [&](const auto &each) {
      return each.empty() || each.size() == count;
    };
    if (!cdr.ok() || parents.size() != count || restPositions.size() != count ||
        restRotations.size() != count || frame.positions.size() != count ||
        !fits(frame.rotations) || !fits(frame.confidence))
      return false;
    auto joints = std::make_shared<std::vector<PhSkeletonJoint>>(count);
    for (size_t i = 0; i < count; ++i) {
      if (parents[i] < -1 || parents[i] >= static_cast<int32_t>(count))
        return false;
      (*joints)[i] = {std::move(names[i]), parents[i], restPositions[i],
                      restRotations[i]};
    }
    frame.joints = std::move(joints);
    return true;
  }

private:
  static bool isSame(const PhSkeletonJoint &a, const PhSkeletonJoint &b) {
    const PhQuaternionf &p = a.restRotation, &q = b.restRotation;
    return a.name == b.name && a.parent == b.parent &&
           a.restPosition.x() == b.restPosition.x() &&
           a.restPosition.y() == b.restPosition.y() &&
           a.restPosition.z() == b.restPosition.z() && p.x() == q.x() &&
           p.y() == q.y() && p.z() == q.z() && p.w() == q.w();
  }
};

} // namespace

std::vector<std::shared_ptr<const PhSensorRecordingCodec>>
phCommonSensorCodecs() {
  return {
      std::make_shared<PoseCodec>(),    std::make_shared<RangeCodec>(),
      std::make_shared<LensCodec>(),    std::make_shared<TimecodeCodec>(),
      std::make_shared<TagCodec>(),     std::make_shared<ExpressionsCodec>(),
      std::make_shared<SkeletonCodec>()};
}
