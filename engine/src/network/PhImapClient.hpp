#pragma once

#include "network/PhSmtpClient.hpp"
#include "network/PhTlsStream.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// One IMAP session (RFC 9051 / 3501) with a mail server: a login, one folder
// selected, and its messages named by UID. Blocking, for the thread of
// whoever reads; shutdown() from another thread stops a wait.
class PH_API PhImapClient {
public:
  struct Settings {
    std::string host;
    uint16_t port = 993;
    PhMailSecurity security = PhMailSecurity::Tls;
    PhTlsStream::ClientTls tls;
    std::string user;
    std::string password;
    // OAuth2 (XOAUTH2) with this token instead of the password.
    std::string accessToken;
    std::chrono::milliseconds timeout{30000};
  };

  struct Result {
    bool ok = false;
    // Why, for a person: the server's words or the connection's.
    std::string error;
    // A lost connection or a busy server: worth trying again.
    bool temporary = false;
    // The server refused the user name or the password.
    bool authFailed = false;
  };

  struct Folder {
    // A new value means the UIDs seen before name other messages now.
    uint32_t uidValidity = 0;
    // The UID the next message to arrive will have (at least).
    uint32_t uidNext = 0;
    uint32_t exists = 0;
  };

  struct Fetched {
    uint32_t uid = 0;
    uint64_t size = 0;
    // The whole message, or its header only when it was larger than asked.
    std::string raw;
    bool whole = false;
  };

  PhImapClient();
  ~PhImapClient();

  // Connects, secures and logs in.
  Result open(const Settings &settings);
  bool isOpen() const;
  // What the server says it can do (upper case): IDLE, MOVE, UIDPLUS...
  bool has(std::string_view capability) const;

  // Selects `folder` (UTF-8: "INBOX", "Processed", "[Gmail]/すべてのメール").
  Result select(const std::string &folder, Folder &out);
  // UIDs of the selected folder's messages that match `criteria` (IMAP
  // SEARCH: "UNSEEN UID 120:*"), ascending.
  Result search(const std::string &criteria, std::vector<uint32_t> &uids);
  // The message's size, then all of it, or its header alone past `maxSize`.
  // Read without marking it seen (BODY.PEEK). `out.uid` is 0 when it is gone.
  Result fetch(uint32_t uid, uint64_t maxSize, Fetched &out);
  Result markSeen(uint32_t uid);
  // To another folder, created when missing: MOVE, else COPY and expunge.
  Result move(uint32_t uid, const std::string &folder);

  // IDLE: the server says when something arrives without being asked.
  Result idleStart();
  // Waits up to `wait`; `arrived` when the folder has new messages.
  Result idleWait(std::chrono::milliseconds wait, bool &arrived);
  Result idleDone();
  bool idling() const;
  // Asks the server what changed (NOOP); `arrived` as for idleWait.
  Result poll(bool &arrived);

  // Says goodbye (LOGOUT) and closes.
  void close();
  void shutdown();

  // Folder names on the wire are modified UTF-7 (RFC 3501 5.1.3).
  static std::string encodeFolder(std::string_view utf8);
  static std::string decodeFolder(std::string_view wire);
  // A string as an IMAP quoted string, its CR and LF dropped: they would end
  // the command.
  static std::string quoted(std::string_view text);

private:
  struct Response {
    // The lines, each {n} literal followed by the marker "{n}" kept.
    std::string text;
    std::vector<std::string> literals;
  };

  bool readResponse(Response &response, std::chrono::milliseconds timeout);
  // Sends `line` tagged, and reads until its answer, keeping the untagged.
  bool command(const std::string &line, Response &done,
               std::vector<Response> *untagged = nullptr);
  void noteUntagged(const Response &response);
  Result answered(const Response &done, const std::string &doing);
  Result lost(const std::string &doing);
  Result authenticate();
  // AUTHENTICATE `mechanism` with its initial response: false when the
  // connection went. A challenge after the response (XOAUTH2's why) is
  // answered empty, so the server ends with its NO.
  bool sasl(const std::string &mechanism, const std::string &token,
            Response &done);
  bool capabilities();

  Settings _settings;
  PhTlsStream _stream;
  std::vector<std::string> _capabilities;
  uint32_t _tag = 0;
  std::string _idleTag;
  uint32_t _exists = 0;
  bool _arrived = false;
};
