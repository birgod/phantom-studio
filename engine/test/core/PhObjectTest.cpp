#include <PhLink.hpp>
#include <PhObject.hpp>
#include <PhSignalInfo.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhTypeTraits.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <utility>

// ──────────────────────────────────────────────────────────────────────────
// PhLink
// ──────────────────────────────────────────────────────────────────────────

TEST(PhLinkTest, ReadsTargetUntilCut) {
  int value = 0;
  PhLinkSource<int> source(&value);
  PhLink<int> link = source.link();
  EXPECT_EQ(link.get(), &value);

  source.cut();
  EXPECT_EQ(link.get(), nullptr);
  EXPECT_FALSE(link);
  source.cut(); // idempotent
}

TEST(PhLinkTest, SourceGoingCutsLinks) {
  int value = 0;
  PhLink<int> link;
  {
    PhLinkSource<int> source(&value);
    link = source.link();
  }
  EXPECT_EQ(link.get(), nullptr);
}

TEST(PhLinkTest, RetargetMovesExistingLinks) {
  int a = 0, b = 0;
  PhLinkSource<int> source(&a);
  PhLink<int> link = source.link();
  source.retarget(&b);
  EXPECT_EQ(link.get(), &b);
}

TEST(PhLinkTest, MoveAssignCutsTheReplacedSource) {
  int a = 0, b = 0;
  PhLinkSource<int> first(&a);
  PhLink<int> toA = first.link();
  first = PhLinkSource<int>(&b);
  EXPECT_EQ(toA.get(), nullptr);
  EXPECT_EQ(first.link().get(), &b);
}

TEST(PhLinkTest, DefaultAndNullLinksReadNull) {
  EXPECT_EQ(PhLink<int>().get(), nullptr);
  EXPECT_EQ(PhLink<int>(nullptr).get(), nullptr);
  EXPECT_EQ(PhLinkSource<int>().link().get(), nullptr);
}

// ──────────────────────────────────────────────────────────────────────────
// PhWeakRef / PhRef
// ──────────────────────────────────────────────────────────────────────────

TEST(PhRefTest, WeakRefReadsNullOnceObjectIsDestroyed) {
  PhWeakRef<PhObject> ref;
  {
    PhObject object("ref-target");
    ref = object.makeWeakRef();
    EXPECT_EQ(ref.get(), &object);
  }
  EXPECT_EQ(ref.get(), nullptr);
}

TEST(PhRefTest, RefKeepsIdAfterTargetIsGone) {
  PhRef<PhObject> ref;
  {
    PhObject object("ref-id");
    ref = &object;
    EXPECT_TRUE(ref.isValid());
  }
  EXPECT_FALSE(ref.isValid());
  EXPECT_EQ(ref.getId(), "ref-id");
}

TEST(PhRefTest, RefFollowsAMovedObject) {
  auto source = std::make_unique<PhObject>("moved");
  PhRef<PhObject> ref(source.get());
  PhObject moved(std::move(*source));
  EXPECT_EQ(ref.get(), &moved);
  source.reset();
  EXPECT_EQ(ref.get(), &moved);
}

TEST(PhRefTest, InvalidateRefsCutsEveryRef) {
  PhObject object("invalidate");
  PhRef<PhObject> ref(&object);
  PhWeakRef<PhObject> weak = object.makeWeakRef();
  object.invalidateRefs();
  EXPECT_FALSE(ref.isValid());
  EXPECT_FALSE(weak.isValid());
  EXPECT_FALSE(object.makeWeakRef().isValid());
}

// Matched by name, not by shape: a type with the same members is no reference.
struct LooksLikeARef {
  using element_type = PhObject;
  PhObject *get() const { return nullptr; }
  bool isValid() const { return false; }
  const std::string &getId() const;
  std::shared_ptr<PhObject> shared() const;
};
static_assert(PhTypeTraits::PhRefPointer<PhRef<PhObject>>);
static_assert(PhTypeTraits::PhWeakRefPointer<PhWeakRef<PhObject>>);
static_assert(!PhTypeTraits::PhRefPointer<LooksLikeARef>);
static_assert(!PhTypeTraits::PhWeakRefPointer<LooksLikeARef>);
static_assert(!PhTypeTraits::PhRefPointer<std::shared_ptr<PhObject>>);

namespace {
// Stands for an asset: shared by its users, kept alive by a reference.
class AssetLike : public PhObject {
public:
  using PhObject::PhObject;
  bool isHeldByReferences() const override { return true; }
};
class DerivedAsset : public AssetLike {
public:
  using AssetLike::AssetLike;
};
} // namespace

TEST(PhRefTest, AnAssetIsHeld) {
  auto asset = std::make_shared<AssetLike>("asset");
  std::weak_ptr<AssetLike> alive = asset;
  PhRef<AssetLike> ref = asset;
  asset.reset();
  ASSERT_FALSE(alive.expired()) << "the reference keeps it";
  EXPECT_EQ(ref->getId(), "asset");
  EXPECT_EQ(ref.getId(), "asset");
  EXPECT_NE(ref.shared(), nullptr);
  ref.reset();
  EXPECT_TRUE(alive.expired());
}

TEST(PhRefTest, AnObjectHandedOverSharedIsStillOnlyWatched) {
  // A component is owned by its node through a shared_ptr. A reference to it
  // must not become a second owner.
  auto object = std::make_shared<PhObject>("component");
  std::weak_ptr<PhObject> alive = object;
  PhRef<PhObject> ref = object;
  EXPECT_EQ(ref.shared(), nullptr);
  EXPECT_EQ(ref.get(), object.get());
  object.reset();
  EXPECT_TRUE(alive.expired());
  EXPECT_FALSE(ref.isValid());
  EXPECT_EQ(ref.getId(), "component");
}

TEST(PhRefTest, OneSpellingDecidesByWhatItIsGiven) {
  auto asset = std::make_shared<AssetLike>("asset");
  PhObject node("node");
  PhRef<PhObject> ref = asset; // held
  EXPECT_EQ(ref.shared(), asset);
  ref = &node; // watched
  EXPECT_EQ(ref.shared(), nullptr);
  EXPECT_EQ(ref.get(), &node);
  ref = nullptr;
  EXPECT_FALSE(ref.isValid());
  EXPECT_TRUE(ref.getId().empty());
}

TEST(PhRefTest, AReferenceToADerivedAssetConverts) {
  PhRef<AssetLike> ref = std::make_shared<DerivedAsset>("derived");
  EXPECT_EQ(ref.getId(), "derived");
  PhRef<PhObject> base = ref;
  EXPECT_EQ(base.get(), ref.get());
  EXPECT_NE(base.shared(), nullptr);
}

TEST(PhObjectTest, EmitsPropertyChangedSignalForName) {
  PhObject object("object-id");

  uint64_t receivedRevision = 0;
  std::string receivedProperty;
  PhObject *receivedObject = nullptr;

  object.onPropertyChanged([&](const PhPropertyChangeEvent &event) {
    receivedObject = event.object;
    receivedProperty = event.propertyPath;
    receivedRevision = event.revision;
  });

  object.setName("Camera");

  EXPECT_EQ(receivedObject, &object);
  EXPECT_EQ(receivedProperty, "name");
  EXPECT_EQ(receivedRevision, object.getPropertyRevision());
}

TEST(PhObjectTest, DisconnectPropertyChangedStopsCallbacks) {
  PhObject object("object-id");

  int callCount = 0;
  auto connection = object.onPropertyChanged(
      [&](const PhPropertyChangeEvent &) { ++callCount; });

  object.setName("A");
  object.disconnectPropertyChanged(connection);
  object.setName("B");

  EXPECT_EQ(callCount, 1);
}

// ──────────────────────────────────────────────────────────────────────────
// propertyChanged signal via reflection
// ──────────────────────────────────────────────────────────────────────────

TEST(PhObjectSignalReflectionTest, SignalRegistered) {
  auto *typeInfo = PhTypeRegistry::getType<PhObject>();
  ASSERT_NE(typeInfo, nullptr);

  auto *sig = typeInfo->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);
  // The same type, which is not to say the same object: a type the engine and
  // this binary both name has a type_info in each.
  ASSERT_NE(sig->getEventTypeId(), nullptr);
  EXPECT_TRUE(*sig->getEventTypeId() == typeid(PhPropertyChangeEvent));
}

TEST(PhObjectSignalReflectionTest, ConnectViaReflectionReceivesEvent) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");
  std::string receivedPath;
  uint64_t receivedRevision = 0;

  auto id = sig->connect(&object, [&](const void *ptr) {
    const auto *event = static_cast<const PhPropertyChangeEvent *>(ptr);
    receivedPath = event->propertyPath;
    receivedRevision = event->revision;
  });

  object.setName("reflected");

  EXPECT_EQ(receivedPath, "name");
  EXPECT_GT(receivedRevision, 0u);

  sig->disconnect(&object, id);
}

TEST(PhObjectSignalReflectionTest, DisconnectViaReflectionStopsCallbacks) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");
  int callCount = 0;
  auto id = sig->connect(&object, [&](const void *) { ++callCount; });

  object.setName("first");
  sig->disconnect(&object, id);
  object.setName("second");

  EXPECT_EQ(callCount, 1);
}

TEST(PhObjectSignalReflectionTest, MultipleConnectionsAllReceive) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");
  int count1 = 0, count2 = 0;
  auto id1 = sig->connect(&object, [&](const void *) { ++count1; });
  auto id2 = sig->connect(&object, [&](const void *) { ++count2; });

  object.setName("hello");

  EXPECT_EQ(count1, 1);
  EXPECT_EQ(count2, 1);

  sig->disconnect(&object, id1);
  sig->disconnect(&object, id2);
}

TEST(PhObjectSignalReflectionTest, EventDataMatchesDirectCallback) {
  auto *sig = PhTypeRegistry::getType<PhObject>()->getSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");

  PhPropertyChangeEvent directEvent;
  object.onPropertyChanged(
      [&](const PhPropertyChangeEvent &e) { directEvent = e; });

  PhPropertyChangeEvent reflectedEvent;
  auto id = sig->connect(&object, [&](const void *ptr) {
    reflectedEvent = *static_cast<const PhPropertyChangeEvent *>(ptr);
  });

  object.setName("sync-test");

  EXPECT_EQ(directEvent.propertyPath, reflectedEvent.propertyPath);
  EXPECT_EQ(directEvent.revision, reflectedEvent.revision);
  EXPECT_EQ(directEvent.object, reflectedEvent.object);

  sig->disconnect(&object, id);
}
