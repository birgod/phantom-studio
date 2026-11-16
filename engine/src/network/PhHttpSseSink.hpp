#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// Thin handle over an in-flight Server-Sent Events stream, handed to an SSE
// handler so it can push events. Wraps an opaque httplib data sink.
class PH_API PhHttpSseSink {
public:
  explicit PhHttpSseSink(void *sink) : _sink(sink) {}

  // Send an event payload. Returns false once the client has disconnected.
  bool send(const std::string &data) const;
  bool send(const std::string &event, const std::string &data) const;
  bool comment(const std::string &text) const;

private:
  void *_sink; // httplib::DataSink*
};
