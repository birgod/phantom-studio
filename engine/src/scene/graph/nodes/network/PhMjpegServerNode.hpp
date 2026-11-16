#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Serves a picture live as Motion JPEG (multipart/x-mixed-replace) on a port
// and path: what a browser's <img> shows as video, and what a page written
// for a camera's video.cgi -- or for a Flask server's /video_feed -- reads.
//
// Each new picture on `image` is encoded once, at most `maxRate` a second and
// shrunk to `maxWidth`, and sent to every client watching; with no one
// watching nothing is encoded. A client slower than the pictures gets the
// newest each time rather than falling behind.
//
// Out: `clients`, how many are watching; `error`, why the port could not be
// served.
class PH_API PhMjpegServerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMjpegServerNode();
  ~PhMjpegServerNode() override;

  int getPort() const;
  void setPort(int port);
  const std::string &getPath() const;
  void setPath(const std::string &path);
  int getQuality() const;
  void setQuality(int quality);
  // Pictures wider are shrunk to this (their aspect kept); 0 sends them as
  // they are.
  int getMaxWidth() const;
  void setMaxWidth(int pixels);
  // Pictures a second at most; 0 sends every one.
  float getMaxRate() const;
  void setMaxRate(float rate);

  int clientCount() const;

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
