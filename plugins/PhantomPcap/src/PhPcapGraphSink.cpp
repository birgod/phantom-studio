#include "PhPcapGraphSink.hpp"

#include <format>
#include <utility>

void PhPcapGraphSink::setNext(std::shared_ptr<PhPcapSink> next) {
  std::lock_guard lock(_mutex);
  _next = std::move(next);
}

std::shared_ptr<PhPcapSink> PhPcapGraphSink::next() const {
  std::lock_guard lock(_mutex);
  return _next;
}

std::string PhPcapGraphSink::take() {
  std::lock_guard lock(_mutex);
  return std::exchange(_kept, std::string());
}

uint64_t PhPcapGraphSink::dropped() const {
  std::lock_guard lock(_mutex);
  return _dropped;
}

void PhPcapGraphSink::deliver(const PhPcapFrame &frame) {
  if (auto sink = next())
    sink->deliver(frame);
  std::lock_guard lock(_mutex);
  PhPcapDatagram datagram;
  if (_parser.parse(frame, datagram) != PhPcapParse::Datagram)
    return;
  if (_kept.size() + datagram.size > kMostKept) {
    _dropped += datagram.size;
    return;
  }
  _kept.append(reinterpret_cast<const char *>(datagram.payload), datagram.size);
}

void PhPcapGraphSink::reset() {
  if (auto sink = next())
    sink->reset();
  std::lock_guard lock(_mutex);
  _parser.reset();
}

std::string PhPcapGraphSink::describe() const {
  auto sink = next();
  std::string text = sink ? sink->describe() : std::string();
  if (const uint64_t lost = dropped())
    text += std::format("{}{} bytes not taken by the graph and left out.",
                        text.empty() ? "" : " ", lost);
  return text;
}
