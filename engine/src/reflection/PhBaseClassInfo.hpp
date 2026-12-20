#pragma once

class PhTypeInfo;

// The link from a type to one it is derived from: that type, and the cast of a
// pointer up to it, which moves the pointer under multiple inheritance.
class PhBaseClassInfo {
public:
  using Cast = void *(void *);

  PhBaseClassInfo(PhTypeInfo *type, Cast *cast) : _type(type), _cast(cast) {}

  PhTypeInfo *type() const { return _type; }
  void *cast(void *derived) const { return derived ? _cast(derived) : nullptr; }

private:
  PhTypeInfo *_type;
  Cast *_cast;
};
