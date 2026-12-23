#include "device/screen/PhScreenCapture.hpp"

PhScreenGrant::~PhScreenGrant() = default;
PhScreenCapture::~PhScreenCapture() = default;

#ifndef __linux__
std::shared_ptr<PhScreenGrant>
PhScreenCapture::ask(const Request &, const std::function<bool()> &,
                     std::string &why) {
  why = "Screens cannot be captured on this system yet.";
  return nullptr;
}
std::unique_ptr<PhScreenCapture>
PhScreenCapture::open(std::shared_ptr<PhScreenGrant>, PictureListener,
                      std::string &why) {
  why = "Screens cannot be captured on this system yet.";
  return nullptr;
}
#endif
