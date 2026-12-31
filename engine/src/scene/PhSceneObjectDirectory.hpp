#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class PhObject;
class PhScene;
enum class PhGraphPortDirection;
enum class PhGraphPortKind;

struct PH_API PhSceneResourceReference {
  std::string propertyName;
  std::string refTypeName;
  std::string resourceId;
  std::string resourceName;
  int elementIndex = -1;
};

// A graph node's port, as a caller wiring the graph needs it: the id a
// connection takes and the name it is known by.
struct PH_API PhSceneObjectPort {
  std::string id;
  std::string name;
  PhGraphPortDirection direction{};
  PhGraphPortKind kind{};
  std::string dataType;
  std::string drivesProperty; // the property this input drives, if any
};

// A component of a plugin that is not loaded, kept on its node as the file had
// it (PhAbsentComponent): nothing runs it, and it cannot be edited until the
// plugin is on again.
struct PH_API PhSceneAbsentComponent {
  std::string typeName;
  std::string id;
  // Where it sat among the node's components, counting these too.
  int index = -1;
};

// An expression on the object (PhObjectExpressions).
struct PH_API PhSceneObjectExpression {
  std::string key; // "position.x"
  std::string text;
  PhVariant result; // nothing when it has no answer
  std::string error;
  bool driving = false; // the property has its value now
};

// What the objects of one type show, by name: said once for all of them, not
// in each of thousands of entries.
struct PH_API PhSceneObjectNames {
  std::vector<std::string> values;   // sorted, each once
  std::vector<std::string> editable; // as the type has them
  bool operator==(const PhSceneObjectNames &) const = default;
};

// The names of what an object lets be edited, read as a list of them.
class PH_API PhSceneObjectEditable {
public:
  PhSceneObjectEditable() = default;
  PhSceneObjectEditable(std::shared_ptr<const PhSceneObjectNames> names)
      : _names(std::move(names)) {}

  operator const std::vector<std::string> &() const;
  auto begin() const { return list().begin(); }
  auto end() const { return list().end(); }
  size_t size() const { return list().size(); }
  bool empty() const { return list().empty(); }

private:
  const std::vector<std::string> &list() const { return *this; }

  std::shared_ptr<const PhSceneObjectNames> _names;
};

// The values an object shows, read as a map of them by name.
class PH_API PhSceneObjectValues {
public:
  using Map = std::unordered_map<std::string, PhVariant>;
  struct Value {
    const std::string &first;
    const PhVariant &second;
  };

  class Iterator {
  public:
    using iterator_category = std::input_iterator_tag;
    using value_type = Value;
    using difference_type = std::ptrdiff_t;
    struct pointer {
      Value value;
      const Value *operator->() const { return &value; }
    };
    using reference = Value;

    Iterator() = default;
    Value operator*() const {
      return {_of->_names->values[_at], _of->_values[_at]};
    }
    pointer operator->() const { return {**this}; }
    Iterator &operator++() {
      ++_at;
      skip();
      return *this;
    }
    Iterator operator++(int) {
      Iterator before = *this;
      ++*this;
      return before;
    }
    bool operator==(const Iterator &) const = default;

  private:
    friend class PhSceneObjectValues;
    Iterator(const PhSceneObjectValues &of, size_t at) : _of(&of), _at(at) {}
    // What has no value is not in it.
    void skip() {
      while (_at < _of->_values.size() && !_of->_values[_at].isValid())
        ++_at;
    }

    const PhSceneObjectValues *_of = nullptr;
    size_t _at = 0;
  };

  PhSceneObjectValues() = default;
  explicit PhSceneObjectValues(const Map &values);
  // One for each name of `names`, in their order; an invalid one is none.
  PhSceneObjectValues(std::shared_ptr<const PhSceneObjectNames> names,
                      std::vector<PhVariant> values)
      : _names(std::move(names)), _values(std::move(values)) {}

  Iterator begin() const {
    Iterator first(*this, 0);
    first.skip();
    return first;
  }
  Iterator end() const { return Iterator(*this, _values.size()); }
  size_t size() const {
    return static_cast<size_t>(std::distance(begin(), end()));
  }
  bool empty() const { return begin() == end(); }
  Iterator find(std::string_view name) const;
  bool contains(std::string_view name) const { return find(name) != end(); }
  // ⚠️ Throws std::out_of_range when it has none, as a map does.
  const PhVariant &at(std::string_view name) const;
  Map map() const;

private:
  std::shared_ptr<const PhSceneObjectNames> _names;
  std::vector<PhVariant> _values;
};

// A few texts by name, read as a map of them: most objects have none, which a
// map makes room for all the same.
class PhSceneObjectTexts {
public:
  using Map = std::unordered_map<std::string, std::string>;
  using Texts = std::vector<std::pair<std::string, std::string>>;

  PhSceneObjectTexts() = default;
  explicit PhSceneObjectTexts(const Map &texts)
      : _texts(texts.begin(), texts.end()) {}

  Texts::const_iterator begin() const { return _texts.begin(); }
  Texts::const_iterator end() const { return _texts.end(); }
  size_t size() const { return _texts.size(); }
  bool empty() const { return _texts.empty(); }
  Texts::const_iterator find(std::string_view name) const {
    return std::find_if(begin(), end(), [name](const auto &each) {
      return each.first == name;
    });
  }
  bool contains(std::string_view name) const { return find(name) != end(); }
  // ⚠️ Throws std::out_of_range when there is none, as a map does.
  const std::string &at(std::string_view name) const {
    const auto found = find(name);
    if (found == end())
      throw std::out_of_range("no text of that name");
    return found->second;
  }
  // Of one name once.
  void add(std::string name, std::string text) {
    _texts.emplace_back(std::move(name), std::move(text));
  }
  Map map() const { return Map(begin(), end()); }

private:
  Texts _texts;
};

// Whether an entry was looked up since it was made. A copy was not.
class PhSceneObjectRead {
public:
  PhSceneObjectRead() = default;
  PhSceneObjectRead(const PhSceneObjectRead &) {}
  PhSceneObjectRead &operator=(const PhSceneObjectRead &) { return *this; }

  // True the first time.
  bool note() const {
    return !_isRead.load(std::memory_order_relaxed) &&
           !_isRead.exchange(true, std::memory_order_relaxed);
  }

private:
  mutable std::atomic<bool> _isRead = false;
};

struct PH_API PhSceneObjectDirectoryEntry {
  std::string id;
  std::string parentId;
  std::string name;
  std::string objectKind;
  std::string typeName;
  std::string tag;
  PhSceneObjectEditable editableProperties;
  // Of a node's transform, what something else decides now ("size.x": a layout
  // the layer is in), so that no edit takes.
  std::vector<std::string> decidedProperties;
  PhSceneObjectValues propertyValues;
  // Dropdown choices for properties that declare a PhMeta::OptionsMethod,
  // resolved here because only the runtime thread may call into the live
  // object. Values are newline-separated, as the method returns them.
  PhSceneObjectTexts propertyOptions;
  // Why this object is broken, in the author's words rather than the engine's:
  // a script that does not compile, a class whose file was deleted. Empty when
  // there is nothing wrong.
  //
  // Carried on the object and not among the properties because the object that
  // needs it most is the one whose properties are missing -- a scripted
  // component with no class has nothing else to show.
  std::string error;
  // The script this object runs, if it runs one: the class it reports and the
  // asset it is in. The panel opens and removes it from here.
  std::string scriptClass;
  std::string scriptAsset;
  bool scriptMissing = false;
  // Set when this object's type needs a physics feature its world's backend
  // does not have (e.g. a tendon under a backend with no constraint solver).
  // Names the feature, so the panel can say why the object is inert.
  std::string unsupportedFeature;
  // Unsupported capability per property. Unlike unsupportedFeature this only
  // disables the affected row, leaving the rest of the component editable.
  PhSceneObjectTexts unsupportedProperties;
  std::vector<PhSceneResourceReference> resourceReferences;
  // Graph nodes only. In the snapshot, so a caller wiring the graph reads the
  // ports with the rest of the tree instead of reaching into the live scene.
  std::vector<PhSceneObjectPort> ports;
  std::vector<PhSceneObjectExpression> expressions;
  // Nodes only: the components it keeps for plugins that are not loaded.
  std::vector<PhSceneAbsentComponent> absentComponents;
  int siblingIndex = -1;
  // Its own, whatever a preview shows (PhAnimationPreview).
  bool active = true;
  bool hiddenInHierarchy = false;
  // A model used as one part made it: it is neither named, moved nor taken
  // away (PhNodeFlag::OfModel).
  bool ofModel = false;
  bool locked = false;            // self lock
  bool lockedInHierarchy = false; // self or ancestor locked
  bool transformLocked = false;   // a node's transform lock (own)
  PhSceneObjectRead read;         // by the two of the directory that find it
};

struct PH_API PhSceneObjectKind {
  static constexpr std::string_view Object = "object";
  // A node of any kind (PhSceneNode: a 3D node, a layer, a 2D node) and a
  // component on one. Which kind is the scene's: one scene holds one kind.
  static constexpr std::string_view Node = "node";
  static constexpr std::string_view Component = "component";
  static constexpr std::string_view GraphNode = "graphNode";
};

// The entries of a directory, read as a list of them. Each is shared with the
// directories before it that said the same of the object, so that a big scene
// is not copied for the one thing in it that is moved; and so are the pages the
// list of them is in.
class PhSceneObjectEntries {
public:
  using Shared = std::shared_ptr<const PhSceneObjectDirectoryEntry>;

  class Iterator {
  public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = PhSceneObjectDirectoryEntry;
    using difference_type = std::ptrdiff_t;
    using pointer = const PhSceneObjectDirectoryEntry *;
    using reference = const PhSceneObjectDirectoryEntry &;

    Iterator() = default;
    Iterator(const PhSceneObjectEntries &of, size_t page)
        : _of(&of), _page(page) {}
    reference operator*() const { return *(*_of->_pages[_page])[_at]; }
    pointer operator->() const { return &**this; }
    Iterator &operator++() {
      if (++_at == _of->_pages[_page]->size()) {
        ++_page;
        _at = 0;
      }
      return *this;
    }
    Iterator operator++(int) {
      Iterator before = *this;
      ++*this;
      return before;
    }
    bool operator==(const Iterator &) const = default;

  private:
    const PhSceneObjectEntries *_of = nullptr;
    size_t _page = 0;
    size_t _at = 0;
  };

  Iterator begin() const { return Iterator(*this, 0); }
  Iterator end() const { return Iterator(*this, _pages.size()); }
  size_t size() const { return _size; }
  bool empty() const { return _size == 0; }
  const PhSceneObjectDirectoryEntry &operator[](size_t index) const {
    const size_t page = pageOf(index);
    return *(*_pages[page])[index - _starts[page]];
  }
  void reserve(size_t count) { _pages.reserve((count + kPage - 1) / kPage); }
  // Never null.
  void push_back(Shared entry) {
    if (_pages.empty() || _pages.back()->size() >= kPage) {
      _pages.push_back(std::make_shared<Page>());
      _pages.back()->reserve(kPage);
      _starts.push_back(_size);
    }
    own(_pages.size() - 1).push_back(std::move(entry));
    ++_size;
  }
  void replace(size_t index, Shared entry) {
    const size_t page = pageOf(index);
    own(page)[index - _starts[page]] = std::move(entry);
  }
  // Those of `other` from `from` until `to`, its pages with them where they can
  // stay as they are.
  void append(const PhSceneObjectEntries &other, size_t from, size_t to) {
    for (size_t page = from < to ? other.pageOf(from) : 0; from < to; ++page) {
      const std::shared_ptr<Page> &entries = other._pages[page];
      const size_t first = other._starts[page];
      const size_t end =
          first + entries->size() < to ? first + entries->size() : to;
      // Two that go in one page do, or there would be ever more of them.
      if (from == first && end - first == entries->size() &&
          (_pages.empty() || _pages.back()->size() + end - first > kPage)) {
        _starts.push_back(_size);
        _pages.push_back(entries);
        _size += end - first;
      } else {
        for (size_t at = from; at < end; ++at)
          push_back((*entries)[at - first]);
      }
      from = end;
    }
  }

private:
  static constexpr size_t kPage = 256;
  using Page = std::vector<Shared>;

  // The page, which no other list has.
  Page &own(size_t index) {
    std::shared_ptr<Page> &page = _pages[index];
    // ⚠️ One other may be letting go of it just now: a copy too many, never one
    // too few, as whoever takes one more takes it from this list.
    if (page.use_count() > 1)
      page = std::make_shared<Page>(*page);
    // After all that the last other did with it.
    std::atomic_thread_fence(std::memory_order_acquire);
    return *page;
  }

  size_t pageOf(size_t index) const {
    // All but the last are full in a list that nothing was put in since.
    const size_t guess = index / kPage;
    if (guess < _starts.size() && _starts[guess] <= index &&
        index - _starts[guess] < _pages[guess]->size())
      return guess;
    return static_cast<size_t>(
               std::upper_bound(_starts.begin(), _starts.end(), index) -
               _starts.begin()) -
           1;
  }

  std::vector<std::shared_ptr<Page>> _pages; // none of them empty
  std::vector<size_t> _starts;               // the first of each
  size_t _size = 0;
};

struct PH_API PhSceneObjectDirectory {
  std::string rootObjectId;
  std::string rootObjectKind;
  PhSceneObjectEntries objects;

  // What these two find is what somebody looks at: a describer that has not the
  // time for all there is keeps it up to date before the rest.
  const PhSceneObjectDirectoryEntry *findObject(std::string_view id) const;
  std::vector<const PhSceneObjectDirectoryEntry *>
  childObjects(std::string_view parentId, std::string_view objectKind,
               bool includeHidden = false) const;

  // Without going through all there are, in the order of the scene. Not looked
  // at by that: their values are as those of any other.
  std::vector<const PhSceneObjectDirectoryEntry *>
  objectsOf(std::string_view typeName) const;
  std::vector<const PhSceneObjectDirectoryEntry *> oneOfEachType() const;

private:
  friend class PhSceneObjectDescriber;
  // Places in `objects`, sorted: what those above look things up by. Null
  // where nobody made them, and they go through all there are.
  struct Index {
    std::vector<uint32_t> byId;
    std::vector<uint32_t> byParent;
    std::map<std::string, std::vector<uint32_t>, std::less<>> byType;
  };
  // Which were found since the describer last asked, by their ids.
  struct Reads;

  static constexpr uint32_t kNowhere = ~0u;
  uint32_t find(std::string_view id) const;
  void noteRead(const PhSceneObjectDirectoryEntry &entry) const;
  void index();
  // Anew from the one of `before`: `now` is where each of that is in this one,
  // or ~0u, and `others` those of this one that are no more at the same place
  // of the two, or new.
  void indexFrom(const PhSceneObjectDirectory &before,
                 const std::vector<uint32_t> &now,
                 std::vector<uint32_t> others);

  std::shared_ptr<const Index> _index;
  std::shared_ptr<Reads> _reads;
};

// Describes a scene again and again, as it changes: of an object that is as it
// was the last time (PhMeta::TellsChanges), the entry is the one from then.
//
// Most objects do not tell of all they show (how far a player is, what a script
// says), and are looked at each time; of thousands, as many as there is time
// for, the ones that are read first and the others in turn.
class PH_API PhSceneObjectDescriber {
public:
  PhSceneObjectDescriber();
  ~PhSceneObjectDescriber();
  PhSceneObjectDescriber(const PhSceneObjectDescriber &) = delete;
  PhSceneObjectDescriber &operator=(const PhSceneObjectDescriber &) = delete;

  struct Limit {
    // For values only: what came, went or moved is in the directory whatever it
    // takes, and so is all of a small scene.
    std::chrono::nanoseconds time = std::chrono::nanoseconds::max();
    // Values that something told of may wait their turn as well: of a scene
    // that runs, where thousands may move all the time.
    bool changesWait = false;
    // Where they do, how long one that nobody reads stands before it is looked
    // at again, time or not: for that, a few times a second is enough.
    std::chrono::nanoseconds apart = std::chrono::milliseconds(150);
    // Nothing has happened; this is only for what the times before had no time
    // for.
    bool isRest = false;
  };

  // On the thread the scene is touched on.
  PhSceneObjectDirectory describe(const PhScene &scene, const Limit &limit);
  PhSceneObjectDirectory describe(const PhScene &scene);

  // Whether something was not looked at since the scene was last described for
  // more than the rest.
  bool isBehind() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

PH_API std::vector<PhSceneObjectExpression>
describeExpressions(const PhObject &object);
PH_API PhSceneObjectDirectoryEntry describeSceneObject(const PhObject &object);
PH_API PhSceneObjectDirectory buildSceneObjectDirectory(const PhScene &scene);
