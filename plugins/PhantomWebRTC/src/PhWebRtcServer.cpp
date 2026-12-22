#include "PhWebRtcServer.hpp"

#include "core/PhString.hpp"
#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::string urlEncode(const std::string &text) {
  std::string out;
  for (unsigned char c : text) {
    if (PhString::isAsciiAlnum(c) || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      char buf[4];
      std::snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

std::string urlDecode(const std::string &text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size()) {
      out.push_back(
          static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16)));
      i += 2;
    } else if (text[i] == '+') {
      out.push_back(' ');
    } else {
      out.push_back(text[i]);
    }
  }
  return out;
}

std::string htmlEscape(const std::string &text) {
  std::string out;
  for (char c : text) {
    switch (c) {
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '&':
      out += "&amp;";
      break;
    case '"':
      out += "&quot;";
      break;
    default:
      out.push_back(c);
    }
  }
  return out;
}

// "/whep/<name>[/<id>]" -> name, id. False when the path is not that shape.
bool splitPath(const std::string &path, const char *prefix, std::string &name,
               std::string &id) {
  const std::string head = std::string("/") + prefix + "/";
  if (path.rfind(head, 0) != 0)
    return false;
  const std::string rest = path.substr(head.size());
  const size_t slash = rest.find('/');
  name = urlDecode(rest.substr(0, slash));
  id = slash == std::string::npos ? "" : urlDecode(rest.substr(slash + 1));
  return !name.empty();
}

// Non-trickle clients: the offer goes out once ICE gathering is complete (or
// after two seconds), and the answer comes back whole.
const char *kPageScript = R"JS(
async function gathered(pc) {
  if (pc.iceGatheringState === 'complete') return;
  await new Promise(resolve => {
    const done = () => { if (pc.iceGatheringState === 'complete') resolve(); };
    pc.addEventListener('icegatheringstatechange', done);
    setTimeout(resolve, 2000);
  });
}
async function negotiate(pc, status) {
  await pc.setLocalDescription(await pc.createOffer());
  await gathered(pc);
  const reply = await fetch(location.pathname, {
    method: 'POST', headers: {'Content-Type': 'application/sdp'},
    body: pc.localDescription.sdp});
  if (reply.status !== 201) throw new Error(reply.status + ' ' + await reply.text());
  const session = reply.headers.get('Location');
  addEventListener('pagehide', () => {
    if (session) fetch(session, {method: 'DELETE', keepalive: true});
  });
  await pc.setRemoteDescription({type: 'answer', sdp: await reply.text()});
  pc.addEventListener('connectionstatechange', () => status(pc.connectionState));
}
function preferH264(transceiver) {
  const caps = RTCRtpSender.getCapabilities && RTCRtpSender.getCapabilities('video');
  if (!caps || !transceiver.setCodecPreferences) return;
  const h264 = caps.codecs.filter(c => c.mimeType === 'video/H264' &&
      (c.sdpFmtpLine || '').includes('packetization-mode=1'));
  const rest = caps.codecs.filter(c => !h264.includes(c));
  if (h264.length) transceiver.setCodecPreferences(h264.concat(rest));
}
)JS";

std::string page(const std::string &title, const std::string &body,
                 const std::string &script) {
  return "<!doctype html><html><head><meta charset=\"utf-8\">"
         "<meta name=\"viewport\" "
         "content=\"width=device-width,initial-scale=1\">"
         "<title>" +
         htmlEscape(title) +
         "</title><style>"
         "body{margin:0;background:#111;color:#ddd;font:14px "
         "system-ui,sans-serif}"
         "video{display:block;width:100vw;height:calc(100vh - "
         "28px);background:#000;object-fit:contain}"
         "#status{height:28px;line-height:28px;padding:0 12px}a{color:#4fc1ff}"
         "</style></head><body>" +
         body + "<script>" + kPageScript + script + "</script></body></html>";
}

std::string playerPage(const std::string &name) {
  return page(name,
              "<video id=\"v\" autoplay playsinline muted controls></video>"
              "<div id=\"status\">connecting…</div>",
              R"JS(
const status = s => document.getElementById('status').textContent = s;
const pc = new RTCPeerConnection();
pc.addTransceiver('video', {direction: 'recvonly'});
pc.addTransceiver('audio', {direction: 'recvonly'});
const stream = new MediaStream();
pc.ontrack = e => { stream.addTrack(e.track); document.getElementById('v').srcObject = stream; };
negotiate(pc, status).catch(e => status('failed: ' + e.message));
)JS");
}

std::string publisherPage(const std::string &name) {
  return page(name,
              "<video id=\"v\" autoplay playsinline muted></video>"
              "<div id=\"status\">asking for the camera…</div>",
              R"JS(
const status = s => document.getElementById('status').textContent = s;
navigator.mediaDevices.getUserMedia({video: true, audio: true}).then(media => {
  document.getElementById('v').srcObject = media;
  const pc = new RTCPeerConnection();
  for (const track of media.getTracks()) {
    const t = pc.addTransceiver(track, {direction: 'sendonly'});
    if (track.kind === 'video') preferH264(t);
  }
  status('connecting…');
  return negotiate(pc, status);
}).catch(e => status('failed: ' + e.message));
)JS");
}

} // namespace

std::shared_ptr<PhWebRtcServer> PhWebRtcServer::acquire(uint16_t port,
                                                        std::string *error) {
  static std::mutex registryMutex;
  static std::map<uint16_t, std::weak_ptr<PhWebRtcServer>> registry;
  std::lock_guard lock(registryMutex);
  if (auto existing = registry[port].lock())
    return existing;
  std::shared_ptr<PhWebRtcServer> server(new PhWebRtcServer(port));
  if (!server->start(error))
    return nullptr;
  registry[port] = server;
  return server;
}

PhWebRtcServer::PhWebRtcServer(uint16_t port)
    : _port(port), _http(std::make_unique<PhHttpServer>()) {}

PhWebRtcServer::~PhWebRtcServer() {
  if (_http)
    _http->stop();
}

std::string PhWebRtcServer::path(Kind kind, const std::string &name) {
  return std::string(kind == Kind::Whep ? "/whep/" : "/whip/") +
         urlEncode(name);
}

std::shared_ptr<PhWebRtcEndpoint>
PhWebRtcServer::find(Kind kind, const std::string &name) {
  std::lock_guard lock(_mutex);
  auto it = _endpoints.find({kind, name});
  return it == _endpoints.end() ? nullptr : it->second.lock();
}

void PhWebRtcServer::publish(
    Kind kind, const std::string &name,
    const std::shared_ptr<PhWebRtcEndpoint> &endpoint) {
  std::lock_guard lock(_mutex);
  _endpoints[{kind, name}] = endpoint;
}

void PhWebRtcServer::unpublish(Kind kind, const std::string &name,
                               const PhWebRtcEndpoint *endpoint) {
  std::lock_guard lock(_mutex);
  auto it = _endpoints.find({kind, name});
  if (it == _endpoints.end())
    return;
  auto current = it->second.lock();
  if (!current || current.get() == endpoint)
    _endpoints.erase(it);
}

bool PhWebRtcServer::start(std::string *error) {
  // The handlers point back at this server without owning it: its destructor
  // stops the HTTP server, which waits for requests in flight, before any of
  // what they use is gone.
  PhWebRtcServer *self = this;

  auto offer = [self](Kind kind, const char *prefix,
                      const PhHttpServer::Request &req,
                      PhHttpServer::Reply &reply) {
    std::string name, id;
    if (!splitPath(req.path, prefix, name, id) || !id.empty()) {
      reply.set(404, "not found");
      return;
    }
    const std::string type = req.header("Content-Type");
    if (type.find("application/sdp") == std::string::npos) {
      reply.set(415, "the offer must be application/sdp");
      return;
    }
    auto endpoint = self->find(kind, name);
    if (!endpoint) {
      reply.set(404, "no stream named \"" + name + "\" here");
      return;
    }
    std::string answer, session, failure;
    if (!endpoint->answer(req.body, answer, session, failure)) {
      PH_LOG_WARN("PhantomWebRTC: {} {} refused: {}", prefix, name, failure);
      reply.set(400, failure);
      return;
    }
    reply.set(201, answer, "application/sdp");
    reply.headers.emplace_back("Location",
                               path(kind, name) + "/" + urlEncode(session));
  };
  auto hangUp = [self](Kind kind, const char *prefix,
                       const PhHttpServer::Request &req,
                       PhHttpServer::Reply &reply) {
    std::string name, id;
    if (!splitPath(req.path, prefix, name, id) || id.empty()) {
      reply.set(404, "not found");
      return;
    }
    if (auto endpoint = self->find(kind, name))
      endpoint->hangUp(id);
    reply.set(200, "");
  };

  _http->get("/", [self](const PhHttpServer::Request &,
                         PhHttpServer::Reply &reply) {
    std::string list;
    {
      std::lock_guard lock(self->_mutex);
      for (const auto &[key, endpoint] : self->_endpoints) {
        if (endpoint.expired())
          continue;
        const std::string href = path(key.first, key.second);
        list += "<li><a href=\"" + href + "\">" + htmlEscape(key.second) +
                "</a> (" + (key.first == Kind::Whep ? "watch" : "publish") +
                ")</li>";
      }
    }
    reply.set(
        200,
        page("Phantom Studio WebRTC",
             "<div style=\"padding:12px\"><h3>Phantom Studio WebRTC</h3><ul>" +
                 (list.empty() ? std::string("<li>nothing published</li>")
                               : list) +
                 "</ul></div>",
             ""),
        "text/html; charset=utf-8");
  });
  _http->get(R"(/whep/[^/]+)",
             [](const PhHttpServer::Request &req, PhHttpServer::Reply &reply) {
               std::string name, id;
               splitPath(req.path, "whep", name, id);
               reply.set(200, playerPage(name), "text/html; charset=utf-8");
             });
  _http->get(R"(/whip/[^/]+)",
             [](const PhHttpServer::Request &req, PhHttpServer::Reply &reply) {
               std::string name, id;
               splitPath(req.path, "whip", name, id);
               reply.set(200, publisherPage(name), "text/html; charset=utf-8");
             });
  _http->post(R"(/whep/[^/]+)", [offer](const PhHttpServer::Request &req,
                                        PhHttpServer::Reply &reply) {
    offer(Kind::Whep, "whep", req, reply);
  });
  _http->post(R"(/whip/[^/]+)", [offer](const PhHttpServer::Request &req,
                                        PhHttpServer::Reply &reply) {
    offer(Kind::Whip, "whip", req, reply);
  });
  _http->del(R"(/whep/[^/]+/[^/]+)", [hangUp](const PhHttpServer::Request &req,
                                              PhHttpServer::Reply &reply) {
    hangUp(Kind::Whep, "whep", req, reply);
  });
  _http->del(R"(/whip/[^/]+/[^/]+)", [hangUp](const PhHttpServer::Request &req,
                                              PhHttpServer::Reply &reply) {
    hangUp(Kind::Whip, "whip", req, reply);
  });

  if (!_http->start(PhEndpoint(PhIpAddress::any(), _port))) {
    const std::string message =
        "could not listen on port " + std::to_string(_port);
    PH_LOG_ERROR("PhantomWebRTC: {}", message);
    if (error)
      *error = message;
    return false;
  }
  PH_LOG_INFO("PhantomWebRTC: WHIP/WHEP on http://localhost:{}/",
              _http->port());
  _port = _http->port();
  return true;
}
