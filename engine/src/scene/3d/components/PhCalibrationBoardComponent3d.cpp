#include "PhCalibrationBoardComponent3d.hpp"
#include "PhCalibration.hpp"
#include "PhCalibrationBoardResource.hpp"
#include "PhColor.hpp"
#include "PhNode3d.hpp"
#include "PhPrimitiveBatch.hpp"
#include "PhReflection.hpp"

namespace {

constexpr float kLineWidth = 1.5f;
const PhColor kColor{0.2f, 0.9f, 1.0f, 1.0f};
const PhColor kSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};

} // namespace

struct PhCalibrationBoardComponent3d::Impl {
  PhSharedRef<PhCalibrationBoardResource> board;
};

PhCalibrationBoardComponent3d::PhCalibrationBoardComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhCalibrationBoardComponent3d::~PhCalibrationBoardComponent3d() = default;

PhSharedRef<PhCalibrationBoardResource>
PhCalibrationBoardComponent3d::getBoard() const {
  return _impl->board;
}

void PhCalibrationBoardComponent3d::setBoard(
    PhSharedRef<PhCalibrationBoardResource> board) {
  if (_impl->board.shared() == board.shared())
    return;
  _impl->board = std::move(board);
  notifyPropertyChanged("board");
}

void PhCalibrationBoardComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!getNode() || !_impl->board.get())
    return;
  const PhCalibrationBoard board = _impl->board->getBoard();
  if (!board.isValid())
    return;
  const PhMatrix4f world = getNode()->getWorldMatrix();
  const auto place = [&world](float x, float y) {
    const PhVector4f p(world * PhVector4f(x, y, 0.0f, 1.0f));
    return PhVector3f(p.x(), p.y(), p.z());
  };
  const PhColor &color = context.selected ? kSelectedColor : kColor;
  const float halfWidth = 0.5f * board.width();
  const float halfHeight = 0.5f * board.height();
  for (int i = 0; i <= board.squaresX; ++i) {
    const float x = static_cast<float>(i) * board.squareLength - halfWidth;
    context.batch.addLine(place(x, -halfHeight), place(x, halfHeight),
                          kLineWidth, color);
  }
  for (int i = 0; i <= board.squaresY; ++i) {
    const float y = static_cast<float>(i) * board.squareLength - halfHeight;
    context.batch.addLine(place(-halfWidth, y), place(halfWidth, y), kLineWidth,
                          color);
  }
}

PH_REGISTRATION {
  PhType<PhCalibrationBoardComponent3d>("CalibrationBoardComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Calibration Board")
      .type_meta(PhMeta::PresetCategory, "Calibration")
      .type_meta(PhMeta::Unique, true)
      .property("board", &PhCalibrationBoardComponent3d::getBoard,
                &PhCalibrationBoardComponent3d::setBoard);
}
