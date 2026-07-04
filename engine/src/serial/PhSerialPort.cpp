#include "PhSerialPort.hpp"

#if defined(_WIN32)

#include <windows.h>

struct PhSerialPort::Impl {
  HANDLE handle = INVALID_HANDLE_VALUE;
};

PhSerialPort::PhSerialPort() : _impl(std::make_unique<Impl>()) {}
PhSerialPort::~PhSerialPort() { close(); }

std::vector<std::string> PhSerialPort::listPorts() {
  std::vector<std::string> ports;
  char target[512];
  for (int i = 1; i <= 255; ++i) {
    std::string name = "COM" + std::to_string(i);
    if (QueryDosDeviceA(name.c_str(), target, sizeof(target)) != 0)
      ports.push_back(name);
  }
  return ports;
}

bool PhSerialPort::open(const std::string &path, const PhSerialConfig &config) {
  close();
  // \\.\ prefix is required for COM10+.
  std::string full = "\\\\.\\" + path;
  HANDLE h = CreateFileA(full.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE)
    return false;

  DCB dcb = {};
  dcb.DCBlength = sizeof(dcb);
  if (!GetCommState(h, &dcb)) {
    CloseHandle(h);
    return false;
  }
  dcb.BaudRate = static_cast<DWORD>(config.baud);
  dcb.ByteSize = static_cast<BYTE>(config.dataBits);
  switch (config.parity) {
  case PhSerialParity::None: dcb.Parity = NOPARITY; break;
  case PhSerialParity::Even: dcb.Parity = EVENPARITY; break;
  case PhSerialParity::Odd: dcb.Parity = ODDPARITY; break;
  }
  dcb.fParity = config.parity != PhSerialParity::None;
  dcb.StopBits =
      config.stopBits == PhSerialStopBits::Two ? TWOSTOPBITS : ONESTOPBIT;
  dcb.fOutxCtsFlow = config.flowControl == PhSerialFlowControl::RtsCts;
  dcb.fRtsControl = config.flowControl == PhSerialFlowControl::RtsCts
                        ? RTS_CONTROL_HANDSHAKE
                        : RTS_CONTROL_ENABLE;
  dcb.fOutX = dcb.fInX = config.flowControl == PhSerialFlowControl::XonXoff;
  if (!SetCommState(h, &dcb)) {
    CloseHandle(h);
    return false;
  }

  // ReadFile returns immediately with whatever is available; readFor() drives
  // the timeout via WaitForSingleObject-style polling below.
  COMMTIMEOUTS to = {};
  to.ReadIntervalTimeout = MAXDWORD;
  to.ReadTotalTimeoutConstant = 0;
  to.ReadTotalTimeoutMultiplier = 0;
  SetCommTimeouts(h, &to);

  _impl->handle = h;
  return true;
}

bool PhSerialPort::isOpen() const {
  return _impl->handle != INVALID_HANDLE_VALUE;
}

void PhSerialPort::close() {
  if (_impl->handle != INVALID_HANDLE_VALUE) {
    CloseHandle(_impl->handle);
    _impl->handle = INVALID_HANDLE_VALUE;
  }
}

long PhSerialPort::readFor(std::string &out, std::chrono::milliseconds timeout) {
  if (!isOpen())
    return -1;
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  char buffer[4096];
  for (;;) {
    DWORD read = 0;
    if (!ReadFile(_impl->handle, buffer, sizeof(buffer), &read, nullptr))
      return -1;
    if (read > 0) {
      out.assign(buffer, read);
      return static_cast<long>(read);
    }
    if (std::chrono::steady_clock::now() >= deadline)
      return 0;
    Sleep(1);
  }
}

long PhSerialPort::write(const void *data, size_t size) {
  if (!isOpen())
    return -1;
  DWORD written = 0;
  if (!WriteFile(_impl->handle, data, static_cast<DWORD>(size), &written,
                 nullptr))
    return -1;
  return static_cast<long>(written);
}

#else // POSIX

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

namespace {
// Map a numeric baud to a termios constant. Returns false for unsupported rates.
bool baudConstant(int baud, speed_t &out) {
  switch (baud) {
  case 9600: out = B9600; return true;
  case 19200: out = B19200; return true;
  case 38400: out = B38400; return true;
  case 57600: out = B57600; return true;
  case 115200: out = B115200; return true;
  case 230400: out = B230400; return true;
#ifdef B460800
  case 460800: out = B460800; return true;
#endif
#ifdef B921600
  case 921600: out = B921600; return true;
#endif
  default: return false;
  }
}
} // namespace

struct PhSerialPort::Impl {
  int fd = -1;
};

PhSerialPort::PhSerialPort() : _impl(std::make_unique<Impl>()) {}
PhSerialPort::~PhSerialPort() { close(); }

std::vector<std::string> PhSerialPort::listPorts() {
  std::vector<std::string> ports;
  DIR *dir = ::opendir("/dev");
  if (!dir)
    return ports;
  while (dirent *entry = ::readdir(dir)) {
    std::string name = entry->d_name;
    // Linux: ttyUSB*/ttyACM*/ttyS*; macOS: cu.*/tty.*
    if (name.rfind("ttyUSB", 0) == 0 || name.rfind("ttyACM", 0) == 0 ||
        name.rfind("ttyS", 0) == 0 || name.rfind("cu.", 0) == 0 ||
        name.rfind("tty.", 0) == 0)
      ports.push_back("/dev/" + name);
  }
  ::closedir(dir);
  return ports;
}

bool PhSerialPort::open(const std::string &path, const PhSerialConfig &config) {
  close();
  int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (fd < 0)
    return false;

  termios tty = {};
  if (::tcgetattr(fd, &tty) != 0) {
    ::close(fd);
    return false;
  }

  speed_t speed;
  if (!baudConstant(config.baud, speed)) {
    ::close(fd);
    return false;
  }
  ::cfsetispeed(&tty, speed);
  ::cfsetospeed(&tty, speed);
  ::cfmakeraw(&tty);

  tty.c_cflag &= ~CSIZE;
  switch (config.dataBits) {
  case 5: tty.c_cflag |= CS5; break;
  case 6: tty.c_cflag |= CS6; break;
  case 7: tty.c_cflag |= CS7; break;
  default: tty.c_cflag |= CS8; break;
  }

  if (config.parity == PhSerialParity::None) {
    tty.c_cflag &= ~PARENB;
  } else {
    tty.c_cflag |= PARENB;
    if (config.parity == PhSerialParity::Odd)
      tty.c_cflag |= PARODD;
    else
      tty.c_cflag &= ~PARODD;
  }

  if (config.stopBits == PhSerialStopBits::Two)
    tty.c_cflag |= CSTOPB;
  else
    tty.c_cflag &= ~CSTOPB;

#ifdef CRTSCTS
  if (config.flowControl == PhSerialFlowControl::RtsCts)
    tty.c_cflag |= CRTSCTS;
  else
    tty.c_cflag &= ~CRTSCTS;
#endif
  if (config.flowControl == PhSerialFlowControl::XonXoff)
    tty.c_iflag |= (IXON | IXOFF);
  else
    tty.c_iflag &= ~(IXON | IXOFF | IXANY);

  tty.c_cflag |= (CLOCAL | CREAD);
  tty.c_cc[VMIN] = 0;
  tty.c_cc[VTIME] = 0;

  if (::tcsetattr(fd, TCSANOW, &tty) != 0) {
    ::close(fd);
    return false;
  }
  ::tcflush(fd, TCIOFLUSH);

  _impl->fd = fd;
  return true;
}

bool PhSerialPort::isOpen() const { return _impl->fd >= 0; }

void PhSerialPort::close() {
  if (_impl->fd >= 0) {
    ::close(_impl->fd);
    _impl->fd = -1;
  }
}

long PhSerialPort::readFor(std::string &out, std::chrono::milliseconds timeout) {
  if (!isOpen())
    return -1;
  pollfd pfd{_impl->fd, POLLIN, 0};
  int rc = ::poll(&pfd, 1,
                  static_cast<int>(timeout.count() > 0 ? timeout.count() : 0));
  if (rc < 0)
    return errno == EINTR ? 0 : -1;
  if (rc == 0)
    return 0; // timeout
  char buffer[4096];
  ssize_t n = ::read(_impl->fd, buffer, sizeof(buffer));
  if (n < 0)
    return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
  if (n == 0)
    return -1; // EOF (device removed)
  out.assign(buffer, static_cast<size_t>(n));
  return static_cast<long>(n);
}

long PhSerialPort::write(const void *data, size_t size) {
  if (!isOpen())
    return -1;
  ssize_t n = ::write(_impl->fd, data, size);
  return n < 0 ? -1 : static_cast<long>(n);
}

#endif
