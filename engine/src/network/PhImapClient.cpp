#include "network/PhImapClient.hpp"

#include "core/PhBase64.hpp"
#include "core/PhString.hpp"
#include "network/PhOAuth2.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <optional>

namespace {

// A response line, past which the server is not talking IMAP any more.
constexpr size_t kLongestLine = 1024 * 1024;
// What a literal is given at least to arrive: a large message on a slow link
// takes longer than one answer.
constexpr uint64_t kSlowestBytesPerSecond = 64 * 1024;

std::string upper(std::string_view text) {
  std::string out(text);
  for (auto &c : out)
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return out;
}

// The literal's length a line ends with ("... {123}" or "{123+}"), or -1.
int64_t literalAtEnd(std::string_view line) {
  if (line.empty() || line.back() != '}')
    return -1;
  const size_t open = line.rfind('{');
  if (open == std::string_view::npos)
    return -1;
  std::string_view digits = line.substr(open + 1, line.size() - open - 2);
  if (!digits.empty() && digits.back() == '+')
    digits.remove_suffix(1);
  if (digits.empty() || digits.size() > 12 ||
      !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; }))
    return -1;
  return std::stoll(std::string(digits));
}

// The number after the word `name` ("UID 42", "[UIDNEXT 7]"), or nullopt.
std::optional<uint64_t> numberAfter(std::string_view text,
                                    std::string_view name) {
  const std::string haystack = upper(text);
  size_t at = 0;
  while ((at = haystack.find(name, at)) != std::string::npos) {
    const bool startsWord =
        at == 0 || !std::isalnum(static_cast<unsigned char>(haystack[at - 1]));
    const size_t after = at + name.size();
    if (startsWord && after < haystack.size() && haystack[after] == ' ') {
      size_t end = after + 1;
      while (end < haystack.size() &&
             std::isdigit(static_cast<unsigned char>(haystack[end])))
        ++end;
      if (end > after + 1)
        return std::stoull(haystack.substr(after + 1, end - after - 1));
    }
    at = after;
  }
  return std::nullopt;
}

// UTF-8 to UTF-16 code units and back, for modified UTF-7.
std::u16string utf16Of(std::string_view utf8) {
  std::u16string out;
  for (size_t i = 0; i < utf8.size();) {
    const auto c = static_cast<unsigned char>(utf8[i]);
    uint32_t cp = 0xFFFD;
    size_t length = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 0x6 && i + 1 < utf8.size()) {
      cp = ((c & 0x1Fu) << 6) | (utf8[i + 1] & 0x3F);
      length = 2;
    } else if ((c >> 4) == 0xE && i + 2 < utf8.size()) {
      cp = ((c & 0x0Fu) << 12) | ((utf8[i + 1] & 0x3F) << 6) |
           (utf8[i + 2] & 0x3F);
      length = 3;
    } else if ((c >> 3) == 0x1E && i + 3 < utf8.size()) {
      cp = ((c & 0x07u) << 18) | ((utf8[i + 1] & 0x3F) << 12) |
           ((utf8[i + 2] & 0x3F) << 6) | (utf8[i + 3] & 0x3F);
      length = 4;
    }
    i += length;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    } else {
      out.push_back(static_cast<char16_t>(cp));
    }
  }
  return out;
}

void appendUtf8(std::string &out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

constexpr std::string_view kUtf7Alphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+,";

} // namespace

PhImapClient::PhImapClient() = default;
PhImapClient::~PhImapClient() { _stream.close(); }

std::string PhImapClient::quoted(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '\r' || c == '\n')
      continue;
    if (c == '"' || c == '\\')
      out.push_back('\\');
    out.push_back(c);
  }
  return out + "\"";
}

std::string PhImapClient::encodeFolder(std::string_view utf8) {
  std::string out;
  std::u16string run;
  const auto flush = [&] {
    if (run.empty())
      return;
    out.push_back('&');
    uint32_t bits = 0;
    int count = 0;
    for (const char16_t unit : run) {
      bits = (bits << 16) | unit;
      count += 16;
      while (count >= 6) {
        count -= 6;
        out.push_back(kUtf7Alphabet[(bits >> count) & 0x3F]);
      }
    }
    if (count > 0)
      out.push_back(kUtf7Alphabet[(bits << (6 - count)) & 0x3F]);
    out.push_back('-');
    run.clear();
  };
  for (const char16_t unit : utf16Of(utf8)) {
    if (unit >= 0x20 && unit <= 0x7E) {
      flush();
      out += unit == u'&' ? std::string("&-")
                          : std::string(1, static_cast<char>(unit));
    } else {
      run.push_back(unit);
    }
  }
  flush();
  return out;
}

std::string PhImapClient::decodeFolder(std::string_view wire) {
  std::string out;
  for (size_t i = 0; i < wire.size(); ++i) {
    if (wire[i] != '&') {
      out.push_back(wire[i]);
      continue;
    }
    const size_t end = wire.find('-', i + 1);
    if (end == std::string_view::npos) {
      out.append(wire.substr(i));
      break;
    }
    if (end == i + 1) {
      out.push_back('&');
      i = end;
      continue;
    }
    std::u16string units;
    uint32_t bits = 0;
    int count = 0;
    for (size_t j = i + 1; j < end; ++j) {
      const size_t value = kUtf7Alphabet.find(wire[j]);
      if (value == std::string_view::npos)
        break;
      bits = (bits << 6) | static_cast<uint32_t>(value);
      count += 6;
      if (count >= 16) {
        count -= 16;
        units.push_back(static_cast<char16_t>((bits >> count) & 0xFFFF));
      }
    }
    for (size_t k = 0; k < units.size(); ++k) {
      uint32_t cp = units[k];
      if (cp >= 0xD800 && cp < 0xDC00 && k + 1 < units.size() &&
          units[k + 1] >= 0xDC00 && units[k + 1] < 0xE000) {
        cp = 0x10000 + ((cp - 0xD800) << 10) + (units[k + 1] - 0xDC00);
        ++k;
      }
      appendUtf8(out, cp);
    }
    i = end;
  }
  return out;
}

bool PhImapClient::readResponse(Response &response,
                                std::chrono::milliseconds timeout) {
  response = {};
  std::string line;
  if (!_stream.readLine(line, timeout, kLongestLine))
    return false;
  response.text = line;
  for (int64_t size = literalAtEnd(line); size >= 0;
       size = literalAtEnd(line)) {
    std::string literal(static_cast<size_t>(size), '\0');
    const auto give = std::max<std::chrono::milliseconds>(
        _settings.timeout,
        std::chrono::milliseconds(static_cast<uint64_t>(size) * 1000 /
                                  kSlowestBytesPerSecond));
    if (size > 0 && !_stream.readExact(literal.data(), literal.size(), give))
      return false;
    response.literals.push_back(std::move(literal));
    if (!_stream.readLine(line, _settings.timeout, kLongestLine))
      return false;
    response.text += line;
  }
  return true;
}

void PhImapClient::noteUntagged(const Response &response) {
  const std::string text = upper(response.text);
  if (!text.starts_with("* "))
    return;
  // "* 12 EXISTS": the folder holds 12 now.
  const size_t space = text.find(' ', 2);
  if (space != std::string::npos &&
      std::isdigit(static_cast<unsigned char>(text[2]))) {
    const std::string word = text.substr(space + 1);
    const auto count =
        static_cast<uint32_t>(std::stoul(text.substr(2, space - 2)));
    if (word.starts_with("EXISTS")) {
      if (count > _exists)
        _arrived = true;
      _exists = count;
    } else if (word.starts_with("EXPUNGE") && _exists > 0) {
      --_exists;
    }
    return;
  }
  if (text.starts_with("* CAPABILITY ")) {
    _capabilities.clear();
    for (const auto word :
         PhString::split(std::string_view(text).substr(13), ' '))
      if (!word.empty())
        _capabilities.emplace_back(word);
  }
}

bool PhImapClient::command(const std::string &line, Response &done,
                           std::vector<Response> *untagged) {
  const std::string tag = std::format("A{}", ++_tag);
  if (!_stream.write(tag + " " + line + "\r\n", _settings.timeout))
    return false;
  Response response;
  while (readResponse(response, _settings.timeout)) {
    if (response.text.starts_with(tag + " ")) {
      done = std::move(response);
      done.text.erase(0, tag.size() + 1);
      // The capabilities some servers give with OK, after a login.
      if (const size_t at = upper(done.text).find("[CAPABILITY ");
          at != std::string::npos) {
        const size_t end = done.text.find(']', at);
        Response list;
        list.text = "* " + done.text.substr(at + 1, end - at - 1);
        noteUntagged(list);
      }
      return true;
    }
    noteUntagged(response);
    if (untagged)
      untagged->push_back(std::move(response));
  }
  return false;
}

PhImapClient::Result PhImapClient::answered(const Response &done,
                                            const std::string &doing) {
  Result result;
  const std::string text = upper(done.text);
  if (text.starts_with("OK")) {
    result.ok = true;
    return result;
  }
  // [UNAVAILABLE], [INUSE] and the like: the server's trouble, for now.
  result.temporary = text.find("[UNAVAILABLE]") != std::string::npos ||
                     text.find("[INUSE]") != std::string::npos ||
                     text.find("[LIMIT]") != std::string::npos;
  const size_t space = done.text.find(' ');
  const std::string words =
      space == std::string::npos ? done.text : done.text.substr(space + 1);
  result.error = std::format("{} refused {}: {}", _settings.host, doing, words);
  return result;
}

PhImapClient::Result PhImapClient::lost(const std::string &doing) {
  Result result;
  result.temporary = true;
  result.error =
      std::format("{} {}: {}", _settings.host, doing, _stream.error());
  _stream.close();
  return result;
}

bool PhImapClient::sasl(const std::string &mechanism, const std::string &token,
                        Response &done) {
  // With SASL-IR the response rides on the command; else it follows the
  // server's first "+".
  const bool inline_ = has("SASL-IR");
  const std::string tag = std::format("A{}", ++_tag);
  if (!_stream.write(tag + " AUTHENTICATE " + mechanism +
                         (inline_ ? " " + token : std::string()) + "\r\n",
                     _settings.timeout))
    return false;
  bool sent = inline_;
  Response response;
  while (readResponse(response, _settings.timeout)) {
    if (response.text.starts_with("+")) {
      if (!_stream.write((sent ? std::string() : token) + "\r\n",
                         _settings.timeout))
        return false;
      sent = true;
    } else if (response.text.starts_with(tag + " ")) {
      done = std::move(response);
      done.text.erase(0, tag.size() + 1);
      return true;
    } else {
      noteUntagged(response);
    }
  }
  return false;
}

bool PhImapClient::capabilities() {
  Response done;
  return command("CAPABILITY", done) && upper(done.text).starts_with("OK");
}

bool PhImapClient::has(std::string_view capability) const {
  return std::ranges::find(_capabilities, upper(capability)) !=
         _capabilities.end();
}

PhImapClient::Result PhImapClient::open(const Settings &settings) {
  close();
  _settings = settings;
  _capabilities.clear();
  _exists = 0;
  _arrived = false;
  _idleTag.clear();
  if (!_stream.connect(_settings.host, _settings.port, _settings.timeout))
    return lost(std::format("cannot be reached on port {}", _settings.port));
  if (_settings.security == PhMailSecurity::Tls &&
      !_stream.startClientTls(_settings.tls, _settings.timeout)) {
    Result result = lost("refused TLS");
    // A certificate is not trusted on the next try either.
    result.temporary = _stream.timedOut();
    return result;
  }
  Response greeting;
  if (!readResponse(greeting, _settings.timeout))
    return lost("did not greet");
  const std::string said = upper(greeting.text);
  if (said.starts_with("* BYE")) {
    Result result;
    result.temporary = true;
    result.error = std::format("{} turned the connection away: {}",
                               _settings.host, greeting.text.substr(2));
    _stream.close();
    return result;
  }
  if (!said.starts_with("* OK") && !said.starts_with("* PREAUTH"))
    return lost("does not speak IMAP here");
  if (const size_t at = said.find("[CAPABILITY "); at != std::string::npos) {
    Response list;
    list.text =
        "* " + greeting.text.substr(at + 1, said.find(']', at) - at - 1);
    noteUntagged(list);
  }
  if (_capabilities.empty() && !capabilities())
    return lost("did not say what it can do");

  if (_settings.security == PhMailSecurity::StartTls) {
    if (!has("STARTTLS")) {
      Result result;
      result.error = std::format(
          "{} does not offer STARTTLS: choose Tls (port 993) or check the "
          "port.",
          _settings.host);
      _stream.close();
      return result;
    }
    Response done;
    if (!command("STARTTLS", done))
      return lost("did not answer STARTTLS");
    if (const Result result = answered(done, "STARTTLS"); !result.ok) {
      _stream.close();
      return result;
    }
    if (!_stream.startClientTls(_settings.tls, _settings.timeout)) {
      Result result = lost("refused TLS");
      result.temporary = _stream.timedOut();
      return result;
    }
    // What it said before TLS is not trusted after it.
    _capabilities.clear();
    if (!capabilities())
      return lost("did not say what it can do");
  }

  if (!_settings.user.empty() && !said.starts_with("* PREAUTH")) {
    Result result = authenticate();
    if (!result.ok) {
      _stream.close();
      return result;
    }
  }
  Result result;
  result.ok = true;
  return result;
}

PhImapClient::Result PhImapClient::authenticate() {
  Response done;
  const auto refused = [&](const std::string &doing) {
    Result result = answered(done, doing);
    result.authFailed = !result.temporary;
    return result;
  };
  if (!_settings.accessToken.empty()) {
    if (!has("AUTH=XOAUTH2")) {
      Result result;
      result.error =
          std::format("{} takes no OAuth2 login here.", _settings.host);
      return result;
    }
    if (!sasl("XOAUTH2", phXOAuth2(_settings.user, _settings.accessToken),
              done))
      return lost("did not answer the login");
  } else if (has("AUTH=PLAIN")) {
    if (!sasl("PLAIN",
              phBase64Encode(std::string(1, '\0') + _settings.user +
                             std::string(1, '\0') + _settings.password),
              done))
      return lost("did not answer the login");
  } else if (has("LOGINDISABLED")) {
    Result result;
    result.error =
        std::format("{} takes no login this knows here{}.", _settings.host,
                    _settings.security == PhMailSecurity::None
                        ? ": most servers take one only over TLS"
                        : "");
    return result;
  } else {
    if (!command("LOGIN " + quoted(_settings.user) + " " +
                     quoted(_settings.password),
                 done))
      return lost("did not answer the login");
  }
  if (!upper(done.text).starts_with("OK"))
    return refused("the login");
  // The capabilities may change once logged in (MOVE, IDLE).
  if (upper(done.text).find("[CAPABILITY ") == std::string::npos) {
    _capabilities.clear();
    if (!capabilities())
      return lost("did not say what it can do");
  }
  Result result;
  result.ok = true;
  return result;
}

bool PhImapClient::isOpen() const { return _stream.isOpen(); }

PhImapClient::Result PhImapClient::select(const std::string &folder,
                                          Folder &out) {
  out = {};
  Response done;
  std::vector<Response> untagged;
  _exists = 0;
  if (!command("SELECT " + quoted(encodeFolder(folder)), done, &untagged))
    return lost("went away");
  Result result = answered(done, "to open the folder '" + folder + "'");
  if (!result.ok)
    return result;
  for (const auto &response : untagged) {
    if (const auto value = numberAfter(response.text, "UIDVALIDITY"))
      out.uidValidity = static_cast<uint32_t>(*value);
    if (const auto value = numberAfter(response.text, "UIDNEXT"))
      out.uidNext = static_cast<uint32_t>(*value);
  }
  out.exists = _exists;
  _arrived = false;
  return result;
}

PhImapClient::Result PhImapClient::search(const std::string &criteria,
                                          std::vector<uint32_t> &uids) {
  uids.clear();
  Response done;
  std::vector<Response> untagged;
  if (!command("UID SEARCH " + criteria, done, &untagged))
    return lost("went away");
  Result result = answered(done, "the search");
  if (!result.ok)
    return result;
  for (const auto &response : untagged) {
    if (!upper(response.text).starts_with("* SEARCH"))
      continue;
    for (const auto word :
         PhString::split(std::string_view(response.text).substr(8), ' '))
      if (!word.empty() && std::ranges::all_of(word, [](char c) {
            return c >= '0' && c <= '9';
          }))
        uids.push_back(static_cast<uint32_t>(std::stoul(std::string(word))));
  }
  std::ranges::sort(uids);
  return result;
}

PhImapClient::Result PhImapClient::fetch(uint32_t uid, uint64_t maxSize,
                                         Fetched &out) {
  out = {};
  Response done;
  std::vector<Response> untagged;
  // The FETCH answer that is about `uid`: others (flags changed by someone
  // else) may come along.
  const auto about = [&](const Response &response) {
    return upper(response.text).find(" FETCH ") != std::string::npos &&
           numberAfter(response.text, "UID") == uid;
  };
  if (!command(std::format("UID FETCH {} (UID RFC822.SIZE)", uid), done,
               &untagged))
    return lost("went away");
  Result result = answered(done, "to say how large a message is");
  if (!result.ok)
    return result;
  const auto sized = std::ranges::find_if(untagged, about);
  if (sized == untagged.end())
    return result; // gone meanwhile
  out.size = numberAfter(sized->text, "RFC822.SIZE").value_or(0);
  out.whole = out.size <= maxSize;

  untagged.clear();
  if (!command(std::format("UID FETCH {} (UID BODY.PEEK[{}])", uid,
                           out.whole ? "" : "HEADER"),
               done, &untagged))
    return lost("went away");
  result = answered(done, "to give a message");
  if (!result.ok)
    return result;
  const auto body = std::ranges::find_if(untagged, about);
  if (body == untagged.end())
    return result;
  if (!body->literals.empty()) {
    out.raw = body->literals.front();
  } else if (const size_t open = body->text.find("] \"");
             open != std::string::npos) {
    // A short one as a quoted string.
    const size_t close = body->text.rfind('"');
    if (close > open + 2)
      out.raw = body->text.substr(open + 3, close - open - 3);
  }
  out.uid = uid;
  return result;
}

PhImapClient::Result PhImapClient::markSeen(uint32_t uid) {
  Response done;
  if (!command(std::format("UID STORE {} +FLAGS.SILENT (\\Seen)", uid), done))
    return lost("went away");
  return answered(done, "to mark a message seen");
}

PhImapClient::Result PhImapClient::move(uint32_t uid,
                                        const std::string &folder) {
  const std::string name = quoted(encodeFolder(folder));
  Response done;
  const bool moves = has("MOVE");
  const std::string verb = moves ? "MOVE" : "COPY";
  const auto put = [&] {
    return command(std::format("UID {} {} {}", verb, uid, name), done);
  };
  if (!put())
    return lost("went away");
  // [TRYCREATE]: the folder is not there yet.
  if (upper(done.text).find("[TRYCREATE]") != std::string::npos) {
    Response created;
    if (!command("CREATE " + name, created))
      return lost("went away");
    if (const Result result =
            answered(created, "to make the folder '" + folder + "'");
        !result.ok)
      return result;
    if (!put())
      return lost("went away");
  }
  Result result = answered(done, "to move a message to '" + folder + "'");
  if (!result.ok || moves)
    return result;
  if (!command(std::format("UID STORE {} +FLAGS.SILENT (\\Deleted)", uid),
               done))
    return lost("went away");
  if (result = answered(done, "to take a message away"); !result.ok)
    return result;
  // Without UIDPLUS, EXPUNGE takes every message marked deleted.
  if (!command(has("UIDPLUS") ? std::format("UID EXPUNGE {}", uid)
                              : std::string("EXPUNGE"),
               done))
    return lost("went away");
  return answered(done, "to take a message away");
}

PhImapClient::Result PhImapClient::idleStart() {
  Result result;
  _idleTag = std::format("A{}", ++_tag);
  if (!_stream.write(_idleTag + " IDLE\r\n", _settings.timeout))
    return lost("went away");
  Response response;
  while (readResponse(response, _settings.timeout)) {
    if (response.text.starts_with("+")) {
      result.ok = true;
      return result;
    }
    if (response.text.starts_with(_idleTag + " ")) {
      response.text.erase(0, _idleTag.size() + 1);
      _idleTag.clear();
      return answered(response, "to wait (IDLE)");
    }
    noteUntagged(response);
  }
  _idleTag.clear();
  return lost("did not answer IDLE");
}

PhImapClient::Result PhImapClient::idleWait(std::chrono::milliseconds wait,
                                            bool &arrived) {
  Result result;
  Response response;
  if (readResponse(response, wait)) {
    if (!_idleTag.empty() && response.text.starts_with(_idleTag + " ")) {
      // The server ended the wait itself.
      _idleTag.clear();
    } else {
      noteUntagged(response);
      if (upper(response.text).starts_with("* BYE"))
        return lost("closed the connection");
    }
  } else if (!_stream.timedOut()) {
    return lost("went away");
  }
  arrived = _arrived;
  _arrived = false;
  result.ok = true;
  return result;
}

PhImapClient::Result PhImapClient::idleDone() {
  Result result;
  if (_idleTag.empty()) {
    result.ok = true;
    return result;
  }
  const std::string tag = std::move(_idleTag);
  _idleTag.clear();
  if (!_stream.write("DONE\r\n", _settings.timeout))
    return lost("went away");
  Response response;
  while (readResponse(response, _settings.timeout)) {
    if (response.text.starts_with(tag + " ")) {
      response.text.erase(0, tag.size() + 1);
      return answered(response, "to stop waiting (IDLE)");
    }
    noteUntagged(response);
  }
  return lost("did not stop waiting");
}

bool PhImapClient::idling() const { return !_idleTag.empty(); }

PhImapClient::Result PhImapClient::poll(bool &arrived) {
  Response done;
  if (!command("NOOP", done))
    return lost("went away");
  arrived = _arrived;
  _arrived = false;
  return answered(done, "NOOP");
}

void PhImapClient::close() {
  if (_stream.isOpen()) {
    const auto timeout = _settings.timeout;
    _settings.timeout = std::chrono::seconds(2);
    if (idling())
      idleDone();
    Response ignored;
    command("LOGOUT", ignored);
    _settings.timeout = timeout;
  }
  _stream.close();
  _idleTag.clear();
}

void PhImapClient::shutdown() { _stream.shutdown(); }
