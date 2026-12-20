#include "scene/3d/components/PhCalibrationBoardComponent3d.hpp"

#include "calibration/PhCalibration.hpp"
#include "core/PhColor.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

namespace {

constexpr float kLineWidth = 1.5f;
const PhColor kColor{0.2f, 0.9f, 1.0f, 1.0f};
const PhColor kSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};

} // namespace

struct PhCalibrationBoardComponent3d::Impl {
  PhRef<PhCalibrationBoardResource> board;
};

PhCalibrationBoardComponent3d::PhCalibrationBoardComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhCalibrationBoardComponent3d::~PhCalibrationBoardComponent3d() = default;

PhRef<PhCalibrationBoardResource> PhCalibrationBoardComponent3d::board() const {
  return _impl->board;
}

void PhCalibrationBoardComponent3d::setBoard(
    PhRef<PhCalibrationBoardResource> board) {
  if (_impl->board.shared() == board.shared())
    return;
  _impl->board = std::move(board);
  notifyPropertyChanged("board");
}

void PhCalibrationBoardComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!node() || !_impl->board.get())
    return;
  const PhCalibrationBoard board = _impl->board->board();
  if (!board.isValid())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const auto place = [&world](float x, float y) {
    const PhVector4f p(world * PhVector4f(x, y, 0.0f, 1.0f));
    return PhVector3f(p.x(), p.y(), p.z());
  };
  const PhColor &color = context.selected ? kSelectedColor : kColor;
  const float halfWidth = 0.5f * board.width();
  const float halfHeight = 0.5f * board.height();
  const auto line = [&](float x0, float y0, float x1, float y1) {
    context.batch.addLine(place(x0, y0), place(x1, y1), kLineWidth, color);
  };
  if (board.pattern == PhBoardPattern::ChArUco ||
      board.pattern == PhBoardPattern::Chessboard) {
    // The squares, without the white around them.
    const float border =
        0.5f * static_cast<float>(board.cellsAcross() - board.columns) *
        board.spacing;
    for (int i = 0; i <= board.columns; ++i) {
      const float x =
          static_cast<float>(i) * board.spacing - halfWidth + border;
      line(x, -halfHeight + border, x, halfHeight - border);
    }
    for (int i = 0; i <= board.rows; ++i) {
      const float y =
          static_cast<float>(i) * board.spacing - halfHeight + border;
      line(-halfWidth + border, y, halfWidth - border, y);
    }
    return;
  }
  line(-halfWidth, -halfHeight, halfWidth, -halfHeight);
  line(-halfWidth, halfHeight, halfWidth, halfHeight);
  line(-halfWidth, -halfHeight, -halfWidth, halfHeight);
  line(halfWidth, -halfHeight, halfWidth, halfHeight);
  const float reach = 0.5f * board.circleDiameter;
  for (int id = 0; id < board.pointCount(); ++id) {
    const PhVector3f p = phBoardPointInNode(board, id);
    line(p.x() - reach, p.y(), p.x() + reach, p.y());
    line(p.x(), p.y() - reach, p.x(), p.y() + reach);
  }
}

PH_REGISTRATION {
  PhType<PhCalibrationBoardComponent3d>("CalibrationBoardComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Calibration Board")
      .type_meta(PhMeta::PresetCategory, "Calibration")
      .type_meta(PhMeta::Unique)
      .property("board", &PhCalibrationBoardComponent3d::board,
                &PhCalibrationBoardComponent3d::setBoard)
      .meta(PhMeta::NoLease);
}
