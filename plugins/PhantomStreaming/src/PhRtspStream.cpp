#include "PhRtspStream.hpp"

#include <core/PhBase64.hpp>
#include <core/PhLog.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpSocket.hpp>
#include <network/PhUdpSocket.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

namespace {

constexpr uint8_t kVideoPt = 96;
constexpr uint8_t kAudioPt = 97;
constexpr size_t kMaxPayload = 1400;
// A TCP client further behind than this is caught up by dropping to the next
// keyframe: a viewer would rather skip than watch the past.
constexpr size_t kMaxQueuedBytes = 4 * 1024 * 1024;

uint32_t random32() {
  static std::mutex mutex;
  static std::mt19937 random{std::random_device{}()};
  std::lock_guard lock(mutex);
  return random();
}

std::string hex(const uint8_t *data, size_t size) {
  std::string out;
  char buf[3];
  for (size_t i = 0; i < size; ++i) {
    std::snprintf(buf, sizeof(buf), "%02x", data[i]);
    out += buf;
  }
  return out;
}

// SPS and PPS out of an avcC record.
void parameterSets(const std::vector<uint8_t> &avcC, std::vector<uint8_t> &sps,
                   std::vector<uint8_t> &pps) {
  sps.clear();
  pps.clear();
  if (avcC.size() < 7)
    return;
  size_t pos = 5;
  for (int pass = 0; pass < 2 && pos < avcC.size(); ++pass) {
    const int count = pass == 0 ? (avcC[pos] & 0x1f) : avcC[pos];
    ++pos;
    for (int i = 0; i < count && pos + 2 <= avcC.size(); ++i) {
      const size_t n = (size_t(avcC[pos]) << 8) | avcC[pos + 1];
      pos += 2;
      if (pos + n > avcC.size())
        return;
      auto &target = pass == 0 ? sps : pps;
      if (target.empty())
        target.assign(avcC.begin() + pos, avcC.begin() + pos + n);
      pos += n;
    }
  }
}

} // namespace

/* =============================================================== session */

PhRtspStream::Session::Session(std::string id,
                               std::shared_ptr<PhTcpSocket> control,
                               std::mutex &write)
    : _id(std::move(id)), _control(std::move(control)), _write(write) {
  for (auto &t : _tracks) {
    t.ssrc = random32();
    t.seq = static_cast<uint16_t>(random32());
    t.base = random32();
  }
  _thread = std::thread([this] { writer(); });
}

PhRtspStream::Session::~Session() {
  {
    std::lock_guard lock(_queueMutex);
    _stop = true;
  }
  _queueWake.notify_all();
  if (_thread.joinable())
    _thread.join();
}

void PhRtspStream::Session::setTcp(int track, int rtpChannel) {
  Track &t = _tracks[track];
  t.setUp = true;
  t.tcp = true;
  t.channel = rtpChannel;
}

bool PhRtspStream::Session::setUdp(int track, const PhEndpoint &client,
                                   uint16_t &serverRtp, uint16_t &serverRtcp) {
  Track &t = _tracks[track];
  t.rtp = std::make_unique<PhUdpSocket>();
  t.rtcp = std::make_unique<PhUdpSocket>();
  if (!t.rtp->bind(PhEndpoint(PhIpAddress::any(), 0)) ||
      !t.rtcp->bind(PhEndpoint(PhIpAddress::any(), 0)))
    return false;
  serverRtp = t.rtp->localEndpoint().port();
  serverRtcp = t.rtcp->localEndpoint().port();
  t.rtpTo = client;
  t.rtcpTo =
      PhEndpoint(client.address(), static_cast<uint16_t>(client.port() + 1));
  t.setUp = true;
  t.tcp = false;
  return true;
}

void PhRtspStream::Session::play() {
  _waitingForKeyframe = true;
  _playing = true;
}

std::string PhRtspStream::Session::rtpInfo(const std::string &base) const {
  std::string out;
  for (int i = 0; i < 2; ++i) {
    const Track &t = _tracks[i];
    if (!t.setUp)
      continue;
    if (!out.empty())
      out += ",";
    out += "url=" + base + "/trackID=" + std::to_string(i) +
           ";seq=" + std::to_string(t.seq) +
           ";rtptime=" + std::to_string(t.packets ? t.lastTimestamp : t.base);
  }
  return out;
}

void PhRtspStream::Session::enqueue(std::vector<uint8_t> bytes,
                                    bool resumable) {
  std::lock_guard lock(_queueMutex);
  if (_dropping && !resumable)
    return;
  _dropping = false;
  if (_queuedBytes > kMaxQueuedBytes) {
    _queue.clear();
    _queuedBytes = 0;
    _dropping = true;
    PH_LOG_WARN("PhantomStreaming: RTSP client {} is falling behind; skipping "
                "to a keyframe",
                _id);
    return;
  }
  _queuedBytes += bytes.size();
  _queue.push_back(std::move(bytes));
  _queueWake.notify_one();
}

void PhRtspStream::Session::writer() {
  for (;;) {
    std::vector<uint8_t> bytes;
    {
      std::unique_lock lock(_queueMutex);
      _queueWake.wait(lock, [&] { return _stop || !_queue.empty(); });
      if (_stop)
        return;
      bytes = std::move(_queue.front());
      _queue.pop_front();
      _queuedBytes -= bytes.size();
    }
    std::lock_guard write(_write);
    if (!_control->sendAll(bytes.data(), bytes.size()))
      _playing = false; // the connection's thread notices and tears down
  }
}

void PhRtspStream::Session::sendRtp(int track, uint32_t timestamp, bool marker,
                                    uint8_t pt, const uint8_t *payload,
                                    size_t size, const uint8_t *prefix,
                                    size_t prefixSize) {
  Track &t = _tracks[track];
  if (!t.setUp)
    return;
  const size_t rtpSize = 12 + prefixSize + size;
  std::vector<uint8_t> out;
  out.reserve(rtpSize + 4);
  if (t.tcp) {
    out.push_back('$');
    out.push_back(static_cast<uint8_t>(t.channel));
    out.push_back(static_cast<uint8_t>(rtpSize >> 8));
    out.push_back(static_cast<uint8_t>(rtpSize));
  }
  const uint32_t ts = t.base + timestamp;
  out.push_back(0x80);
  out.push_back(static_cast<uint8_t>((marker ? 0x80 : 0) | pt));
  out.push_back(static_cast<uint8_t>(t.seq >> 8));
  out.push_back(static_cast<uint8_t>(t.seq));
  for (int i = 3; i >= 0; --i)
    out.push_back(static_cast<uint8_t>(ts >> (i * 8)));
  for (int i = 3; i >= 0; --i)
    out.push_back(static_cast<uint8_t>(t.ssrc >> (i * 8)));
  if (prefixSize)
    out.insert(out.end(), prefix, prefix + prefixSize);
  out.insert(out.end(), payload, payload + size);
  ++t.seq;
  ++t.packets;
  t.octets += static_cast<uint32_t>(prefixSize + size);
  t.lastTimestamp = ts;
  if (t.tcp) {
    const bool resumable = _resumable;
    _resumable = false;
    enqueue(std::move(out), resumable);
  } else {
    t.rtp->sendTo(out.data(), out.size(), t.rtpTo);
  }
}

void PhRtspStream::Session::report(int track, uint32_t clockRate) {
  Track &t = _tracks[track];
  const auto now = std::chrono::steady_clock::now();
  if (!t.setUp || t.packets == 0 ||
      now - t.lastReport < std::chrono::seconds(1))
    return;
  t.lastReport = now;
  // NTP time (seconds since 1900) of the last packet's RTP time.
  const auto wall = std::chrono::system_clock::now().time_since_epoch();
  const double seconds =
      std::chrono::duration<double>(wall).count() + 2208988800.0;
  const uint32_t msw = static_cast<uint32_t>(seconds);
  const uint32_t lsw = static_cast<uint32_t>((seconds - msw) * 4294967296.0);
  (void)clockRate;
  std::vector<uint8_t> sr = {0x80, 200, 0, 6};
  auto put = [&](uint32_t v) {
    for (int i = 3; i >= 0; --i)
      sr.push_back(static_cast<uint8_t>(v >> (i * 8)));
  };
  put(t.ssrc);
  put(msw);
  put(lsw);
  put(t.lastTimestamp);
  put(t.packets);
  put(t.octets);
  if (t.tcp) {
    std::vector<uint8_t> framed = {'$', static_cast<uint8_t>(t.channel + 1), 0,
                                   static_cast<uint8_t>(sr.size())};
    framed.insert(framed.end(), sr.begin(), sr.end());
    enqueue(std::move(framed), false);
  } else {
    t.rtcp->sendTo(sr.data(), sr.size(), t.rtcpTo);
  }
}

/* ================================================================ stream */

PhRtspStream::PhRtspStream(std::function<void()> wantKeyframe)
    : _wantKeyframe(std::move(wantKeyframe)) {}

PhRtspStream::~PhRtspStream() {
  std::lock_guard lock(_mutex);
  _sessions.clear();
}

void PhRtspStream::configure(const PhCanvasEncoder::Config &config) {
  std::lock_guard lock(_mutex);
  _config = config;
  parameterSets(config.videoConfig, _sps, _pps);
  _configured.notify_all();
}

std::string PhRtspStream::sdp(const std::string &address,
                              std::chrono::milliseconds wait) {
  std::unique_lock lock(_mutex);
  _configured.wait_for(lock, wait, [&] { return _config.has_value(); });
  if (!_config || _sps.size() < 4 || _pps.empty())
    return "";
  const auto &c = *_config;
  std::string out;
  out += "v=0\r\n";
  out += "o=- " + std::to_string(random32()) + " 1 IN IP4 " + address + "\r\n";
  out += "s=Phantom Studio\r\n";
  out += "c=IN IP4 0.0.0.0\r\n";
  out += "t=0 0\r\n";
  out += "a=control:*\r\n";
  out += "a=range:npt=now-\r\n";
  out += "m=video 0 RTP/AVP 96\r\n";
  out += "a=rtpmap:96 H264/90000\r\n";
  out += "a=fmtp:96 packetization-mode=1;profile-level-id=" +
         hex(_sps.data() + 1, 3) +
         ";sprop-parameter-sets=" + phBase64Encode(_sps.data(), _sps.size()) +
         "," + phBase64Encode(_pps.data(), _pps.size()) + "\r\n";
  out += "a=framerate:" + std::to_string(c.frameRate) + "\r\n";
  out += "a=control:trackID=0\r\n";
  out += "m=audio 0 RTP/AVP 97\r\n";
  out += "a=rtpmap:97 MPEG4-GENERIC/" + std::to_string(c.sampleRate) + "/" +
         std::to_string(c.channels) + "\r\n";
  out += "a=fmtp:97 "
         "streamtype=5;profile-level-id=1;mode=AAC-hbr;sizelength=13;"
         "indexlength=3;"
         "indexdeltalength=3;config=" +
         hex(c.audioSpecificConfig.data(), c.audioSpecificConfig.size()) +
         "\r\n";
  out += "a=control:trackID=1\r\n";
  return out;
}

std::shared_ptr<PhRtspStream::Session>
PhRtspStream::createSession(std::shared_ptr<PhTcpSocket> control,
                            std::mutex &controlWrite) {
  char id[17];
  std::snprintf(id, sizeof(id), "%08x%08x", random32(), random32());
  std::shared_ptr<Session> session(
      new Session(id, std::move(control), controlWrite));
  std::lock_guard lock(_mutex);
  _sessions.push_back(session);
  return session;
}

void PhRtspStream::removeSession(const std::shared_ptr<Session> &session) {
  std::lock_guard lock(_mutex);
  std::erase(_sessions, session);
}

void PhRtspStream::play(const std::shared_ptr<Session> &session) {
  {
    std::lock_guard lock(_mutex);
    session->play();
  }
  if (_wantKeyframe)
    _wantKeyframe();
}

int PhRtspStream::playing() const {
  std::lock_guard lock(_mutex);
  int count = 0;
  for (const auto &s : _sessions)
    count += s->_playing ? 1 : 0;
  return count;
}

void PhRtspStream::video(const PhMediaPacket &packet) {
  std::lock_guard lock(_mutex);
  // Length-prefixed NAL units.
  std::vector<std::pair<const uint8_t *, size_t>> nals;
  const auto &d = packet.data;
  for (size_t pos = 0; pos + 4 <= d.size();) {
    const size_t n = (size_t(d[pos]) << 24) | (size_t(d[pos + 1]) << 16) |
                     (size_t(d[pos + 2]) << 8) | d[pos + 3];
    pos += 4;
    if (n == 0 || pos + n > d.size())
      break;
    nals.emplace_back(d.data() + pos, n);
    pos += n;
  }
  if (packet.keyframe) {
    // In-band parameter sets ahead of every IDR, for a client that joined
    // without reading the SDP's (or lost them).
    nals.insert(nals.begin(), {_pps.data(), _pps.size()});
    nals.insert(nals.begin(), {_sps.data(), _sps.size()});
  }
  const uint32_t ts = static_cast<uint32_t>(packet.pts);
  for (auto &session : _sessions) {
    if (!session->_playing || !session->_tracks[0].setUp)
      continue;
    if (session->_waitingForKeyframe) {
      if (!packet.keyframe)
        continue;
      session->_waitingForKeyframe = false;
    }
    session->_resumable = packet.keyframe;
    for (size_t i = 0; i < nals.size(); ++i) {
      const auto [nal, size] = nals[i];
      const bool last = i + 1 == nals.size();
      if (size <= kMaxPayload) {
        session->sendRtp(0, ts, last, kVideoPt, nal, size);
        continue;
      }
      // FU-A: the NAL header split into an indicator and a header per fragment.
      const uint8_t indicator = static_cast<uint8_t>((nal[0] & 0xe0) | 28);
      const uint8_t type = nal[0] & 0x1f;
      size_t pos = 1;
      while (pos < size) {
        const size_t n = std::min(kMaxPayload - 2, size - pos);
        const bool start = pos == 1, end = pos + n == size;
        const uint8_t fu[2] = {
            indicator,
            static_cast<uint8_t>((start ? 0x80 : 0) | (end ? 0x40 : 0) | type)};
        session->sendRtp(0, ts, last && end, kVideoPt, nal + pos, n, fu, 2);
        pos += n;
      }
    }
    session->report(0, 90000);
  }
}

void PhRtspStream::audio(const PhMediaPacket &packet) {
  std::lock_guard lock(_mutex);
  if (packet.data.empty() || packet.data.size() >= 8192)
    return;
  // AU-headers-length (16 bits), then one AU-header: 13-bit size, 3-bit index.
  const uint16_t auSize = static_cast<uint16_t>(packet.data.size() << 3);
  const uint8_t header[4] = {0x00, 0x10, static_cast<uint8_t>(auSize >> 8),
                             static_cast<uint8_t>(auSize)};
  const uint32_t ts = static_cast<uint32_t>(std::max<int64_t>(0, packet.pts));
  for (auto &session : _sessions) {
    if (!session->_playing || !session->_tracks[1].setUp ||
        session->_waitingForKeyframe)
      continue;
    session->sendRtp(1, ts, true, kAudioPt, packet.data.data(),
                     packet.data.size(), header, 4);
    session->report(1, 48000);
  }
}

void PhRtspStream::finish() {}
