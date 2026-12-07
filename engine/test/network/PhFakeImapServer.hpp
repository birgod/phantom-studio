#pragma once

#include "core/PhBase64.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTcpListener.hpp"
#include "network/PhTcpSocket.hpp"
#include "network/PhTlsStream.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

// An IMAP server for tests, on the loopback: one connection at a time,
// folders in memory, and enough of the protocol for a client that selects a
// folder, searches by UID, fetches, marks, moves and idles.
class PhFakeImapServer {
public:
  struct Message {
    uint32_t uid = 0;
    std::string raw;
    std::set<std::string> flags; // "\\Seen", "\\Deleted"
  };

  bool tlsFromStart = false;
  bool offerStartTls = false;
  std::string certFile;
  std::string keyFile;
  std::string user = "lobby@example.com";
  std::string password = "secret";
  bool idle = true;
  bool moves = true;
  bool plain = true; // AUTH=PLAIN with SASL-IR; else LOGIN only
  // XOAUTH2 offered (with PLAIN), taking this token.
  bool xoauth2 = false;
  std::string accessToken = "good-token";
  uint32_t uidValidity = 1;
  // Folders the server has; INBOX always.
  std::set<std::string> folders = {"INBOX"};

  PhFakeImapServer() {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _listener.setBlocking(false);
  }
  ~PhFakeImapServer() { stop(); }

  void start() {
    _thread = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      dropConnection();
      _thread.join();
    }
  }
  // Ends the connection in use, as a server restarting would.
  void dropConnection() {
    std::lock_guard lock(_mutex);
    if (_stream)
      _stream->shutdown();
  }

  uint16_t port() const { return _listener.localEndpoint().port(); }

  // A message arrives in `folder`; one idling there hears of it.
  uint32_t deliver(const std::string &raw,
                   const std::string &folder = "INBOX") {
    std::lock_guard lock(_mutex);
    auto &messages = _messages[folder];
    const uint32_t uid = ++_uidNext[folder];
    messages.push_back({uid, raw, {}});
    if (_idling && _selected == folder && _stream)
      _stream->write(std::format("* {} EXISTS\r\n", messages.size()));
    return uid;
  }

  std::vector<Message> messages(const std::string &folder = "INBOX") {
    std::lock_guard lock(_mutex);
    return _messages[folder];
  }
  bool seen(uint32_t uid, const std::string &folder = "INBOX") {
    std::lock_guard lock(_mutex);
    for (const auto &message : _messages[folder])
      if (message.uid == uid)
        return message.flags.contains("\\Seen");
    return false;
  }
  void markSeen(uint32_t uid, const std::string &folder = "INBOX") {
    std::lock_guard lock(_mutex);
    for (auto &message : _messages[folder])
      if (message.uid == uid)
        message.flags.insert("\\Seen");
  }
  int logins() {
    std::lock_guard lock(_mutex);
    return _logins;
  }
  int connections() {
    std::lock_guard lock(_mutex);
    return _connections;
  }
  bool idling() {
    std::lock_guard lock(_mutex);
    return _idling;
  }
  // Until a client idles, or `timeout`.
  bool
  waitIdling(std::chrono::milliseconds timeout = std::chrono::seconds(10)) {
    std::unique_lock lock(_mutex);
    return _changed.wait_for(lock, timeout, [&] { return _idling; });
  }

private:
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
        _selected.clear();
        _idling = false;
      }
      talk(*stream, stop);
      std::lock_guard lock(_mutex);
      _stream.reset();
      _idling = false;
    }
  }

  void say(PhTlsStream &stream, const std::string &line) {
    std::lock_guard lock(_mutex);
    stream.write(line + "\r\n");
  }

  std::string capabilities(bool secured, bool loggedIn) const {
    std::string out = "CAPABILITY IMAP4rev1";
    if (offerStartTls && !secured)
      out += " STARTTLS";
    if (!loggedIn && plain)
      out += " AUTH=PLAIN SASL-IR";
    if (!loggedIn && xoauth2)
      out += plain ? " AUTH=XOAUTH2" : " AUTH=XOAUTH2 SASL-IR";
    if (loggedIn) {
      if (idle)
        out += " IDLE";
      if (moves)
        out += " MOVE";
      out += " UIDPLUS";
    }
    return out;
  }

  void talk(PhTlsStream &stream, std::stop_token stop) {
    using namespace std::chrono_literals;
    if (tlsFromStart && !stream.startServerTls(certFile, keyFile, 5s))
      return;
    bool secured = tlsFromStart;
    bool loggedIn = false;
    say(stream, "* OK [" + capabilities(secured, false) + "] fake ready");
    std::string line;
    while (!stop.stop_requested() && stream.readLine(line, 30s)) {
      const auto words = split(line);
      if (words.size() < 2) {
        say(stream, "* BAD what?");
        continue;
      }
      const std::string tag = words[0];
      const std::string verb = upper(words[1]);
      const auto ok = [&](const std::string &text = "done") {
        say(stream, tag + " OK " + text);
      };
      const auto no = [&](const std::string &text) {
        say(stream, tag + " NO " + text);
      };
      if (verb == "CAPABILITY") {
        say(stream, "* " + capabilities(secured, loggedIn));
        ok();
      } else if (verb == "STARTTLS") {
        ok("begin TLS");
        if (!stream.startServerTls(certFile, keyFile, 5s))
          return;
        secured = true;
      } else if (verb == "LOGIN") {
        countLogin();
        if (words.size() >= 4 && unquoted(words[2]) == user &&
            unquoted(words[3]) == password) {
          loggedIn = true;
          ok("[" + capabilities(secured, true) + "] logged in");
        } else {
          no("[AUTHENTICATIONFAILED] Invalid credentials");
        }
      } else if (verb == "AUTHENTICATE") {
        countLogin();
        std::string token = words.size() >= 4 ? words[3] : std::string();
        if (token.empty()) {
          say(stream, "+ ");
          if (!stream.readLine(token, 5s))
            return;
        }
        const bool oauth = words.size() >= 3 && upper(words[2]) == "XOAUTH2";
        const std::string expected =
            oauth
                ? "user=" + user +
                      "\x01"
                      "auth=Bearer " +
                      accessToken + "\x01\x01"
                : std::string(1, '\0') + user + std::string(1, '\0') + password;
        const bool right = phBase64Decode(token).value_or("") == expected;
        if (oauth && !right) {
          // As Gmail: why, as a challenge the client ends with an empty line.
          say(stream, "+ " + phBase64Encode(R"({"status":"401"})"));
          std::string empty;
          if (!stream.readLine(empty, 5s))
            return;
        }
        if (right) {
          loggedIn = true;
          ok("logged in");
        } else {
          no("[AUTHENTICATIONFAILED] Invalid credentials");
        }
      } else if (!loggedIn && verb != "LOGOUT" && verb != "NOOP") {
        say(stream, tag + " BAD log in first");
      } else if (verb == "SELECT") {
        const std::string folder = unquoted(words.size() > 2 ? words[2] : "");
        std::lock_guard lock(_mutex);
        if (!folders.contains(folder)) {
          stream.write(tag + " NO no such folder\r\n");
          continue;
        }
        _selected = folder;
        stream.write(std::format("* {} EXISTS\r\n", _messages[folder].size()));
        stream.write(std::format("* OK [UIDVALIDITY {}] ok\r\n", uidValidity));
        stream.write(
            std::format("* OK [UIDNEXT {}] ok\r\n", _uidNext[folder] + 1));
        stream.write(tag + " OK [READ-WRITE] selected\r\n");
      } else if (verb == "CREATE") {
        std::lock_guard lock(_mutex);
        folders.insert(unquoted(words.size() > 2 ? words[2] : ""));
        stream.write(tag + " OK created\r\n");
      } else if (verb == "UID" && words.size() >= 3) {
        uidCommand(stream, tag, upper(words[2]), words);
      } else if (verb == "EXPUNGE") {
        expunge(std::nullopt);
        ok();
      } else if (verb == "IDLE") {
        {
          std::lock_guard lock(_mutex);
          stream.write("+ idling\r\n");
          _idling = true;
        }
        _changed.notify_all();
        std::string done;
        bool ended = false;
        while (!stop.stop_requested()) {
          if (stream.readLine(done, 200ms)) {
            ended = true;
            break;
          }
          if (!stream.timedOut())
            break;
        }
        {
          std::lock_guard lock(_mutex);
          _idling = false;
        }
        if (!ended)
          return;
        ok("idle done");
      } else if (verb == "NOOP") {
        ok();
      } else if (verb == "LOGOUT") {
        say(stream, "* BYE bye");
        ok();
        return;
      } else {
        say(stream, tag + " BAD unknown");
      }
    }
  }

  void countLogin() {
    std::lock_guard lock(_mutex);
    ++_logins;
  }

  void expunge(std::optional<uint32_t> uid) {
    std::lock_guard lock(_mutex);
    std::erase_if(_messages[_selected], [&](const Message &message) {
      return message.flags.contains("\\Deleted") &&
             (!uid || message.uid == *uid);
    });
  }

  // "5", "5:*", "3:7", "1,4,9".
  static bool inSet(const std::string &set, uint32_t uid, uint32_t highest) {
    size_t start = 0;
    while (start <= set.size()) {
      size_t end = set.find(',', start);
      if (end == std::string::npos)
        end = set.size();
      const std::string item = set.substr(start, end - start);
      const size_t colon = item.find(':');
      const auto value = [&](const std::string &text) {
        return text == "*" ? highest : static_cast<uint32_t>(std::stoul(text));
      };
      if (colon == std::string::npos) {
        if (value(item) == uid)
          return true;
      } else {
        uint32_t a = value(item.substr(0, colon));
        uint32_t b = value(item.substr(colon + 1));
        if (a > b)
          std::swap(a, b);
        if (uid >= a && uid <= b)
          return true;
      }
      start = end + 1;
    }
    return false;
  }

  void uidCommand(PhTlsStream &stream, const std::string &tag,
                  const std::string &verb,
                  const std::vector<std::string> &words) {
    std::lock_guard lock(_mutex);
    auto &messages = _messages[_selected];
    const uint32_t highest = messages.empty() ? 0 : messages.back().uid;
    const auto write = [&](const std::string &text) {
      stream.write(text + "\r\n");
    };
    if (verb == "SEARCH") {
      bool unseen = false;
      std::string range;
      for (size_t i = 3; i < words.size(); ++i) {
        const std::string word = upper(words[i]);
        if (word == "UNSEEN")
          unseen = true;
        else if (word == "UID" && i + 1 < words.size())
          range = words[++i];
      }
      std::string found = "* SEARCH";
      for (const auto &message : messages) {
        if (unseen && message.flags.contains("\\Seen"))
          continue;
        if (!range.empty() && !inSet(range, message.uid, highest))
          continue;
        found += " " + std::to_string(message.uid);
      }
      write(found);
      write(tag + " OK search done");
      return;
    }
    const std::string set = words.size() > 3 ? words[3] : "";
    if (verb == "FETCH") {
      const std::string items = upper(joinFrom(words, 4));
      for (size_t i = 0; i < messages.size(); ++i) {
        const auto &message = messages[i];
        if (!inSet(set, message.uid, highest))
          continue;
        if (items.find("RFC822.SIZE") != std::string::npos) {
          write(std::format("* {} FETCH (UID {} RFC822.SIZE {})", i + 1,
                            message.uid, message.raw.size()));
        } else if (items.find("BODY.PEEK[HEADER]") != std::string::npos) {
          const size_t end = message.raw.find("\r\n\r\n");
          const std::string header = message.raw.substr(
              0, end == std::string::npos ? std::string::npos : end + 4);
          stream.write(std::format("* {} FETCH (UID {} BODY[HEADER] {{{}}}\r\n",
                                   i + 1, message.uid, header.size()) +
                       header + ")\r\n");
        } else if (items.find("BODY.PEEK[]") != std::string::npos) {
          stream.write(std::format("* {} FETCH (UID {} BODY[] {{{}}}\r\n",
                                   i + 1, message.uid, message.raw.size()) +
                       message.raw + ")\r\n");
        }
      }
      write(tag + " OK fetch done");
      return;
    }
    if (verb == "STORE") {
      const std::string flags = joinFrom(words, 5);
      for (auto &message : messages) {
        if (!inSet(set, message.uid, highest))
          continue;
        if (flags.find("\\Seen") != std::string::npos)
          message.flags.insert("\\Seen");
        if (flags.find("\\Deleted") != std::string::npos)
          message.flags.insert("\\Deleted");
      }
      write(tag + " OK store done");
      return;
    }
    if (verb == "MOVE" || verb == "COPY") {
      const std::string to = unquoted(words.size() > 4 ? words[4] : "");
      if (!folders.contains(to)) {
        write(tag + " NO [TRYCREATE] no such folder");
        return;
      }
      for (auto it = messages.begin(); it != messages.end();) {
        if (!inSet(set, it->uid, highest)) {
          ++it;
          continue;
        }
        Message copy = *it;
        copy.uid = ++_uidNext[to];
        copy.flags.erase("\\Deleted");
        _messages[to].push_back(copy);
        if (verb == "MOVE")
          it = messages.erase(it);
        else
          ++it;
      }
      write(tag + " OK done");
      return;
    }
    if (verb == "EXPUNGE") {
      std::erase_if(messages, [&](const Message &message) {
        return message.flags.contains("\\Deleted") &&
               inSet(set, message.uid, highest);
      });
      write(tag + " OK expunged");
      return;
    }
    write(tag + " BAD unknown");
  }

  static std::string upper(std::string text) {
    for (auto &c : text)
      c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return text;
  }
  static std::string unquoted(const std::string &text) {
    if (text.size() < 2 || text.front() != '"')
      return text;
    std::string out;
    for (size_t i = 1; i + 1 < text.size(); ++i) {
      if (text[i] == '\\' && i + 2 < text.size())
        ++i;
      out.push_back(text[i]);
    }
    return out;
  }
  // Words, a quoted string being one.
  static std::vector<std::string> split(const std::string &text) {
    std::vector<std::string> words;
    std::string current;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
      const char c = text[i];
      if (quoted && c == '\\' && i + 1 < text.size()) {
        current.push_back(c);
        current.push_back(text[++i]);
        continue;
      }
      if (c == '"')
        quoted = !quoted;
      if (c == ' ' && !quoted) {
        if (!current.empty())
          words.push_back(std::move(current));
        current.clear();
        continue;
      }
      current.push_back(c);
    }
    if (!current.empty())
      words.push_back(std::move(current));
    return words;
  }
  static std::string joinFrom(const std::vector<std::string> &words,
                              size_t from) {
    std::string out;
    for (size_t i = from; i < words.size(); ++i)
      out += (out.empty() ? "" : " ") + words[i];
    return out;
  }

  PhTcpListener _listener;
  std::mutex _mutex;
  std::condition_variable _changed;
  std::map<std::string, std::vector<Message>> _messages;
  std::map<std::string, uint32_t> _uidNext;
  std::shared_ptr<PhTlsStream> _stream;
  std::string _selected;
  bool _idling = false;
  int _logins = 0;
  int _connections = 0;
  std::jthread _thread;
};
