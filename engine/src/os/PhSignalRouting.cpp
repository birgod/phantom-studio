#include "os/PhSignalRouting.hpp"

#ifdef _WIN32

void phStartRuntime(const std::function<void()> &start) { start(); }

void phLoadRuntimeModule(const std::function<const void *()> &load) { load(); }

#else

#include "core/PhLog.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <tuple>
#include <utility>

#include <dlfcn.h>
#include <sys/ucontext.h>
#ifdef __APPLE__
#include <mach-o/loader.h>
#else
#include <link.h>
#endif

namespace {

// ⚠️ Everything from here to the handlers runs inside a signal handler: no
// locks, no allocation, no logging.

using Action = struct sigaction;

// What a runtime makes an exception of: raised by an instruction, so whose code
// that instruction is says who answers.
constexpr std::array kFaults{SIGSEGV, SIGBUS, SIGFPE};

// A library with a runtime of its own, and the handlers it installed.
struct Module {
  uintptr_t begin = 0;
  uintptr_t end = 0;
  std::array<Action, kFaults.size()> faults{};
  // Go's collector stops a goroutine that never yields with SIGURG, sent to
  // the thread it runs on. Only the library that sent it can tell.
  Action urgent{};
};

// More than a process can map: every Go library takes static TLS, and glibc
// has room for about two hundred.
constexpr int kMaxModules = 512;
Module g_modules[kMaxModules];
std::atomic<int> g_moduleCount{0};

// The handlers that belong to no module, each installed over the one before:
// the system's default, then a runtime's (CoreCLR). A handler that does not
// want a fault passes it to the one it replaced, which has to be the level
// below and never the engine's own -- that would hand it straight back.
constexpr int kMaxLevels = 8;
Action g_others[kFaults.size()][kMaxLevels];
std::atomic<int> g_top[kFaults.size()];
Action g_otherUrgent{};

// A runtime is setting its handlers, over a stand-in for the engine's.
std::atomic<bool> g_starting{false};

uintptr_t faultingInstruction(const void *context) {
  const auto *user = static_cast<const ucontext_t *>(context);
#if defined(__APPLE__) && defined(__aarch64__)
  return static_cast<uintptr_t>(
      __darwin_arm_thread_state64_get_pc(user->uc_mcontext->__ss));
#elif defined(__APPLE__)
  return static_cast<uintptr_t>(user->uc_mcontext->__ss.__rip);
#elif defined(__aarch64__)
  return static_cast<uintptr_t>(user->uc_mcontext.pc);
#else
  return static_cast<uintptr_t>(user->uc_mcontext.gregs[REG_RIP]);
#endif
}

const Module *moduleAt(uintptr_t address) {
  const int count = g_moduleCount.load(std::memory_order_acquire);
  for (int i = 0; i < count; ++i)
    if (address >= g_modules[i].begin && address < g_modules[i].end)
      return &g_modules[i];
  return nullptr;
}

bool isHandler(const Action &action) {
  return action.sa_handler != SIG_DFL && action.sa_handler != SIG_IGN;
}

void call(const Action &action, int signal, siginfo_t *info, void *context) {
  if (!isHandler(action)) {
    if (action.sa_handler == SIG_IGN && info->si_code <= 0)
      return;
    // What the system would have done: the instruction faults again when this
    // returns, and the dump shows it rather than this. ⚠️ macOS reports a
    // SIGSEGV that was sent as a fault: there, only the next one ends the
    // process.
    Action standard{};
    standard.sa_handler = SIG_DFL;
    sigaction(signal, &standard, nullptr);
    if (info->si_code <= 0)
      raise(signal); // sent rather than raised: nothing faults again
    return;
  }
  // The signals the handler asked to have blocked, rather than all of them: one
  // that leaves by jumping keeps what is blocked here.
  sigset_t blocked = static_cast<const ucontext_t *>(context)->uc_sigmask;
  for (int each = 1; each < NSIG; ++each)
    if (sigismember(&action.sa_mask, each) == 1)
      sigaddset(&blocked, each);
  if (!(action.sa_flags & SA_NODEFER))
    sigaddset(&blocked, signal);
  pthread_sigmask(SIG_SETMASK, &blocked, nullptr);
  if (action.sa_flags & SA_SIGINFO)
    action.sa_sigaction(signal, info, context);
  else
    action.sa_handler(signal);
}

size_t slotOf(int signal) {
  size_t slot = 0;
  while (slot + 1 < kFaults.size() && kFaults[slot] != signal)
    ++slot;
  return slot;
}

void onFault(int signal, siginfo_t *info, void *context) {
  const size_t slot = slotOf(signal);
  if (const Module *module = moduleAt(faultingInstruction(context)))
    call(module->faults[slot], signal, info, context);
  else
    call(g_others[slot][g_top[slot].load(std::memory_order_acquire)], signal,
         info, context);
}

// What a runtime starting at `Level` finds installed, and so passes on to what
// is not its own.
template <int Level>
void onPassedOn(int signal, siginfo_t *info, void *context) {
  const size_t slot = slotOf(signal);
  // Until the engine's handler is back in front, a fault of a module already
  // running comes here through the starting runtime's.
  const Module *module = g_starting.load(std::memory_order_acquire)
                             ? moduleAt(faultingInstruction(context))
                             : nullptr;
  call(module ? module->faults[slot] : g_others[slot][Level], signal, info,
       context);
}

void onUrgent(int signal, siginfo_t *info, void *context) {
  const int count = g_moduleCount.load(std::memory_order_acquire);
  for (int i = 0; i < count; ++i)
    if (isHandler(g_modules[i].urgent))
      call(g_modules[i].urgent, signal, info, context);
  if (isHandler(g_otherUrgent))
    call(g_otherUrgent, signal, info, context);
}

// The handlers end here.

using Handler = void (*)(int, siginfo_t *, void *);

template <int... Levels>
constexpr std::array<Handler, sizeof...(Levels)>
passedOnHandlers(std::integer_sequence<int, Levels...>) {
  return {&onPassedOn<Levels>...};
}

constexpr auto kPassedOn =
    passedOnHandlers(std::make_integer_sequence<int, kMaxLevels>());

std::mutex g_startMutex;

void install(int signal, Handler handler) {
  Action action{};
  action.sa_sigaction = handler;
  // On the alternate stack: a goroutine's own may have no room for a handler.
  action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
  sigfillset(&action.sa_mask);
  sigaction(signal, &action, nullptr);
}

using Handlers = std::array<Action, NSIG>;

Handlers installedHandlers() {
  Handlers all{};
  for (int signal = 1; signal < NSIG; ++signal)
    sigaction(signal, nullptr, &all[signal]); // some are the C library's own
  return all;
}

bool sameHandler(const Action &a, const Action &b) {
  return a.sa_sigaction == b.sa_sigaction;
}

// The signals a runtime sends one of its own threads to stop it.
bool stopsAThread(int signal) {
#ifdef __APPLE__
  return signal == SIGUSR1;
#else
  return signal >= SIGRTMIN && signal <= SIGRTMAX;
#endif
}

// The addresses the library holding `address` is mapped at.
std::pair<uintptr_t, uintptr_t> imageAround(const void *address) {
  std::pair<uintptr_t, uintptr_t> range{0, 0};
#ifdef __APPLE__
  Dl_info info{};
  if (!dladdr(address, &info) || !info.dli_fbase)
    return range;
  const auto *header = static_cast<const mach_header_64 *>(info.dli_fbase);
  const auto *command = reinterpret_cast<const load_command *>(header + 1);
  range.first = reinterpret_cast<uintptr_t>(header);
  for (uint32_t i = 0; i < header->ncmds; ++i) {
    const auto *segment = reinterpret_cast<const segment_command_64 *>(command);
    // The code: in the shared cache a library's other segments are elsewhere.
    if (command->cmd == LC_SEGMENT_64 &&
        std::string_view(segment->segname) == SEG_TEXT)
      range.second = range.first + segment->vmsize;
    command = reinterpret_cast<const load_command *>(
        reinterpret_cast<const char *>(command) + command->cmdsize);
  }
#else
  struct Search {
    uintptr_t address;
    std::pair<uintptr_t, uintptr_t> *range;
  } search{reinterpret_cast<uintptr_t>(address), &range};
  dl_iterate_phdr(
      [](dl_phdr_info *info, size_t, void *data) {
        auto *search = static_cast<Search *>(data);
        uintptr_t begin = UINTPTR_MAX;
        uintptr_t end = 0;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
          const auto &segment = info->dlpi_phdr[i];
          if (segment.p_type != PT_LOAD)
            continue;
          const uintptr_t from = info->dlpi_addr + segment.p_vaddr;
          begin = std::min(begin, from);
          end = std::max<uintptr_t>(end, from + segment.p_memsz);
        }
        if (search->address < begin || search->address >= end)
          return 0;
        *search->range = {begin, end};
        return 1;
      },
      &search);
#endif
  return range;
}

// Takes in a handler something else installed since, and puts the stand-in a
// starting runtime is to find in place.
void prepareToStart(const Handlers &before) {
  for (size_t slot = 0; slot < kFaults.size(); ++slot) {
    const Action &current = before[kFaults[slot]];
    if (current.sa_sigaction != &onFault) {
      const bool first = g_moduleCount.load() == 0;
      const int top = g_top[slot].load();
      const int level = first ? 0 : std::min(top + 1, kMaxLevels - 1);
      g_others[slot][level] = current;
      g_top[slot].store(level, std::memory_order_release);
    }
    install(kFaults[slot], kPassedOn[g_top[slot].load()]);
  }
  const Action &urgent = before[SIGURG];
  if (urgent.sa_sigaction != &onUrgent)
    g_otherUrgent = urgent;
  g_starting.store(true, std::memory_order_release);
}

void finishStarting() {
  for (int signal : kFaults)
    install(signal, &onFault);
  install(SIGURG, &onUrgent);
  g_starting.store(false, std::memory_order_release);
}

} // namespace

void phStartRuntime(const std::function<void()> &start) {
  std::lock_guard lock(g_startMutex);
  // With no module there is nothing to route: the runtime's handlers are the
  // ones the first module finds.
  if (g_moduleCount.load() == 0) {
    start();
    return;
  }

  prepareToStart(installedHandlers());
  start();
  const Handlers after = installedHandlers();
  for (size_t slot = 0; slot < kFaults.size(); ++slot) {
    const Action &installed = after[kFaults[slot]];
    const int top = g_top[slot].load();
    if (installed.sa_sigaction == kPassedOn[top])
      continue;
    if (top + 1 == kMaxLevels) {
      PH_LOG_WARN("Too many runtimes set signal handlers; the last one's are "
                  "not used");
      continue;
    }
    g_others[slot][top + 1] = installed;
    g_top[slot].store(top + 1, std::memory_order_release);
  }
  if (after[SIGURG].sa_sigaction != &onUrgent)
    g_otherUrgent = after[SIGURG];
  finishStarting();
}

void phLoadRuntimeModule(const std::function<const void *()> &load) {
  std::lock_guard lock(g_startMutex);
  const int count = g_moduleCount.load();
  if (count == kMaxModules) {
    PH_LOG_ERROR("Too many libraries with a runtime of their own are loaded");
    return;
  }

  const Handlers before = installedHandlers();
  prepareToStart(before);
  const void *address = load();
  const Handlers after = installedHandlers();
  if (!address) {
    if (count > 0) {
      finishStarting();
      return;
    }
    for (int signal : kFaults)
      sigaction(signal, &before[signal], nullptr);
    g_starting.store(false, std::memory_order_release);
    return;
  }

  Module &module = g_modules[count];
  std::tie(module.begin, module.end) = imageAround(address);
  for (size_t slot = 0; slot < kFaults.size(); ++slot)
    module.faults[slot] = after[kFaults[slot]];
  if (!sameHandler(after[SIGURG], before[SIGURG]))
    module.urgent = after[SIGURG];
  g_moduleCount.store(count + 1, std::memory_order_release);
  finishStarting();

  // Go moves every handler it finds to the alternate stack, where CoreCLR's
  // for stopping a thread does not survive the collection it stops it for.
  // ⚠️ Only those: a signal sent to the process can land on a goroutine, whose
  // own stack has no room for a handler.
  for (int signal = 1; signal < NSIG; ++signal)
    if (stopsAThread(signal) && isHandler(before[signal]) &&
        sameHandler(before[signal], after[signal]))
      sigaction(signal, &before[signal], nullptr);
}

#endif
