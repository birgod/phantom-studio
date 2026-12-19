#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"

// An object shared by whoever uses it: an asset (PhResource). A PhRef to one
// keeps it alive, and it runs -- a device is open, a texture is on the GPU --
// while any one uses it. It counts its uses and does not know whose they are;
// a use is held as a PhLease, which is what pairs the two calls.
class PH_API PhSharedObject : public PhObject {
public:
  using PhObject::PhObject;
  ~PhSharedObject() override;

  // One more use. Throws when it does not come up, and then is not used.
  virtual void beginUse() = 0;
  // One fewer.
  virtual void endUse() = 0;
};
