#include "PhRtmpServer.hpp"

#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include "PhRtmpConnection.hpp"
#include "PhRtmpIngest.hpp"

#include <chrono>

namespace {

constexpr uint32_t kWindow = 5000000;

std::vector<uint8_t> be32(uint32_t v) {
  return {static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16),
          static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
}

PhAmf0 status(const char *level, const std::string &code,
              const std::string &description) {
  return PhAmf0::object({{"level", PhAmf0::str(level)},
                         {"code", PhAmf0::str(code)},
                         {"description", PhAmf0::str(description)}});
}

} // namespace

std::shared_ptr<PhRtmpServer> PhRtmpServer::acquire(uint16_t port,
                                                    std::string *error) {
  static std::mutex registryMutex;
  static std::map<uint16_t, std::weak_ptr<PhRtmpServer>> registry;
  std::lock_guard lock(registryMutex);
  if (auto existing = registry[port].lock())
    return existing;
  std::shared_ptr<PhRtmpServer> server(new PhRtmpServer(port));
  if (!server->start(error))
    return nullptr;
  registry[port] = server;
  return server;
}

PhRtmpServer::PhRtmpServer(uint16_t port) : _port(port) {}

PhRtmpServer::~PhRtmpServer() {
  {
    std::lock_guard lock(_mutex);
    _stopping = true;
    for (auto &c : _clients)
      c.connection->shutdown();
  }
  if (_listener)
    _listener->close(); // unblocks accept()
  if (_acceptThread.joinable())
    _acceptThread.join();
  for (auto &c : _clients)
    if (c.thread.joinable())
      c.thread.join();
}

bool PhRtmpServer::start(std::string *error) {
  _listener = std::make_unique<PhTcpListener>();
  if (!_listener->listen(PhEndpoint(PhIpAddress::any(), _port))) {
    const std::string message =
        "could not listen for RTMP on port " + std::to_string(_port);
    PH_LOG_ERROR("PhantomStreaming: {}", message);
    if (error)
      *error = message;
    return false;
  }
  _port = _listener->localEndpoint().port();
  _acceptThread = std::thread([this] { acceptLoop(); });
  PH_LOG_INFO("PhantomStreaming: RTMP on rtmp://localhost:{}/live/<name>",
              _port);
  return true;
}

void PhRtmpServer::publish(const std::string &key,
                           const std::shared_ptr<PhRtmpIngest> &ingest) {
  std::lock_guard lock(_mutex);
  _ingests[key] = ingest;
}

void PhRtmpServer::unpublish(const std::string &key,
                             const PhRtmpIngest *ingest) {
  std::lock_guard lock(_mutex);
  auto it = _ingests.find(key);
  if (it == _ingests.end())
    return;
  auto current = it->second.lock();
  if (!current || current.get() == ingest)
    _ingests.erase(it);
}

std::shared_ptr<PhRtmpIngest> PhRtmpServer::find(const std::string &key) {
  std::lock_guard lock(_mutex);
  auto it = _ingests.find(key);
  return it == _ingests.end() ? nullptr : it->second.lock();
}

void PhRtmpServer::acceptLoop() {
  for (;;) {
    std::unique_ptr<PhTcpSocket> socket = _listener->accept();
    std::lock_guard lock(_mutex);
    if (_stopping)
      return;
    // Threads of connections that ended are joined here, on the way.
    for (auto it = _clients.begin(); it != _clients.end();) {
      if (it->done && it->thread.joinable()) {
        it->thread.join();
        it = _clients.erase(it);
      } else {
        ++it;
      }
    }
    if (!socket) {
      // An accept that failed without the server stopping: do not spin.
      _mutex.unlock();
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      _mutex.lock();
      continue;
    }
    socket->setBlocking(true);
    auto connection = std::make_shared<PhRtmpConnection>(std::move(socket));
    _clients.push_back(Client{connection, {}, false});
    Client &client = _clients.back();
    client.thread = std::thread([this, connection, &client] {
      serve(connection);
      connection->shutdown(); // the publisher sees the end now, not at the next
                              // accept
      std::lock_guard doneLock(_mutex);
      client.done = true;
    });
  }
}

void PhRtmpServer::serve(std::shared_ptr<PhRtmpConnection> connection) {
  if (!connection->serverHandshake())
    return;
  const void *session = connection.get();
  std::shared_ptr<PhRtmpIngest> ingest;
  uint32_t streamId = 1;
  PhRtmpConnection::Message m;
  while (connection->read(m)) {
    if (m.type == PhRtmpConnection::CommandAmf0) {
      const auto values = PhAmf0::decodeAll(m.payload.data(), m.payload.size());
      if (values.empty() || values[0].type != PhAmf0::Type::String)
        continue;
      const std::string &name = values[0].string;
      const double txn = values.size() > 1 ? values[1].number : 0;
      if (name == "connect") {
        connection->sendControl(PhRtmpConnection::WindowAckSize, be32(kWindow));
        auto bandwidth = be32(kWindow);
        bandwidth.push_back(2); // dynamic
        connection->sendControl(PhRtmpConnection::SetPeerBandwidth, bandwidth);
        connection->setChunkSize(4096);
        connection->sendCommand(
            0, {PhAmf0::str("_result"), PhAmf0::num(txn),
                PhAmf0::object({{"fmsVer", PhAmf0::str("FMS/3,0,1,123")},
                                {"capabilities", PhAmf0::num(31)}}),
                PhAmf0::object(
                    {{"level", PhAmf0::str("status")},
                     {"code", PhAmf0::str("NetConnection.Connect.Success")},
                     {"description", PhAmf0::str("Connection succeeded.")},
                     {"objectEncoding", PhAmf0::num(0)}})});
      } else if (name == "releaseStream" || name == "FCPublish") {
        connection->sendCommand(0, {PhAmf0::str("_result"), PhAmf0::num(txn),
                                    PhAmf0::null(), PhAmf0::undefined()});
      } else if (name == "createStream") {
        connection->sendCommand(0, {PhAmf0::str("_result"), PhAmf0::num(txn),
                                    PhAmf0::null(), PhAmf0::num(streamId)});
      } else if (name == "publish") {
        std::string key = values.size() > 3 ? values[3].string : "";
        // A key may carry a query (?token=...): the name is what precedes it.
        key = key.substr(0, key.find('?'));
        ingest = find(key);
        if (!ingest) {
          PH_LOG_WARN("PhantomStreaming: RTMP publish of unknown key '{}' from "
                      "{} refused",
                      key, connection->peer());
          connection->sendCommand(m.streamId,
                                  {PhAmf0::str("onStatus"), PhAmf0::num(0),
                                   PhAmf0::null(),
                                   status("error", "NetStream.Publish.BadName",
                                          "No input named " + key)});
          return;
        }
        std::vector<uint8_t> begin = {0, 0};
        const auto id = be32(m.streamId);
        begin.insert(begin.end(), id.begin(), id.end());
        connection->sendControl(PhRtmpConnection::UserControl,
                                begin); // StreamBegin
        connection->sendCommand(m.streamId,
                                {PhAmf0::str("onStatus"), PhAmf0::num(0),
                                 PhAmf0::null(),
                                 status("status", "NetStream.Publish.Start",
                                        key + " is now published.")});
        ingest->begin(session);
        PH_LOG_INFO("PhantomStreaming: RTMP publisher {} on '{}'",
                    connection->peer(), key);
      } else if (name == "FCUnpublish" || name == "deleteStream" ||
                 name == "closeStream") {
        break;
      }
    } else if (m.type == PhRtmpConnection::Video && ingest &&
               m.payload.size() >= 5) {
      const uint8_t *p = m.payload.data();
      if ((p[0] & 0x0f) != 7)
        continue; // AVC only
      const bool keyframe = (p[0] >> 4) == 1;
      if (p[1] == 0) {
        ingest->videoConfig(session, p + 5, m.payload.size() - 5);
      } else if (p[1] == 1) {
        int32_t cts = (int32_t(p[2]) << 16) | (int32_t(p[3]) << 8) | p[4];
        if (cts & 0x800000)
          cts |= ~0xffffff; // sign-extend 24 bits
        ingest->video(session, p + 5, m.payload.size() - 5, m.timestamp, cts,
                      keyframe);
      }
    } else if (m.type == PhRtmpConnection::Audio && ingest &&
               m.payload.size() >= 2) {
      const uint8_t *p = m.payload.data();
      if ((p[0] >> 4) != 10)
        continue; // AAC only
      if (p[1] == 0)
        ingest->audioConfig(session, p + 2, m.payload.size() - 2);
      else
        ingest->audio(session, p + 2, m.payload.size() - 2);
    }
  }
  if (ingest) {
    ingest->end(session);
    PH_LOG_INFO("PhantomStreaming: RTMP publisher {} left", connection->peer());
  }
}
