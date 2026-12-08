#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>

class PhHttpServer;
class PhHlsStream;

// HLS over the engine's HTTP server: one server per port, shared by every
// stream that names it.
//
//   GET /hls/<name>/index.m3u8[?_HLS_msn=&_HLS_part=]   media playlist
//   GET /hls/<name>/init<id>.mp4                         init segment
//   GET /hls/<name>/seg<msn>.m4s                         segment
//   GET /hls/<name>/part<msn>.<i>.m4s                    partial segment
//   GET /hls/<name>/                                     a player page
//   GET /                                                what is served here
//
// Every response allows any origin: a GET with no custom headers needs no
// preflight, so players on other pages can read it too.
class PhHlsServer {
public:
  static std::shared_ptr<PhHlsServer> acquire(uint16_t port,
                                              std::string *error = nullptr);
  ~PhHlsServer();

  void publish(const std::string &name,
               const std::shared_ptr<PhHlsStream> &stream);
  void unpublish(const std::string &name, const PhHlsStream *stream);

  uint16_t port() const { return _port; }
  static std::string path(const std::string &name); // "/hls/<name>/"

private:
  explicit PhHlsServer(uint16_t port);
  bool start(std::string *error);
  std::shared_ptr<PhHlsStream> find(const std::string &name);

  uint16_t _port = 0;
  std::unique_ptr<PhHttpServer> _http;
  std::mutex _mutex;
  std::map<std::string, std::weak_ptr<PhHlsStream>> _streams;
};
