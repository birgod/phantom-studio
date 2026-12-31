#include <core/PhLease.hpp>
#include <core/PhNode.hpp>
#include <core/PhObjectMeta.hpp>
#include <core/PhObjectScript.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/PhResource.hpp>

#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

class UsedResource : public PhResource {
public:
  int enables = 0;
  int disables = 0;

protected:
  void onEnable() override { ++enables; }
  void onDisable() override { ++disables; }
};

// Holds resources the way a component does: a reference it uses, one it only
// names, a list, and a read-only view.
class User : public PhNode {
public:
  PhRef<UsedResource> _used;
  PhRef<UsedResource> _named;
  std::vector<std::shared_ptr<UsedResource>> _list;
  bool usedWasEnabledInOnLoad = false;

  PhRef<UsedResource> used() const { return _used; }
  void setUsed(PhRef<UsedResource> r) {
    _used = std::move(r);
    notifyPropertyChanged("used");
  }
  PhRef<UsedResource> named() const { return _named; }
  void setNamed(PhRef<UsedResource> r) {
    _named = std::move(r);
    notifyPropertyChanged("named");
  }
  std::vector<std::shared_ptr<UsedResource>> list() const { return _list; }
  void setList(std::vector<std::shared_ptr<UsedResource>> l) {
    _list = std::move(l);
    notifyPropertyChanged("list");
  }
  PhRef<UsedResource> peek() const { return _used; }
  void changedEverything() { notifyPropertyChanged(); }

  void onLoad() override {
    usedWasEnabledInOnLoad = _used && _used->isEnabled();
  }
};

// A resource that uses another, as a material uses its textures.
class UsingResource : public PhResource {
public:
  PhRef<UsedResource> _inner;
  PhRef<UsedResource> inner() const { return _inner; }
  void setInner(PhRef<UsedResource> r) {
    _inner = std::move(r);
    notifyPropertyChanged("inner");
  }
};

class Idle : public PhObjectScript {
public:
  PhTypeInfo *type() const override { return nullptr; }
  void load() override {}
  void start() override {}
  void stop() override {}
  void unload() override {}
  bool reload() override { return true; }
  std::optional<PhVariant> callHook(std::string_view,
                                    std::span<const PhVariant>) override {
    return std::nullopt;
  }
};

std::shared_ptr<UsedResource> resource() {
  return std::make_shared<UsedResource>();
}

} // namespace

PH_REGISTRATION {
  PhType<UsedResource>("LeasesTestUsedResource").base<PhResource>();
  PhType<User>("LeasesTestUser")
      .base<PhNode>()
      .property("used", &User::used, &User::setUsed)
      .property("named", &User::named, &User::setNamed)
      .meta(PhMeta::NoLease)
      .property("list", &User::list, &User::setList)
      .readOnlyProperty("peek", &User::peek);
  PhType<UsingResource>("LeasesTestUsingResource")
      .base<PhResource>()
      .property("inner", &UsingResource::inner, &UsingResource::setInner);
}

TEST(PhObjectLeases, ANodeUsesWhatItHoldsWhileLoaded) {
  auto a = resource();
  User user;
  user.setUsed(a);
  EXPECT_FALSE(a->isEnabled());

  user.loadNode();
  EXPECT_EQ(a->enableCount(), 1);
  EXPECT_TRUE(user.usedWasEnabledInOnLoad) << "leased before onLoad";

  user.unloadNode();
  EXPECT_FALSE(a->isEnabled());
  EXPECT_EQ(a->enables, 1);
  EXPECT_EQ(a->disables, 1);
}

TEST(PhObjectLeases, ANamedResourceIsNotUsed) {
  auto a = resource();
  User user;
  user.setNamed(a);
  user.loadNode();
  EXPECT_FALSE(a->isEnabled());
}

TEST(PhObjectLeases, AReadOnlyViewIsNotAUse) {
  auto a = resource();
  User user;
  user._used = a; // behind the setter's back: only peek and used see it
  user.loadNode();
  // `used` reads it on load; peek (read-only) is not a second lease.
  EXPECT_EQ(a->enableCount(), 1);
}

TEST(PhObjectLeases, ChangingItWhileLoadedMovesTheLease) {
  auto a = resource();
  auto b = resource();
  User user;
  user.setUsed(a);
  user.loadNode();

  user.setUsed(b);
  EXPECT_FALSE(a->isEnabled());
  EXPECT_EQ(b->enableCount(), 1);

  // The same one again is no change: nothing goes down and comes back up.
  user.setUsed(b);
  EXPECT_EQ(b->enables, 1);
  EXPECT_EQ(b->disables, 0);

  user.setUsed({});
  EXPECT_FALSE(b->isEnabled());
  user.unloadNode();
  EXPECT_EQ(b->disables, 1);
}

TEST(PhObjectLeases, EachElementOfAListIsUsed) {
  auto a = resource();
  auto b = resource();
  User user;
  user.setList({a, b, a});
  user.loadNode();
  EXPECT_EQ(a->enableCount(), 2);
  EXPECT_EQ(b->enableCount(), 1);

  user.setList({b});
  EXPECT_FALSE(a->isEnabled());
  EXPECT_EQ(b->enableCount(), 1);
  EXPECT_EQ(b->disables, 0);
}

TEST(PhObjectLeases, AChangeThatNamesNothingRereadsEverything) {
  auto a = resource();
  User user;
  user.loadNode();
  user._used = a; // behind the setter's back
  user.setName("renamed");
  EXPECT_FALSE(a->isEnabled()) << "a change to another property";
  user.changedEverything(); // what a script reload says
  EXPECT_TRUE(a->isEnabled());
}

// Thousands of them may move in every step.
TEST(PhObjectLeases, OneThatHoldsNothingIsNotListenedTo) {
  User user;
  user.loadNode();
  EXPECT_FALSE(user.propertyChanged().empty());
  user.unloadNode();
  EXPECT_TRUE(user.propertyChanged().empty());

  PhNode plain;
  plain.setScript(std::make_unique<Idle>()); // before it is loaded
  plain.loadNode();
  EXPECT_FALSE(plain.propertyChanged().empty());
  PhNode late;
  late.loadNode();
  EXPECT_TRUE(late.propertyChanged().empty());
  // Its class may be one that holds something.
  late.setScript(std::make_unique<Idle>());
  EXPECT_FALSE(late.propertyChanged().empty());
  late.unloadNode();
  EXPECT_TRUE(late.propertyChanged().empty());
}

TEST(PhObjectLeases, DestroyingALoadedObjectLetsGo) {
  auto a = resource();
  {
    User user;
    user.setUsed(a);
    user.loadNode();
    EXPECT_TRUE(a->isEnabled());
  }
  EXPECT_FALSE(a->isEnabled());
}

TEST(PhObjectLeases, AResourceUsesWhatItHoldsWhileEnabled) {
  auto inner = resource();
  auto outer = std::make_shared<UsingResource>();
  outer->setInner(inner);
  EXPECT_FALSE(inner->isEnabled());

  outer->enable();
  EXPECT_EQ(inner->enableCount(), 1);
  outer->enable(); // a second holder of the outer one is not a second use
  EXPECT_EQ(inner->enableCount(), 1);

  outer->disable();
  EXPECT_TRUE(inner->isEnabled());
  outer->disable();
  EXPECT_FALSE(inner->isEnabled());
}

namespace {
// Never registered: reflection does not know this class.
class UnreflectedResource : public UsedResource {};
} // namespace

TEST(PhObjectLeases, AResourceOfAnUnreflectedClassIsUsedAsWhatItIsHeldAs) {
  std::shared_ptr<UsedResource> a = std::make_shared<UnreflectedResource>();
  User user;
  user.setUsed(a);
  user.setList({a});
  user.loadNode();
  EXPECT_EQ(a->enableCount(), 2);
  user.unloadNode();
  EXPECT_FALSE(a->isEnabled());
}

namespace {
// Says when it is used and let go, and can refuse to come up.
class Logged : public PhSharedObject {
public:
  Logged(std::string id, std::vector<std::string> &log)
      : PhSharedObject(std::move(id)), _log(log) {}
  bool broken = false;
  int uses = 0;
  void beginUse() override {
    if (broken)
      throw std::runtime_error("broken");
    ++uses;
    _log.push_back("+" + id());
  }
  void endUse() override {
    --uses;
    _log.push_back("-" + id());
  }

private:
  std::vector<std::string> &_log;
};
} // namespace

TEST(PhLease, IsOneUseForAsLongAsItLives) {
  std::vector<std::string> log;
  auto a = std::make_shared<Logged>("a", log);
  std::weak_ptr<Logged> alive = a;
  {
    PhLease lease(a);
    EXPECT_EQ(lease->uses, 1);
    a.reset();
    EXPECT_FALSE(alive.expired()) << "it keeps what it uses";
  }
  EXPECT_TRUE(alive.expired());
  EXPECT_EQ(log, (std::vector<std::string>{"+a", "-a"}));
}

TEST(PhLease, TheNewOneIsUpBeforeTheOldIsLetGo) {
  std::vector<std::string> log;
  auto a = std::make_shared<Logged>("a", log);
  auto b = std::make_shared<Logged>("b", log);
  PhLease lease(a);
  lease = PhLease(b);
  EXPECT_EQ(log, (std::vector<std::string>{"+a", "+b", "-a"}));
  lease.reset();
  lease.reset(); // empty: nothing more to let go
  EXPECT_EQ(b->uses, 0);
  EXPECT_FALSE(lease);
}

TEST(PhLease, MovingItIsNotASecondUse) {
  std::vector<std::string> log;
  auto a = std::make_shared<Logged>("a", log);
  PhLease first(a);
  PhLease second(std::move(first));
  EXPECT_FALSE(first);
  EXPECT_EQ(second.shared(), a);
  first = std::move(second);
  EXPECT_EQ(log, (std::vector<std::string>{"+a"}));
}

TEST(PhLease, WhatDoesNotComeUpIsNotUsed) {
  std::vector<std::string> log;
  auto a = std::make_shared<Logged>("a", log);
  auto broken = std::make_shared<Logged>("broken", log);
  broken->broken = true;
  PhLease lease(a);
  EXPECT_THROW(lease = PhLease(broken), std::runtime_error);
  EXPECT_EQ(lease.shared(), a) << "what it had is still in use";
  EXPECT_EQ(broken->uses, 0);
  lease.reset();
  EXPECT_EQ(log, (std::vector<std::string>{"+a", "-a"}));
}

TEST(PhLease, AnObjectCanUseItselfWithoutOwningItself) {
  std::vector<std::string> log;
  Logged a("a", log);
  {
    const auto use = PhLease<Logged>::borrow(a);
    EXPECT_EQ(a.uses, 1);
  }
  EXPECT_EQ(a.uses, 0);
}

TEST(PhLease, OfNothingIsEmpty) {
  PhLease lease(std::shared_ptr<UsedResource>{});
  EXPECT_FALSE(lease);
}
