#pragma once

class PhServerInterface {
public:
  virtual ~PhServerInterface() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};
