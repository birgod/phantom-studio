#include <core/PhNode.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectRegistry.hpp>
#include <core/PhObjectScript.hpp>
#include <core/PhSharedObject.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhSignalInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhTypeTraits.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

// ──────────────────────────────────────────────────────────────────────────
// PhRef
// ──────────────────────────────────────────────────────────────────────────

TEST(PhRefTest, ReadsNullOnceObjectIsDestroyed) {
  PhRef<PhObject> ref;
  {
    PhObject object("ref-target");
    ref = &object;
    EXPECT_EQ(ref.get(), &object);
  }
  EXPECT_EQ(ref.get(), nullptr);
  EXPECT_FALSE(ref);
}

TEST(PhRefTest, RefKeepsIdAfterTargetIsGone) {
  PhRef<PhObject> ref;
  {
    PhObject object("ref-id");
    ref = &object;
    EXPECT_TRUE(ref.isValid());
  }
  EXPECT_FALSE(ref.isValid());
  EXPECT_EQ(ref.id(), "ref-id");
}

// A model's texture is named once the model is published, after its materials
// refer to it.
TEST(PhRefTest, AnIdGivenLaterReachesTheReferencesThereAre) {
  PhRef<PhObject> ref;
  {
    PhObject object("before");
    ref = &object;
    const std::string &held = ref.id();
    object.setId("after");
    EXPECT_EQ(ref.id(), "after");
    EXPECT_EQ(held, "before") << "what was handed out stays readable";
  }
  EXPECT_EQ(ref.id(), "after");
}

TEST(PhRefTest, InvalidateRefsCutsEveryRef) {
  PhObject object("invalidate");
  PhRef<PhObject> ref(&object);
  object.invalidateRefs();
  EXPECT_FALSE(ref.isValid());
  EXPECT_FALSE(PhRef<PhObject>(&object).isValid()) << "nor any made after";
}

// An object's address is who it is: a script host, a reference or an owner
// points back at it.
static_assert(!std::is_move_constructible_v<PhObject>);
static_assert(!std::is_move_assignable_v<PhObject>);

// Matched by name, not by shape: a type with the same members is no reference.
struct LooksLikeARef {
  using element_type = PhObject;
  PhObject *get() const { return nullptr; }
  bool isValid() const { return false; }
  const std::string &id() const;
  std::shared_ptr<PhObject> shared() const;
};
static_assert(PhTypeTraits::PhRefPointer<PhRef<PhObject>>);
static_assert(!PhTypeTraits::PhRefPointer<LooksLikeARef>);
static_assert(!PhTypeTraits::PhRefPointer<std::shared_ptr<PhObject>>);

namespace {
// Stands for an asset: shared by its users, kept alive by a reference.
class AssetLike : public PhSharedObject {
public:
  using PhSharedObject::PhSharedObject;
  void beginUse() override {}
  void endUse() override {}
};
class DerivedAsset : public AssetLike {
public:
  using AssetLike::AssetLike;
};
} // namespace

// What is built anew in the place of another goes on being what was referred
// to.
TEST(PhRefTest, ReferencesGoOverToWhatTakesTheObjectsPlace) {
  auto first = std::make_unique<PhObject>("first");
  PhObject other("other");
  const PhRef<PhObject> ref(first.get());
  const PhRef<PhObject> own(&other);
  other.takeRefsOf(*first);
  EXPECT_EQ(ref.get(), &other);
  EXPECT_EQ(ref.id(), "other");
  first.reset();
  EXPECT_EQ(ref.get(), &other);
  EXPECT_EQ(own.get(), &other);
  {
    PhObject third("third");
    third.takeRefsOf(other); // and on, with all it had taken
    EXPECT_EQ(ref.get(), &third);
    EXPECT_EQ(own.get(), &third);
    third.setId("renamed");
    EXPECT_EQ(ref.id(), "renamed");
    EXPECT_EQ(PhRef<PhObject>(&other).get(), nullptr);
  }
  EXPECT_FALSE(ref.isValid());
  EXPECT_FALSE(own.isValid());
}

TEST(PhRefTest, AnAssetIsHeld) {
  auto asset = std::make_shared<AssetLike>("asset");
  std::weak_ptr<AssetLike> alive = asset;
  PhRef<AssetLike> ref = asset;
  asset.reset();
  ASSERT_FALSE(alive.expired()) << "the reference keeps it";
  EXPECT_EQ(ref->id(), "asset");
  EXPECT_EQ(ref.id(), "asset");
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
  EXPECT_EQ(ref.id(), "component");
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
  EXPECT_TRUE(ref.id().empty());
}

TEST(PhRefTest, AReferenceToADerivedAssetConverts) {
  PhRef<AssetLike> ref = std::make_shared<DerivedAsset>("derived");
  EXPECT_EQ(ref.id(), "derived");
  PhRef<PhObject> base = ref;
  EXPECT_EQ(base.get(), ref.get());
  EXPECT_NE(base.shared(), nullptr);
}

TEST(PhObjectRegistryTest, FindsALiveObjectByItsId) {
  {
    PhObject object("registered");
    EXPECT_EQ(PhObjectRegistry::find("registered").get(), &object);
    object.setId("renamed");
    EXPECT_FALSE(PhObjectRegistry::find("registered"));
    EXPECT_EQ(PhObjectRegistry::find("renamed").get(), &object);
  }
  EXPECT_FALSE(PhObjectRegistry::find("renamed"));
  EXPECT_FALSE(PhObjectRegistry::find(""));
}

TEST(PhObjectRegistryTest, TheOlderOfTwoAnswersAgainOnceTheNewerIsGone) {
  PhObject older("twice");
  {
    PhObject newer("twice");
    EXPECT_EQ(PhObjectRegistry::find("twice").get(), &newer);
  }
  EXPECT_EQ(PhObjectRegistry::find("twice").get(), &older);
}

TEST(PhObjectRegistryTest, TheOlderGoingLeavesTheNewer) {
  auto older = std::make_unique<PhObject>("twice");
  PhObject newer("twice");
  older.reset();
  EXPECT_EQ(PhObjectRegistry::find("twice").get(), &newer);
}

TEST(PhObjectRegistryTest, WhatItFindsIsWatchedAndSaysWhoseItIs) {
  const int owner = 0;
  PhRef<PhObject> found;
  {
    PhObject object("watched");
    object.setAffinity(&owner);
    found = PhObjectRegistry::find("watched");
    EXPECT_EQ(found.id(), "watched");
    EXPECT_EQ(found.affinity(), &owner);
    object.invalidateRefs();
    EXPECT_FALSE(PhObjectRegistry::find("watched")) << "it is going";
  }
  EXPECT_FALSE(found);
}

// Its PhObject is not at its own address, as a server's is not when it is one
// beside its subsystem base.
struct CallableBefore {
  virtual ~CallableBefore() = default;
  int before = 5;
};
class CallableObject : public CallableBefore, public PhObject {
public:
  int held() const { return before; }
  int sum(int a, int b) { return before + a + b; }
  int sum(int a, int b, int c) { return before + a + b + c; }
  std::string describe(int v) { return "int:" + std::to_string(v); }
  std::string describe(const std::string &v) { return "text:" + v; }
};
class CallableChild : public CallableObject {};

static void registerCallable() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhType<CallableObject>("CallableObject")
        .base<PhObject>()
        .constructor<>()
        .readOnlyProperty("held", &CallableObject::held)
        .method<int(int, int)>("sum", &CallableObject::sum)
        .method<int(int, int, int)>("sum", &CallableObject::sum)
        .method<std::string(int)>("describe", &CallableObject::describe)
        .method<std::string(const std::string &)>("describe",
                                                  &CallableObject::describe);
    PhType<CallableChild>("CallableChild")
        .base<CallableObject>()
        .constructor<>();
  });
}

TEST(PhObjectTest, InvokePicksTheOverloadTheArgumentsFit) {
  registerCallable();
  CallableObject object;
  EXPECT_EQ(object.invoke("sum", {1, 2}).toInt32(), 8);
  EXPECT_EQ(object.invoke("sum", {1, 2, 3}).toInt32(), 11);
  EXPECT_EQ(object.invoke("describe", {4}).toString(), "int:4");
  EXPECT_EQ(object.invoke("describe", {std::string("x")}).toString(), "text:x");
  EXPECT_THROW(object.invoke("sum", {1}), std::runtime_error);
  EXPECT_THROW(object.invoke("missing"), std::runtime_error);

  CallableChild child;
  EXPECT_EQ(child.invoke("sum", {1, 2, 3}).toInt32(), 11);
}

TEST(PhObjectTest, AMemberIsReachedOnWhicheverBaseDeclaresIt) {
  registerCallable();
  CallableChild object;
  object.setName("before");
  EXPECT_EQ(object.getProperty("name").toString(), "before");
  EXPECT_EQ(object.getProperty("held").toInt32(), 5);
  EXPECT_TRUE(object.setProperty("name", std::string("after")));
  EXPECT_EQ(object.name(), "after");
  EXPECT_TRUE(
      object.invoke("isInstanceOf", {std::string("CallableObject")}).toBool());
}

TEST(PhObjectTest, EmitsPropertyChangedSignalForName) {
  PhObject object("object-id");

  uint64_t receivedRevision = 0;
  std::string receivedProperty;
  PhObject *receivedObject = nullptr;

  object.propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    receivedObject = event.object;
    receivedProperty = event.propertyPath;
    receivedRevision = event.revision;
  });

  object.setName("Camera");

  EXPECT_EQ(receivedObject, &object);
  EXPECT_EQ(receivedProperty, "name");
  EXPECT_EQ(receivedRevision, object.propertyRevision());
}

TEST(PhObjectTest, DisconnectPropertyChangedStopsCallbacks) {
  PhObject object("object-id");

  int callCount = 0;
  auto connection = object.propertyChanged().connect(
      [&](const PhPropertyChangeEvent &) { ++callCount; });

  object.setName("A");
  object.propertyChanged().disconnect(connection);
  object.setName("B");

  EXPECT_EQ(callCount, 1);
}

// ──────────────────────────────────────────────────────────────────────────
// propertyChanged signal via reflection
// ──────────────────────────────────────────────────────────────────────────

TEST(PhObjectSignalReflectionTest, SignalRegistered) {
  auto *typeInfo = PhTypeRegistry::getType<PhObject>();
  ASSERT_NE(typeInfo, nullptr);

  auto *sig = typeInfo->findSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);
  // The same type, which is not to say the same object: a type the engine and
  // this binary both name has a type_info in each.
  ASSERT_NE(sig->eventTypeId(), nullptr);
  EXPECT_TRUE(*sig->eventTypeId() == typeid(PhPropertyChangeEvent));
}

TEST(PhObjectSignalReflectionTest, ConnectViaReflectionReceivesEvent) {
  auto *sig =
      PhTypeRegistry::getType<PhObject>()->findSignal("propertyChanged");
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
  auto *sig =
      PhTypeRegistry::getType<PhObject>()->findSignal("propertyChanged");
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
  auto *sig =
      PhTypeRegistry::getType<PhObject>()->findSignal("propertyChanged");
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
  auto *sig =
      PhTypeRegistry::getType<PhObject>()->findSignal("propertyChanged");
  ASSERT_NE(sig, nullptr);

  PhObject object("test-id");

  PhPropertyChangeEvent directEvent;
  object.propertyChanged().connect(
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

// ──────────────────────────────────────────────────────────────────────────
// PhObjectScript
// ──────────────────────────────────────────────────────────────────────────

namespace {

// Writes down what its object asks of it. Implements onUpdate only.
class RecordingScript : public PhObjectScript {
public:
  explicit RecordingScript(std::vector<std::string> &log) : _log(log) {}

  PhTypeInfo *type() const override { return reported; }
  void load() override { _log.push_back("load"); }
  void start() override { _log.push_back("start"); }
  void stop() override { _log.push_back("stop"); }
  void unload() override { _log.push_back("unload"); }
  bool reload() override {
    _log.push_back("reload");
    return true;
  }
  std::optional<PhVariant> callHook(std::string_view hook,
                                    std::span<const PhVariant> args) override {
    if (hook != "onUpdate")
      return std::nullopt;
    _log.push_back("onUpdate " + args[0].toString());
    return PhVariant(7);
  }

  PhTypeInfo *reported = nullptr;

private:
  std::vector<std::string> &_log;
};

} // namespace

TEST(PhObjectScriptTest, ANodeDrivesItsScriptAlongWithItself) {
  std::vector<std::string> log;
  PhNode node;
  node.setScript(std::make_unique<RecordingScript>(log));
  node.loadNode();
  node.startNode();
  node.updateNode(0.5);
  node.stopNode();
  node.unloadNode();
  EXPECT_EQ(log, (std::vector<std::string>{
                     "load", "start", "onUpdate " + PhVariant(0.5).toString(),
                     "stop", "unload"}));
}

TEST(PhObjectScriptTest, AnObjectIsOfItsScriptsTypeOnceThereIsOne) {
  std::vector<std::string> log;
  PhNode node;
  auto script = std::make_unique<RecordingScript>(log);
  RecordingScript *made = script.get();
  node.setScript(std::move(script));
  EXPECT_EQ(node.typeName(), "Node") << "a script with no class bound";
  made->reported = PhTypeRegistry::findType("Object");
  EXPECT_EQ(node.typeName(), "Object");
}

TEST(PhObjectScriptTest, AHookAnswersOnlyWhenTheScriptDoes) {
  std::vector<std::string> log;
  PhObject object;
  EXPECT_FALSE(phCallScriptHook(&object, "onUpdate", 1.0));
  EXPECT_FALSE(object.reloadScript());

  object.setScript(std::make_unique<RecordingScript>(log));
  EXPECT_TRUE(phCallScriptHook(&object, "onUpdate", 1.0));
  EXPECT_EQ(phCallScriptHookFor<int>(&object, "onUpdate", 1.0), 7);
  EXPECT_FALSE(phCallScriptHook(&object, "onStart"));
  EXPECT_EQ(phCallScriptHookFor<int>(&object, "onStart"), std::nullopt);
}

TEST(PhObjectScriptTest, ReloadingTellsWhoeverShowsTheObject) {
  std::vector<std::string> log;
  PhObject object;
  object.setScript(std::make_unique<RecordingScript>(log));
  int told = 0;
  object.propertyChanged().connect(
      [&](const PhPropertyChangeEvent &) { ++told; });
  EXPECT_TRUE(object.reloadScript());
  EXPECT_EQ(told, 1);
}
