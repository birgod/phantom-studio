#include "network/PhHttpSseSink.hpp"

#include <httplib.h>

bool PhHttpSseSink::send(const std::string &data) const {
  auto *sink = static_cast<httplib::DataSink *>(_sink);
  const std::string frame = "data: " + data + "\n\n";
  return sink->write(frame.data(), frame.size());
}

bool PhHttpSseSink::send(const std::string &event,
                         const std::string &data) const {
  auto *sink = static_cast<httplib::DataSink *>(_sink);
  const std::string frame = "event: " + event + "\ndata: " + data + "\n\n";
  return sink->write(frame.data(), frame.size());
}

bool PhHttpSseSink::comment(const std::string &text) const {
  auto *sink = static_cast<httplib::DataSink *>(_sink);
  const std::string frame = ": " + text + "\n\n";
  return sink->write(frame.data(), frame.size());
}
