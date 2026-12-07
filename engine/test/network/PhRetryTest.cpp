#include "network/PhRetry.hpp"

#include "network/PhIpAddress.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

TEST(PhRetry, BackoffDoublesUpToTheLongest) {
  EXPECT_EQ(phBackoff(1s, 1, 60s), 1s);
  EXPECT_EQ(phBackoff(1s, 2, 60s), 2s);
  EXPECT_EQ(phBackoff(1s, 4, 60s), 8s);
  EXPECT_EQ(phBackoff(1s, 10, 60s), 60s);
  // Huge attempts do not overflow.
  EXPECT_EQ(phBackoff(1s, 1000, 60s), 60s);
  // A first wait longer than the longest stands.
  EXPECT_EQ(phBackoff(120s, 3, 60s), 120s);
}

TEST(PhRetry, RetryAfterTakesSecondsOrADate) {
  EXPECT_EQ(phRetryAfter("120"), std::chrono::milliseconds(120s));
  EXPECT_EQ(phRetryAfter(" 0 "), std::chrono::milliseconds(0));
  // A date passed already: at once.
  EXPECT_EQ(phRetryAfter("Sun, 06 Nov 1994 08:49:37 GMT"),
            std::chrono::milliseconds(0));
  const auto later = phRetryAfter("Fri, 01 Jan 2100 00:00:00 GMT");
  ASSERT_TRUE(later);
  EXPECT_GT(*later, std::chrono::hours(24 * 365));
  EXPECT_FALSE(phRetryAfter(""));
  EXPECT_FALSE(phRetryAfter("-5"));
  EXPECT_FALSE(phRetryAfter("soon"));
}

TEST(PhIpAddress, KnowsALoopbackHost) {
  for (const char *host :
       {"localhost", "LocalHost", "api.localhost", "127.0.0.1", "127.8.9.10",
        "::1", "[::1]", "::ffff:127.0.0.1"})
    EXPECT_TRUE(PhIpAddress::isLoopbackHost(host)) << host;
  for (const char *host : {"0.0.0.0", "::", "10.0.0.1", "example.com",
                           "localhost.example.com", "128.0.0.1", ""})
    EXPECT_FALSE(PhIpAddress::isLoopbackHost(host)) << host;
}

namespace {

bool eventually(const std::function<bool()> &condition) {
  const auto until = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < until) {
    if (condition())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return condition();
}

// A device whose login is refused, at opening or later.
class Account : public PhDeviceResource {
public:
  std::atomic<int> opened{0};
  std::atomic<bool> refuseOpen{false};
  std::atomic<bool> refuseLater{false};

  ~Account() override { stopDriver(); }

  using PhDeviceResource::refusedUntilChanged;

  void fix() {
    refuseOpen = false;
    refuseLater = false;
    restartDriver();
  }

protected:
  class Session final : public Driver {
  public:
    explicit Session(Account &owner) : _owner(owner) {}
    bool pump(std::chrono::milliseconds) override {
      std::this_thread::sleep_for(2ms);
      if (!_owner.refuseLater)
        return true;
      _owner.refuseUntilChanged("Login refused later.", {"test"});
      return false;
    }

  private:
    Account &_owner;
  };

  std::unique_ptr<Driver> openDriver(std::string &why) override {
    ++opened;
    if (refuseOpen) {
      refuseUntilChanged("Login refused.", {"test"});
      return nullptr;
    }
    (void)why;
    return std::make_unique<Session>(*this);
  }
  std::chrono::milliseconds retryInterval() const override { return 10ms; }
};

} // namespace

// The regression this catches: a wrong password tried every retryInterval,
// which gets an account locked.
TEST(PhSensorSourceResource, ARefusalAtOpeningWaitsForAChange) {
  Account account;
  account.refuseOpen = true;
  account.enable();
  ASSERT_TRUE(eventually([&] { return account.opened >= 1; }));
  std::this_thread::sleep_for(150ms);
  EXPECT_EQ(account.opened, 1);
  EXPECT_EQ(account.refusedUntilChanged(), "Login refused.");
  EXPECT_EQ(account.getStatus(),
            PhDiagnostic::error("Login refused.", {"test"}));

  account.fix();
  EXPECT_TRUE(eventually([&] { return account.opened == 2; }));
  EXPECT_TRUE(account.refusedUntilChanged().empty());
  account.disable();
}

TEST(PhSensorSourceResource, ARefusalWhileOpenClosesAndWaitsForAChange) {
  Account account;
  account.enable();
  ASSERT_TRUE(eventually([&] { return account.opened == 1; }));
  account.refuseLater = true;
  ASSERT_TRUE(eventually(
      [&] { return account.refusedUntilChanged() == "Login refused later."; }));
  std::this_thread::sleep_for(150ms);
  EXPECT_EQ(account.opened, 1);
  EXPECT_EQ(account.getStatus(),
            PhDiagnostic::error("Login refused later.", {"test"}));

  account.fix();
  EXPECT_TRUE(eventually([&] { return account.opened == 2; }));
  account.disable();
}
