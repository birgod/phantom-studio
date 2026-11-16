#include "script/PhLspTransport.hpp"

#include <core/PhLog.hpp>

#include <charconv>

namespace {

// "content-length" -> 12345, case-insensitively as the spec requires.
bool parseContentLength(const std::string &header, size_t &length) {
  const size_t colon = header.find(':');
  if (colon == std::string::npos)
    return false;

  std::string name = header.substr(0, colon);
  for (char &c : name)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (name != "content-length")
    return false;

  size_t start = colon + 1;
  while (start < header.size() &&
         std::isspace(static_cast<unsigned char>(header[start])))
    ++start;
  size_t end = header.size();
  while (end > start &&
         std::isspace(static_cast<unsigned char>(header[end - 1])))
    --end;

  const auto result =
      std::from_chars(header.data() + start, header.data() + end, length);
  return result.ec == std::errc();
}

} // namespace

PhLspTransport::PhLspTransport() : _process(std::make_unique<PhProcess>()) {}

PhLspTransport::~PhLspTransport() { close(); }

bool PhLspTransport::start(const std::string &program,
                           const std::vector<std::string> &args,
                           const std::string &workingDirectory) {
  return _process->start(program, args, {}, {}, workingDirectory);
}

bool PhLspTransport::isRunning() const { return _process->isRunning(); }

std::string PhLspTransport::lastStrayOutput() const {
  std::lock_guard lock(_strayMutex);
  return _strayOutput;
}

bool PhLspTransport::send(const std::string &message) {
  // writeLine appends a newline, which would corrupt the framing, so the
  // header and body go out as one write.
  const std::string framed =
      "Content-Length: " + std::to_string(message.size()) + "\r\n\r\n" +
      message;
  return _process->write(framed);
}

bool PhLspTransport::receive(std::string &message) {
  size_t length = 0;
  bool haveLength = false;

  // Headers, one per line, terminated by an empty one.
  for (;;) {
    std::string line;
    if (!_process->readLine(line))
      return false;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      break;
    size_t parsed = 0;
    if (parseContentLength(line, parsed)) {
      length = parsed;
      haveLength = true;
    } else if (line.rfind("Content-", 0) != 0) {
      std::lock_guard lock(_strayMutex);
      _strayOutput = line;
    }
  }

  if (!haveLength) {
    PH_LOG_ERROR("Language server sent a message with no Content-Length");
    return false;
  }
  return _process->readExactly(message, length);
}

void PhLspTransport::close() {
  if (_process && _process->isRunning()) {
    _process->closeStdin();
    _process->terminate();
    _process->wait();
  }
}
