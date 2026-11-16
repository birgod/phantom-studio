#pragma once

#include "reflection/PhApi.hpp"
#include "serial/PhSerial.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <vector>

// Minimal, Qt-free serial (UART/COM) device with blocking read/write, for
// driving hardware (Arduino, GPS, sensors, robots) from headless engine code.
// Blocking by design: meant to run on a worker thread (PhSerialServer's
// reader), not the main loop. A serial device is exclusively owned by whoever
// opens it, so sharing across scenes is the job of PhSerialServer, not this
// class.
class PH_API PhSerialPort {
public:
  PhSerialPort();
  ~PhSerialPort();

  PhSerialPort(const PhSerialPort &) = delete;
  PhSerialPort &operator=(const PhSerialPort &) = delete;

  // Enumerate available devices (POSIX /dev/tty*, Windows COM*). For editor
  // dropdowns; the list is a best-effort snapshot.
  static std::vector<std::string> listPorts();

  // Open `path` (e.g. "/dev/ttyUSB0" or "COM3") with the given line settings.
  bool open(const std::string &path, const PhSerialConfig &config);
  bool isOpen() const;
  void close();

  // Blocking up to `timeout`, returning as soon as anything has arrived.
  // Returns bytes read (>0), 0 on timeout, -1 on error/closed. `out` is
  // resized to the number of bytes read.
  //
  // One thread reads while another writes (PhSerialServer does): neither
  // waits for the other.
  long readFor(std::string &out, std::chrono::milliseconds timeout);

  // Returns bytes written, or -1 on error.
  long write(const void *data, size_t size);
  long write(const std::string &data) {
    return write(data.data(), data.size());
  }

  // Throw away whatever has arrived and not been read: a request/response
  // protocol does before asking, so a stale reply is not taken for the answer.
  void discardInput();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
