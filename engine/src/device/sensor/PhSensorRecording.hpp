#pragma once

#include "device/sensor/PhSensors.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Sensor samples recorded to an MCAP file and played back from one.
//
// A file is one device's take: a channel per sensor, each sample a message
// with its time. The messages are ROS 2's (CDR, with the ros2msg schema
// written beside them), so Foxglove and rosbag2 open a take as it is, and a
// take from them opens here when its messages are of a kind this knows.
//
// What a kind is written as is its codec's business (PhSensorRecordingCodec).
// The engine has those of most of its own kinds; a plugin registers the kinds
// it adds the same way, and unregisters them before its module goes.

// ── CDR (little endian, XCDR1 as ROS 2 writes it)
// ─────────────────────────────

class PhCdrWriter {
public:
  PhCdrWriter() {
    // The encapsulation header: CDR, little endian.
    const std::byte header[4] = {std::byte{0}, std::byte{1}, std::byte{0},
                                 std::byte{0}};
    _data.insert(_data.end(), header, header + 4);
  }

  template <typename T> void write(T value) {
    align(sizeof(T));
    const auto *bytes = reinterpret_cast<const std::byte *>(&value);
    _data.insert(_data.end(), bytes, bytes + sizeof(T));
  }
  void writeString(std::string_view text) {
    write(static_cast<uint32_t>(text.size() + 1));
    const auto *bytes = reinterpret_cast<const std::byte *>(text.data());
    _data.insert(_data.end(), bytes, bytes + text.size());
    _data.push_back(std::byte{0});
  }
  template <typename T> void writeSequence(std::span<const T> values) {
    write(static_cast<uint32_t>(values.size()));
    if (values.empty())
      return;
    align(sizeof(T));
    const auto *bytes = reinterpret_cast<const std::byte *>(values.data());
    _data.insert(_data.end(), bytes, bytes + values.size_bytes());
  }

  std::vector<std::byte> take() { return std::move(_data); }

private:
  // Relative to the end of the encapsulation header.
  void align(size_t to) {
    while ((_data.size() - 4) % to)
      _data.push_back(std::byte{0});
  }
  std::vector<std::byte> _data;
};

class PhCdrReader {
public:
  explicit PhCdrReader(std::span<const std::byte> data) : _data(data) {
    // Only little endian CDR: what ROS 2 writes on every platform it runs on.
    _ok = data.size() >= 4 && data[1] == std::byte{1};
  }

  bool ok() const { return _ok; }

  template <typename T> T read() {
    T value{};
    align(sizeof(T));
    if (!fits(sizeof(T)))
      return value;
    std::memcpy(&value, _data.data() + 4 + _at, sizeof(T));
    _at += sizeof(T);
    return value;
  }
  std::string readString() {
    const uint32_t size = read<uint32_t>();
    if (!fits(size))
      return {};
    std::string text(reinterpret_cast<const char *>(_data.data() + 4 + _at),
                     size ? size - 1 : 0);
    _at += size;
    return text;
  }
  template <typename T> std::vector<T> readSequence() {
    const uint32_t count = read<uint32_t>();
    std::vector<T> values;
    if (!count)
      return values;
    align(sizeof(T));
    if (!fits(static_cast<size_t>(count) * sizeof(T)))
      return values;
    values.resize(count);
    std::memcpy(values.data(), _data.data() + 4 + _at, count * sizeof(T));
    _at += count * sizeof(T);
    return values;
  }

private:
  void align(size_t to) { _at = (_at + to - 1) / to * to; }
  bool fits(size_t size) {
    if (_ok && 4 + _at + size <= _data.size())
      return true;
    _ok = false;
    return false;
  }

  std::span<const std::byte> _data;
  size_t _at = 0;
  bool _ok = false;
};

// std_msgs/Header: a time (seconds and nanoseconds since the epoch) and the
// frame the message is in.
struct PhRosHeader {
  int64_t timeNs = 0;
  std::string frameId;
};
PH_API void phWriteRosHeader(PhCdrWriter &cdr, const PhRosHeader &header);
PH_API PhRosHeader phReadRosHeader(PhCdrReader &cdr);
// The ros2msg text of std_msgs/Header and what it is made of, to append to a
// schema that has a header.
PH_API const char *phRosHeaderSchema();

// ── Codecs ─────────────────────────────────────────────────────────────────

// One sample as written.
struct PhRecordedSample {
  std::vector<std::byte> data;
  int64_t timeNs = 0; // since the epoch
  uint64_t sequence = 0;
};

// One that is still to be written: `write` makes its bytes, on any thread and
// while the codec it came from is there.
struct PhSampleToWrite {
  int64_t timeNs = 0;
  uint64_t sequence = 0;
  std::function<std::vector<std::byte>()> write;
};

// How one kind of sample is written to a recording and read back.
class PH_API PhSensorRecordingCodec {
public:
  virtual ~PhSensorRecordingCodec() = default;

  // The sample type's kKind.
  virtual const char *kind() const = 0;
  // The ROS 2 message ("sensor_msgs/msg/LaserScan") and its ros2msg text.
  virtual const char *schemaName() const = 0;
  virtual const char *schemaText() const = 0;

  // A sensor of this kind to play into.
  virtual std::shared_ptr<PhSensor>
  makeSensor(const std::string &name) const = 0;
  // Where such a sensor sits on its device when the file does not say: one
  // something else wrote. A scanner's frame turned into the device's.
  virtual PhMatrix4f defaultToDevice() const { return PhMatrix4f::Identity(); }

  // Whether one takes long to write or to read: pictures and clouds. Several
  // are then worked on at a time, which the codec must be able to do.
  virtual bool isHeavy() const { return false; }

  // Every sample `sensor` published after `seen` (a frameCount()), oldest
  // first, appended to `out`; `seen` moves to the newest. A sample's time is
  // its host time plus `epochOffsetNs`. Returns how many fell out of the
  // sensor's history before they were taken.
  virtual uint64_t collect(const PhSensor &sensor, uint64_t &seen,
                           const std::string &frameId, int64_t epochOffsetNs,
                           std::vector<PhSampleToWrite> &out) const = 0;
  // The same, written at once.
  uint64_t take(const PhSensor &sensor, uint64_t &seen,
                const std::string &frameId, int64_t epochOffsetNs,
                std::vector<PhRecordedSample> &out) const;

  // What `sensor` said before a take began and still holds as it does, at
  // `timeNs`: someone who stands still, and is not told of again. Nothing for a
  // kind whose samples each stand for themselves.
  virtual std::optional<PhRecordedSample>
  standing(const PhSensor & /*sensor*/, const std::string & /*frameId*/,
           int64_t /*timeNs*/) const {
    return std::nullopt;
  }

  // Whether what is said holds until something else is: the sample before a
  // moment is then what there is at it (`standing`).
  virtual bool holds() const { return false; }

  // Reads one, on any thread, for what is returned to publish it, once. Null
  // when it does not read.
  using Publish = std::function<void(PhSensor &)>;
  virtual Publish read(std::span<const std::byte> data, uint64_t sequence,
                       uint32_t round = 0) const = 0;
  // Read one and publish it on `sensor`. False when it does not read. `round`
  // counts how often the take has been played before: what has an id has
  // another each time, being someone else to whoever follows it.
  virtual bool play(PhSensor &sensor, std::span<const std::byte> data,
                    uint64_t sequence, uint32_t round = 0) const = 0;
  // The take is over: what it was last said to be there is not any more.
  virtual void rest(PhSensor & /*sensor*/) const {}
};

// A codec for a PhSensorOf<Frame>: what is left is the message.
template <typename Frame>
class PhSensorRecordingCodecOf : public PhSensorRecordingCodec {
public:
  const char *kind() const override { return Frame::kKind; }

  std::shared_ptr<PhSensor> makeSensor(const std::string &name) const override {
    return std::make_shared<PhSensorOf<Frame>>(name, 8);
  }

  uint64_t collect(const PhSensor &sensor, uint64_t &seen,
                   const std::string &frameId, int64_t epochOffsetNs,
                   std::vector<PhSampleToWrite> &out) const override {
    if (sensor.kind() != Frame::kKind)
      return 0;
    const auto &typed = static_cast<const PhSensorOf<Frame> &>(sensor);
    // The kept samples are the newest few, counted without a gap, so the
    // count read on both sides of since() names the newest when it held still.
    std::vector<typename PhSensorOf<Frame>::FramePtr> frames;
    uint64_t newest = 0;
    for (;;) {
      newest = typed.frameCount();
      frames = typed.since(seen);
      if (typed.frameCount() == newest)
        break;
    }
    if (newest <= seen)
      return 0;
    const uint64_t lost = newest - seen - frames.size();
    seen = newest;
    for (const auto &frame : frames) {
      PhSampleToWrite sample;
      sample.timeNs = frame->stamp.hostTimeNs + epochOffsetNs;
      sample.sequence = frame->stamp.sequence;
      // The header says when it was measured, as ROS's does: the device's
      // clock when it has one (the clock its sensors share), else when it
      // reached the host. The message's own time is always the host's.
      const int64_t measured =
          frame->stamp.deviceTimeNs ? frame->stamp.deviceTimeNs : sample.timeNs;
      sample.write = [this, frame, header = PhRosHeader{measured, frameId}] {
        return encode(*frame, header);
      };
      out.push_back(std::move(sample));
    }
    return lost;
  }

  Publish read(std::span<const std::byte> data, uint64_t sequence,
               uint32_t round = 0) const override {
    const auto frame = std::make_shared<Frame>();
    if (!decode(data, *frame))
      return nullptr;
    if (round > 0)
      renumber(*frame, round);
    frame->stamp.sequence = sequence;
    frame->stamp.hostTimeNs = 0; // the time it is played
    return [frame](PhSensor &sensor) {
      if (sensor.kind() == Frame::kKind)
        static_cast<PhSensorOf<Frame> &>(sensor).publish(std::move(*frame));
    };
  }

  bool play(PhSensor &sensor, std::span<const std::byte> data,
            uint64_t sequence, uint32_t round = 0) const override {
    if (sensor.kind() != Frame::kKind)
      return false;
    const Publish publish = read(data, sequence, round);
    if (!publish)
      return false;
    publish(sensor);
    return true;
  }

protected:
  virtual std::vector<std::byte> encode(const Frame &frame,
                                        const PhRosHeader &header) const = 0;
  // Fills in all but the stamp's sequence and host time.
  virtual bool decode(std::span<const std::byte> data, Frame &frame) const = 0;
  virtual void renumber(Frame & /*frame*/, uint32_t /*round*/) const {}
};

// A plugin registers the codecs of its kinds in initialize and unregisters
// them in finalize: they are its module's code. A second registration of a kind
// replaces the first.
PH_API void phRegisterSensorRecordingCodec(
    std::shared_ptr<const PhSensorRecordingCodec>);
PH_API void phUnregisterSensorRecordingCodec(const std::string &kind);
PH_API std::shared_ptr<const PhSensorRecordingCodec>
phSensorRecordingCodec(const std::string &kind);
// Every kind there is a codec for.
PH_API std::vector<std::string> phSensorRecordingKinds();

// ── Files ──────────────────────────────────────────────────────────────────

// A take being written.
class PH_API PhSensorRecordingWriter {
public:
  struct Counts {
    uint64_t messages = 0;
    uint64_t lost = 0;    // fell out of a sensor's history before taken
    uint64_t written = 0; // bytes so far
    int64_t firstNs = 0;  // since the epoch
    int64_t lastNs = 0;   // the last message, or where the take was ended
  };

  PhSensorRecordingWriter();
  ~PhSensorRecordingWriter();
  PhSensorRecordingWriter(const PhSensorRecordingWriter &) = delete;
  PhSensorRecordingWriter &operator=(const PhSensorRecordingWriter &) = delete;

  // `device` is said in the file (the device's type and name); it is not read
  // back to decide anything.
  bool open(const std::filesystem::path &file, const std::string &deviceType,
            const std::string &deviceName, std::string &error);
  bool isOpen() const;

  // Writes what `sensor` published since it was last asked, giving it a
  // channel the first time. False when its kind has no codec: it is left out.
  bool record(const PhSensor &sensor);

  // The take lasts until now, though nothing may have been heard for a while:
  // played over and over, it is as long each time as it was. Without this it
  // ends with its last message. Then close().
  void endTake();

  // Writes the index and the summary. A file not closed (the program died)
  // still reads, without the index and without its last unwritten chunk.
  void close();

  Counts counts() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// The last of what sensors published, in memory and as it would be written, for
// whoever wants a take of it after all. Any thread.
class PH_API PhSensorRecordingMemory {
public:
  struct Counts {
    uint64_t messages = 0;
    uint64_t bytes = 0;
    double seconds = 0.0; // from the first there is until now
    // It is less than was asked for, there being no room.
    bool isCut = false;
  };
  // What there is at a moment, which goes on being that.
  class PH_API Take {
  public:
    struct Impl;
    explicit Take(std::unique_ptr<Impl> impl);
    ~Take();
    // A file as PhSensorRecordingWriter writes it.
    bool write(const std::filesystem::path &file, const std::string &deviceType,
               const std::string &deviceName, std::string &error) const;
    Counts counts() const;

  private:
    std::unique_ptr<Impl> _impl;
  };

  PhSensorRecordingMemory();
  ~PhSensorRecordingMemory();
  PhSensorRecordingMemory(const PhSensorRecordingMemory &) = delete;
  PhSensorRecordingMemory &operator=(const PhSensorRecordingMemory &) = delete;

  // So much of the time before now, and no more than so many bytes.
  void setLimits(double seconds, uint64_t bytes);
  // Takes in what `sensor` published since it was last asked, and lets go of
  // what is too old. False when its kind has no codec.
  bool record(const PhSensor &sensor);
  void clear();

  Counts counts() const;
  // Null when there is nothing.
  std::shared_ptr<const Take> take() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// One recorded sensor.
struct PhRecordedSensor {
  std::string kind;
  std::string name;
  PhMatrix4f toDevice = PhMatrix4f::Identity();
  uint64_t messages = 0;
  bool readable = false; // a codec reads its messages
};

// A take being read.
class PH_API PhSensorRecordingReader {
public:
  PhSensorRecordingReader();
  ~PhSensorRecordingReader();
  PhSensorRecordingReader(const PhSensorRecordingReader &) = delete;
  PhSensorRecordingReader &operator=(const PhSensorRecordingReader &) = delete;

  bool open(const std::filesystem::path &file, std::string &error);
  void close();

  // In the order of their channels.
  const std::vector<PhRecordedSensor> &sensors() const;
  // The device it was recorded from, as the file says. Empty for a file
  // something else wrote.
  const std::string &deviceType() const;
  int64_t startNs() const; // the first message's time, since the epoch
  // Where it was ended (PhSensorRecordingWriter::endTake), or the last
  // message's time.
  int64_t endNs() const;

  // Every message from `fromNs` on, in time order. `each` gets the sensor's
  // index, the time, the sequence and the bytes (valid during the call), and
  // returns false to stop. False when the file could not be read through.
  bool read(
      int64_t fromNs,
      const std::function<bool(size_t sensor, int64_t timeNs, uint64_t sequence,
                               std::span<const std::byte> data)> &each);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
