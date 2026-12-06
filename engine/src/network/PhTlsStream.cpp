#include "network/PhTlsStream.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpSocket.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <optional>

#ifndef PH_PLATFORM_WINDOWS
#include <csignal>
#endif

// httplib::tls is the TLS layer cpp-httplib keeps over its backend (Mbed TLS
// here). Its header calls it internal: an upgrade of cpp-httplib may change
// it, and PhTlsStreamTest is what notices.
#include <httplib.h>

namespace tls = httplib::tls;
using Clock = std::chrono::steady_clock;

namespace {

// A wait is cut into slices so shutdown() from another thread is seen within
// one, on every platform: Winsock's shutdown does not wake a WSAPoll.
constexpr std::chrono::milliseconds kSlice{200};
// What "for good" is for a handshake, which takes a time in seconds.
constexpr std::chrono::seconds kLongHandshake{3600};

std::string socketError(PhSocket::Error error) {
  switch (error) {
  case PhSocket::Error::Refused:
    return "connection refused";
  case PhSocket::Error::TimedOut:
    return "timed out";
  case PhSocket::Error::Unreachable:
    return "host unreachable";
  case PhSocket::Error::Closed:
    return "connection closed";
  default:
    return "connection failed";
  }
}

// Mbed TLS writes with a plain send(): on Linux a write to a peer that has
// gone raises SIGPIPE, which ends the process. cpp-httplib's server ignores it
// process-wide for the same reason.
void ignoreBrokenPipes() {
#ifndef PH_PLATFORM_WINDOWS
  static std::once_flag once;
  std::call_once(once, [] { std::signal(SIGPIPE, SIG_IGN); });
#endif
}

class Deadline {
public:
  explicit Deadline(std::chrono::milliseconds timeout) {
    if (timeout.count() >= 0)
      _at = Clock::now() + timeout;
  }
  // Negative while it waits for good.
  std::chrono::milliseconds left() const {
    if (!_at)
      return PhTlsStream::kForever;
    return std::max(std::chrono::milliseconds(0),
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        *_at - Clock::now()));
  }

private:
  std::optional<Clock::time_point> _at;
};

} // namespace

struct PhTlsStream::Impl {
  std::unique_ptr<PhTcpSocket> socket;
  // shutdown() may come from another thread while the socket is replaced.
  std::mutex socketMutex;
  std::string host;

  tls::ctx_t ctx = nullptr;
  tls::session_t session = nullptr;
  // A reader and a writer may share the session; neither holds it while it
  // waits for the socket.
  std::mutex tlsMutex;

  // Read and not taken yet: from `offset` on.
  std::string buffer;
  size_t offset = 0;

  std::atomic<bool> stopped = false;
  std::string error;
  bool timedOut = false;

  ~Impl() { dropTls(); }

  socket_t native() const {
    return static_cast<socket_t>(socket ? socket->handle()
                                        : PhSocket::InvalidHandle);
  }

  void dropTls() {
    if (session)
      tls::free_session(session);
    if (ctx)
      tls::free_context(ctx);
    session = nullptr;
    ctx = nullptr;
  }

  void setSocket(std::unique_ptr<PhTcpSocket> next) {
    std::lock_guard lock(socketMutex);
    socket = std::move(next);
  }

  // Back to no connection. A shutdown() stays: a connect it came before
  // gives up too.
  void reset() {
    if (session) {
      std::lock_guard lock(tlsMutex);
      tls::shutdown(session, true);
    }
    dropTls();
    setSocket(nullptr);
    buffer.clear();
    offset = 0;
  }

  bool fail(std::string why) {
    error = std::move(why);
    timedOut = false;
    return false;
  }

  bool failTimedOut() {
    error = "timed out";
    timedOut = true;
    return false;
  }

  // Until the socket is ready, the deadline passes (false) or shutdown().
  bool wait(bool forRead, const Deadline &deadline) {
    while (!stopped.load()) {
      const auto left = deadline.left();
      if (left.count() == 0)
        return failTimedOut();
      const auto slice = left.count() < 0 ? kSlice : std::min(left, kSlice);
      if (forRead ? socket->waitReadable(slice) : socket->waitWritable(slice))
        return true;
    }
    return fail("connection closed");
  }

  // Some bytes from the connection, past the buffer: >0, 0 when the peer
  // closed, -1 on an error or the deadline.
  long receive(void *data, size_t size, const Deadline &deadline) {
    if (!socket || stopped.load())
      return fail("not connected"), -1;
    while (true) {
      bool forRead = true;
      if (session) {
        tls::TlsError err;
        long n;
        {
          std::lock_guard lock(tlsMutex);
          n = static_cast<long>(tls::read(session, data, size, err));
        }
        if (n > 0)
          return n;
        if (n == 0)
          return 0;
        if (err.code == tls::ErrorCode::WantWrite)
          forRead = false;
        else if (err.code != tls::ErrorCode::WantRead)
          return fail("TLS: " + tls::error_string(err.backend_code)), -1;
      } else {
        const long n = socket->receive(data, size);
        if (n >= 0)
          return n;
        if (socket->lastError() != PhSocket::Error::WouldBlock)
          return fail(socketError(socket->lastError())), -1;
      }
      if (!wait(forRead, deadline))
        return -1;
    }
  }

  // More into the buffer. False on close (error() says so), an error or the
  // deadline.
  bool fill(const Deadline &deadline) {
    if (offset > 0 && offset == buffer.size()) {
      buffer.clear();
      offset = 0;
    } else if (offset > 64 * 1024) {
      buffer.erase(0, offset);
      offset = 0;
    }
    char chunk[16 * 1024];
    const long n = receive(chunk, sizeof(chunk), deadline);
    if (n == 0)
      return fail("connection closed");
    if (n < 0)
      return false;
    buffer.append(chunk, static_cast<size_t>(n));
    return true;
  }

  size_t take(void *data, size_t size) {
    const size_t n = std::min(size, buffer.size() - offset);
    std::memcpy(data, buffer.data() + offset, n);
    offset += n;
    return n;
  }

  bool handshake(bool client, const Deadline &deadline) {
    const auto left = deadline.left();
    const auto timeout = left.count() < 0
                             ? std::chrono::microseconds(kLongHandshake)
                             : std::chrono::microseconds(left);
    const auto seconds =
        std::chrono::duration_cast<std::chrono::seconds>(timeout);
    tls::TlsError err;
    const bool ok =
        client ? tls::connect_nonblocking(
                     session, native(), static_cast<time_t>(seconds.count()),
                     static_cast<time_t>((timeout - seconds).count()), &err)
               : tls::accept_nonblocking(
                     session, native(), static_cast<time_t>(seconds.count()),
                     static_cast<time_t>((timeout - seconds).count()), &err);
    // The handshake leaves the socket blocking; reads and writes wait on
    // their own.
    socket->setBlocking(false);
    if (ok)
      return true;
    switch (err.code) {
    case tls::ErrorCode::WantRead:
    case tls::ErrorCode::WantWrite:
      return failTimedOut();
    case tls::ErrorCode::CertVerifyFailed: {
      const std::string why =
          tls::verify_error_string(tls::get_verify_error(session));
      return fail("certificate not trusted" + (why.empty() ? "" : ": " + why));
    }
    case tls::ErrorCode::HostnameMismatch:
      return fail("the certificate is not for " + host);
    case tls::ErrorCode::PeerClosed:
    case tls::ErrorCode::SyscallError:
      return fail("connection closed during the TLS handshake");
    default:
      return fail("TLS handshake failed: " +
                  tls::error_string(err.backend_code));
    }
  }
};

PhTlsStream::PhTlsStream() : _impl(std::make_unique<Impl>()) {
  ignoreBrokenPipes();
}
PhTlsStream::~PhTlsStream() = default;
PhTlsStream::PhTlsStream(PhTlsStream &&) noexcept = default;
PhTlsStream &PhTlsStream::operator=(PhTlsStream &&) noexcept = default;

bool PhTlsStream::connect(const std::string &host, uint16_t port,
                          std::chrono::milliseconds timeout) {
  _impl->reset();
  const Deadline deadline(timeout);
  _impl->host = host;
  std::vector<PhIpAddress> addresses;
  if (const auto literal = PhIpAddress::fromString(host))
    addresses.push_back(*literal);
  else
    addresses = PhIpAddress::resolve(host);
  if (addresses.empty())
    return _impl->fail("cannot find the host " + host);

  for (const auto &address : addresses) {
    _impl->setSocket(std::make_unique<PhTcpSocket>());
    auto &tcp = *_impl->socket;
    const bool started = tcp.startConnect(PhEndpoint(address, port));
    if (started && (tcp.lastError() != PhSocket::Error::WouldBlock ||
                    (_impl->wait(false, deadline) && tcp.finishConnect()))) {
      tcp.setNoDelay(true);
      _impl->error.clear();
      _impl->timedOut = false;
      return true;
    }
    if (_impl->stopped.load() || _impl->timedOut)
      break;
    _impl->fail(socketError(tcp.lastError()));
  }
  _impl->setSocket(nullptr);
  return false;
}

void PhTlsStream::adopt(std::unique_ptr<PhTcpSocket> socket) {
  _impl->reset();
  if (socket)
    socket->setBlocking(false);
  _impl->setSocket(std::move(socket));
}

bool PhTlsStream::startClientTls(const ClientTls &options,
                                 std::chrono::milliseconds timeout) {
  auto &impl = *_impl;
  if (!impl.socket || impl.session)
    return impl.fail(impl.session ? "TLS already started" : "not connected");
  impl.buffer.clear();
  impl.offset = 0;

  impl.ctx = tls::create_client_context();
  if (!impl.ctx)
    return impl.fail("TLS is not available");
  if (options.verify) {
    const bool loaded =
        options.caFile.empty()
            ? tls::load_system_certs(impl.ctx)
            : tls::load_ca_file(impl.ctx, options.caFile.c_str());
    if (!loaded) {
      impl.dropTls();
      return impl.fail(options.caFile.empty()
                           ? "no certificate authorities on this machine"
                           : "cannot read the authorities in " +
                                 options.caFile);
    }
  }
  tls::set_verify_client(impl.ctx, options.verify);
  impl.session = tls::create_session(impl.ctx, impl.native());
  if (!impl.session) {
    impl.dropTls();
    return impl.fail("TLS is not available");
  }
  // An address is never sent as SNI (RFC 6066); its certificate is checked
  // for the address after the handshake.
  const bool isAddress = PhIpAddress::fromString(impl.host).has_value();
  if (!isAddress && !impl.host.empty())
    tls::set_sni(impl.session, impl.host.c_str(), options.verify);

  if (!impl.handshake(true, Deadline(timeout))) {
    impl.dropTls();
    return false;
  }
  if (options.verify && isAddress) {
    const auto cert = tls::get_peer_cert(impl.session);
    const bool matches = cert && tls::verify_hostname(cert, impl.host.c_str());
    if (cert)
      tls::free_cert(cert);
    if (!matches) {
      impl.dropTls();
      return impl.fail("the certificate is not for " + impl.host);
    }
  }
  impl.error.clear();
  return true;
}

bool PhTlsStream::startServerTls(const std::string &certFile,
                                 const std::string &keyFile,
                                 std::chrono::milliseconds timeout) {
  auto &impl = *_impl;
  if (!impl.socket || impl.session)
    return impl.fail(impl.session ? "TLS already started" : "not connected");
  impl.buffer.clear();
  impl.offset = 0;
  impl.ctx = tls::create_server_context();
  if (!impl.ctx || !tls::set_server_cert_file(impl.ctx, certFile.c_str(),
                                              keyFile.c_str(), nullptr)) {
    impl.dropTls();
    return impl.fail("cannot read the certificate " + certFile);
  }
  impl.session = tls::create_session(impl.ctx, impl.native());
  if (!impl.session || !impl.handshake(false, Deadline(timeout))) {
    impl.dropTls();
    return impl.session ? false : impl.fail("TLS is not available");
  }
  impl.error.clear();
  return true;
}

bool PhTlsStream::isTls() const { return _impl && _impl->session; }

bool PhTlsStream::isOpen() const {
  return _impl && _impl->socket && _impl->socket->isOpen() &&
         !_impl->stopped.load();
}

long PhTlsStream::read(void *data, size_t size,
                       std::chrono::milliseconds timeout) {
  auto &impl = *_impl;
  if (size == 0)
    return 0;
  if (impl.offset < impl.buffer.size())
    return static_cast<long>(impl.take(data, size));
  return impl.receive(data, size, Deadline(timeout));
}

bool PhTlsStream::readExact(void *data, size_t size,
                            std::chrono::milliseconds timeout) {
  auto &impl = *_impl;
  const Deadline deadline(timeout);
  auto *out = static_cast<char *>(data);
  size_t got = impl.take(out, size);
  while (got < size) {
    const long n = impl.receive(out + got, size - got, deadline);
    if (n == 0)
      return impl.fail("connection closed");
    if (n < 0)
      return false;
    got += static_cast<size_t>(n);
  }
  return true;
}

bool PhTlsStream::readLine(std::string &line, std::chrono::milliseconds timeout,
                           size_t maxLength) {
  auto &impl = *_impl;
  const Deadline deadline(timeout);
  // What was looked through already, from `offset` on (fill() may move it).
  size_t scanned = 0;
  while (true) {
    const size_t end = impl.buffer.find('\n', impl.offset + scanned);
    if (end != std::string::npos) {
      size_t length = end - impl.offset;
      if (length > 0 && impl.buffer[end - 1] == '\r')
        --length;
      if (length > maxLength)
        return impl.fail("a line too long");
      line.assign(impl.buffer, impl.offset, length);
      impl.offset = end + 1;
      return true;
    }
    scanned = impl.buffer.size() - impl.offset;
    if (scanned > maxLength)
      return impl.fail("a line too long");
    if (!impl.fill(deadline))
      return false;
  }
}

bool PhTlsStream::write(std::string_view data,
                        std::chrono::milliseconds timeout) {
  auto &impl = *_impl;
  if (!impl.socket || impl.stopped.load())
    return impl.fail("not connected");
  const Deadline deadline(timeout);
  size_t sent = 0;
  while (sent < data.size()) {
    bool forRead = false;
    if (impl.session) {
      tls::TlsError err;
      long n;
      {
        std::lock_guard lock(impl.tlsMutex);
        n = static_cast<long>(tls::write(impl.session, data.data() + sent,
                                         data.size() - sent, err));
      }
      if (n > 0) {
        sent += static_cast<size_t>(n);
        continue;
      }
      if (err.code == tls::ErrorCode::WantRead)
        forRead = true;
      else if (err.code != tls::ErrorCode::WantWrite)
        return impl.fail(n == 0
                             ? "connection closed"
                             : "TLS: " + tls::error_string(err.backend_code));
    } else {
      const long n = impl.socket->send(data.data() + sent, data.size() - sent);
      if (n > 0) {
        sent += static_cast<size_t>(n);
        continue;
      }
      if (n < 0 && impl.socket->lastError() != PhSocket::Error::WouldBlock)
        return impl.fail(socketError(impl.socket->lastError()));
    }
    if (!impl.wait(forRead, deadline))
      return false;
  }
  return true;
}

void PhTlsStream::shutdown() {
  if (!_impl)
    return;
  _impl->stopped = true;
  std::lock_guard lock(_impl->socketMutex);
  if (_impl->socket)
    _impl->socket->shutdown();
}

void PhTlsStream::close() {
  _impl->reset();
  _impl->stopped = false;
}

std::string PhTlsStream::error() const { return _impl->error; }
bool PhTlsStream::timedOut() const { return _impl->timedOut; }

PhSocket::Handle PhTlsStream::handle() const {
  return _impl->socket ? _impl->socket->handle() : PhSocket::InvalidHandle;
}
