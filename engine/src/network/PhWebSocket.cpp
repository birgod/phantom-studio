#include "network/PhWebSocket.hpp"

#include "core/PhBase64.hpp"
#include "core/PhString.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhTls.hpp"
#include "network/PhTlsStream.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstring>
#include <format>
#include <mutex>

#include <psa/crypto.h>

namespace {

constexpr const char *kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr std::chrono::seconds kHandshakeTimeout{30};
// How long the rest of a frame that has begun may keep it waiting.
constexpr std::chrono::seconds kStall{30};
// A leaving end's last word, to one who may not be listening.
constexpr std::chrono::seconds kGoodbye{2};
constexpr size_t kMaxMessageSize = size_t{256} << 20;
// Read a part at a time: the length a frame claims is not memory it gets.
constexpr size_t kPart = 64 * 1024;

enum Opcode : uint8_t {
  OpContinuation = 0x0,
  OpText = 0x1,
  OpBinary = 0x2,
  OpClose = 0x8,
  OpPing = 0x9,
  OpPong = 0xA,
};

struct WsUrl {
  bool tls = false;
  std::string host;
  uint16_t port = 80;
  std::string path = "/";
};

bool parsePort(std::string_view text, uint16_t &port) {
  const char *end = text.data() + text.size();
  const auto [last, error] = std::from_chars(text.data(), end, port);
  return error == std::errc() && last == end && port != 0;
}

bool parseUrl(const std::string &url, WsUrl &out) {
  size_t pos = 0;
  if (url.rfind("wss://", 0) == 0) {
    out.tls = true;
    out.port = 443;
    pos = 6;
  } else if (url.rfind("ws://", 0) == 0) {
    out.tls = false;
    out.port = 80;
    pos = 5;
  } else {
    return false;
  }

  const size_t pathStart = url.find_first_of("/?", pos);
  const std::string authority = pathStart == std::string::npos
                                    ? url.substr(pos)
                                    : url.substr(pos, pathStart - pos);
  if (pathStart != std::string::npos)
    out.path = (url[pathStart] == '?' ? "/" : "") + url.substr(pathStart);

  if (!authority.empty() && authority[0] == '[') { // [IPv6]:port
    const size_t rb = authority.find(']');
    if (rb == std::string::npos) {
      return false;
    }
    out.host = authority.substr(1, rb - 1);
    const std::string_view rest = std::string_view(authority).substr(rb + 1);
    if (!rest.empty() &&
        (rest[0] != ':' || !parsePort(rest.substr(1), out.port))) {
      return false;
    }
  } else {
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
      out.host = authority.substr(0, colon);
      if (!parsePort(std::string_view(authority).substr(colon + 1), out.port)) {
        return false;
      }
    } else {
      out.host = authority;
    }
  }
  return !out.host.empty();
}

// The accept key of the handshake. Empty if PSA cannot hash, which no key
// matches.
std::string sha1Base64(const std::string &in) {
  uint8_t md[PSA_HASH_LENGTH(PSA_ALG_SHA_1)] = {};
  size_t length = 0;
  if (!phTlsInitialize() ||
      psa_hash_compute(PSA_ALG_SHA_1,
                       reinterpret_cast<const uint8_t *>(in.data()), in.size(),
                       md, sizeof(md), &length) != PSA_SUCCESS)
    return {};
  return phBase64Encode(md, length);
}

std::string extractHeader(const std::string &raw, std::string_view headerName) {
  size_t pos = 0;
  while (pos < raw.size()) {
    size_t eol = raw.find("\r\n", pos);
    if (eol == std::string::npos) {
      eol = raw.size();
    }
    const std::string_view line(raw.data() + pos, eol - pos);
    const size_t colon = line.find(':');
    if (colon != std::string_view::npos &&
        PhString::equalsIgnoreCase(line.substr(0, colon), headerName)) {
      return std::string(PhString::trim(line.substr(colon + 1)));
    }
    pos = eol + 2;
  }
  return {};
}

} // namespace

struct PhWebSocket::Impl {
  PhTlsStream stream;
  std::mutex writeMutex; // serialize all outbound frames

  bool isClient = true;
  std::atomic<bool> connected = false;
  bool verifyPeer = true;
  std::string caCertPath;
  std::chrono::milliseconds connectTimeout = kHandshakeTimeout;
  size_t maxMessageSize = kMaxMessageSize;

  // The message under way, over as many calls as it takes.
  std::string assembled;
  bool isBinary = false;
  bool started = false;

  // Why it failed, where the stream does not know.
  mutable std::mutex problemMutex;
  std::string problem;

  bool fail(std::string why) {
    std::lock_guard lock(problemMutex);
    problem = std::move(why);
    return false;
  }

  // The handshake key and the per-frame masking key, from PSA's generator
  // (which TLS draws from too).
  static void randomBytes(uint8_t *out, size_t len) {
    psa_generate_random(out, len);
  }

  // Another thread may be sending: it is woken, and done with the stream
  // before that goes.
  void teardown() {
    connected = false;
    stream.shutdown();
    std::lock_guard lock(writeMutex);
    stream.close();
    assembled.clear();
    started = false;
  }

  bool readExact(void *buf, size_t n) {
    return stream.readExact(buf, n, kStall);
  }

  bool writeAll(const void *buf, size_t n,
                std::chrono::milliseconds timeout = PhTlsStream::kForever) {
    return stream.write(std::string_view(static_cast<const char *>(buf), n),
                        timeout);
  }

  // The head of an HTTP request or response, each line ending in CRLF.
  std::string readHandshake() {
    std::string head;
    std::string line;
    while (stream.readLine(line, connectTimeout, 8192)) {
      if (line.empty())
        return head;
      head += line + "\r\n";
      if (head.size() > 16384)
        break;
    }
    return {};
  }

  bool clientHandshake(const WsUrl &u, const PhWebSocket::Headers &headers) {
    uint8_t raw[16];
    randomBytes(raw, sizeof(raw));
    const std::string key = phBase64Encode(raw, sizeof(raw));

    std::string req = "GET " + u.path + " HTTP/1.1\r\n";
    const bool isIpv6 = u.host.find(':') != std::string::npos;
    req += "Host: " + (isIpv6 ? "[" + u.host + "]" : u.host);
    const bool defaultPort =
        (u.tls && u.port == 443) || (!u.tls && u.port == 80);
    if (!defaultPort) {
      req += ":" + std::to_string(u.port);
    }
    req += "\r\n";
    req += "Upgrade: websocket\r\n";
    req += "Connection: Upgrade\r\n";
    req += "Sec-WebSocket-Key: " + key + "\r\n";
    req += "Sec-WebSocket-Version: 13\r\n";
    for (const auto &[k, v] : headers) {
      req += k + ": " + v + "\r\n";
    }
    req += "\r\n";
    if (!writeAll(req.data(), req.size(), connectTimeout)) {
      return false;
    }

    const std::string resp = readHandshake();
    if (resp.empty()) {
      return false; // the stream says why
    }
    const std::string status = resp.substr(0, resp.find("\r\n"));
    if (!status.starts_with("HTTP/1.1 101")) {
      return fail("the server answers " + status.substr(0, 100));
    }
    return extractHeader(resp, "sec-websocket-accept") ==
               sha1Base64(key + kWsGuid) ||
           fail("the server does not speak WebSocket");
  }

  bool serverHandshake() {
    const std::string req = readHandshake();
    if (req.empty()) {
      return false;
    }
    const std::string key = extractHeader(req, "sec-websocket-key");
    if (key.empty()) {
      return false;
    }
    std::string resp = "HTTP/1.1 101 Switching Protocols\r\n";
    resp += "Upgrade: websocket\r\n";
    resp += "Connection: Upgrade\r\n";
    resp += "Sec-WebSocket-Accept: " + sha1Base64(key + kWsGuid) + "\r\n\r\n";
    return writeAll(resp.data(), resp.size());
  }

  bool sendFrame(uint8_t opcode, const void *payload, size_t len,
                 std::chrono::milliseconds timeout = PhTlsStream::kForever) {
    std::lock_guard<std::mutex> lock(writeMutex);
    if (!connected)
      return false;

    std::string frame;
    frame.push_back(static_cast<char>(0x80 | opcode)); // FIN + opcode

    const bool mask = isClient;
    const uint8_t maskBit = mask ? 0x80 : 0;
    if (len < 126) {
      frame.push_back(static_cast<char>(maskBit | len));
    } else if (len <= 0xFFFF) {
      frame.push_back(static_cast<char>(maskBit | 126));
      frame.push_back(static_cast<char>((len >> 8) & 0xFF));
      frame.push_back(static_cast<char>(len & 0xFF));
    } else {
      frame.push_back(static_cast<char>(maskBit | 127));
      for (int i = 7; i >= 0; --i) {
        frame.push_back(static_cast<char>((len >> (8 * i)) & 0xFF));
      }
    }

    uint8_t key[4] = {0, 0, 0, 0};
    if (mask) {
      randomBytes(key, 4);
      frame.append(reinterpret_cast<char *>(key), 4);
    }

    const size_t header = frame.size();
    frame.resize(header + len);
    const auto *p = static_cast<const uint8_t *>(payload);
    for (size_t i = 0; i < len; ++i) {
      frame[header + i] = static_cast<char>(mask ? (p[i] ^ key[i & 3]) : p[i]);
    }
    return writeAll(frame.data(), frame.size(), timeout);
  }

  struct Frame {
    bool fin = false;
    uint8_t opcode = 0;
    std::string payload;
  };

  // A frame that begins within `wait`. False on the timeout too (`timedOut`).
  bool readFrame(Frame &out, std::chrono::milliseconds wait, bool &timedOut) {
    uint8_t h[2];
    const long got = stream.read(h, 1, wait);
    timedOut = got < 0 && stream.timedOut();
    if (got == 0) {
      return fail("connection closed");
    }
    if (got < 0 || !readExact(h + 1, 1)) {
      return false;
    }
    out.fin = (h[0] & 0x80) != 0;
    out.opcode = h[0] & 0x0F;
    const bool masked = (h[1] & 0x80) != 0;
    uint64_t len = h[1] & 0x7F;
    if (len == 126) {
      uint8_t e[2];
      if (!readExact(e, 2)) {
        return false;
      }
      len = (static_cast<uint64_t>(e[0]) << 8) | e[1];
    } else if (len == 127) {
      uint8_t e[8];
      if (!readExact(e, 8)) {
        return false;
      }
      len = 0;
      for (int i = 0; i < 8; ++i) {
        len = (len << 8) | e[i];
      }
    }
    uint8_t key[4] = {0, 0, 0, 0};
    if (masked && !readExact(key, 4)) {
      return false;
    }
    const size_t before = out.opcode == OpContinuation ? assembled.size() : 0;
    if (len > maxMessageSize - std::min(before, maxMessageSize)) {
      constexpr char kTooBig[] = {0x03, static_cast<char>(0xF1)}; // 1009
      sendFrame(OpClose, kTooBig, sizeof(kTooBig), kGoodbye);
      return fail(
          std::format("a message larger than {} bytes comes", maxMessageSize));
    }
    while (out.payload.size() < len) {
      const size_t have = out.payload.size();
      const size_t part = std::min<uint64_t>(len - have, kPart);
      out.payload.resize(have + part);
      if (!readExact(out.payload.data() + have, part)) {
        return false;
      }
    }
    if (masked) {
      for (uint64_t i = 0; i < len; ++i) {
        out.payload[i] = static_cast<char>(
            static_cast<uint8_t>(out.payload[i]) ^ key[i & 3]);
      }
    }
    return true;
  }

  // That the other end said goodbye, and its reason.
  void closedByPeer(const std::string &payload) {
    std::string why = "closed by the other end";
    if (payload.size() >= 2) {
      why += std::format(" ({}", (static_cast<uint8_t>(payload[0]) << 8) |
                                     static_cast<uint8_t>(payload[1]));
      if (payload.size() > 2)
        why += ": " + payload.substr(2);
      why += ")";
    }
    fail(std::move(why));
  }

  void closeGraceful(uint16_t code, const std::string &reason) {
    if (connected) {
      std::string payload;
      payload.push_back(static_cast<char>((code >> 8) & 0xFF));
      payload.push_back(static_cast<char>(code & 0xFF));
      payload += reason;
      sendFrame(OpClose, payload.data(), payload.size(), kGoodbye);
    }
    teardown();
  }
};

PhWebSocket::PhWebSocket() : _impl(std::make_unique<Impl>()) {}
PhWebSocket::~PhWebSocket() = default;
PhWebSocket::PhWebSocket(PhWebSocket &&) noexcept = default;
PhWebSocket &PhWebSocket::operator=(PhWebSocket &&) noexcept = default;

void PhWebSocket::setVerifyPeer(bool enable) { _impl->verifyPeer = enable; }
void PhWebSocket::setCaCertPath(const std::string &path) {
  _impl->caCertPath = path;
}
void PhWebSocket::setConnectTimeout(std::chrono::milliseconds timeout) {
  _impl->connectTimeout = timeout;
}
void PhWebSocket::setMaxMessageSize(size_t bytes) {
  _impl->maxMessageSize = bytes;
}

bool PhWebSocket::connect(const std::string &url, const Headers &headers) {
  _impl->fail({}); // nothing yet
  WsUrl u;
  if (!parseUrl(url, u)) {
    // Not the address itself: it may have a token in it.
    return _impl->fail("not a ws:// or wss:// address");
  }
  if (!phTlsInitialize()) {
    return _impl->fail("TLS is not available");
  }

  if (!_impl->stream.connect(u.host, u.port, _impl->connectTimeout))
    return false;
  _impl->isClient = true;
  if (u.tls &&
      !_impl->stream.startClientTls({_impl->verifyPeer, _impl->caCertPath},
                                    _impl->connectTimeout))
    return false;
  if (!_impl->clientHandshake(u, headers)) {
    return false;
  }
  _impl->connected = true;
  return true;
}

bool PhWebSocket::accept(std::unique_ptr<PhTcpSocket> socket) {
  if (!phTlsInitialize()) {
    return false;
  }
  _impl->stream.adopt(std::move(socket));
  _impl->isClient = false;
  if (!_impl->serverHandshake()) {
    return false;
  }
  _impl->connected = true;
  return true;
}

bool PhWebSocket::isConnected() const { return _impl && _impl->connected; }

bool PhWebSocket::sendText(const std::string &text) {
  return _impl->connected && _impl->sendFrame(OpText, text.data(), text.size());
}

bool PhWebSocket::sendBinary(const void *data, size_t size) {
  return _impl->connected && _impl->sendFrame(OpBinary, data, size);
}

bool PhWebSocket::ping(const std::string &payload) {
  return _impl->connected &&
         _impl->sendFrame(OpPing, payload.data(), payload.size());
}

bool PhWebSocket::receive(Message &out) {
  return receive(out, PhTlsStream::kForever) == Received::Message;
}

PhWebSocket::Received PhWebSocket::receive(Message &out,
                                           std::chrono::milliseconds timeout) {
  using Clock = std::chrono::steady_clock;
  auto &impl = *_impl;
  if (!impl.connected) {
    return Received::Closed;
  }
  const bool forever = timeout.count() < 0;
  const auto until =
      forever ? Clock::time_point::max() : Clock::now() + timeout;
  while (true) {
    // What is there already is taken even without any time.
    const auto left =
        forever
            ? timeout
            : std::max(std::chrono::milliseconds(0),
                       std::chrono::duration_cast<std::chrono::milliseconds>(
                           until - Clock::now()));
    Impl::Frame frame;
    bool timedOut = false;
    if (!impl.readFrame(frame, left, timedOut)) {
      if (timedOut)
        return Received::Nothing;
      impl.teardown();
      return Received::Closed;
    }
    switch (frame.opcode) {
    case OpText:
    case OpBinary:
      impl.isBinary = frame.opcode == OpBinary;
      impl.assembled = std::move(frame.payload);
      impl.started = true;
      break;
    case OpContinuation:
      if (!impl.started)
        continue;
      impl.assembled += frame.payload;
      break;
    case OpPing:
      impl.sendFrame(OpPong, frame.payload.data(), frame.payload.size(),
                     kStall);
      continue;
    case OpClose:
      impl.closedByPeer(frame.payload);
      impl.sendFrame(OpClose, frame.payload.data(), frame.payload.size(),
                     kGoodbye);
      impl.teardown();
      return Received::Closed;
    default:
      continue;
    }
    if (frame.fin) {
      out = {impl.isBinary, std::exchange(impl.assembled, {})};
      impl.started = false;
      return Received::Message;
    }
  }
}

void PhWebSocket::close(uint16_t code, const std::string &reason) {
  if (_impl) {
    _impl->closeGraceful(code, reason);
  }
}

void PhWebSocket::shutdown() {
  if (_impl)
    _impl->stream.shutdown();
}

std::string PhWebSocket::error() const {
  if (!_impl)
    return {};
  {
    std::lock_guard lock(_impl->problemMutex);
    if (!_impl->problem.empty())
      return _impl->problem;
  }
  return _impl->stream.error();
}

PhSocket::Handle PhWebSocket::handle() const {
  return _impl ? _impl->stream.handle() : PhSocket::InvalidHandle;
}
