#include "os/PhProcess.hpp"

#include "os/PhBrokenPipe.hpp"
#include "os/PhEnvironment.hpp"
#include "os/PhFilePath.hpp"

#include <filesystem>
#include <sstream>
#include <string>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace {
bool isProgram(const std::filesystem::path &path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec))
    return false;
#if defined(_WIN32)
  return true;
#else
  return access(path.c_str(), X_OK) == 0;
#endif
}

// The first whole line of what has been read so far, taken out of it without
// its terminator -- "\n", or the "\r\n" Windows tools end lines with. Left in,
// the '\r' was part of every line a caller saw, and anything that looked at a
// line's last character (a "[project]" suffix, an appended log) got it wrong.
bool takeLine(std::string &buffer, std::string &out) {
  const size_t nl = buffer.find('\n');
  if (nl == std::string::npos)
    return false;
  const size_t end = nl > 0 && buffer[nl - 1] == '\r' ? nl - 1 : nl;
  out = buffer.substr(0, end);
  buffer.erase(0, nl + 1);
  return true;
}
} // namespace

std::string PhProcess::findProgram(const std::string &name,
                                   const std::string &built) {
  if (!built.empty() && isProgram(built))
    return built;
#if defined(_WIN32)
  constexpr char kSeparator = ';';
  const std::string file = name + ".exe";
#else
  constexpr char kSeparator = ':';
  const std::string &file = name;
#endif
  std::istringstream folders(PhEnvironment::get("PATH").value_or(""));
  for (std::string folder; std::getline(folders, folder, kSeparator);)
    if (const auto path = std::filesystem::path(folder) / file;
        !folder.empty() && isProgram(path))
      return path.string();
  return name;
}

std::string PhProcess::siblingProgram(const std::string &name) {
#if defined(_WIN32)
  return PhFilePath::toUtf8(PhFilePath::exeRoot() / (name + ".exe"));
#else
  const std::filesystem::path beside = PhFilePath::exeRoot() / name;
#if defined(__APPLE__)
  // In the application's bundle exe:// is Resources, and programs are next to
  // that (cmake/PhInstall.cmake).
  std::error_code error;
  const std::filesystem::path bundled =
      (PhFilePath::exeRoot() / ".." / "MacOS" / name).lexically_normal();
  if (!std::filesystem::exists(beside, error) &&
      std::filesystem::exists(bundled, error))
    return PhFilePath::toUtf8(bundled);
#endif
  return PhFilePath::toUtf8(beside);
#endif
}

std::string PhProcess::currentProgram() {
#if defined(_WIN32)
  std::wstring path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                            static_cast<DWORD>(path.size()));
    if (length < path.size()) {
      path.resize(length);
      return PhFilePath::toUtf8(std::filesystem::path(path));
    }
    path.resize(path.size() * 2);
  }
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string path(size, '\0');
  if (_NSGetExecutablePath(path.data(), &size) != 0)
    return {};
  return path.c_str();
#else
  std::error_code error;
  return PhFilePath::toUtf8(
      std::filesystem::read_symlink("/proc/self/exe", error));
#endif
}

std::string PhProcess::run(const std::string &program,
                           const std::vector<std::string> &args,
                           const std::vector<EnvVar> &envSet,
                           std::string *said) {
  PhProcess process;
  if (!process.start(program, args, envSet))
    return program + " did not start";
  process.closeStdin();
  std::string all;
  for (std::string line; process.readLine(line);)
    if (!line.empty())
      all += (all.empty() ? "" : " ") + line;
  const int code = process.wait();
  if (said)
    *said = all;
  if (code == 0)
    return {};
  return all.empty() ? program + " ended with " + std::to_string(code) : all;
}

bool PhProcess::writeLine(const std::string &line) {
  return write(line + "\n");
}

#if defined(_WIN32)
#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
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

// What interrupt() sets in the process `pid` and listenForInterrupt() waits on
// there: per session, as the console's own stop events are.
std::wstring interruptEventName(DWORD pid) {
  return L"Local\\PhProcess.interrupt." + std::to_wstring(pid);
}

void (*g_interruptHandler)() = nullptr;

VOID CALLBACK onInterrupt(PVOID, BOOLEAN) {
  if (g_interruptHandler)
    g_interruptHandler();
}
} // namespace

struct PhProcess::Impl {
  HANDLE inWrite = nullptr; // write end of child's stdin
  HANDLE outRead = nullptr; // read end of child's stdout
  PROCESS_INFORMATION pi{};
  bool group = false;
  HANDLE job = nullptr; // the group (setProcessGroup), killed when closed
  bool started = false;
  bool finished = false;
  int exitCode = -1;
  std::string buf;

  ~Impl() {
    if (inWrite)
      CloseHandle(inWrite);
    if (outRead)
      CloseHandle(outRead);
    if (job) {
      TerminateJobObject(job, 1);
      CloseHandle(job);
    }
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

void PhProcess::setProcessGroup(bool enabled) { _impl->group = enabled; }

bool PhProcess::start(const std::string &program,
                      const std::vector<std::string> &args,
                      const std::vector<EnvVar> &envSet,
                      const std::vector<std::string> &envUnset,
                      const std::string &workingDirectory) {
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
      // A name that is set goes from the inherited ones too: two entries for
      // one name and the child reads the first.
      bool drop = false;
      auto named = [e](const std::string &name) {
        const size_t n = name.size();
        return _strnicmp(e, name.c_str(), n) == 0 && e[n] == '=';
      };
      for (const auto &name : envUnset)
        drop = drop || named(name);
      for (const auto &[name, value] : envSet)
        drop = drop || named(name);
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

  STARTUPINFOEXA si{};
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = inRead;
  si.StartupInfo.hStdOutput = outWrite;
  si.StartupInfo.hStdError = outWrite;

  // These two and no other. Told only to inherit, a child gets every
  // inheritable handle there is at that moment: a file another thread is
  // writing, which then stays open -- and closed to others -- for as long as
  // the child runs, or the pipe of a child started beside it, whose end is
  // then not seen.
  HANDLE inherited[] = {inRead, outWrite};
  SIZE_T attributesSize = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attributesSize);
  std::vector<char> attributes(attributesSize);
  si.lpAttributeList =
      reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
  const bool listed = InitializeProcThreadAttributeList(si.lpAttributeList, 1,
                                                        0, &attributesSize);
  const bool ready =
      listed && UpdateProcThreadAttribute(
                    si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                    inherited, sizeof(inherited), nullptr, nullptr);

  std::vector<char> cmdMutable(cmd.begin(), cmd.end());
  cmdMutable.push_back('\0');

  // No console window: the child's input and output are the pipes above. A
  // console program started from the editor -- which has no console of its
  // own -- would otherwise get a fresh one, flashing up on every launch.
  // A group starts suspended, so the child is in its job before it can start
  // anything that would escape it.
  const DWORD flags = CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
                      (_impl->group ? CREATE_SUSPENDED : DWORD{0});
  const bool ok = ready && CreateProcessA(nullptr, cmdMutable.data(), nullptr,
                                          nullptr, TRUE, flags, envBlock.data(),
                                          workingDirectory.empty()
                                              ? nullptr
                                              : workingDirectory.c_str(),
                                          &si.StartupInfo, &_impl->pi);
  if (listed)
    DeleteProcThreadAttributeList(si.lpAttributeList);
  // The child owns these ends now.
  CloseHandle(inRead);
  CloseHandle(outWrite);
  if (!ok) {
    CloseHandle(inWrite);
    CloseHandle(outRead);
    return false;
  }
  if (_impl->group) {
    // Kill-on-close: closing the last handle -- ours, which this process
    // dropping for any reason also does -- ends everything in it.
    HANDLE job = CreateJobObjectA(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job &&
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                sizeof(limits)) &&
        AssignProcessToJobObject(job, _impl->pi.hProcess)) {
      _impl->job = job;
    } else if (job) {
      CloseHandle(job); // the child alone, then
    }
    ResumeThread(_impl->pi.hThread);
  }
  _impl->inWrite = inWrite;
  _impl->outRead = outRead;
  _impl->started = true;
  return true;
}

bool PhProcess::isRunning() const {
  if (!_impl->started || _impl->finished)
    return false;
  if (WaitForSingleObject(_impl->pi.hProcess, 0) == WAIT_TIMEOUT)
    return true;
  DWORD code = 0;
  GetExitCodeProcess(_impl->pi.hProcess, &code);
  _impl->exitCode = static_cast<int>(code);
  _impl->finished = true;
  return false;
}

bool PhProcess::write(const std::string &data) {
  if (!_impl->inWrite)
    return false;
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
    if (takeLine(_impl->buf, out))
      return true;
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

bool PhProcess::readExactly(std::string &out, size_t size) {
  if (!_impl->outRead)
    return false;
  while (_impl->buf.size() < size) {
    char chunk[4096];
    DWORD n = 0;
    if (!ReadFile(_impl->outRead, chunk, sizeof(chunk), &n, nullptr) || n == 0)
      return false;
    _impl->buf.append(chunk, n);
  }
  out = _impl->buf.substr(0, size);
  _impl->buf.erase(0, size);
  return true;
}

bool PhProcess::readLineFor(std::string &out,
                            std::chrono::milliseconds timeout) {
  if (!_impl->outRead)
    return false;

  auto popLine = [&]() -> bool { return takeLine(_impl->buf, out); };
  if (popLine())
    return true;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (;;) {
    DWORD available = 0;
    if (!PeekNamedPipe(_impl->outRead, nullptr, 0, nullptr, &available,
                       nullptr)) {
      if (!_impl->buf.empty()) {
        out.swap(_impl->buf);
        _impl->buf.clear();
        return true;
      }
      return false;
    }

    if (available > 0) {
      char chunk[4096];
      DWORD read = 0;
      const DWORD want =
          std::min<DWORD>(available, static_cast<DWORD>(sizeof(chunk)));
      if (!ReadFile(_impl->outRead, chunk, want, &read, nullptr) || read == 0)
        return false;
      _impl->buf.append(chunk, read);
      if (popLine())
        return true;
      continue;
    }

    if (!isRunning()) {
      if (!_impl->buf.empty()) {
        out.swap(_impl->buf);
        _impl->buf.clear();
        return true;
      }
      return false;
    }

    if (std::chrono::steady_clock::now() >= deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

void PhProcess::closeStdin() {
  if (_impl->inWrite) {
    CloseHandle(_impl->inWrite);
    _impl->inWrite = nullptr;
  }
}

void PhProcess::terminate() {
  if (_impl->job)
    TerminateJobObject(_impl->job, 0);
  else if (_impl->started)
    TerminateProcess(_impl->pi.hProcess, 0);
}

bool PhProcess::interrupt() {
  if (!isRunning())
    return false;
  HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE,
                            interruptEventName(_impl->pi.dwProcessId).c_str());
  if (!event)
    return false; // it does not listen, or not yet
  const bool asked = SetEvent(event) != 0;
  CloseHandle(event);
  return asked;
}

bool PhProcess::listenForInterrupt(void (*handler)()) {
  if (g_interruptHandler || !handler)
    return false;
  HANDLE event = CreateEventW(
      nullptr, TRUE, FALSE, interruptEventName(GetCurrentProcessId()).c_str());
  if (!event)
    return false;
  g_interruptHandler = handler;
  // The event and the wait stay for the life of the process: the ask may
  // come at any time until it ends.
  HANDLE wait = nullptr;
  if (!RegisterWaitForSingleObject(&wait, event, onInterrupt, nullptr, INFINITE,
                                   WT_EXECUTEONLYONCE)) {
    g_interruptHandler = nullptr;
    CloseHandle(event);
    return false;
  }
  return true;
}

int PhProcess::wait() {
  if (!_impl->started)
    return -1;
  if (_impl->finished)
    return _impl->exitCode;
  WaitForSingleObject(_impl->pi.hProcess, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(_impl->pi.hProcess, &code);
  _impl->exitCode = static_cast<int>(code);
  _impl->finished = true;
  return _impl->exitCode;
}

bool PhProcess::waitForFinished(std::chrono::milliseconds timeout,
                                int &exitCode) {
  if (!_impl->started)
    return false;
  if (_impl->finished) {
    exitCode = _impl->exitCode;
    return true;
  }
  const DWORD result = WaitForSingleObject(_impl->pi.hProcess,
                                           static_cast<DWORD>(timeout.count()));
  if (result != WAIT_OBJECT_0)
    return false;
  DWORD code = 0;
  GetExitCodeProcess(_impl->pi.hProcess, &code);
  _impl->exitCode = static_cast<int>(code);
  _impl->finished = true;
  exitCode = _impl->exitCode;
  return true;
}

#else
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <thread>
#include <vector>

#include <sys/select.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

struct PhProcess::Impl {
  pid_t pid = -1;
  int inFd = -1;  // write end of child's stdin
  int outFd = -1; // read end of child's stdout
  bool group = false;
  pid_t groupId = -1; // kept past the leader's exit: its children may not be
  bool finished = false;
  int exitCode = -1;
  std::string buf;

  ~Impl() {
    if (inFd >= 0)
      ::close(inFd);
    if (outFd >= 0)
      ::close(outFd);
    if (groupId > 0)
      ::kill(-groupId, SIGKILL);
    if (pid > 0) {
      ::kill(pid, SIGKILL);
      int status = 0;
      ::waitpid(pid, &status, 0);
    }
  }
};

PhProcess::PhProcess() : _impl(std::make_unique<Impl>()) {}
PhProcess::~PhProcess() = default;

void PhProcess::setProcessGroup(bool enabled) { _impl->group = enabled; }

bool PhProcess::start(const std::string &program,
                      const std::vector<std::string> &args,
                      const std::vector<EnvVar> &envSet,
                      const std::vector<std::string> &envUnset,
                      const std::string &workingDirectory) {
  if (_impl->pid > 0)
    return false;
  phIgnoreBrokenPipes();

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

  // Build the child environment from ours, applying unset then set. A name
  // that is set goes from the inherited ones too: two entries for one name
  // and getenv() reads the first, so ours would not override.
  auto named = [](const char *entry, const std::string &name) {
    const size_t n = name.size();
    return std::strncmp(entry, name.c_str(), n) == 0 && entry[n] == '=';
  };
  auto keep = [&](const char *entry) {
    for (const auto &name : envUnset)
      if (named(entry, name))
        return false;
    for (const auto &[name, value] : envSet)
      if (named(entry, name))
        return false;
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
    if (_impl->group)
      ::setpgid(0, 0);
    ::dup2(inPipe[0], STDIN_FILENO);
    ::dup2(outPipe[1], STDOUT_FILENO);
    ::dup2(outPipe[1], STDERR_FILENO);
    ::close(inPipe[0]);
    ::close(inPipe[1]);
    ::close(outPipe[0]);
    ::close(outPipe[1]);
    if (!workingDirectory.empty() && ::chdir(workingDirectory.c_str()) != 0)
      ::_exit(126);
    // An ignored signal stays ignored past exec, and a pipeline ends by it.
    std::signal(SIGPIPE, SIG_DFL);
    environ = envp.data(); // async-signal-safe pointer swap
    ::execvp(program.c_str(), argv.data());
    ::_exit(127); // exec failed
  }

  // Parent. Set here too, so the group exists before either side goes on.
  if (_impl->group) {
    ::setpgid(pid, pid);
    _impl->groupId = pid;
  }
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
  if (_impl->finished)
    return false;
  int status = 0;
  const pid_t result = ::waitpid(_impl->pid, &status, WNOHANG);
  if (result == 0)
    return true;
  if (result == _impl->pid) {
    _impl->exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    _impl->finished = true;
    _impl->pid = -1;
  }
  return false;
}

bool PhProcess::write(const std::string &data) {
  if (_impl->inFd < 0)
    return false;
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
    if (takeLine(_impl->buf, out))
      return true;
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

bool PhProcess::readExactly(std::string &out, size_t size) {
  if (_impl->outFd < 0)
    return false;
  while (_impl->buf.size() < size) {
    char chunk[4096];
    const ssize_t n = ::read(_impl->outFd, chunk, sizeof(chunk));
    if (n <= 0)
      return false;
    _impl->buf.append(chunk, static_cast<size_t>(n));
  }
  out = _impl->buf.substr(0, size);
  _impl->buf.erase(0, size);
  return true;
}

bool PhProcess::readLineFor(std::string &out,
                            std::chrono::milliseconds timeout) {
  if (_impl->outFd < 0)
    return false;

  // A line may arrive in pieces: some of it is not the end of the wait.
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (!takeLine(_impl->buf, out)) {
    const auto left =
        std::max(std::chrono::duration_cast<std::chrono::microseconds>(
                     deadline - std::chrono::steady_clock::now()),
                 std::chrono::microseconds(0));
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(_impl->outFd, &readSet);
    timeval tv{};
    tv.tv_sec = static_cast<time_t>(left.count() / 1000000);
    tv.tv_usec = static_cast<suseconds_t>(left.count() % 1000000);
    const int ready =
        ::select(_impl->outFd + 1, &readSet, nullptr, nullptr, &tv);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready <= 0)
      return false;

    char chunk[4096];
    const ssize_t n = ::read(_impl->outFd, chunk, sizeof(chunk));
    if (n > 0) {
      _impl->buf.append(chunk, static_cast<size_t>(n));
      continue;
    }
    // Over: what is left is a line without an end.
    if (n == 0 && !_impl->buf.empty()) {
      out.swap(_impl->buf);
      _impl->buf.clear();
      return true;
    }
    return false;
  }
  return true;
}

void PhProcess::closeStdin() {
  if (_impl->inFd >= 0) {
    ::close(_impl->inFd);
    _impl->inFd = -1;
  }
}

void PhProcess::terminate() {
  if (_impl->groupId > 0)
    ::kill(-_impl->groupId, SIGTERM);
  else if (_impl->pid > 0)
    ::kill(_impl->pid, SIGTERM);
}

bool PhProcess::interrupt() {
  if (!isRunning())
    return false;
  if (_impl->groupId > 0)
    return ::kill(-_impl->groupId, SIGTERM) == 0;
  return ::kill(_impl->pid, SIGTERM) == 0;
}

bool PhProcess::listenForInterrupt(void (*)()) { return false; }

int PhProcess::wait() {
  if (_impl->finished)
    return _impl->exitCode;
  if (_impl->pid <= 0)
    return -1;
  int status = 0;
  if (::waitpid(_impl->pid, &status, 0) < 0)
    return -1;
  _impl->pid = -1;
  _impl->exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  _impl->finished = true;
  return _impl->exitCode;
}

bool PhProcess::waitForFinished(std::chrono::milliseconds timeout,
                                int &exitCode) {
  if (_impl->finished) {
    exitCode = _impl->exitCode;
    return true;
  }
  if (_impl->pid <= 0)
    return false;

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  for (;;) {
    int status = 0;
    const pid_t result = ::waitpid(_impl->pid, &status, WNOHANG);
    if (result == _impl->pid) {
      _impl->pid = -1;
      _impl->exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
      _impl->finished = true;
      exitCode = _impl->exitCode;
      return true;
    }
    if (result < 0)
      return false;
    if (std::chrono::steady_clock::now() >= deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

#endif
