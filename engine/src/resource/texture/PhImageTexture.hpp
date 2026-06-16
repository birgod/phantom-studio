#pragma once

#include "PhTexture.hpp"
#include <memory>
#include <string>

class PhImage;

class PH_API PhImageTexture : public PhTexture {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageTexture();
  ~PhImageTexture() override;

  PhImageTexture(const PhImageTexture &) = delete;
  PhImageTexture &operator=(const PhImageTexture &) = delete;
  PhImageTexture(PhImageTexture &&) = delete;
  PhImageTexture &operator=(PhImageTexture &&) = delete;

  void setSourcePath(const std::string &path);
  const std::string &getSourcePath() const;

  bool loadSource(const std::string &path) override;

  void setImage(std::shared_ptr<PhImage> image);
  std::shared_ptr<PhImage> getImage() const;

  void prepareGpuResources() override;

protected:
  void onLoad() override;
  void onReload() override;
  void onEnable() override;
};
