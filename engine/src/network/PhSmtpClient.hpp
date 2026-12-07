#pragma once

#include "network/PhTlsStream.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <string>
#include <vector>

// How a mail server's connection is kept private.
enum class PhMailSecurity {
  // TLS from the start: SMTP on 465, IMAP on 993.
  Tls,
  // Plain, then STARTTLS before anything private: SMTP on 587.
  StartTls,
  // Never TLS: a test server on this machine (Mailpit, GreenMail).
  None,
};

// One SMTP session (RFC 5321) with a server: EHLO, STARTTLS, AUTH (PLAIN or
// LOGIN), then messages one after another on the same connection. Blocking,
// for the thread of whoever sends.
class PH_API PhSmtpClient {
public:
  struct Settings {
    std::string host;
    uint16_t port = 587;
    PhMailSecurity security = PhMailSecurity::StartTls;
    PhTlsStream::ClientTls tls;
    // No user: no AUTH (a relay that knows this machine).
    std::string user;
    std::string password;
    // OAuth2 (XOAUTH2) with this token instead of the password.
    std::string accessToken;
    std::chrono::milliseconds timeout{30000};
    // The name given in EHLO.
    std::string clientName = "localhost";
  };

  struct Result {
    bool ok = false;
    // The server's last reply code; 0 when it said nothing (no connection).
    int code = 0;
    std::string reply;
    // Why, for a person: the server's words or the connection's.
    std::string error;
    // Not taken for now (4xx, a lost connection): worth sending again.
    bool temporary = false;
    // The server refused the user name or the password (535 and its kin).
    bool authFailed = false;
    // Recipients the server refused while taking the rest.
    std::vector<std::string> refused;
  };

  PhSmtpClient();
  ~PhSmtpClient();

  // Connects, greets, secures and logs in. Sends need it open.
  Result open(const Settings &settings);
  bool isOpen() const;
  // `message` as phWriteMime wrote it (CRLF lines), from `from` to each of
  // `recipients`. A recipient the server refuses is listed in `refused` and
  // the rest still get it; refused by all, it fails.
  Result send(const std::string &from,
              const std::vector<std::string> &recipients,
              const std::string &message);
  // Says goodbye (QUIT) and closes.
  void close();
  // From another thread: stops what is waiting for the server.
  void shutdown();

  // Lines starting with '.' doubled and the message ended by "\r\n.\r\n":
  // what DATA carries (RFC 5321 4.5.2).
  static std::string dotStuffed(const std::string &message);

private:
  struct Reply {
    int code = 0;
    std::vector<std::string> lines; // the text after each code
    std::string text() const;
  };

  bool readReply(Reply &reply);
  bool command(const std::string &line, Reply &reply);
  Result failure(const Reply &reply, const std::string &doing);
  Result lost(const std::string &doing);
  bool hello(Reply &reply);
  Result authenticate();

  Settings _settings;
  PhTlsStream _stream;
  std::vector<std::string> _extensions; // EHLO's, upper case
};
