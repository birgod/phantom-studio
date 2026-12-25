#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Minimal, Qt-free child process with piped stdin/stdout, for driving CLI tools
// (e.g. Claude Code) from headless engine code. Line-oriented and blocking by
// design: meant to run on a worker thread (PhAsyncGraphNode), not the main
// loop.
class PH_API PhProcess {
public:
  using EnvVar = std::pair<std::string, std::string>;

  PhProcess();
  ~PhProcess();

  PhProcess(const PhProcess &) = delete;
  PhProcess &operator=(const PhProcess &) = delete;

  // Make the child and everything it starts one group, before start():
  // terminate() and the destructor then end them all, not only the child. For
  // a launcher whose real work is a grandchild -- a shell running a script, a
  // CLI that spawns what it runs -- which would otherwise outlive it. On
  // Windows the group is a job object that also dies with this process, crash
  // included; elsewhere it is a process group.
  void setProcessGroup(bool enabled);

  // Where the program `name` (without .exe) is: `built`, the path the build
  // machine had it at, while that is a program here, else the first on PATH.
  // `name` as it is when there is none, which starting it then finds out.
  static std::string findProgram(const std::string &name,
                                 const std::string &built = {});

  // Where a program of ours is that comes with this one (PhantomRuntime), by
  // its name without .exe. Not looked for: it may not be there.
  static std::string siblingProgram(const std::string &name);
  // The program this process runs.
  static std::string currentProgram();

  // Start `program args...`. envSet adds/overrides variables; envUnset removes
  // them from the child's inherited environment. Returns false on spawn error.
  bool start(const std::string &program, const std::vector<std::string> &args,
             const std::vector<EnvVar> &envSet = {},
             const std::vector<std::string> &envUnset = {},
             const std::string &workingDirectory = {});

  // Runs a tool to its end, told nothing. Empty when that was 0; else what it
  // said, its lines in one. `said` is that whatever the end was.
  static std::string run(const std::string &program,
                         const std::vector<std::string> &args,
                         const std::vector<EnvVar> &envSet = {},
                         std::string *said = nullptr);

  bool isRunning() const;
  bool write(const std::string &data);     // verbatim, no newline appended
  bool writeLine(const std::string &line); // appends '\n'
  bool readLine(std::string &out);         // blocks; false on EOF/closed
  bool readLineFor(std::string &out, std::chrono::milliseconds timeout);
  // Read exactly `size` bytes (blocking); false on EOF before that many
  // arrive. Shares the buffer with readLine, so a protocol whose header is
  // line-based and whose body is length-prefixed -- LSP -- can use both.
  bool readExactly(std::string &out, size_t size);
  void closeStdin();
  // Ends it, the group when one: SIGTERM, which a program may catch; on
  // Windows at once (TerminateProcess), exit code 0.
  void terminate();
  // Asks it to stop, so that it finishes what it is doing and exits as it
  // would. SIGTERM, the group when one; Windows has no signal for a program
  // without a console window, so there it sets the event the program waits on
  // with listenForInterrupt(), and asks the child alone. False when it is not
  // running or, on Windows, does not listen: terminate() is what ends it then.
  bool interrupt();
  // In the program being run: `handler` is called, on a thread of its own,
  // once interrupt() asks it to stop. Windows only, where it is how it hears;
  // elsewhere that is SIGTERM, which the program handles itself, and this is
  // false.
  static bool listenForInterrupt(void (*handler)());
  int wait(); // wait for exit; returns exit code (-1 on error)
  bool waitForFinished(std::chrono::milliseconds timeout, int &exitCode);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
