#include "network/PhWebSocket.hpp"

#include "core/PhBase64.hpp"
#include "core/PhString.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhTls.hpp"
#include "network/PhTlsStream.hpp"

#include <cstring>
#include <mutex>

#include <psa/crypto.h>

namespace {

constexpr const char *kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr std::chrono::seconds kHandshakeTimeout{30};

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

  const size_t pathStart = url.find('/', pos);
  const std::string authority = pathStart == std::string::npos
                                    ? url.substr(pos)
                                    : url.substr(pos, pathStart - pos);
  out.path = pathStart == std::string::npos ? "/" : url.substr(pathStart);

  if (!authority.empty() && authority[0] == '[') { // [IPv6]:port
    const size_t rb = authority.find(']');
    if (rb == std::string::npos) {
      return false;
    }
    out.host = authority.substr(1, rb - 1);
    if (rb + 1 < authority.size() && authority[rb + 1] == ':') {
      out.port = static_cast<uint16_t>(std::stoi(authority.substr(rb + 2)));
    }
  } else {
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
      out.host = authority.substr(0, colon);
      out.port = static_cast<uint16_t>(std::stoi(authority.substr(colon + 1)));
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
  bool connected = false;
  bool verifyPeer = true;
  std::string caCertPath;

  // The handshake key and the per-frame masking key, from PSA's generator
  // (which TLS draws from too).
  static void randomBytes(uint8_t *out, size_t len) {
    psa_generate_random(out, len);
  }

  void teardown() {
    stream.close();
    connected = false;
  }

  bool readExact(void *buf, size_t n) {
    return stream.readExact(buf, n, PhTlsStream::kForever);
  }

  bool writeAll(const void *buf, size_t n) {
    return stream.write(std::string_view(static_cast<const char *>(buf), n));
  }

  // The head of an HTTP request or response, each line ending in CRLF.
  std::string readHandshake() {
    std::string head;
    std::string line;
    while (stream.readLine(line, kHandshakeTimeout, 8192)) {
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
    req += "Host: " + u.host;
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
    if (!writeAll(req.data(), req.size())) {
      return false;
    }

    const std::string resp = readHandshake();
    if (resp.find(" 101 ") == std::string::npos) {
      return false;
    }
    return extractHeader(resp, "sec-websocket-accept") ==
           sha1Base64(key + kWsGuid);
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

  bool sendFrame(uint8_t opcode, const void *payload, size_t len) {
    std::lock_guard<std::mutex> lock(writeMutex);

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
    return writeAll(frame.data(), frame.size());
  }

  struct Frame {
    bool fin = false;
    uint8_t opcode = 0;
    std::string payload;
  };

  bool readFrame(Frame &out) {
    uint8_t h[2];
    if (!readExact(h, 2)) {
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
    out.payload.resize(len);
    if (len && !readExact(out.payload.data(), len)) {
      return false;
    }
    if (masked) {
      for (uint64_t i = 0; i < len; ++i) {
        out.payload[i] = static_cast<char>(
            static_cast<uint8_t>(out.payload[i]) ^ key[i & 3]);
      }
    }
    return true;
  }

  void closeGraceful(uint16_t code, const std::string &reason) {
    if (connected) {
      std::string payload;
      payload.push_back(static_cast<char>((code >> 8) & 0xFF));
      payload.push_back(static_cast<char>(code & 0xFF));
      payload += reason;
      sendFrame(OpClose, payload.data(), payload.size());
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

bool PhWebSocket::connect(const std::string &url, const Headers &headers) {
  WsUrl u;
  if (!parseUrl(url, u)) {
    return false;
  }
  if (!phTlsInitialize()) {
    return false;
  }

  if (!_impl->stream.connect(u.host, u.port, kHandshakeTimeout))
    return false;
  _impl->isClient = true;
  if (u.tls && !_impl->stream.startClientTls(
                   {_impl->verifyPeer, _impl->caCertPath}, kHandshakeTimeout))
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
  if (!_impl->connected) {
    return false;
  }
  std::string assembled;
  bool binary = false;
  bool started = false;
  while (true) {
    Impl::Frame frame;
    if (!_impl->readFrame(frame)) {
      _impl->teardown();
      return false;
    }
    switch (frame.opcode) {
    case OpText:
    case OpBinary:
      binary = frame.opcode == OpBinary;
      assembled = std::move(frame.payload);
      started = true;
      if (frame.fin) {
        out = {binary, std::move(assembled)};
        return true;
      }
      break;
    case OpContinuation:
      if (!started) {
        break;
      }
      assembled += frame.payload;
      if (frame.fin) {
        out = {binary, std::move(assembled)};
        return true;
      }
      break;
    case OpPing:
      _impl->sendFrame(OpPong, frame.payload.data(), frame.payload.size());
      break;
    case OpPong:
      break;
    case OpClose:
      _impl->sendFrame(OpClose, frame.payload.data(), frame.payload.size());
      _impl->teardown();
      return false;
    default:
      break;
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
  return _impl ? _impl->stream.error() : std::string();
}

PhSocket::Handle PhWebSocket::handle() const {
  return _impl ? _impl->stream.handle() : PhSocket::InvalidHandle;
}
