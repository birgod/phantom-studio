#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include <memory>

class PhCalibrationBoardResource;

// Where a real calibration board stands in the scene. A camera that sees the
// board is placed from it (PhPlaceCameraFromBoardCommand), and the board's
// outline drawn here is what to check it against afterwards: seen through that
// camera, it lies on the real one.
//
// The board is centred on the node and faces -z, as it does to someone looking
// along the node's +z, with its top towards +y. Lay the node down to lay the
// board on the floor.
class PH_API PhCalibrationBoardComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCalibrationBoardComponent3d();
  ~PhCalibrationBoardComponent3d() override;

  PhSharedRef<PhCalibrationBoardResource> getBoard() const;
  void setBoard(PhSharedRef<PhCalibrationBoardResource> board);

  void renderGizmo(const PhEditorDrawContext &context) override;
};
