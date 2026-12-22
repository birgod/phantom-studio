#include "PhHlsServer.hpp"

#include "core/PhString.hpp"
#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhIpAddress.hpp>
#include "PhHlsStream.hpp"

#include <cstdio>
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

bool parseInt(const std::string &text, int64_t &value) {
  if (text.empty())
    return false;
  try {
    size_t used = 0;
    value = std::stoll(text, &used);
    return used == text.size();
  } catch (...) {
    return false;
  }
}

std::string playerPage(const std::string &name) {
  // hls.js for everything but Safari, which plays LL-HLS itself.
  return "<!doctype html><html><head><meta charset=\"utf-8\">"
         "<meta name=\"viewport\" "
         "content=\"width=device-width,initial-scale=1\">"
         "<title>" +
         htmlEscape(name) +
         "</title><style>"
         "body{margin:0;background:#111;color:#ddd;font:14px "
         "system-ui,sans-serif}"
         "video{display:block;width:100vw;height:calc(100vh - "
         "28px);background:#000;object-fit:contain}"
         "#status{height:28px;line-height:28px;padding:0 12px}"
         "</style></head><body>"
         "<video id=\"v\" autoplay playsinline muted controls></video>"
         "<div id=\"status\">loading…</div>"
         "<script "
         "src=\"https://cdn.jsdelivr.net/npm/hls.js@1.5.20/dist/hls.min.js\"></"
         "script>"
         "<script>"
         "const "
         "v=document.getElementById('v'),status=s=>document.getElementById('"
         "status').textContent=s;"
         "const src='main.m3u8';"
         "if(v.canPlayType('application/"
         "vnd.apple.mpegurl')){v.src=src;status('native HLS');}"
         "else if(window.Hls&&Hls.isSupported()){"
         "const h=new "
         "Hls({lowLatencyMode:true,backBufferLength:30});h.loadSource(src);h."
         "attachMedia(v);"
         "h.on(Hls.Events.MANIFEST_PARSED,()=>status('low-latency HLS'));"
         "h.on(Hls.Events.ERROR,(e,d)=>{if(d.fatal)status('error: "
         "'+d.details);});"
         "setInterval(()=>{if(h.latency)status('low-latency HLS — latency "
         "'+h.latency.toFixed(2)+' s');},1000);"
         "}else status('this browser cannot play HLS');"
         "</script></body></html>";
}

void allowAnyOrigin(PhHttpServer::Reply &reply) {
  reply.headers.emplace_back("Access-Control-Allow-Origin", "*");
}

void binary(PhHttpServer::Reply &reply, const std::vector<uint8_t> &bytes,
            const char *type, const char *cache) {
  reply.set(200, std::string(bytes.begin(), bytes.end()), type);
  reply.headers.emplace_back("Cache-Control", cache);
  allowAnyOrigin(reply);
}

} // namespace

std::shared_ptr<PhHlsServer> PhHlsServer::acquire(uint16_t port,
                                                  std::string *error) {
  static std::mutex registryMutex;
  static std::map<uint16_t, std::weak_ptr<PhHlsServer>> registry;
  std::lock_guard lock(registryMutex);
  if (auto existing = registry[port].lock())
    return existing;
  std::shared_ptr<PhHlsServer> server(new PhHlsServer(port));
  if (!server->start(error))
    return nullptr;
  registry[port] = server;
  return server;
}

PhHlsServer::PhHlsServer(uint16_t port)
    : _port(port), _http(std::make_unique<PhHttpServer>()) {}

PhHlsServer::~PhHlsServer() {
  // Waiting requests are woken by their streams' abort(); this joins them.
  if (_http)
    _http->stop();
}

std::string PhHlsServer::path(const std::string &name) {
  return "/hls/" + urlEncode(name) + "/";
}

void PhHlsServer::publish(const std::string &name,
                          const std::shared_ptr<PhHlsStream> &stream) {
  std::lock_guard lock(_mutex);
  _streams[name] = stream;
}

void PhHlsServer::unpublish(const std::string &name,
                            const PhHlsStream *stream) {
  std::lock_guard lock(_mutex);
  auto it = _streams.find(name);
  if (it == _streams.end())
    return;
  auto current = it->second.lock();
  if (!current || current.get() == stream)
    _streams.erase(it);
}

std::shared_ptr<PhHlsStream> PhHlsServer::find(const std::string &name) {
  std::lock_guard lock(_mutex);
  auto it = _streams.find(name);
  return it == _streams.end() ? nullptr : it->second.lock();
}

bool PhHlsServer::start(std::string *error) {
  // The handlers point back at this server without owning it: the destructor
  // stops the HTTP server, which waits for requests in flight, first.
  PhHlsServer *self = this;

  _http->get("/", [self](const PhHttpServer::Request &,
                         PhHttpServer::Reply &reply) {
    std::string list;
    {
      std::lock_guard lock(self->_mutex);
      for (const auto &[name, stream] : self->_streams)
        if (!stream.expired())
          list += "<li><a href=\"" + path(name) + "\">" + htmlEscape(name) +
                  "</a></li>";
    }
    reply.set(
        200,
        "<!doctype html><meta charset=\"utf-8\"><title>Phantom Studio "
        "HLS</title>"
        "<body style=\"background:#111;color:#ddd;font:14px "
        "system-ui\"><h3>Phantom Studio HLS</h3><ul>" +
            (list.empty() ? std::string("<li>nothing published</li>") : list) +
            "</ul>",
        "text/html; charset=utf-8");
  });

  _http->get(R"(/hls/.+)", [self](const PhHttpServer::Request &req,
                                  PhHttpServer::Reply &reply) {
    // /hls/<name>[/<file>]
    const std::string rest = req.path.substr(5);
    const size_t slash = rest.find('/');
    const std::string name = urlDecode(rest.substr(0, slash));
    const std::string file =
        slash == std::string::npos ? "" : rest.substr(slash + 1);
    auto stream = self->find(name);
    if (!stream) {
      reply.set(404, "no stream named \"" + name + "\" here");
      allowAnyOrigin(reply);
      return;
    }
    if (file.empty() || file == "index.html") {
      if (slash == std::string::npos) {
        // Relative URLs in the page resolve against a trailing slash.
        reply.set(301, "");
        reply.headers.emplace_back("Location", path(name));
        return;
      }
      reply.set(200, playerPage(name), "text/html; charset=utf-8");
      return;
    }
    // The multivariant playlist, which says what the media playlist
    // (index.m3u8) holds: codecs, and the video range HDR needs stated.
    if (file == "main.m3u8") {
      reply.set(200, stream->multivariantPlaylist("index.m3u8"),
                "application/vnd.apple.mpegurl");
      reply.headers.emplace_back("Cache-Control", "no-cache");
      allowAnyOrigin(reply);
      return;
    }
    if (file == "index.m3u8") {
      int64_t msn = -1, part = -1;
      if (!req.param("_HLS_msn").empty() &&
          !parseInt(req.param("_HLS_msn"), msn)) {
        reply.set(400, "bad _HLS_msn");
        return;
      }
      if (!req.param("_HLS_part").empty() &&
          !parseInt(req.param("_HLS_part"), part)) {
        reply.set(400, "bad _HLS_part");
        return;
      }
      reply.set(200, stream->playlist(msn, static_cast<int>(part)),
                "application/vnd.apple.mpegurl");
      reply.headers.emplace_back("Cache-Control", "no-cache");
      allowAnyOrigin(reply);
      return;
    }
    std::vector<uint8_t> bytes;
    int64_t a = 0, b = 0;
    auto between = [&](const std::string &prefix, const std::string &suffix,
                       std::string &middle) {
      if (file.size() <= prefix.size() + suffix.size() ||
          file.rfind(prefix, 0) != 0 ||
          file.compare(file.size() - suffix.size(), suffix.size(), suffix) != 0)
        return false;
      middle = file.substr(prefix.size(),
                           file.size() - prefix.size() - suffix.size());
      return true;
    };
    std::string middle;
    if (between("init", ".mp4", middle) && parseInt(middle, a)) {
      if (stream->initSegment(static_cast<int>(a), bytes))
        return binary(reply, bytes, "video/mp4", "max-age=3600");
    } else if (between("seg", ".m4s", middle) && parseInt(middle, a)) {
      if (stream->segment(a, bytes))
        return binary(reply, bytes, "video/iso.segment", "max-age=60");
    } else if (between("part", ".m4s", middle)) {
      const size_t dot = middle.find('.');
      if (dot != std::string::npos && parseInt(middle.substr(0, dot), a) &&
          parseInt(middle.substr(dot + 1), b) &&
          stream->part(a, static_cast<int>(b), bytes))
        return binary(reply, bytes, "video/iso.segment", "max-age=60");
    }
    reply.set(404, "not found");
    allowAnyOrigin(reply);
  });

  if (!_http->start(PhEndpoint(PhIpAddress::any(), _port))) {
    const std::string message =
        "could not listen on port " + std::to_string(_port);
    PH_LOG_ERROR("PhantomStreaming: {}", message);
    if (error)
      *error = message;
    return false;
  }
  _port = _http->port();
  PH_LOG_INFO("PhantomStreaming: HLS on http://localhost:{}/", _port);
  return true;
}
