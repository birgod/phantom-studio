#include "PhProcess.hpp"

#if defined(_WIN32)
#include <cstring>
#include <vector>
#include <windows.h>

namespace {
// Quote an argument per the Windows command-line (CommandLineToArgvW) rules.
std::string quoteArg(const std::string &s) {
  if (!s.empty() && s.find_first_of(" \t\n\v\"") == std::string::npos)
    return s;
  std::string r = "\"";
  for (auto it = s.begin();; ++it) {
    unsigned backslashes = 0;
    while (it != s.end() && *it == '\\') {
      ++it;
      ++backslashes;
    }
    if (it == s.end()) {
      r.append(backslashes * 2, '\\');
      break;
    } else if (*it == '"') {
      r.append(backslashes * 2 + 1, '\\');
      r += '"';
    } else {
      r.append(backslashes, '\\');
      r += *it;
    }
  }
  r += '"';
  return r;
}
} // namespace

struct PhProcess::Impl {
  HANDLE inWrite = nullptr; // write end of child's stdin
  HANDLE outRead = nullptr; // read end of child's stdout
  PROCESS_INFORMATION pi{};
  bool started = false;
  std::string buf;

  ~Impl() {
    if (inWrite)
      CloseHandle(inWrite);
    if (outRead)
      CloseHandle(outRead);
    if (started) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 2000);
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    }
  }
};

PhProcess::PhProcess() : _impl(std::make_unique<Impl>()) {}
PhProcess::~PhProcess() = default;

bool PhProcess::start(const std::string &program,
                      const std::vector<std::string> &args,
                      const std::vector<EnvVar> &envSet,
                      const std::vector<std::string> &envUnset) {
  if (_impl->started)
    return false;

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;

  HANDLE inRead = nullptr, inWrite = nullptr;
  HANDLE outRead = nullptr, outWrite = nullptr;
  if (!CreatePipe(&inRead, &inWrite, &sa, 0))
    return false;
  if (!CreatePipe(&outRead, &outWrite, &sa, 0)) {
    CloseHandle(inRead);
    CloseHandle(inWrite);
    return false;
  }
  // Parent-side handles must not be inherited by the child.
  SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);

  // Build the command line: program + quoted args.
  std::string cmd = quoteArg(program);
  for (const auto &a : args)
    cmd += " " + quoteArg(a);

  // Build the child environment from ours, applying unset then set.
  std::string envBlock;
  if (LPCH env = GetEnvironmentStringsA()) {
    for (LPCH e = env; *e; e += std::strlen(e) + 1) {
      bool drop = false;
      for (const auto &name : envUnset) {
        const size_t n = name.size();
        if (std::strncmp(e, name.c_str(), n) == 0 && e[n] == '=') {
          drop = true;
          break;
        }
      }
      if (!drop) {
        envBlock.append(e);
        envBlock.push_back('\0');
      }
    }
    FreeEnvironmentStringsA(env);
  }
  for (const auto &[k, v] : envSet) {
    envBlock.append(k + "=" + v);
    envBlock.push_back('\0');
  }
  envBlock.push_back('\0'); // double-null terminate

  STARTUPINFOA si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = inRead;
  si.hStdOutput = outWrite;
  si.hStdError = outWrite;

  std::vector<char> cmdMutable(cmd.begin(), cmd.end());
  cmdMutable.push_back('\0');

  const BOOL ok =
      CreateProcessA(nullptr, cmdMutable.data(), nullptr, nullptr, TRUE, 0,
                     envBlock.data(), nullptr, &si, &_impl->pi);
  // The child owns these ends now.
  CloseHandle(inRead);
  CloseHandle(outWrite);
  if (!ok) {
    CloseHandle(inWrite);
    CloseHandle(outRead);
    return false;
  }
  _impl->inWrite = inWrite;
  _impl->outRead = outRead;
  _impl->started = true;
  return true;
}

bool PhProcess::isRunning() const {
  if (!_impl->started)
    return false;
  return WaitForSingleObject(_impl->pi.hProcess, 0) == WAIT_TIMEOUT;
}

bool PhProcess::writeLine(const std::string &line) {
  if (!_impl->inWrite)
    return false;
  std::string data = line;
  data.push_back('\n');
  DWORD written = 0;
  size_t total = 0;
  while (total < data.size()) {
    if (!WriteFile(_impl->inWrite, data.data() + total,
                   static_cast<DWORD>(data.size() - total), &written,
                   nullptr) ||
        written == 0)
      return false;
    total += written;
  }
  return true;
}

bool PhProcess::readLine(std::string &out) {
  if (!_impl->outRead)
    return false;
  for (;;) {
    const size_t nl = _impl->buf.find('\n');
    if (nl != std::string::npos) {
      out = _impl->buf.substr(0, nl);
      _impl->buf.erase(0, nl + 1);
      return true;
    }
    char chunk[4096];
    DWORD n = 0;
    if (!ReadFile(_impl->outRead, chunk, sizeof(chunk), &n, nullptr) ||
        n == 0) {
      if (!_impl->buf.empty()) {
        out.swap(_impl->buf);
        _impl->buf.clear();
        return true;
      }
      return false;
    }
    _impl->buf.append(chunk, n);
  }
}

void PhProcess::closeStdin() {
  if (_impl->inWrite) {
    CloseHandle(_impl->inWrite);
    _impl->inWrite = nullptr;
  }
}

void PhProcess::terminate() {
  if (_impl->started)
    TerminateProcess(_impl->pi.hProcess, 0);
}

int PhProcess::wait() {
  if (!_impl->started)
    return -1;
  WaitForSingleObject(_impl->pi.hProcess, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(_impl->pi.hProcess, &code);
  return static_cast<int>(code);
}

#else
#include <csignal>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;

struct PhProcess::Impl {
  pid_t pid = -1;
  int inFd = -1;  // write end of child's stdin
  int outFd = -1; // read end of child's stdout
  std::string buf;

  ~Impl() {
    if (inFd >= 0)
      ::close(inFd);
    if (outFd >= 0)
      ::close(outFd);
    if (pid > 0) {
      ::kill(pid, SIGKILL);
      int status = 0;
      ::waitpid(pid, &status, 0);
    }
  }
};

PhProcess::PhProcess() : _impl(std::make_unique<Impl>()) {}
PhProcess::~PhProcess() = default;

bool PhProcess::start(const std::string &program,
                      const std::vector<std::string> &args,
                      const std::vector<EnvVar> &envSet,
                      const std::vector<std::string> &envUnset) {
  if (_impl->pid > 0)
    return false;

  int inPipe[2];
  int outPipe[2];
  if (::pipe(inPipe) != 0)
    return false;
  if (::pipe(outPipe) != 0) {
    ::close(inPipe[0]);
    ::close(inPipe[1]);
    return false;
  }

  // Build argv (child sees a copy via COW; storage must outlive the fork).
  std::vector<std::string> argvStore;
  argvStore.reserve(args.size() + 1);
  argvStore.push_back(program);
  for (const auto &a : args)
    argvStore.push_back(a);
  std::vector<char *> argv;
  for (auto &s : argvStore)
    argv.push_back(s.data());
  argv.push_back(nullptr);

  // Build the child environment from ours, applying unset then set.
  auto keep = [&](const char *entry) {
    for (const auto &name : envUnset) {
      const size_t n = name.size();
      if (std::strncmp(entry, name.c_str(), n) == 0 && entry[n] == '=')
        return false;
    }
    return true;
  };
  std::vector<std::string> envStore;
  for (char **e = environ; *e; ++e)
    if (keep(*e))
      envStore.push_back(*e);
  for (const auto &[k, v] : envSet)
    envStore.push_back(k + "=" + v);
  std::vector<char *> envp;
  for (auto &s : envStore)
    envp.push_back(s.data());
  envp.push_back(nullptr);

  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(inPipe[0]);
    ::close(inPipe[1]);
    ::close(outPipe[0]);
    ::close(outPipe[1]);
    return false;
  }

  if (pid == 0) {
    // Child.
    ::dup2(inPipe[0], STDIN_FILENO);
    ::dup2(outPipe[1], STDOUT_FILENO);
    ::dup2(outPipe[1], STDERR_FILENO);
    ::close(inPipe[0]);
    ::close(inPipe[1]);
    ::close(outPipe[0]);
    ::close(outPipe[1]);
    environ = envp.data(); // async-signal-safe pointer swap
    ::execvp(program.c_str(), argv.data());
    ::_exit(127); // exec failed
  }

  // Parent.
  ::close(inPipe[0]);
  ::close(outPipe[1]);
  _impl->pid = pid;
  _impl->inFd = inPipe[1];
  _impl->outFd = outPipe[0];
  return true;
}

bool PhProcess::isRunning() const {
  if (_impl->pid <= 0)
    return false;
  int status = 0;
  return ::waitpid(_impl->pid, &status, WNOHANG) == 0;
}

bool PhProcess::writeLine(const std::string &line) {
  if (_impl->inFd < 0)
    return false;
  std::string data = line;
  data.push_back('\n');
  size_t written = 0;
  while (written < data.size()) {
    const ssize_t n =
        ::write(_impl->inFd, data.data() + written, data.size() - written);
    if (n <= 0)
      return false;
    written += static_cast<size_t>(n);
  }
  return true;
}

bool PhProcess::readLine(std::string &out) {
  if (_impl->outFd < 0)
    return false;
  for (;;) {
    const size_t nl = _impl->buf.find('\n');
    if (nl != std::string::npos) {
      out = _impl->buf.substr(0, nl);
      _impl->buf.erase(0, nl + 1);
      return true;
    }
    char chunk[4096];
    const ssize_t n = ::read(_impl->outFd, chunk, sizeof(chunk));
    if (n > 0) {
      _impl->buf.append(chunk, static_cast<size_t>(n));
    } else if (n == 0) {
      if (!_impl->buf.empty()) {
        out.swap(_impl->buf);
        _impl->buf.clear();
        return true;
      }
      return false;
    } else {
      return false;
    }
  }
}

void PhProcess::closeStdin() {
  if (_impl->inFd >= 0) {
    ::close(_impl->inFd);
    _impl->inFd = -1;
  }
}

void PhProcess::terminate() {
  if (_impl->pid > 0)
    ::kill(_impl->pid, SIGTERM);
}

int PhProcess::wait() {
  if (_impl->pid <= 0)
    return -1;
  int status = 0;
  if (::waitpid(_impl->pid, &status, 0) < 0)
    return -1;
  _impl->pid = -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

#endif
