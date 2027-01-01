#include "render/PhPicturesShown.hpp"

#include <atomic>
#include <utility>

namespace {

constexpr int kOwnRounds = 3;

thread_local PhPicturesShown *looking = nullptr;
thread_local PhPicturesShown *stepping = nullptr;

} // namespace

PhPicturesShown::Look::Look(PhPicturesShown &shown) : _shown(shown) {
  looking = &shown;
  shown._sawOwn = shown._sawOther = false;
}

PhPicturesShown::Look::~Look() {
  looking = nullptr;
  _shown._seen = std::exchange(_shown._asked, {});
  _shown._own.clear();
  if (_shown._sawOther)
    _shown._rounds = 0;
  else if (_shown._sawOwn)
    ++_shown._rounds;
}

PhPicturesShown::Step::Step(PhPicturesShown &shown)
    : _before(std::exchange(stepping, &shown)) {}

PhPicturesShown::Step::~Step() { stepping = _before; }

uint64_t PhPicturesShown::nextPicture() {
  static std::atomic<uint64_t> last = 0;
  const uint64_t picture = ++last;
  if (stepping)
    stepping->_own.insert(picture);
  return picture;
}

bool PhPicturesShown::isNew(const void *texture, uint64_t picture) {
  return !looking || looking->look(texture, picture);
}

bool PhPicturesShown::look(const void *texture, uint64_t picture) {
  _asked[texture] = picture;
  if (picture == 0)
    return false;
  if (const auto seen = _seen.find(texture);
      seen != _seen.end() && seen->second == picture)
    return false;
  if (!_own.contains(picture)) {
    _sawOther = true;
    return true;
  }
  if (_rounds >= kOwnRounds)
    return false;
  _sawOwn = true;
  return true;
}
