#pragma once

#include <ai/PhAiSignIn.hpp>

#include <memory>
#include <mutex>
#include <string>

class PhProcess;

// Claude Code's own login: `claude auth status` to probe, `claude auth login`
// for the browser flow, whose code is pasted back on its stdin.
class PhClaudeCodeSignIn : public PhAiSignIn {
public:
  explicit PhClaudeCodeSignIn(std::string program);

  Status status(std::stop_token stop) override;
  void signIn(const Prompts &prompts, std::stop_token stop) override;
  void submitCode(const std::string &code) override;

private:
  std::string _program;
  std::mutex _mutex; // guards _login
  std::shared_ptr<PhProcess> _login;
};
