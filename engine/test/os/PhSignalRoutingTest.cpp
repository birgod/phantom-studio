#include <os/PhSignalRouting.hpp>

#include <gtest/gtest.h>

#ifndef _WIN32

#include <atomic>
#include <csetjmp>
#include <csignal>
#include <cstdlib>
#include <cstring>

#include <unistd.h>

// This executable stands in for a library with a runtime of its own: its
// addresses are the ones phLoadRuntimeModule is given. A fault in the C library
// is somebody else's.

namespace {

sigjmp_buf g_after;
std::atomic<int> g_moduleFaults{0};
std::atomic<int> g_runtimeFaults{0};
std::atomic<int> g_firstFaults{0};
std::atomic<int> g_urgent{0};
void (*g_replaced)(int, siginfo_t *, void *) = nullptr;

void moduleHandler(int, siginfo_t *, void *) {
  ++g_moduleFaults;
  siglongjmp(g_after, 1);
}

void firstHandler(int, siginfo_t *, void *) {
  ++g_firstFaults;
  siglongjmp(g_after, 1);
}

// A runtime that takes no fault of anyone's and passes it on, as CoreCLR does
// with one that is not in managed code.
void passingHandler(int signal, siginfo_t *info, void *context) {
  ++g_runtimeFaults;
  g_replaced(signal, info, context);
}

void urgentHandler(int) { ++g_urgent; }

struct sigaction installSegv(void (*handler)(int, siginfo_t *, void *)) {
  struct sigaction action{};
  struct sigaction before{};
  action.sa_sigaction = handler;
  action.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &action, &before);
  return before;
}

// Through a volatile, so that the compiler does not reason about them; what is
// written to as well, or GCC 14 drops the write.
void faultHere() {
  if (sigsetjmp(g_after, 1) == 0) {
    volatile int *volatile nowhere = nullptr;
    *nowhere = 1;
  }
}

void faultInTheCLibrary() {
  static size_t (*volatile length)(const char *) = &strlen;
  if (sigsetjmp(g_after, 1) == 0) {
    const char *volatile nowhere = nullptr;
    static volatile size_t kept;
    kept = length(nowhere);
  }
}

const void *loadThisModule() {
  installSegv(&moduleHandler);
  std::signal(SIGURG, &urgentHandler);
  return reinterpret_cast<const void *>(&faultHere);
}

} // namespace

// Each in a process of its own: handlers are left in place for good.

TEST(PhSignalRoutingTest, AFaultGoesToWhoseCodeRaisedIt) {
  installSegv(&firstHandler);
  phLoadRuntimeModule(&loadThisModule);

  faultHere();
  EXPECT_EQ(g_moduleFaults, 1);
  EXPECT_EQ(g_firstFaults, 0);
  faultInTheCLibrary();
  EXPECT_EQ(g_moduleFaults, 1);
  EXPECT_EQ(g_firstFaults, 1);
}

TEST(PhSignalRoutingTest, ARuntimeStartedAfterAModuleDoesNotComeBeforeIt) {
  installSegv(&firstHandler);
  phLoadRuntimeModule(&loadThisModule);
  phStartRuntime([] {
    g_replaced = installSegv(&passingHandler).sa_sigaction;
    // Already while it starts.
    faultHere();
    EXPECT_EQ(g_moduleFaults, 1);
  });
  EXPECT_EQ(g_runtimeFaults, 1);

  faultHere();
  EXPECT_EQ(g_moduleFaults, 2);
  EXPECT_EQ(g_runtimeFaults, 1);

  // Passed on to the handler before it, and not back to itself.
  faultInTheCLibrary();
  EXPECT_EQ(g_runtimeFaults, 2);
  EXPECT_EQ(g_firstFaults, 1);
}

TEST(PhSignalRoutingTest, EveryModuleHearsTheUrgentSignal) {
  phLoadRuntimeModule(&loadThisModule);
  phLoadRuntimeModule([]() -> const void * {
    std::signal(SIGURG, [](int) { g_urgent += 10; });
    return reinterpret_cast<const void *>(&faultHere);
  });
  raise(SIGURG);
  EXPECT_EQ(g_urgent, 11);
}

TEST(PhSignalRoutingTest, ALibraryThatDidNotLoadLeavesTheHandlersAlone) {
  installSegv(&firstHandler);
  phLoadRuntimeModule([]() -> const void * { return nullptr; });
  struct sigaction after{};
  sigaction(SIGSEGV, nullptr, &after);
  EXPECT_EQ(after.sa_sigaction, &firstHandler);
}

// What CoreCLR stops a thread with: on the alternate stack it does not work.
TEST(PhSignalRoutingTest, AHandlerThatStopsAThreadIsAsItWas) {
#ifdef __APPLE__
  static const int kStop = SIGUSR1;
#else
  static const int kStop = SIGRTMIN;
#endif
  std::signal(kStop, &urgentHandler);
  phLoadRuntimeModule([]() -> const void * {
    // As Go does to every handler it finds.
    struct sigaction found{};
    sigaction(kStop, nullptr, &found);
    found.sa_flags |= SA_ONSTACK;
    sigaction(kStop, &found, nullptr);
    return reinterpret_cast<const void *>(&faultHere);
  });
  struct sigaction after{};
  sigaction(kStop, nullptr, &after);
  EXPECT_EQ(after.sa_handler, &urgentHandler);
  EXPECT_EQ(after.sa_flags & SA_ONSTACK, 0);
}

// With nobody else to answer, a fault still ends the process as it would have.
TEST(PhSignalRoutingDeathTest, AFaultNobodyAnswersEndsTheProcess) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(
      {
        std::signal(SIGSEGV, SIG_DFL);
        phLoadRuntimeModule(&loadThisModule);
        faultInTheCLibrary();
      },
      testing::KilledBySignal(SIGSEGV), "");
#ifndef __APPLE__ // which does not tell one that was sent from a fault
  EXPECT_EXIT(
      {
        std::signal(SIGSEGV, SIG_DFL);
        phLoadRuntimeModule(&loadThisModule);
        kill(getpid(), SIGSEGV);
        pause();
      },
      testing::KilledBySignal(SIGSEGV), "");
#endif
}

#endif
