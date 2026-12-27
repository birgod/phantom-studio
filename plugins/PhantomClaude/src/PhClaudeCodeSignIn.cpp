#include "PhClaudeCodeSignIn.hpp"

#include <os/PhProcess.hpp>
#include <serialization/PhArchive.hpp>

#include <regex>

PhClaudeCodeSignIn::PhClaudeCodeSignIn(std::string program)
    : _program(std::move(program)) {}

PhAiSignIn::Status PhClaudeCodeSignIn::status(std::stop_token stop) {
  PhProcess proc;
  if (!proc.start(_program, {"auth", "status", "--json"}))
    return {false, "CLI not found"};
  const std::stop_callback ended(stop, [&proc] { proc.terminate(); });
  proc.closeStdin();
  // stderr arrives on the same pipe; the answer is the line that parses.
  Status status;
  bool answered = false;
  std::string line;
  while (proc.readLine(line)) {
    const PhArchive j = PhArchive::fromJson(line);
    if (!j.isObject())
      continue;
    answered = true;
    status.signedIn = j.value("loggedIn", false);
    status.detail = j.value("email", std::string());
  }
  // execvp failing in the child is exit code 127, not a failed start.
  if (proc.wait() == 127 && !answered)
    status.detail = "CLI not found";
  return status;
}

void PhClaudeCodeSignIn::signIn(const Prompts &prompts, std::stop_token stop) {
  auto proc = std::make_shared<PhProcess>();
  // The subscription login (claude.ai), in the person's own environment.
  if (!proc->start(_program, {"auth", "login", "--claudeai"}))
    return;
  {
    std::lock_guard lock(_mutex);
    _login = proc;
  }
  const std::stop_callback ended(stop, [&proc] { proc->terminate(); });
  static const std::regex url(R"(https?://\S+)");
  bool opened = false;
  std::string line;
  while (proc->readLine(line)) {
    std::smatch match;
    if (opened || !std::regex_search(line, match, url))
      continue;
    opened = true;
    if (prompts.openUrl)
      prompts.openUrl(match.str());
    // The browser shows a code to paste back.
    if (prompts.requestCode)
      prompts.requestCode();
  }
  proc->wait();
  std::lock_guard lock(_mutex);
  if (_login == proc)
    _login.reset();
}

void PhClaudeCodeSignIn::submitCode(const std::string &code) {
  std::lock_guard lock(_mutex);
  if (!_login)
    return;
  const auto begin = code.find_first_not_of(" \t\r\n");
  const auto end = code.find_last_not_of(" \t\r\n");
  _login->writeLine(begin == std::string::npos
                        ? std::string()
                        : code.substr(begin, end - begin + 1));
}
