#include "PhRtspServer.hpp"

#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include "PhRtspStream.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <map>
#include <sstream>
#include <vector>

namespace {

struct Request {
  std::string method;
  std::string url;
  std::map<std::string, std::string> headers; // lower-case names
  std::string header(const std::string &name) const {
    auto it = headers.find(name);
    return it == headers.end() ? "" : it->second;
  }
};

std::string lower(std::string s) {
  for (char &c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string &s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  const auto e = s.find_last_not_of(" \t\r\n");
  return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

// Reads requests off the connection, skipping the interleaved ($) RTP/RTCP
// a TCP client sends back (receiver reports).
class Reader {
public:
  explicit Reader(PhTcpSocket &socket) : _socket(socket) {}

  bool next(Request &out) {
    for (;;) {
      if (!fill(1))
        return false;
      if (_buffer[0] == '$') {
        if (!fill(4))
          return false;
        const size_t n =
            (size_t(uint8_t(_buffer[2])) << 8) | uint8_t(_buffer[3]);
        if (!fill(4 + n))
          return false;
        _buffer.erase(0, 4 + n);
        continue;
      }
      const size_t end = _buffer.find("\r\n\r\n");
      if (end == std::string::npos) {
        if (_buffer.size() > 65536 || !more())
          return false;
        continue;
      }
      std::istringstream lines(_buffer.substr(0, end));
      _buffer.erase(0, end + 4);
      std::string line;
      std::getline(lines, line);
      std::istringstream first(line);
      out = Request{};
      first >> out.method >> out.url;
      while (std::getline(lines, line)) {
        const size_t colon = line.find(':');
        if (colon != std::string::npos)
          out.headers[lower(trim(line.substr(0, colon)))] =
              trim(line.substr(colon + 1));
      }
      // A body (ANNOUNCE, SET_PARAMETER) is read and ignored.
      const size_t length =
          std::strtoul(out.header("content-length").c_str(), nullptr, 10);
      if (length > 0) {
        if (!fill(length))
          return false;
        _buffer.erase(0, length);
      }
      return !out.method.empty();
    }
  }

private:
  bool more() {
    char chunk[4096];
    const long n = _socket.receive(chunk, sizeof(chunk));
    if (n <= 0)
      return false;
    _buffer.append(chunk, static_cast<size_t>(n));
    return true;
  }
  bool fill(size_t size) {
    while (_buffer.size() < size)
      if (!more())
        return false;
    return true;
  }

  PhTcpSocket &_socket;
  std::string _buffer;
};

// rtsp://host[:port]/<name>[/trackID=N] -> name, track (-1 when absent).
void parseUrl(const std::string &url, std::string &name, int &track) {
  std::string path = url;
  if (const size_t scheme = path.find("://"); scheme != std::string::npos) {
    const size_t slash = path.find('/', scheme + 3);
    path = slash == std::string::npos ? "" : path.substr(slash + 1);
  }
  path = path.substr(0, path.find('?'));
  track = -1;
  if (const size_t t = path.find("trackID="); t != std::string::npos) {
    track = std::atoi(path.c_str() + t + 8);
    path = path.substr(0, t);
  }
  while (!path.empty() && path.back() == '/')
    path.pop_back();
  name = path.substr(0, path.find('/'));
}

bool portPair(const std::string &transport, const std::string &key, int &a,
              int &b) {
  const size_t at = transport.find(key + "=");
  if (at == std::string::npos)
    return false;
  a = std::atoi(transport.c_str() + at + key.size() + 1);
  const size_t dash = transport.find('-', at);
  b = dash != std::string::npos && dash < transport.find(';', at)
          ? std::atoi(transport.c_str() + dash + 1)
          : a + 1;
  return true;
}

} // namespace

std::shared_ptr<PhRtspServer> PhRtspServer::acquire(uint16_t port,
                                                    std::string *error) {
  static std::mutex registryMutex;
  static std::map<uint16_t, std::weak_ptr<PhRtspServer>> registry;
  std::lock_guard lock(registryMutex);
  if (auto existing = registry[port].lock())
    return existing;
  std::shared_ptr<PhRtspServer> server(new PhRtspServer(port));
  if (!server->start(error))
    return nullptr;
  registry[port] = server;
  return server;
}

PhRtspServer::PhRtspServer(uint16_t port) : _port(port) {}

PhRtspServer::~PhRtspServer() {
  {
    std::lock_guard lock(_mutex);
    _stopping = true;
    for (auto &c : _clients)
      c.socket->shutdown();
  }
  if (_listener)
    _listener->close();
  if (_acceptThread.joinable())
    _acceptThread.join();
  for (auto &c : _clients)
    if (c.thread.joinable())
      c.thread.join();
}

bool PhRtspServer::start(std::string *error) {
  _listener = std::make_unique<PhTcpListener>();
  if (!_listener->listen(PhEndpoint(PhIpAddress::any(), _port))) {
    const std::string message =
        "could not listen for RTSP on port " + std::to_string(_port);
    PH_LOG_ERROR("PhantomStreaming: {}", message);
    if (error)
      *error = message;
    return false;
  }
  _port = _listener->localEndpoint().port();
  _acceptThread = std::thread([this] { acceptLoop(); });
  PH_LOG_INFO("PhantomStreaming: RTSP on rtsp://localhost:{}/<name>", _port);
  return true;
}

void PhRtspServer::publish(const std::string &name,
                           const std::shared_ptr<PhRtspStream> &stream) {
  std::lock_guard lock(_mutex);
  _streams[name] = stream;
}

void PhRtspServer::unpublish(const std::string &name,
                             const PhRtspStream *stream) {
  std::lock_guard lock(_mutex);
  auto it = _streams.find(name);
  if (it == _streams.end())
    return;
  auto current = it->second.lock();
  if (!current || current.get() == stream)
    _streams.erase(it);
}

std::shared_ptr<PhRtspStream> PhRtspServer::find(const std::string &name) {
  std::lock_guard lock(_mutex);
  auto it = _streams.find(name);
  return it == _streams.end() ? nullptr : it->second.lock();
}

void PhRtspServer::acceptLoop() {
  for (;;) {
    std::unique_ptr<PhTcpSocket> accepted = _listener->accept();
    std::unique_lock lock(_mutex);
    if (_stopping)
      return;
    for (auto it = _clients.begin(); it != _clients.end();) {
      if (it->done && it->thread.joinable()) {
        it->thread.join();
        it = _clients.erase(it);
      } else {
        ++it;
      }
    }
    if (!accepted) {
      lock.unlock();
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    accepted->setBlocking(true);
    accepted->setNoDelay(true);
    std::shared_ptr<PhTcpSocket> socket(std::move(accepted));
    _clients.push_back(Client{socket, {}, false});
    Client &client = _clients.back();
    client.thread = std::thread([this, socket, &client] {
      serve(socket);
      std::lock_guard doneLock(_mutex);
      client.done = true;
    });
  }
}

void PhRtspServer::serve(std::shared_ptr<PhTcpSocket> socket) {
  std::mutex write;
  Reader reader(*socket);
  std::shared_ptr<PhRtspStream> stream;
  std::shared_ptr<PhRtspStream::Session> session;
  const std::string peer = socket->remoteEndpoint().toString();

  auto respond = [&](const Request &req, int code, const char *reason,
                     const std::string &headers = "",
                     const std::string &body = "") {
    std::string out =
        "RTSP/1.0 " + std::to_string(code) + " " + reason + "\r\n";
    out += "CSeq: " + req.header("cseq") + "\r\n";
    out += "Server: Phantom Studio\r\n";
    if (session)
      out += "Session: " + session->id() + ";timeout=60\r\n";
    out += headers;
    if (!body.empty())
      out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    out += "\r\n" + body;
    std::lock_guard lock(write);
    return socket->sendAll(out.data(), out.size());
  };

  Request req;
  while (reader.next(req)) {
    std::string name;
    int track = -1;
    parseUrl(req.url, name, track);
    const std::string base = req.url.substr(0, req.url.find("/trackID="));
    if (req.method == "OPTIONS") {
      respond(req, 200, "OK",
              "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, "
              "GET_PARAMETER\r\n");
    } else if (req.method == "DESCRIBE") {
      auto found = find(name);
      if (!found) {
        respond(req, 404, "Not Found");
        continue;
      }
      const std::string sdp =
          found->sdp(socket->localEndpoint().address().toString(),
                     std::chrono::seconds(5));
      if (sdp.empty()) {
        respond(req, 503, "Service Unavailable"); // the encoder has not started
        continue;
      }
      stream = found;
      respond(req, 200, "OK",
              "Content-Base: " + base +
                  "/\r\nContent-Type: application/sdp\r\n",
              sdp);
    } else if (req.method == "SETUP") {
      if (!stream)
        stream = find(name);
      if (!stream || track < 0 || track > 1) {
        respond(req, 404, "Not Found");
        continue;
      }
      if (!session)
        session = stream->createSession(socket, write);
      const std::string transport = req.header("transport");
      int a = 0, b = 0;
      if (transport.find("RTP/AVP/TCP") != std::string::npos) {
        if (!portPair(transport, "interleaved", a, b)) {
          a = track * 2;
          b = a + 1;
        }
        session->setTcp(track, a);
        respond(req, 200, "OK",
                "Transport: RTP/AVP/TCP;unicast;interleaved=" +
                    std::to_string(a) + "-" + std::to_string(a + 1) + "\r\n");
      } else if (portPair(transport, "client_port", a, b)) {
        uint16_t rtp = 0, rtcp = 0;
        const PhEndpoint client(socket->remoteEndpoint().address(),
                                static_cast<uint16_t>(a));
        if (!session->setUdp(track, client, rtp, rtcp)) {
          respond(req, 500, "Internal Server Error");
          continue;
        }
        respond(req, 200, "OK",
                "Transport: RTP/AVP;unicast;client_port=" + std::to_string(a) +
                    "-" + std::to_string(b) + ";server_port=" +
                    std::to_string(rtp) + "-" + std::to_string(rtcp) + "\r\n");
      } else {
        respond(req, 461, "Unsupported Transport");
      }
    } else if (req.method == "PLAY") {
      if (!stream || !session) {
        respond(req, 455, "Method Not Valid in This State");
        continue;
      }
      respond(req, 200, "OK",
              "Range: npt=now-\r\nRTP-Info: " + session->rtpInfo(base) +
                  "\r\n");
      stream->play(session);
      PH_LOG_INFO("PhantomStreaming: RTSP client {} playing '{}'", peer, name);
    } else if (req.method == "TEARDOWN") {
      respond(req, 200, "OK");
      break;
    } else if (req.method == "GET_PARAMETER" || req.method == "SET_PARAMETER") {
      respond(req, 200, "OK");
    } else {
      respond(req, 501, "Not Implemented");
    }
  }
  if (stream && session) {
    stream->removeSession(session);
    PH_LOG_INFO("PhantomStreaming: RTSP client {} left", peer);
  }
}
