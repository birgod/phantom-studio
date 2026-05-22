#pragma once

class PhSubsystem {
public:
  virtual ~PhSubsystem() = default;

  virtual bool initialize() = 0;
  virtual void finalize() = 0;
};
