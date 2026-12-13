#include <reflection/PhMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/PhResource.hpp>
#include <scene/PhSceneObject.hpp>

#include <memory>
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
class User : public PhSceneObject {
public:
  PhRef<UsedResource> used;
  PhRef<UsedResource> named;
  std::vector<std::shared_ptr<UsedResource>> list;
  bool usedWasEnabledInOnLoad = false;

  PhRef<UsedResource> getUsed() const { return used; }
  void setUsed(PhRef<UsedResource> r) {
    used = std::move(r);
    notifyPropertyChanged("used");
  }
  PhRef<UsedResource> getNamed() const { return named; }
  void setNamed(PhRef<UsedResource> r) {
    named = std::move(r);
    notifyPropertyChanged("named");
  }
  std::vector<std::shared_ptr<UsedResource>> getList() const { return list; }
  void setList(std::vector<std::shared_ptr<UsedResource>> l) {
    list = std::move(l);
    notifyPropertyChanged("list");
  }
  PhRef<UsedResource> peek() const { return used; }
  void changedEverything() { notifyPropertyChanged(); }

  void onLoad() override { usedWasEnabledInOnLoad = used && used->isEnabled(); }
};

// A resource that uses another, as a material uses its textures.
class UsingResource : public PhResource {
public:
  PhRef<UsedResource> inner;
  PhRef<UsedResource> getInner() const { return inner; }
  void setInner(PhRef<UsedResource> r) {
    inner = std::move(r);
    notifyPropertyChanged("inner");
  }
};

std::shared_ptr<UsedResource> resource() {
  return std::make_shared<UsedResource>();
}

} // namespace

PH_REGISTRATION {
  PhType<UsedResource>("UsesTestUsedResource").base_class<PhResource>();
  PhType<User>("UsesTestUser")
      .base_class<PhSceneObject>()
      .property("used", &User::getUsed, &User::setUsed)
      .property("named", &User::getNamed, &User::setNamed)
      .meta(PhMeta::NoClaim, true)
      .property("list", &User::getList, &User::setList)
      .meta(PhMeta::RefElement, "UsesTestUsedResource")
      .readonly_property("peek", &User::peek);
  PhType<UsingResource>("UsesTestUsingResource")
      .base_class<PhResource>()
      .property("inner", &UsingResource::getInner, &UsingResource::setInner);
}

TEST(PhResourceUses, ASceneObjectUsesWhatItHoldsWhileLoaded) {
  auto a = resource();
  User user;
  user.setUsed(a);
  EXPECT_FALSE(a->isEnabled());

  user.sceneLoad();
  EXPECT_EQ(a->getEnableCount(), 1);
  EXPECT_TRUE(user.usedWasEnabledInOnLoad) << "claimed before onLoad";

  user.sceneUnload();
  EXPECT_FALSE(a->isEnabled());
  EXPECT_EQ(a->enables, 1);
  EXPECT_EQ(a->disables, 1);
}

TEST(PhResourceUses, ANamedResourceIsNotUsed) {
  auto a = resource();
  User user;
  user.setNamed(a);
  user.sceneLoad();
  EXPECT_FALSE(a->isEnabled());
}

TEST(PhResourceUses, AReadOnlyViewIsNotAUse) {
  auto a = resource();
  User user;
  user.used = a; // behind the setter's back: only peek and used see it
  user.sceneLoad();
  // `used` reads it on load; peek (read-only) is not a second claim.
  EXPECT_EQ(a->getEnableCount(), 1);
}

TEST(PhResourceUses, ChangingItWhileLoadedMovesTheClaim) {
  auto a = resource();
  auto b = resource();
  User user;
  user.setUsed(a);
  user.sceneLoad();

  user.setUsed(b);
  EXPECT_FALSE(a->isEnabled());
  EXPECT_EQ(b->getEnableCount(), 1);

  // The same one again is no change: nothing goes down and comes back up.
  user.setUsed(b);
  EXPECT_EQ(b->enables, 1);
  EXPECT_EQ(b->disables, 0);

  user.setUsed({});
  EXPECT_FALSE(b->isEnabled());
  user.sceneUnload();
  EXPECT_EQ(b->disables, 1);
}

TEST(PhResourceUses, EachElementOfAListIsUsed) {
  auto a = resource();
  auto b = resource();
  User user;
  user.setList({a, b, a});
  user.sceneLoad();
  EXPECT_EQ(a->getEnableCount(), 2);
  EXPECT_EQ(b->getEnableCount(), 1);

  user.setList({b});
  EXPECT_FALSE(a->isEnabled());
  EXPECT_EQ(b->getEnableCount(), 1);
  EXPECT_EQ(b->disables, 0);
}

TEST(PhResourceUses, AChangeThatNamesNothingRereadsEverything) {
  auto a = resource();
  User user;
  user.sceneLoad();
  user.used = a; // behind the setter's back
  user.setName("renamed");
  EXPECT_FALSE(a->isEnabled()) << "a change to another property";
  user.changedEverything(); // what a script reload says
  EXPECT_TRUE(a->isEnabled());
}

TEST(PhResourceUses, DestroyingALoadedObjectLetsGo) {
  auto a = resource();
  {
    User user;
    user.setUsed(a);
    user.sceneLoad();
    EXPECT_TRUE(a->isEnabled());
  }
  EXPECT_FALSE(a->isEnabled());
}

TEST(PhResourceUses, MovingALoadedObjectKeepsFollowingIt) {
  auto a = resource();
  auto b = resource();
  User moved;
  {
    User user;
    user.setUsed(a);
    user.sceneLoad();
    moved = std::move(user);
  }
  EXPECT_TRUE(a->isEnabled()) << "the move took the claim along";
  moved.setUsed(b);
  EXPECT_FALSE(a->isEnabled());
  EXPECT_TRUE(b->isEnabled());
}

TEST(PhResourceUses, AResourceUsesWhatItHoldsWhileEnabled) {
  auto inner = resource();
  auto outer = std::make_shared<UsingResource>();
  outer->setInner(inner);
  EXPECT_FALSE(inner->isEnabled());

  outer->enable();
  EXPECT_EQ(inner->getEnableCount(), 1);
  outer->enable(); // a second holder of the outer one is not a second use
  EXPECT_EQ(inner->getEnableCount(), 1);

  outer->disable();
  EXPECT_TRUE(inner->isEnabled());
  outer->disable();
  EXPECT_FALSE(inner->isEnabled());
}

namespace {
// Never registered: reflection does not know this class.
class UnreflectedResource : public UsedResource {};
} // namespace

TEST(PhResourceUses, AResourceOfAnUnreflectedClassIsUsedAsWhatItIsHeldAs) {
  std::shared_ptr<UsedResource> a = std::make_shared<UnreflectedResource>();
  User user;
  user.setUsed(a);
  user.setList({a});
  user.sceneLoad();
  EXPECT_EQ(a->getEnableCount(), 2);
  user.sceneUnload();
  EXPECT_FALSE(a->isEnabled());
}
