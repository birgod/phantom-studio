#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>
#include <math/PhVector.hpp>

#include <cstdint>
#include <memory>
#include <vector>

struct PhIldaFile;
class PhIldaResource;

// Plays the frames of an ILDA file as drawings, for Laser Send as well as for a
// layer. The file does not say how fast; `frame` says which one instead, as
// from a timeline.
class PhIldaPlayerNode : public PhGraphNode {
public:
  PhIldaPlayerNode();
  ~PhIldaPlayerNode() override;

  PhRef<PhIldaResource> animation() const;
  void setAnimation(PhRef<PhIldaResource> animation);
  // Which one's frames, of a file for several.
  int projector() const { return _projector; }
  void setProjector(int projector);
  float frameRate() const { return _frameRate; }
  void setFrameRate(float framesPerSecond);
  bool loop() const { return _loop; }
  void setLoop(bool loop);
  PhVector2f size() const { return _size; }
  void setSize(const PhVector2f &size);
  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float width);

  PhDiagnostic status() const { return _status.get(); }

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;

private:
  // Takes up the file there is now, and which of its frames are played.
  void take(std::shared_ptr<const PhIldaFile> file);
  void rewind();

  PhRef<PhIldaResource> _animation;
  int _projector = 0;
  float _frameRate = 30.0f;
  bool _loop = true;
  PhVector2f _size{1000.0f, 1000.0f};
  float _lineWidth = 2.0f;
  PhStatus _status{this};

  std::shared_ptr<const PhIldaFile> _file;
  std::vector<size_t> _frames; // of the file
  double _at = 0.0;            // in frames
  bool _isOver = false;
  uint64_t _restartSeen = 0;
  uint64_t _done = 0;
  // Which one the drawing is of; -1 while it is to be made, -2 for an empty
  // one.
  int _shown = -1;
};
