#include "device/sensor/PhSensorRecording.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "device/range/PhRange.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>

// mcap's symbols stay inside the engine: a plugin may carry its own copy.
#define MCAP_PUBLIC
#define MCAP_IMPLEMENTATION
#include <mcap/reader.hpp>
#include <mcap/writer.hpp>

// ── ROS header ─────────────────────────────────────────────────────────────

void phWriteRosHeader(PhCdrWriter &cdr, const PhRosHeader &header) {
  const int64_t time = std::max<int64_t>(header.timeNs, 0);
  cdr.write(static_cast<int32_t>(time / 1'000'000'000));
  cdr.write(static_cast<uint32_t>(time % 1'000'000'000));
  cdr.writeString(header.frameId);
}

PhRosHeader phReadRosHeader(PhCdrReader &cdr) {
  PhRosHeader header;
  const auto seconds = cdr.read<int32_t>();
  const auto nanoseconds = cdr.read<uint32_t>();
  header.timeNs = static_cast<int64_t>(seconds) * 1'000'000'000 + nanoseconds;
  header.frameId = cdr.readString();
  return header;
}

const char *phRosHeaderSchema() {
  return "====================================================================="
         "===========\n"
         "MSG: std_msgs/Header\n"
         "builtin_interfaces/Time stamp\n"
         "string frame_id\n"
         "====================================================================="
         "===========\n"
         "MSG: builtin_interfaces/Time\n"
         "int32 sec\n"
         "uint32 nanosec\n";
}

// ── LaserScan ──────────────────────────────────────────────────────────────

namespace {

// sensor_msgs/LaserScan. The frames already speak its convention (ray i at
// angle_min + i * angle_increment, counter-clockwise from x forward); what
// differs is no return, which is 0 here and +Inf there (REP 117).
class PhLaserScanRecordingCodec final
    : public PhSensorRecordingCodecOf<PhLaserScanFrame> {
public:
  const char *schemaName() const override {
    return "sensor_msgs/msg/LaserScan";
  }
  const char *schemaText() const override {
    static const std::string text = std::string("std_msgs/Header header\n"
                                                "float32 angle_min\n"
                                                "float32 angle_max\n"
                                                "float32 angle_increment\n"
                                                "float32 time_increment\n"
                                                "float32 scan_time\n"
                                                "float32 range_min\n"
                                                "float32 range_max\n"
                                                "float32[] ranges\n"
                                                "float32[] intensities\n") +
                                    phRosHeaderSchema();
    return text.c_str();
  }
  PhMatrix4f defaultToDevice() const override {
    return phSensorScannerToOptical();
  }

protected:
  std::vector<std::byte> encode(const PhLaserScanFrame &frame,
                                const PhRosHeader &header) const override {
    PhCdrWriter cdr;
    phWriteRosHeader(cdr, header);
    const size_t rays = frame.ranges.size();
    cdr.write(frame.angleMin);
    cdr.write(rays ? frame.angleMin +
                         frame.angleIncrement * static_cast<float>(rays - 1)
                   : frame.angleMin);
    cdr.write(frame.angleIncrement);
    cdr.write(0.0f); // time_increment: not known
    cdr.write(0.0f); // scan_time: not known
    cdr.write(frame.minRange);
    cdr.write(frame.maxRange);
    std::vector<float> ranges = frame.ranges;
    for (float &range : ranges)
      if (range <= 0.0f)
        range = std::numeric_limits<float>::infinity();
    cdr.writeSequence(std::span<const float>(ranges));
    cdr.writeSequence(std::span<const float>(frame.intensities));
    return cdr.take();
  }

  bool decode(std::span<const std::byte> data,
              PhLaserScanFrame &frame) const override {
    PhCdrReader cdr(data);
    const PhRosHeader header = phReadRosHeader(cdr);
    frame.stamp.deviceTimeNs = header.timeNs;
    frame.angleMin = cdr.read<float>();
    cdr.read<float>(); // angle_max: follows from the rest
    frame.angleIncrement = cdr.read<float>();
    cdr.read<float>(); // time_increment
    cdr.read<float>(); // scan_time
    frame.minRange = cdr.read<float>();
    frame.maxRange = cdr.read<float>();
    frame.ranges = cdr.readSequence<float>();
    frame.intensities = cdr.readSequence<float>();
    if (!cdr.ok())
      return false;
    for (float &range : frame.ranges)
      if (!std::isfinite(range) || range < 0.0f)
        range = 0.0f;
    if (frame.intensities.size() != frame.ranges.size())
      frame.intensities.clear();
    return true;
  }
};

struct Registry {
  std::mutex mutex;
  std::map<std::string, std::shared_ptr<const PhSensorRecordingCodec>> codecs;

  Registry() {
    auto laserScan = std::make_shared<PhLaserScanRecordingCodec>();
    codecs[laserScan->kind()] = laserScan;
  }
};

Registry &registry() {
  static Registry instance;
  return instance;
}

// The codec that writes `schema`, for a file something else wrote.
std::shared_ptr<const PhSensorRecordingCodec>
codecForSchema(const std::string &schema) {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  for (const auto &[kind, codec] : r.codecs)
    if (schema == codec->schemaName())
      return codec;
  return nullptr;
}

std::string topicOf(std::string name) {
  for (char &c : name) {
    const bool word = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_';
    c = word ? static_cast<char>(std::tolower(static_cast<unsigned char>(c)))
             : '_';
  }
  return "/" + (name.empty() ? std::string("sensor") : name);
}

std::string matrixText(const PhMatrix4f &m) {
  std::string text;
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      text += std::format("{}{}", text.empty() ? "" : " ", m(row, column));
  return text;
}

std::optional<PhMatrix4f> matrixFrom(const std::string &text) {
  std::istringstream stream(text);
  PhMatrix4f m;
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      if (!(stream >> m(row, column)))
        return std::nullopt;
  return m;
}

int64_t epochNow() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

constexpr const char *kKindKey = "phantom.kind";
constexpr const char *kSensorKey = "phantom.sensor";
constexpr const char *kToDeviceKey = "phantom.toDevice";
constexpr const char *kDeviceKey = "phantom.device";

} // namespace

void phRegisterSensorRecordingCodec(
    std::shared_ptr<const PhSensorRecordingCodec> codec) {
  if (!codec)
    return;
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  r.codecs[codec->kind()] = std::move(codec);
}

void phUnregisterSensorRecordingCodec(const std::string &kind) {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  r.codecs.erase(kind);
}

std::shared_ptr<const PhSensorRecordingCodec>
phSensorRecordingCodec(const std::string &kind) {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  const auto found = r.codecs.find(kind);
  return found == r.codecs.end() ? nullptr : found->second;
}

std::vector<std::string> phSensorRecordingKinds() {
  Registry &r = registry();
  std::lock_guard lock(r.mutex);
  std::vector<std::string> kinds;
  for (const auto &[kind, codec] : r.codecs)
    kinds.push_back(kind);
  return kinds;
}

// ── Writer ─────────────────────────────────────────────────────────────────

struct PhSensorRecordingWriter::Impl {
  struct Channel {
    std::shared_ptr<const PhSensorRecordingCodec> codec;
    mcap::ChannelId id = 0;
    const PhSensor *sensor = nullptr;
    uint64_t seen = 0;
    uint32_t sequence = 0;
  };

  std::ofstream out;
  mcap::McapWriter writer;
  bool open = false;
  std::string deviceType;
  int64_t epochOffset = 0;
  std::map<std::string, mcap::SchemaId> schemas;
  std::map<std::string, Channel> channels;
  std::set<std::string> topics;
  std::vector<PhRecordedSample> samples;
  Counts counts;
};

PhSensorRecordingWriter::PhSensorRecordingWriter()
    : _impl(std::make_unique<Impl>()) {}

PhSensorRecordingWriter::~PhSensorRecordingWriter() { close(); }

bool PhSensorRecordingWriter::open(const std::filesystem::path &file,
                                   const std::string &deviceType,
                                   const std::string &deviceName,
                                   std::string &error) {
  close();
  std::error_code ignored;
  if (file.has_parent_path())
    std::filesystem::create_directories(file.parent_path(), ignored);
  _impl->out.open(file, std::ios::binary | std::ios::trunc);
  if (!_impl->out) {
    error = std::format("Could not write {}.", PhFilePath::toUtf8(file));
    return false;
  }
  mcap::McapWriterOptions options("ros2");
  options.library = "Phantom Studio";
  options.compression = mcap::Compression::Zstd;
  options.compressionLevel = mcap::CompressionLevel::Fast;
  _impl->writer.open(_impl->out, options);
  // Said for whoever looks at the file; nothing here reads it back.
  (void)_impl->writer.write(mcap::Metadata{
      "phantom", {{"deviceType", deviceType}, {"deviceName", deviceName}}});
  _impl->deviceType = deviceType;
  _impl->epochOffset = epochNow() - PhFrameStamp::now();
  _impl->schemas.clear();
  _impl->channels.clear();
  _impl->topics.clear();
  _impl->counts = {};
  _impl->open = true;
  return true;
}

bool PhSensorRecordingWriter::isOpen() const { return _impl->open; }

bool PhSensorRecordingWriter::record(const PhSensor &sensor) {
  if (!_impl->open)
    return false;
  const std::string key = sensor.kind() + "/" + sensor.name();
  auto found = _impl->channels.find(key);
  if (found == _impl->channels.end()) {
    auto codec = phSensorRecordingCodec(sensor.kind());
    if (!codec)
      return false;
    auto schema = _impl->schemas.find(sensor.kind());
    if (schema == _impl->schemas.end()) {
      mcap::Schema record(codec->schemaName(), "ros2msg", codec->schemaText());
      _impl->writer.addSchema(record);
      schema = _impl->schemas.emplace(sensor.kind(), record.id).first;
    }
    std::string topic = topicOf(sensor.name());
    if (_impl->topics.contains(topic))
      topic += "_" + topicOf(sensor.kind()).substr(1);
    _impl->topics.insert(topic);
    mcap::Channel channel(topic, "cdr", schema->second,
                          {{kKindKey, sensor.kind()},
                           {kSensorKey, sensor.name()},
                           {kToDeviceKey, matrixText(sensor.toDevice())},
                           {kDeviceKey, _impl->deviceType}});
    _impl->writer.addChannel(channel);
    Impl::Channel state;
    state.codec = std::move(codec);
    state.id = channel.id;
    state.sensor = &sensor;
    // From now on: what it kept from before is not part of the take.
    state.seen = sensor.frameCount();
    found = _impl->channels.emplace(key, std::move(state)).first;
  }
  Impl::Channel &channel = found->second;
  if (channel.sensor != &sensor || sensor.frameCount() < channel.seen) {
    // The device made it anew: its count starts again.
    channel.sensor = &sensor;
    channel.seen = 0;
  }

  _impl->samples.clear();
  _impl->counts.lost += channel.codec->take(sensor, channel.seen,
                                            topicOf(sensor.name()).substr(1),
                                            _impl->epochOffset, _impl->samples);
  for (const PhRecordedSample &sample : _impl->samples) {
    mcap::Message message;
    message.channelId = channel.id;
    message.sequence = ++channel.sequence;
    message.logTime =
        static_cast<mcap::Timestamp>(std::max<int64_t>(sample.timeNs, 0));
    message.publishTime = message.logTime;
    message.dataSize = sample.data.size();
    message.data = sample.data.data();
    const auto status = _impl->writer.write(message);
    if (!status.ok()) {
      PH_LOG_WARN("Sensor recording: {}", status.message);
      continue;
    }
    Counts &counts = _impl->counts;
    if (!counts.messages)
      counts.firstNs = sample.timeNs;
    counts.lastNs = std::max(counts.lastNs, sample.timeNs);
    ++counts.messages;
  }
  const auto at = _impl->out.tellp();
  if (at > 0)
    _impl->counts.written = static_cast<uint64_t>(at);
  return true;
}

void PhSensorRecordingWriter::close() {
  if (!_impl->open)
    return;
  _impl->writer.close();
  const auto at = _impl->out.tellp();
  if (at > 0)
    _impl->counts.written = static_cast<uint64_t>(at);
  _impl->out.close();
  _impl->open = false;
}

PhSensorRecordingWriter::Counts PhSensorRecordingWriter::counts() const {
  return _impl->counts;
}

// ── Reader ─────────────────────────────────────────────────────────────────

struct PhSensorRecordingReader::Impl {
  std::ifstream in;
  mcap::McapReader reader;
  bool open = false;
  std::vector<PhRecordedSensor> sensors;
  std::map<mcap::ChannelId, size_t> index; // channel -> sensor
  std::string deviceType;
  int64_t start = 0;
  int64_t end = 0;
};

PhSensorRecordingReader::PhSensorRecordingReader()
    : _impl(std::make_unique<Impl>()) {}

PhSensorRecordingReader::~PhSensorRecordingReader() { close(); }

bool PhSensorRecordingReader::open(const std::filesystem::path &file,
                                   std::string &error) {
  close();
  _impl->in.open(file, std::ios::binary);
  if (!_impl->in) {
    error = std::format("Could not open {}.", PhFilePath::toUtf8(file));
    return false;
  }
  auto status = _impl->reader.open(_impl->in);
  if (!status.ok()) {
    error = std::format("{} is not an MCAP file: {}", PhFilePath::toUtf8(file),
                        status.message);
    _impl->in.close();
    return false;
  }
  // A file whose writer died has no summary: read through it instead.
  status =
      _impl->reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan);
  if (!status.ok()) {
    error = std::format("Could not read {}: {}", PhFilePath::toUtf8(file),
                        status.message);
    close();
    return false;
  }

  std::vector<mcap::ChannelPtr> channels;
  for (const auto &[id, channel] : _impl->reader.channels())
    channels.push_back(channel);
  std::ranges::sort(channels, {}, [](const auto &c) { return c->id; });
  const auto &statistics = _impl->reader.statistics();
  for (const auto &channel : channels) {
    PhRecordedSensor sensor;
    const auto meta = [&](const char *key) -> std::string {
      const auto found = channel->metadata.find(key);
      return found == channel->metadata.end() ? std::string() : found->second;
    };
    std::shared_ptr<const PhSensorRecordingCodec> codec;
    sensor.kind = meta(kKindKey);
    if (!sensor.kind.empty()) {
      codec = phSensorRecordingCodec(sensor.kind);
    } else if (auto schema = _impl->reader.schema(channel->schemaId)) {
      if (channel->messageEncoding == "cdr")
        codec = codecForSchema(schema->name);
      sensor.kind = codec ? std::string(codec->kind()) : schema->name;
    }
    sensor.name = meta(kSensorKey);
    if (sensor.name.empty())
      sensor.name = channel->topic.starts_with('/') ? channel->topic.substr(1)
                                                    : channel->topic;
    if (auto matrix = matrixFrom(meta(kToDeviceKey)))
      sensor.toDevice = *matrix;
    else if (codec)
      sensor.toDevice = codec->defaultToDevice();
    sensor.readable = codec && channel->messageEncoding == "cdr";
    if (statistics) {
      const auto count = statistics->channelMessageCounts.find(channel->id);
      if (count != statistics->channelMessageCounts.end())
        sensor.messages = count->second;
    }
    if (_impl->deviceType.empty())
      _impl->deviceType = meta(kDeviceKey);
    _impl->index[channel->id] = _impl->sensors.size();
    _impl->sensors.push_back(std::move(sensor));
  }

  if (statistics && statistics->messageCount) {
    _impl->start = static_cast<int64_t>(statistics->messageStartTime);
    _impl->end = static_cast<int64_t>(statistics->messageEndTime);
  } else {
    // No summary: count it.
    bool first = true;
    for (const auto &view : _impl->reader.readMessages()) {
      const auto time = static_cast<int64_t>(view.message.logTime);
      _impl->start = first ? time : std::min(_impl->start, time);
      _impl->end = first ? time : std::max(_impl->end, time);
      first = false;
      const auto found = _impl->index.find(view.message.channelId);
      if (found != _impl->index.end())
        ++_impl->sensors[found->second].messages;
    }
  }
  _impl->open = true;
  return true;
}

void PhSensorRecordingReader::close() {
  _impl->reader.close();
  _impl->in.close();
  _impl->open = false;
  _impl->sensors.clear();
  _impl->index.clear();
  _impl->deviceType.clear();
  _impl->start = _impl->end = 0;
}

const std::vector<PhRecordedSensor> &PhSensorRecordingReader::sensors() const {
  return _impl->sensors;
}
const std::string &PhSensorRecordingReader::deviceType() const {
  return _impl->deviceType;
}
int64_t PhSensorRecordingReader::startNs() const { return _impl->start; }
int64_t PhSensorRecordingReader::endNs() const { return _impl->end; }

bool PhSensorRecordingReader::read(
    int64_t fromNs,
    const std::function<bool(size_t, int64_t, uint64_t,
                             std::span<const std::byte>)> &each) {
  if (!_impl->open)
    return false;
  bool ok = true;
  const auto onProblem = [&](const mcap::Status &status) {
    PH_LOG_WARN("Sensor recording: {}", status.message);
    ok = false;
  };
  mcap::ReadMessageOptions options(
      static_cast<mcap::Timestamp>(std::max<int64_t>(fromNs, 0)),
      mcap::MaxTime);
  options.readOrder = mcap::ReadMessageOptions::ReadOrder::LogTimeOrder;
  for (const auto &view : _impl->reader.readMessages(onProblem, options)) {
    const auto found = _impl->index.find(view.message.channelId);
    if (found == _impl->index.end())
      continue;
    if (!each(found->second, static_cast<int64_t>(view.message.logTime),
              view.message.sequence,
              std::span<const std::byte>(view.message.data,
                                         view.message.dataSize)))
      return ok;
  }
  return ok;
}
