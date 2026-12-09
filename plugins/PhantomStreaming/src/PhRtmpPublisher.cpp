#include "PhRtmpPublisher.hpp"

#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include "PhFlv.hpp"
#include "PhRtmpConnection.hpp"

#include <algorithm>
#include <chrono>

namespace {

// Packets waiting beyond this mean the network cannot keep up: the queue is
// emptied and sending resumes at the next keyframe.
constexpr size_t kMaxQueuedBytes = 8 * 1024 * 1024;
constexpr auto kRetry = std::chrono::seconds(5);

std::string commandName(const std::vector<PhAmf0> &values) {
  return !values.empty() && values[0].type == PhAmf0::Type::String
             ? values[0].string
             : "";
}

double transaction(const std::vector<PhAmf0> &values) {
  return values.size() > 1 && values[1].type == PhAmf0::Type::Number
             ? values[1].number
             : -1;
}

// The `code` of an onStatus / _error information object.
std::string statusCode(const std::vector<PhAmf0> &values) {
  for (const auto &v : values)
    if (const PhAmf0 *code = v.get("code");
        code && code->type == PhAmf0::Type::String)
      return code->string;
  return "";
}

} // namespace

bool PhRtmpPublisher::parse(const std::string &url, const std::string &key,
                            Destination &out, std::string &error) {
  if (url.rfind("rtmps://", 0) == 0) {
    error = "rtmps:// (RTMP over TLS) is not supported yet; use rtmp://";
    return false;
  }
  if (url.rfind("rtmp://", 0) != 0) {
    error = "the URL must start with rtmp://";
    return false;
  }
  const std::string rest = url.substr(7);
  const size_t slash = rest.find('/');
  if (slash == std::string::npos || slash == 0) {
    error = "the URL needs a host and an application: rtmp://host/app";
    return false;
  }
  std::string authority = rest.substr(0, slash);
  std::string path = rest.substr(slash + 1);
  while (!path.empty() && path.back() == '/')
    path.pop_back();
  out = Destination{};
  const size_t colon = authority.rfind(':');
  if (colon != std::string::npos && authority.find(']') == std::string::npos) {
    out.port =
        static_cast<uint16_t>(std::atoi(authority.substr(colon + 1).c_str()));
    authority = authority.substr(0, colon);
  }
  out.host = authority;
  if (key.empty()) {
    // rtmp://host/app/key: the key is the last segment.
    const size_t last = path.rfind('/');
    if (last == std::string::npos) {
      error = "no stream key: give one, or end the URL with it";
      return false;
    }
    out.app = path.substr(0, last);
    out.key = path.substr(last + 1);
  } else {
    out.app = path;
    out.key = key;
  }
  if (out.host.empty() || out.app.empty() || out.key.empty() || out.port == 0) {
    error = "the URL needs a host, an application and a stream key";
    return false;
  }
  out.tcUrl =
      "rtmp://" + out.host + ":" + std::to_string(out.port) + "/" + out.app;
  return true;
}

PhRtmpPublisher::PhRtmpPublisher(Destination destination,
                                 std::function<void()> onConnected)
    : _destination(std::move(destination)),
      _onConnected(std::move(onConnected)) {}

PhRtmpPublisher::~PhRtmpPublisher() { stop(); }

void PhRtmpPublisher::start() {
  if (_thread.joinable())
    return;
  _thread = std::jthread([this](std::stop_token stop) { run(stop); });
}

void PhRtmpPublisher::stop() {
  if (!_thread.joinable())
    return;
  _thread.request_stop();
  {
    std::lock_guard lock(_mutex);
    if (_connection)
      _connection->shutdown();
  }
  _wake.notify_all();
  _thread.join();
}

std::string PhRtmpPublisher::status() const {
  std::lock_guard lock(_mutex);
  return _status;
}

void PhRtmpPublisher::setStatus(std::string status) {
  std::lock_guard lock(_mutex);
  _status = std::move(status);
}

void PhRtmpPublisher::configure(const PhCanvasEncoder::Config &config) {
  {
    std::lock_guard lock(_mutex);
    _config = config;
  }
  // A session may be waiting for the tracks before it sends anything.
  _wake.notify_all();
}

void PhRtmpPublisher::push(Item item) {
  std::lock_guard lock(_mutex);
  if (!_connected)
    return; // nobody to send to: the stream starts at a keyframe on connect
  if (item.type == PhRtmpConnection::Video) {
    if (_waitingForKeyframe && !item.keyframe)
      return;
    _waitingForKeyframe = false;
  }
  if (_queuedBytes > kMaxQueuedBytes) {
    PH_LOG_WARN("PhantomStreaming: RTMP to {} is falling behind; dropping to "
                "the next keyframe",
                _destination.host);
    _queue.clear();
    _queuedBytes = 0;
    _waitingForKeyframe = true;
    return;
  }
  _queuedBytes += item.payload.size();
  _queue.push_back(std::move(item));
  _wake.notify_one();
}

void PhRtmpPublisher::video(const PhMediaPacket &packet) {
  Item item;
  item.type = PhRtmpConnection::Video;
  item.timestamp = static_cast<uint32_t>(std::max<int64_t>(0, packet.dts) / 90);
  item.keyframe = packet.keyframe;
  const int32_t cts = static_cast<int32_t>((packet.pts - packet.dts) / 90);
  item.payload = phflv::video(packet.keyframe, false, cts, packet.data.data(),
                              packet.data.size());
  push(std::move(item));
}

void PhRtmpPublisher::audio(const PhMediaPacket &packet) {
  Item item;
  item.type = PhRtmpConnection::Audio;
  const int64_t rate = packet.timescale > 0 ? packet.timescale : 48000;
  item.timestamp =
      static_cast<uint32_t>(std::max<int64_t>(0, packet.pts) * 1000 / rate);
  item.keyframe = true;
  item.payload = phflv::audio(false, packet.data.data(), packet.data.size());
  push(std::move(item));
}

void PhRtmpPublisher::run(std::stop_token stop) {
  while (!stop.stop_requested()) {
    const bool clean = session(stop);
    _connected = false;
    {
      std::lock_guard lock(_mutex);
      _connection.reset();
      _queue.clear();
      _queuedBytes = 0;
    }
    if (stop.stop_requested() || clean)
      break;
    std::unique_lock lock(_mutex);
    _wake.wait_for(lock, kRetry, [&] { return stop.stop_requested(); });
  }
}

bool PhRtmpPublisher::session(std::stop_token stop) {
  const Destination &d = _destination;
  setStatus("connecting to " + d.host);
  const auto addresses = PhIpAddress::resolve(d.host);
  if (addresses.empty()) {
    setStatus("cannot resolve " + d.host);
    PH_LOG_WARN("PhantomStreaming: cannot resolve RTMP host {}", d.host);
    return false;
  }
  auto socket = std::make_unique<PhTcpSocket>();
  if (!socket->connect(PhEndpoint(addresses.front(), d.port))) {
    setStatus("cannot connect to " + d.host);
    PH_LOG_WARN("PhantomStreaming: cannot connect to RTMP {}:{}", d.host,
                d.port);
    return false;
  }
  auto connection = std::make_shared<PhRtmpConnection>(std::move(socket));
  {
    std::lock_guard lock(_mutex);
    _connection = connection;
  }
  if (stop.stop_requested() || !connection->clientHandshake()) {
    setStatus("handshake failed");
    return false;
  }
  connection->setChunkSize(4096);

  // Reads until the reply to `txn` (or an onStatus when txn < 0) arrives.
  auto await = [&](double txn, std::vector<PhAmf0> &reply) {
    PhRtmpConnection::Message m;
    while (!stop.stop_requested() && connection->read(m)) {
      if (m.type != PhRtmpConnection::CommandAmf0)
        continue;
      reply = PhAmf0::decodeAll(m.payload.data(), m.payload.size());
      const std::string name = commandName(reply);
      if (txn < 0 ? name == "onStatus"
                  : ((name == "_result" || name == "_error") &&
                     transaction(reply) == txn))
        return true;
    }
    return false;
  };

  std::vector<PhAmf0> reply;
  connection->sendCommand(
      0,
      {PhAmf0::str("connect"), PhAmf0::num(1),
       PhAmf0::object(
           {{"app", PhAmf0::str(d.app)},
            {"type", PhAmf0::str("nonprivate")},
            {"flashVer", PhAmf0::str("FMLE/3.0 (compatible; Phantom Studio)")},
            {"tcUrl", PhAmf0::str(d.tcUrl)}})});
  if (!await(1, reply) || commandName(reply) != "_result") {
    setStatus("connect refused: " + statusCode(reply));
    PH_LOG_WARN("PhantomStreaming: RTMP connect to {} refused ({})", d.tcUrl,
                statusCode(reply));
    return false;
  }
  connection->sendCommand(0, {PhAmf0::str("releaseStream"), PhAmf0::num(2),
                              PhAmf0::null(), PhAmf0::str(d.key)});
  connection->sendCommand(0, {PhAmf0::str("FCPublish"), PhAmf0::num(3),
                              PhAmf0::null(), PhAmf0::str(d.key)});
  connection->sendCommand(
      0, {PhAmf0::str("createStream"), PhAmf0::num(4), PhAmf0::null()});
  if (!await(4, reply) || commandName(reply) != "_result" || reply.size() < 4 ||
      reply[3].type != PhAmf0::Type::Number) {
    setStatus("createStream refused");
    return false;
  }
  const uint32_t streamId = static_cast<uint32_t>(reply[3].number);
  connection->sendCommand(streamId, {PhAmf0::str("publish"), PhAmf0::num(5),
                                     PhAmf0::null(), PhAmf0::str(d.key),
                                     PhAmf0::str("live")});
  if (!await(-1, reply) || statusCode(reply) != "NetStream.Publish.Start") {
    setStatus("publish refused: " + statusCode(reply));
    PH_LOG_WARN("PhantomStreaming: RTMP publish to {} refused ({})", d.tcUrl,
                statusCode(reply));
    return false;
  }

  // Wait for the tracks if the encoder has not produced them yet.
  std::optional<PhCanvasEncoder::Config> config;
  {
    std::unique_lock lock(_mutex);
    _wake.wait_for(lock, std::chrono::seconds(10), [&] {
      return stop.stop_requested() || _config.has_value();
    });
    config = _config;
  }
  if (!config)
    return false;
  // onMetaData, then the decoder configurations, then media.
  {
    PhAmf0 meta;
    meta.type = PhAmf0::Type::Array;
    meta.members = {{"width", PhAmf0::num(config->width)},
                    {"height", PhAmf0::num(config->height)},
                    {"framerate", PhAmf0::num(config->frameRate)},
                    {"videocodecid", PhAmf0::num(7)},
                    {"audiocodecid", PhAmf0::num(10)},
                    {"audiosamplerate", PhAmf0::num(config->sampleRate)},
                    {"audiosamplesize", PhAmf0::num(16)},
                    {"stereo", PhAmf0::boolean_(config->channels == 2)},
                    {"encoder", PhAmf0::str("Phantom Studio")}};
    connection->sendCommand(
        streamId,
        {PhAmf0::str("@setDataFrame"), PhAmf0::str("onMetaData"), meta},
        PhRtmpConnection::DataAmf0);
    const auto avc = phflv::video(true, true, 0, config->videoConfig.data(),
                                  config->videoConfig.size());
    connection->send(PhRtmpConnection::kVideoChunk, PhRtmpConnection::Video,
                     streamId, 0, avc.data(), avc.size());
    const auto aac = phflv::audio(true, config->audioSpecificConfig.data(),
                                  config->audioSpecificConfig.size());
    connection->send(PhRtmpConnection::kAudioChunk, PhRtmpConnection::Audio,
                     streamId, 0, aac.data(), aac.size());
  }
  {
    std::lock_guard lock(_mutex);
    _waitingForKeyframe = true;
  }
  _connected = true;
  setStatus("publishing to " + d.tcUrl);
  PH_LOG_INFO("PhantomStreaming: publishing to {}", d.tcUrl);
  if (_onConnected)
    _onConnected();

  // The server's side keeps talking (acknowledgements, pings): read it on a
  // thread of its own, which also tells this one when the connection ends.
  std::atomic<bool> dead{false};
  std::thread reader([&] {
    PhRtmpConnection::Message m;
    while (connection->read(m)) {
    }
    dead = true;
    _wake.notify_all();
  });

  bool ok = true;
  while (!stop.stop_requested() && !dead) {
    Item item;
    {
      std::unique_lock lock(_mutex);
      _wake.wait_for(lock, std::chrono::milliseconds(500), [&] {
        return stop.stop_requested() || dead || !_queue.empty();
      });
      if (_queue.empty())
        continue;
      item = std::move(_queue.front());
      _queue.pop_front();
      _queuedBytes -= item.payload.size();
    }
    const uint32_t chunk = item.type == PhRtmpConnection::Video
                               ? PhRtmpConnection::kVideoChunk
                               : PhRtmpConnection::kAudioChunk;
    if (!connection->send(chunk, item.type, streamId, item.timestamp,
                          item.payload.data(), item.payload.size())) {
      ok = false;
      break;
    }
  }
  _connected = false;
  if (stop.stop_requested()) {
    // Ending as OBS does: unpublish, then delete the stream.
    connection->sendCommand(0, {PhAmf0::str("FCUnpublish"), PhAmf0::num(6),
                                PhAmf0::null(), PhAmf0::str(d.key)});
    connection->sendCommand(0, {PhAmf0::str("deleteStream"), PhAmf0::num(7),
                                PhAmf0::null(), PhAmf0::num(streamId)});
  }
  connection->shutdown();
  reader.join();
  if (!stop.stop_requested()) {
    setStatus("disconnected; retrying");
    PH_LOG_WARN("PhantomStreaming: RTMP connection to {} lost{}", d.tcUrl,
                ok ? "" : " (send failed)");
  }
  return stop.stop_requested();
}
