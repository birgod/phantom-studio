#include "PhRtmpConnection.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <random>

namespace {

constexpr size_t kHandshakeSize = 1536;
// No message bigger than this is accepted: a peer announcing more is broken.
constexpr uint32_t kMaxMessage = 16 * 1024 * 1024;

void put32(std::vector<uint8_t> &out, uint32_t v) {
  for (int i = 3; i >= 0; --i)
    out.push_back(static_cast<uint8_t>(v >> (i * 8)));
}

uint32_t get24(const uint8_t *p) {
  return (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
}
uint32_t get32(const uint8_t *p) { return (get24(p) << 8) | p[3]; }

} // namespace

PhRtmpConnection::PhRtmpConnection(std::unique_ptr<PhTcpSocket> socket)
    : _socket(std::move(socket)) {
  if (_socket)
    _socket->setNoDelay(true);
}

PhRtmpConnection::~PhRtmpConnection() {
  if (_socket)
    _socket->close();
}

void PhRtmpConnection::shutdown() {
  if (_socket)
    _socket->shutdown();
}

std::string PhRtmpConnection::peer() const {
  return _socket ? _socket->remoteEndpoint().toString() : std::string();
}

bool PhRtmpConnection::readExact(void *out, size_t size) {
  auto *p = static_cast<uint8_t *>(out);
  size_t got = 0;
  while (got < size) {
    const long n = _socket->receive(p + got, size - got);
    if (n <= 0)
      return false;
    got += static_cast<size_t>(n);
  }
  _received += size;
  return true;
}

bool PhRtmpConnection::clientHandshake() {
  // C0 + C1: version 3, then time, zero, and random bytes.
  std::vector<uint8_t> c0c1(1 + kHandshakeSize, 0);
  c0c1[0] = 3;
  std::mt19937 random{std::random_device{}()};
  for (size_t i = 9; i < c0c1.size(); ++i)
    c0c1[i] = static_cast<uint8_t>(random());
  if (!_socket->sendAll(c0c1.data(), c0c1.size()))
    return false;
  std::vector<uint8_t> s0s1s2(1 + 2 * kHandshakeSize);
  if (!readExact(s0s1s2.data(), s0s1s2.size()) || s0s1s2[0] != 3)
    return false;
  // C2 echoes S1.
  return _socket->sendAll(s0s1s2.data() + 1, kHandshakeSize);
}

bool PhRtmpConnection::serverHandshake() {
  std::vector<uint8_t> c0c1(1 + kHandshakeSize);
  if (!readExact(c0c1.data(), c0c1.size()) || c0c1[0] != 3)
    return false;
  std::vector<uint8_t> reply(1 + 2 * kHandshakeSize, 0);
  reply[0] = 3;
  std::mt19937 random{std::random_device{}()};
  for (size_t i = 9; i < 1 + kHandshakeSize; ++i)
    reply[i] = static_cast<uint8_t>(random());
  // S2 echoes C1.
  std::memcpy(reply.data() + 1 + kHandshakeSize, c0c1.data() + 1,
              kHandshakeSize);
  if (!_socket->sendAll(reply.data(), reply.size()))
    return false;
  std::vector<uint8_t> c2(kHandshakeSize);
  return readExact(c2.data(), c2.size());
}

bool PhRtmpConnection::send(uint32_t chunkStream, uint8_t type,
                            uint32_t streamId, uint32_t timestamp,
                            const uint8_t *data, size_t size) {
  std::lock_guard lock(_writeMutex);
  const bool extended = timestamp >= 0xffffff;
  std::vector<uint8_t> out;
  out.reserve(size + size / _outChunkSize * 5 + 18);
  auto basicHeader = [&](uint8_t fmt) {
    if (chunkStream < 64) {
      out.push_back(static_cast<uint8_t>((fmt << 6) | chunkStream));
    } else {
      out.push_back(static_cast<uint8_t>(fmt << 6)); // two-byte form
      out.push_back(static_cast<uint8_t>(chunkStream - 64));
    }
  };
  // The first chunk carries the full (type 0) header, the rest type 3.
  basicHeader(0);
  const uint32_t ts = extended ? 0xffffff : timestamp;
  out.push_back(static_cast<uint8_t>(ts >> 16));
  out.push_back(static_cast<uint8_t>(ts >> 8));
  out.push_back(static_cast<uint8_t>(ts));
  out.push_back(static_cast<uint8_t>(size >> 16));
  out.push_back(static_cast<uint8_t>(size >> 8));
  out.push_back(static_cast<uint8_t>(size));
  out.push_back(type);
  for (int i = 0; i < 4; ++i) // message stream id, little-endian
    out.push_back(static_cast<uint8_t>(streamId >> (i * 8)));
  if (extended)
    put32(out, timestamp);
  size_t sent = 0;
  while (true) {
    const size_t n = std::min<size_t>(_outChunkSize, size - sent);
    out.insert(out.end(), data + sent, data + sent + n);
    sent += n;
    if (sent >= size)
      break;
    basicHeader(3);
    if (extended)
      put32(out, timestamp);
  }
  return _socket->sendAll(out.data(), out.size());
}

bool PhRtmpConnection::sendCommand(uint32_t streamId,
                                   const std::vector<PhAmf0> &values,
                                   uint8_t type) {
  std::vector<uint8_t> body;
  for (const auto &v : values)
    v.encode(body);
  return send(kCommandChunk, type, streamId, 0, body.data(), body.size());
}

bool PhRtmpConnection::sendControl(uint8_t type,
                                   const std::vector<uint8_t> &payload) {
  return send(kControlChunk, type, 0, 0, payload.data(), payload.size());
}

bool PhRtmpConnection::setChunkSize(uint32_t size) {
  std::vector<uint8_t> payload;
  put32(payload, size & 0x7fffffff);
  if (!sendControl(SetChunkSize, payload))
    return false;
  std::lock_guard lock(_writeMutex);
  _outChunkSize = size;
  return true;
}

bool PhRtmpConnection::readChunk(Message &out, bool &complete) {
  complete = false;
  uint8_t b0;
  if (!readExact(&b0, 1))
    return false;
  const uint8_t fmt = b0 >> 6;
  uint32_t csid = b0 & 0x3f;
  if (csid == 0) {
    uint8_t b;
    if (!readExact(&b, 1))
      return false;
    csid = 64 + b;
  } else if (csid == 1) {
    uint8_t b[2];
    if (!readExact(b, 2))
      return false;
    csid = 64 + b[0] + (uint32_t(b[1]) << 8);
  }
  InChunkStream &s = _in[csid];
  const bool starting = s.payload.empty();
  uint8_t header[11];
  const size_t headerSize = fmt == 0 ? 11 : fmt == 1 ? 7 : fmt == 2 ? 3 : 0;
  if (headerSize && !readExact(header, headerSize))
    return false;
  uint32_t field = headerSize ? get24(header) : 0;
  if (fmt <= 2)
    s.extended = field == 0xffffff;
  if (fmt <= 1) {
    s.length = get24(header + 3);
    s.type = header[6];
  }
  if (fmt == 0)
    s.streamId = uint32_t(header[7]) | (uint32_t(header[8]) << 8) |
                 (uint32_t(header[9]) << 16) | (uint32_t(header[10]) << 24);
  if (s.extended) {
    uint8_t ext[4];
    if (!readExact(ext, 4))
      return false;
    if (fmt <= 2)
      field = get32(ext);
  }
  if (fmt == 0) {
    s.timestamp = field;
    s.delta = 0;
  } else if (fmt <= 2) {
    s.delta = field;
    s.timestamp += field;
  } else if (starting) {
    s.timestamp +=
        s.delta; // a type 3 chunk starting a message repeats the delta
  }
  if (s.length > kMaxMessage)
    return false;
  const size_t want =
      std::min<size_t>(_inChunkSize, s.length - s.payload.size());
  const size_t at = s.payload.size();
  s.payload.resize(at + want);
  if (want && !readExact(s.payload.data() + at, want))
    return false;
  if (s.payload.size() >= s.length) {
    out.type = s.type;
    out.streamId = s.streamId;
    out.timestamp = s.timestamp;
    out.payload.swap(s.payload);
    s.payload.clear();
    complete = true;
  }
  // Acknowledge what was received, as often as the peer asked.
  if (_ackWindow && _received - _lastAck >= _ackWindow) {
    _lastAck = _received;
    std::vector<uint8_t> payload;
    put32(payload, static_cast<uint32_t>(_received));
    sendControl(Acknowledgement, payload);
  }
  return true;
}

bool PhRtmpConnection::handleControl(const Message &m) {
  const auto &p = m.payload;
  switch (m.type) {
  case SetChunkSize:
    if (p.size() >= 4)
      _inChunkSize = std::max<uint32_t>(1, get32(p.data()) & 0x7fffffff);
    return true;
  case Abort:
    if (p.size() >= 4)
      _in[get32(p.data())].payload.clear();
    return true;
  case WindowAckSize:
    if (p.size() >= 4)
      _ackWindow = get32(p.data());
    return true;
  case UserControl:
    // PingRequest (6) is answered with a PingResponse (7) of the same time.
    if (p.size() >= 6 && p[0] == 0 && p[1] == 6) {
      std::vector<uint8_t> pong = {0, 7, p[2], p[3], p[4], p[5]};
      sendControl(UserControl, pong);
    }
    return true;
  case Acknowledgement:
  case SetPeerBandwidth:
    return true;
  default:
    return false; // not control
  }
}

bool PhRtmpConnection::read(Message &out) {
  for (;;) {
    bool complete = false;
    if (!readChunk(out, complete))
      return false;
    if (!complete)
      continue;
    if (handleControl(out))
      continue;
    return true;
  }
}
