#include "network/PhSmtpClient.hpp"

#include "core/PhBase64.hpp"
#include "core/PhString.hpp"
#include "network/PhOAuth2.hpp"

#include <algorithm>
#include <format>

namespace {

// The answer to the end of a message may wait on the server's checks
// (RFC 5321 4.5.3.2 allows it ten minutes).
constexpr std::chrono::minutes kLongestDataWait{2};

std::string joined(const std::vector<std::string> &items) {
  std::string out;
  for (const auto &item : items)
    out += (out.empty() ? "" : ", ") + item;
  return out;
}

// A value that goes on a command line: CR and LF would end the command and
// start one of the sender's choosing.
std::string oneLine(std::string_view value) {
  std::string out;
  for (const char c : value)
    if (c != '\r' && c != '\n')
      out.push_back(c);
  return out;
}

} // namespace

std::string PhSmtpClient::Reply::text() const {
  std::string out;
  for (const auto &line : lines) {
    if (!out.empty())
      out += ' ';
    out += line;
  }
  return out;
}

PhSmtpClient::PhSmtpClient() = default;
PhSmtpClient::~PhSmtpClient() { _stream.close(); }

bool PhSmtpClient::readReply(Reply &reply) {
  reply = {};
  std::string line;
  while (true) {
    if (!_stream.readLine(line, _settings.timeout))
      return false;
    if (line.size() < 3 ||
        !std::all_of(line.begin(), line.begin() + 3,
                     [](char c) { return c >= '0' && c <= '9'; }))
      return false;
    reply.code = std::stoi(line.substr(0, 3));
    reply.lines.push_back(line.size() > 4 ? line.substr(4) : std::string());
    if (line.size() == 3 || line[3] != '-')
      return true;
  }
}

bool PhSmtpClient::command(const std::string &line, Reply &reply) {
  return _stream.write(line + "\r\n", _settings.timeout) && readReply(reply);
}

PhSmtpClient::Result PhSmtpClient::failure(const Reply &reply,
                                           const std::string &doing) {
  Result result;
  result.code = reply.code;
  result.reply = reply.text();
  result.temporary = reply.code >= 400 && reply.code < 500;
  result.error = std::format("{} answered {} to {}: {}", _settings.host,
                             reply.code, doing, result.reply);
  // 421: the server is closing the connection.
  if (reply.code == 421)
    _stream.close();
  return result;
}

PhSmtpClient::Result PhSmtpClient::lost(const std::string &doing) {
  Result result;
  result.temporary = true;
  result.error =
      std::format("{} {}: {}", _settings.host, doing, _stream.error());
  _stream.close();
  return result;
}

bool PhSmtpClient::hello(Reply &reply) {
  _extensions.clear();
  if (!command("EHLO " + oneLine(_settings.clientName), reply))
    return false;
  if (reply.code == 250) {
    for (size_t i = 1; i < reply.lines.size(); ++i) {
      _extensions.push_back(PhString::toUpper(reply.lines[i]));
    }
    return true;
  }
  // A server from before ESMTP knows HELO only.
  return command("HELO " + oneLine(_settings.clientName), reply);
}

PhSmtpClient::Result PhSmtpClient::open(const Settings &settings) {
  close();
  _settings = settings;
  Reply reply;
  if (!_stream.connect(_settings.host, _settings.port, _settings.timeout))
    return lost(std::format("cannot be reached on port {}", _settings.port));
  if (_settings.security == PhMailSecurity::Tls &&
      !_stream.startClientTls(_settings.tls, _settings.timeout)) {
    Result result = lost("refused TLS");
    // A certificate is not trusted on the next try either.
    result.temporary = _stream.timedOut();
    return result;
  }
  if (!readReply(reply))
    return lost("did not greet");
  if (reply.code != 220)
    return failure(reply, "the connection");
  if (!hello(reply))
    return lost("did not answer EHLO");
  if (reply.code != 250)
    return failure(reply, "EHLO");

  if (_settings.security == PhMailSecurity::StartTls) {
    if (std::ranges::find(_extensions, "STARTTLS") == _extensions.end()) {
      Result result;
      result.error = std::format(
          "{} does not offer STARTTLS: choose Tls (port 465) or check the "
          "port.",
          _settings.host);
      _stream.close();
      return result;
    }
    if (!command("STARTTLS", reply))
      return lost("did not answer STARTTLS");
    if (reply.code != 220)
      return failure(reply, "STARTTLS");
    if (!_stream.startClientTls(_settings.tls, _settings.timeout)) {
      Result result = lost("refused TLS");
      result.temporary = _stream.timedOut();
      return result;
    }
    // What the server offers may change once it is private (AUTH).
    if (!hello(reply))
      return lost("did not answer EHLO");
    if (reply.code != 250)
      return failure(reply, "EHLO");
  }

  if (!_settings.user.empty()) {
    Result result = authenticate();
    if (!result.ok) {
      close();
      return result;
    }
  }
  Result result;
  result.ok = true;
  result.code = reply.code;
  return result;
}

PhSmtpClient::Result PhSmtpClient::authenticate() {
  std::vector<std::string> mechanisms;
  for (const auto &extension : _extensions) {
    if (!extension.starts_with("AUTH ") && !extension.starts_with("AUTH="))
      continue;
    for (const auto word :
         PhString::split(std::string_view(extension).substr(5), ' '))
      if (!word.empty())
        mechanisms.emplace_back(word);
  }
  const auto offers = [&](std::string_view mechanism) {
    return std::ranges::find(mechanisms, mechanism) != mechanisms.end();
  };

  Reply reply;
  const auto refused = [&](const std::string &doing) {
    Result result = failure(reply, doing);
    // 535 refuses the user or the password; 534 wants another kind of
    // password (Gmail's app passwords); 530 a login it cannot take as asked.
    result.authFailed = reply.code == 535 || reply.code == 534 ||
                        reply.code == 530 || reply.code == 538;
    result.temporary = result.temporary && !result.authFailed;
    return result;
  };
  if (!_settings.accessToken.empty()) {
    if (!offers("XOAUTH2")) {
      Result result;
      result.error = std::format(
          "{} takes no OAuth2 login (it offers {}).", _settings.host,
          mechanisms.empty() ? std::string("none") : joined(mechanisms));
      return result;
    }
    if (!command("AUTH XOAUTH2 " +
                     phXOAuth2(_settings.user, _settings.accessToken),
                 reply))
      return lost("did not answer the login");
    // A refusal comes first as a challenge holding why; an empty line ends
    // it with the 535.
    if (reply.code == 334 && !command("", reply))
      return lost("did not answer the login");
    if (reply.code != 235)
      return refused("the login");
  } else if (offers("PLAIN")) {
    const std::string token =
        phBase64Encode(std::string(1, '\0') + _settings.user +
                       std::string(1, '\0') + _settings.password);
    if (!command("AUTH PLAIN " + token, reply))
      return lost("did not answer the login");
    if (reply.code != 235)
      return refused("the login");
  } else if (offers("LOGIN")) {
    if (!command("AUTH LOGIN", reply))
      return lost("did not answer the login");
    if (reply.code != 334)
      return refused("the login");
    if (!command(phBase64Encode(_settings.user), reply))
      return lost("did not answer the login");
    if (reply.code != 334)
      return refused("the user name");
    if (!command(phBase64Encode(_settings.password), reply))
      return lost("did not answer the login");
    if (reply.code != 235)
      return refused("the password");
  } else {
    Result result;
    result.error =
        mechanisms.empty()
            ? std::format("{} does not take a login here (no AUTH){}.",
                          _settings.host,
                          _settings.security == PhMailSecurity::None
                              ? ": most servers take one only over TLS"
                              : "")
            : std::format("{} takes no login this knows (it offers {}).",
                          _settings.host, joined(mechanisms));
    return result;
  }
  Result result;
  result.ok = true;
  result.code = reply.code;
  return result;
}

bool PhSmtpClient::isOpen() const { return _stream.isOpen(); }

PhSmtpClient::Result
PhSmtpClient::send(const std::string &from,
                   const std::vector<std::string> &recipients,
                   const std::string &message) {
  if (!isOpen()) {
    Result result;
    result.temporary = true;
    result.error = "Not connected.";
    return result;
  }
  Reply reply;
  // After a refusal in the middle, the server forgets the message.
  const auto abandon = [&](Result result) {
    if (isOpen()) {
      Reply ignored;
      if (!command("RSET", ignored))
        _stream.close();
    }
    return result;
  };

  if (!command("MAIL FROM:<" + oneLine(from) + ">", reply))
    return lost("went away");
  if (reply.code != 250)
    return abandon(failure(reply, "the sender <" + from + ">"));

  std::vector<std::string> refused;
  Reply lastRefusal;
  bool someLater = false;
  for (const auto &recipient : recipients) {
    if (!command("RCPT TO:<" + oneLine(recipient) + ">", reply))
      return lost("went away");
    if (reply.code == 250 || reply.code == 251)
      continue;
    if (reply.code == 421)
      return failure(reply, "the recipient <" + recipient + ">");
    refused.push_back(recipient);
    lastRefusal = reply;
    someLater = someLater || (reply.code >= 400 && reply.code < 500);
  }
  if (refused.size() == recipients.size()) {
    Result result =
        failure(lastRefusal, recipients.size() == 1
                                 ? "the recipient <" + recipients.front() + ">"
                                 : "every recipient");
    result.temporary = someLater;
    result.refused = std::move(refused);
    return abandon(std::move(result));
  }

  if (!command("DATA", reply))
    return lost("went away");
  if (reply.code != 354)
    return abandon(failure(reply, "DATA"));
  const auto timeout = _settings.timeout;
  _settings.timeout =
      std::max<std::chrono::milliseconds>(timeout, kLongestDataWait);
  const bool written = _stream.write(dotStuffed(message), _settings.timeout);
  const bool answered = written && readReply(reply);
  _settings.timeout = timeout;
  if (!answered)
    return lost("went away while the message was sent");
  if (reply.code != 250)
    return failure(reply, "the message");

  Result result;
  result.ok = true;
  result.code = reply.code;
  result.reply = reply.text();
  result.refused = std::move(refused);
  if (!result.refused.empty())
    result.error = std::format("{} refused {}: {}", _settings.host,
                               joined(result.refused), lastRefusal.text());
  return result;
}

void PhSmtpClient::close() {
  if (_stream.isOpen()) {
    Reply ignored;
    const auto timeout = _settings.timeout;
    _settings.timeout = std::chrono::seconds(2);
    command("QUIT", ignored);
    _settings.timeout = timeout;
  }
  _stream.close();
  _extensions.clear();
}

void PhSmtpClient::shutdown() { _stream.shutdown(); }

std::string PhSmtpClient::dotStuffed(const std::string &message) {
  std::string out;
  out.reserve(message.size() + message.size() / 64 + 8);
  bool lineStart = true;
  for (size_t i = 0; i < message.size(); ++i) {
    const char c = message[i];
    // Every line ends in CRLF: a bare LF or CR could end the message early
    // at a server that takes them as line ends ("SMTP smuggling").
    if (c == '\r' || c == '\n') {
      out += "\r\n";
      if (c == '\r' && i + 1 < message.size() && message[i + 1] == '\n')
        ++i;
      lineStart = true;
      continue;
    }
    if (lineStart && c == '.')
      out.push_back('.');
    out.push_back(c);
    lineStart = false;
  }
  if (!lineStart)
    out += "\r\n";
  out += ".\r\n";
  return out;
}
