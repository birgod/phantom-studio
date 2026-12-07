#pragma once

#include "core/PhBase64.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhTlsStream.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// An SMTP server for tests, on the loopback: one connection at a time, each
// answered as its settings say, and what it was given kept.
class PhFakeSmtpServer {
public:
  struct Received {
    std::string from;
    std::vector<std::string> recipients;
    std::string data; // with the dots taken back out, CRLF lines
  };

  // TLS from the start, or STARTTLS offered: the certificate's files.
  bool tlsFromStart = false;
  bool offerStartTls = false;
  std::string certFile;
  std::string keyFile;
  // Empty: no AUTH offered.
  std::vector<std::string> mechanisms = {"PLAIN", "LOGIN"};
  std::string user = "lobby@example.com";
  std::string password = "secret";
  // The OAuth2 token XOAUTH2 takes (offered when in mechanisms).
  std::string accessToken = "good-token";
  // The tokens XOAUTH2 was given, in turn.
  std::vector<std::string> tokensGiven() {
    std::lock_guard lock(_tokensMutex);
    return _tokens;
  }
  // The code AUTH is refused with.
  int refusalCode = 535;
  // Recipients refused, with the reply ("550 5.1.1 No such user").
  std::map<std::string, std::string> refuse;
  // The answers to the end of the messages, in turn; then "250 OK".
  std::deque<std::string> dataReplies;
  // A first connection's greeting, then the usual one.
  std::deque<std::string> greetings;

  PhFakeSmtpServer() {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _listener.setBlocking(false);
  }
  ~PhFakeSmtpServer() { stop(); }

  void start() {
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      {
        std::lock_guard lock(_mutex);
        if (_stream)
          _stream->shutdown();
      }
      _thread.join();
    }
  }

  uint16_t port() const { return _listener.localEndpoint().port(); }

  std::vector<Received> received() {
    std::lock_guard lock(_mutex);
    return _received;
  }
  int logins() {
    std::lock_guard lock(_mutex);
    return _logins;
  }
  int connections() {
    std::lock_guard lock(_mutex);
    return _connections;
  }
  // Until `count` messages came, or `timeout`.
  bool waitFor(size_t count,
               std::chrono::milliseconds timeout = std::chrono::seconds(10)) {
    std::unique_lock lock(_mutex);
    return _changed.wait_for(lock, timeout,
                             [&] { return _received.size() >= count; });
  }

private:
  std::mutex _tokensMutex;
  std::vector<std::string> _tokens;
  void run(std::stop_token stop) {
    while (!stop.stop_requested()) {
      if (!_listener.waitReadable(std::chrono::milliseconds(50)))
        continue;
      auto socket = _listener.accept();
      if (!socket)
        continue;
      socket->setBlocking(true);
      auto stream = std::make_shared<PhTlsStream>();
      stream->adopt(std::move(socket));
      {
        std::lock_guard lock(_mutex);
        _stream = stream;
        ++_connections;
      }
      talk(*stream, stop);
      std::lock_guard lock(_mutex);
      _stream.reset();
    }
  }

  void talk(PhTlsStream &stream, std::stop_token stop) {
    using namespace std::chrono_literals;
    const auto say = [&](const std::string &line) {
      return stream.write(line + "\r\n");
    };
    if (tlsFromStart && !stream.startServerTls(certFile, keyFile, 5s))
      return;
    bool secured = tlsFromStart;
    std::string greeting = "220 fake.test ESMTP";
    {
      std::lock_guard lock(_mutex);
      if (!greetings.empty()) {
        greeting = greetings.front();
        greetings.pop_front();
      }
    }
    say(greeting);
    if (!greeting.starts_with("220"))
      return;

    Received current;
    std::string line;
    while (!stop.stop_requested() && stream.readLine(line, 10s)) {
      const std::string verb = upper(line.substr(0, line.find(' ')));
      if (verb == "EHLO") {
        say("250-fake.test");
        if (offerStartTls && !secured)
          say("250-STARTTLS");
        if (!mechanisms.empty()) {
          std::string auth = "250-AUTH";
          for (const auto &mechanism : mechanisms)
            auth += " " + mechanism;
          say(auth);
        }
        say("250 SIZE 35882577");
      } else if (verb == "HELO") {
        say("250 fake.test");
      } else if (verb == "STARTTLS") {
        say("220 Go ahead");
        if (!stream.startServerTls(certFile, keyFile, 5s))
          return;
        secured = true;
      } else if (verb == "AUTH") {
        std::lock_guard lock(_mutex);
        ++_logins;
      } else if (verb == "MAIL") {
        current = {};
        current.from = between(line, '<', '>');
        say("250 OK");
      } else if (verb == "RCPT") {
        const std::string to = between(line, '<', '>');
        if (const auto found = refuse.find(to); found != refuse.end()) {
          say(found->second);
        } else {
          current.recipients.push_back(to);
          say("250 OK");
        }
      } else if (verb == "DATA") {
        say("354 End data with <CR><LF>.<CR><LF>");
        std::string data;
        while (stream.readLine(line, 10s) && line != ".")
          data += (line.starts_with(".") ? line.substr(1) : line) + "\r\n";
        std::string reply = "250 OK queued";
        {
          std::lock_guard lock(_mutex);
          if (!dataReplies.empty()) {
            reply = dataReplies.front();
            dataReplies.pop_front();
          }
          if (reply.starts_with("250")) {
            current.data = data;
            _received.push_back(current);
          }
        }
        _changed.notify_all();
        say(reply);
        if (reply.starts_with("421"))
          return;
      } else if (verb == "RSET" || verb == "NOOP") {
        say("250 OK");
      } else if (verb == "QUIT") {
        say("221 Bye");
        return;
      } else {
        say("500 What?");
      }
      if (verb == "AUTH")
        authenticate(stream, line);
    }
  }

  void authenticate(PhTlsStream &stream, const std::string &line) {
    using namespace std::chrono_literals;
    const auto say = [&](const std::string &reply) {
      stream.write(reply + "\r\n");
    };
    const auto decoded = [](const std::string &text) {
      return phBase64Decode(text).value_or("");
    };
    const auto words = split(line);
    bool ok = false;
    if (words.size() >= 3 && upper(words[1]) == "PLAIN") {
      ok = decoded(words[2]) ==
           std::string(1, '\0') + user + std::string(1, '\0') + password;
    } else if (words.size() >= 3 && upper(words[1]) == "XOAUTH2") {
      const std::string given = decoded(words[2]);
      const std::string prefix = "user=" + user +
                                 "\x01"
                                 "auth=Bearer ";
      std::string token;
      if (given.starts_with(prefix) && given.ends_with("\x01\x01"))
        token = given.substr(prefix.size(), given.size() - prefix.size() - 2);
      {
        std::lock_guard lock(_tokensMutex);
        _tokens.push_back(token);
      }
      ok = !token.empty() && token == accessToken;
      if (!ok) {
        // As Gmail: why, as a challenge the client ends with an empty line.
        say("334 " + phBase64Encode(R"({"status":"401","schemes":"Bearer"})"));
        std::string empty;
        if (!stream.readLine(empty, 5s))
          return;
      }
    } else if (words.size() >= 2 && upper(words[1]) == "LOGIN") {
      std::string given;
      say("334 VXNlcm5hbWU6");
      if (!stream.readLine(given, 5s))
        return;
      const std::string name = decoded(given);
      say("334 UGFzc3dvcmQ6");
      if (!stream.readLine(given, 5s))
        return;
      ok = name == user && decoded(given) == password;
    }
    say(ok ? "235 2.7.0 Accepted"
           : std::to_string(refusalCode) +
                 " 5.7.8 Username and Password not accepted");
  }

  static std::string upper(std::string text) {
    for (auto &c : text)
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
  }
  static std::string between(const std::string &text, char open, char close) {
    const size_t a = text.find(open);
    const size_t b = text.find(close, a == std::string::npos ? 0 : a + 1);
    return a == std::string::npos || b == std::string::npos
               ? std::string()
               : text.substr(a + 1, b - a - 1);
  }
  static std::vector<std::string> split(const std::string &text) {
    std::vector<std::string> words;
    size_t start = 0;
    while (start < text.size()) {
      size_t end = text.find(' ', start);
      if (end == std::string::npos)
        end = text.size();
      if (end > start)
        words.push_back(text.substr(start, end - start));
      start = end + 1;
    }
    return words;
  }

  PhTcpListener _listener;
  std::mutex _mutex;
  std::condition_variable _changed;
  std::vector<Received> _received;
  std::shared_ptr<PhTlsStream> _stream;
  int _logins = 0;
  int _connections = 0;
  std::jthread _thread;
};
