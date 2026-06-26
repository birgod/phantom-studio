#include "PhWebSocket.hpp"
#include "PhEndpoint.hpp"
#include "PhIpAddress.hpp"
#include "PhTcpSocket.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>

#include <array>
#include <cctype>
#include <cstring>

namespace {

constexpr const char *kWsGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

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

std::string base64(const uint8_t *data, size_t size) {
  std::string out(4 * ((size + 2) / 3), '\0');
  const int len = EVP_EncodeBlock(reinterpret_cast<uint8_t *>(out.data()), data,
                                  static_cast<int>(size));
  out.resize(len < 0 ? 0 : static_cast<size_t>(len));
  return out;
}

std::string sha1Base64(const std::string &in) {
  std::array<uint8_t, EVP_MAX_MD_SIZE> md{};
  unsigned int mdLen = 0;
  EVP_MD_CTX *ctx = EVP_MD_CTX_new();
  EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr);
  EVP_DigestUpdate(ctx, in.data(), in.size());
  EVP_DigestFinal_ex(ctx, md.data(), &mdLen);
  EVP_MD_CTX_free(ctx);
  return base64(md.data(), mdLen);
}

std::string extractHeader(const std::string &raw, const std::string &lowerName) {
  size_t pos = 0;
  while (pos < raw.size()) {
    size_t eol = raw.find("\r\n", pos);
    if (eol == std::string::npos) {
      eol = raw.size();
    }
    const std::string line = raw.substr(pos, eol - pos);
    const size_t colon = line.find(':');
    if (colon != std::string::npos) {
      std::string name = line.substr(0, colon);
      for (char &c : name) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      if (name == lowerName) {
        std::string value = line.substr(colon + 1);
        const size_t b = value.find_first_not_of(" \t");
        const size_t e = value.find_last_not_of(" \t\r");
        if (b == std::string::npos) {
          return {};
        }
        return value.substr(b, e - b + 1);
      }
    }
    pos = eol + 2;
  }
  return {};
}

} // namespace

struct PhWebSocket::Impl {
  std::unique_ptr<PhTcpSocket> socket;
  SSL_CTX *ctx = nullptr;
  SSL *ssl = nullptr;
  bool isClient = true;
  bool connected = false;
  bool verifyPeer = true;
  std::string caCertPath;

  ~Impl() { teardown(); }

  void teardown() {
    if (ssl) {
      SSL_shutdown(ssl);
      SSL_free(ssl);
      ssl = nullptr;
    }
    if (ctx) {
      SSL_CTX_free(ctx);
      ctx = nullptr;
    }
    socket.reset();
    connected = false;
  }

  long readRaw(void *buf, size_t n) {
    if (ssl) {
      return SSL_read(ssl, buf, static_cast<int>(n));
    }
    return socket ? socket->receive(buf, n) : -1;
  }

  long writeRaw(const void *buf, size_t n) {
    if (ssl) {
      return SSL_write(ssl, buf, static_cast<int>(n));
    }
    return socket ? socket->send(buf, n) : -1;
  }

  bool readExact(void *buf, size_t n) {
    auto *p = static_cast<uint8_t *>(buf);
    size_t got = 0;
    while (got < n) {
      const long r = readRaw(p + got, n - got);
      if (r <= 0) {
        return false;
      }
      got += static_cast<size_t>(r);
    }
    return true;
  }

  bool writeAll(const void *buf, size_t n) {
    const auto *p = static_cast<const uint8_t *>(buf);
    size_t sent = 0;
    while (sent < n) {
      const long r = writeRaw(p + sent, n - sent);
      if (r <= 0) {
        return false;
      }
      sent += static_cast<size_t>(r);
    }
    return true;
  }

  // Read raw HTTP headers up to the terminating blank line.
  std::string readHandshake() {
    std::string buf;
    char c = 0;
    while (buf.size() < 16384) {
      if (readRaw(&c, 1) <= 0) {
        return {};
      }
      buf.push_back(c);
      if (buf.size() >= 4 &&
          std::memcmp(buf.data() + buf.size() - 4, "\r\n\r\n", 4) == 0) {
        break;
      }
    }
    return buf;
  }

  bool startTls(const std::string &host) {
    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
      return false;
    }
    if (verifyPeer) {
      SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
      if (!caCertPath.empty()) {
        SSL_CTX_load_verify_locations(ctx, caCertPath.c_str(), nullptr);
      } else {
        SSL_CTX_set_default_verify_paths(ctx);
      }
    }
    ssl = SSL_new(ctx);
    if (!ssl) {
      return false;
    }
    SSL_set_fd(ssl, static_cast<int>(socket->handle()));
    SSL_set_tlsext_host_name(ssl, host.c_str());
    if (SSL_connect(ssl) != 1) {
      return false;
    }
    if (verifyPeer && SSL_get_verify_result(ssl) != X509_V_OK) {
      return false;
    }
    return true;
  }

  bool clientHandshake(const WsUrl &u, const PhWebSocket::Headers &headers) {
    uint8_t raw[16];
    RAND_bytes(raw, sizeof(raw));
    const std::string key = base64(raw, sizeof(raw));

    std::string req = "GET " + u.path + " HTTP/1.1\r\n";
    req += "Host: " + u.host;
    const bool defaultPort = (u.tls && u.port == 443) || (!u.tls && u.port == 80);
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
    return extractHeader(resp, "sec-websocket-accept") == sha1Base64(key + kWsGuid);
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
      RAND_bytes(key, 4);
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
        out.payload[i] = static_cast<char>(static_cast<uint8_t>(out.payload[i]) ^
                                           key[i & 3]);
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

  PhEndpoint endpoint;
  if (auto literal = PhIpAddress::fromString(u.host)) {
    endpoint = PhEndpoint(*literal, u.port);
  } else {
    auto resolved = PhIpAddress::resolve(u.host);
    if (resolved.empty()) {
      return false;
    }
    endpoint = PhEndpoint(resolved.front(), u.port);
  }

  _impl->socket = std::make_unique<PhTcpSocket>();
  if (!_impl->socket->connect(endpoint)) {
    return false;
  }
  _impl->isClient = true;
  if (u.tls && !_impl->startTls(u.host)) {
    return false;
  }
  if (!_impl->clientHandshake(u, headers)) {
    return false;
  }
  _impl->connected = true;
  return true;
}

bool PhWebSocket::accept(std::unique_ptr<PhTcpSocket> socket) {
  _impl->socket = std::move(socket);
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

PhSocket::Handle PhWebSocket::handle() const {
  return _impl && _impl->socket ? _impl->socket->handle()
                                : PhSocket::InvalidHandle;
}
