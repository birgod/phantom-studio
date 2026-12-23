#include "os/PhSystemPower.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"
#include "settings/PhSettingsServer.hpp"

#include <mutex>
#include <utility>

#if defined(_WIN32)
#include <windows.h>
#include <powrprof.h>
#else
#include "os/PhProcess.hpp"

#include <chrono>
#include <vector>
#endif

namespace {

std::mutex backendMutex;
PhSystemPower::Backend replacedBackend;

#if defined(_WIN32)

std::string windowsError(DWORD error) {
  switch (error) {
  case ERROR_ACCESS_DENIED:
  case ERROR_NOT_ALL_ASSIGNED:
    return "this user is not allowed to switch off this computer";
  case ERROR_SHUTDOWN_USERS_LOGGED_ON:
    return "somebody else is logged on to this computer: turn on force to "
           "switch it off all the same";
  default:
    return "Windows refused it (error " + std::to_string(error) + ")";
  }
}

// A user who may shut down holds the privilege, but turned off.
DWORD enableShutdownPrivilege() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(),
                        TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
    return GetLastError();
  TOKEN_PRIVILEGES wanted{};
  wanted.PrivilegeCount = 1;
  wanted.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  DWORD error = ERROR_SUCCESS;
  if (!LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege",
                             &wanted.Privileges[0].Luid) ||
      !AdjustTokenPrivileges(token, FALSE, &wanted, 0, nullptr, nullptr))
    error = GetLastError();
  else
    // Succeeds without having given it, and says so here.
    error = GetLastError();
  CloseHandle(token);
  return error;
}

std::string askSystem(PhPowerAction action, bool force) {
  if (const DWORD error = enableShutdownPrivilege(); error != ERROR_SUCCESS)
    return windowsError(error);

  if (action == PhPowerAction::Sleep) {
    // False on a computer that only dims (Modern Standby) too, which no
    // program can ask for.
    if (!IsPwrSuspendAllowed())
      return "this computer has no sleep (S3) that a program can ask for";
    if (!SetSuspendState(FALSE, FALSE, FALSE))
      return windowsError(GetLastError());
    return {};
  }

  // Not SHUTDOWN_HYBRID, what the Start menu does: a computer off that way
  // keeps Windows as it was, and most do not wake by the network from it.
  DWORD flags =
      action == PhPowerAction::Restart ? SHUTDOWN_RESTART : SHUTDOWN_POWEROFF;
  if (force)
    flags |= SHUTDOWN_FORCE_OTHERS | SHUTDOWN_FORCE_SELF;
  const DWORD error = InitiateShutdownW(nullptr, nullptr, 0, flags,
                                        SHTDN_REASON_MAJOR_APPLICATION |
                                            SHTDN_REASON_FLAG_PLANNED);
  // One already on its way is what was asked for.
  if (error != ERROR_SUCCESS && error != ERROR_SHUTDOWN_IN_PROGRESS &&
      error != ERROR_SHUTDOWN_IS_SCHEDULED)
    return windowsError(error);
  return {};
}

#else

std::string run(const std::string &program,
                const std::vector<std::string> &args) {
  PhProcess process;
  if (!process.start(program, args))
    return "cannot run " + program;
  process.closeStdin();
  // Nobody may be there to answer what it asks.
  int exitCode = -1;
  if (!process.waitForFinished(std::chrono::seconds(30), exitCode)) {
    process.terminate();
    return program + " did not answer";
  }
  if (exitCode == 0)
    return {};
  std::string said;
  std::string line;
  while (process.readLineFor(line, std::chrono::milliseconds(100)))
    said += (said.empty() ? "" : " ") + line;
  return said.empty() ? program + " failed (" + std::to_string(exitCode) + ")"
                      : said;
}

#if defined(PH_PLATFORM_MACOS)

// `force` is not something macOS offers without being root.
std::string askSystem(PhPowerAction action, bool /*force*/) {
  if (action == PhPowerAction::Sleep)
    return run("pmset", {"sleepnow"});
  return run(
      "osascript",
      {"-e", std::string("tell application \"System Events\" to ") +
                 (action == PhPowerAction::Restart ? "restart" : "shut down")});
}

#else

std::string askSystem(PhPowerAction action, bool force) {
  std::vector<std::string> args{"--no-ask-password"};
  // Past the programs that asked for it to stay on, and the others logged on.
  if (force)
    args.push_back("--ignore-inhibitors");
  args.push_back(action == PhPowerAction::Restart ? "reboot"
                 : action == PhPowerAction::Sleep ? "suspend"
                                                  : "poweroff");
  return run("systemctl", args);
}

#endif
#endif

} // namespace

bool PhSystemPower::isAllowed() {
  const auto *settings = PhSettingsServer::section<PhPowerSettings>();
  return settings && settings->allowPowerActions;
}

std::string PhSystemPower::notAllowedMessage() {
  // The second for a computer with no editor on it.
  return "this computer may not be switched off from here: turn on Allow "
         "Power Actions in its settings (allowPowerActions = true under "
         "[PowerSettings] in the user's settings.toml)";
}

std::string PhSystemPower::perform(PhPowerAction action, bool force) {
  if (!isAllowed())
    return notAllowedMessage();
  Backend backend;
  {
    const std::lock_guard lock(backendMutex);
    backend = replacedBackend;
  }
  return backend ? backend(action, force) : askSystem(action, force);
}

void PhSystemPower::setBackend(Backend backend) {
  const std::lock_guard lock(backendMutex);
  replacedBackend = std::move(backend);
}

PH_REGISTRATION {
  PhType<PhPowerSettings>("PowerSettings")
      .module("Core")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Hardware")
      .typeMeta(PhMeta::Description,
                "Whether what is played may switch this computer off.")
      .property("allowPowerActions", &PhPowerSettings::allowPowerActions)
      .meta(PhMeta::LocalOnly)
      .meta(PhMeta::Description,
            "Let the Computer Power node shut down, restart or put to sleep "
            "this computer. For the computer a show runs on; leave it off "
            "where graphs are made. No project and no remote caller can turn "
            "it on.");
}
