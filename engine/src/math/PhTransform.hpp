#pragma once

#include "PhMatrix.hpp"
#include "PhQuaternion.hpp"
#include "PhVector.hpp"
#include <functional>

// Forward declaration
template <typename Scalar> class PhTransform;

// Type aliases
using PhTransformf = PhTransform<float>;
using PhTransformd = PhTransform<double>;

template <typename Scalar = float> class PhTransform {
public:
  using Vector3 = PhVector3<Scalar>;
  using Quaternion = PhQuaternion<Scalar>;
  using Matrix4 = PhMatrix4<Scalar>;
  using Matrix3 = PhMatrix3<Scalar>;

private:
  Vector3 _position;
  Quaternion _rotation;
  Vector3 _scale;

  // Cache
  mutable Matrix4 _matrix;
  mutable Matrix4 _inverseMatrix;
  mutable bool _matrixDirty = true;
  mutable bool _inverseMatrixDirty = true;

  // Parent-child hierarchy
  PhTransform *_parent = nullptr;
  std::vector<PhTransform *> _children;

  // Callbacks
  std::function<void()> _onChanged;

  void markDirty() {
    _matrixDirty = true;
    _inverseMatrixDirty = true;

    // Propagate to children
    for (auto *child : _children) {
      child->markDirty();
    }

    if (_onChanged) {
      _onChanged();
    }
  }

public:
  // ============= Constructors =============

  PhTransform()
      : _position(Vector3::Zero()), _rotation(Quaternion::Identity()),
        _scale(Vector3::Ones()) {}

  PhTransform(const Vector3 &position,
              const Quaternion &rotation = Quaternion::Identity(),
              const Vector3 &scale = Vector3::Ones())
      : _position(position), _rotation(rotation), _scale(scale) {}

  // From matrix
  explicit PhTransform(const Matrix4 &matrix) { decompose(matrix); }

  // ============= Component Access =============

  [[nodiscard]] const Vector3 &position() const { return _position; }
  [[nodiscard]] const Quaternion &rotation() const { return _rotation; }
  [[nodiscard]] const Vector3 &scale() const { return _scale; }

  void setPosition(const Vector3 &position) {
    _position = position;
    markDirty();
  }

  void setRotation(const Quaternion &rotation) {
    _rotation = rotation.normalized();
    markDirty();
  }

  void setScale(const Vector3 &scale) {
    _scale = scale;
    markDirty();
  }

  void setScale(Scalar uniformScale) {
    _scale = Vector3::Ones() * uniformScale;
    markDirty();
  }

  // ============= Transform Operations =============

  void translate(const Vector3 &delta) {
    _position += delta;
    markDirty();
  }

  void translateLocal(const Vector3 &delta) {
    _position += _rotation * delta;
    markDirty();
  }

  void rotate(const Quaternion &rotation) {
    _rotation = rotation * _rotation;
    _rotation.normalize();
    markDirty();
  }

  void rotateLocal(const Quaternion &rotation) {
    _rotation = _rotation * rotation;
    _rotation.normalize();
    markDirty();
  }

  void rotateAround(const Vector3 &point, const Vector3 &axis, Scalar angle) {
    Quaternion q(axis, angle);
    Vector3 diff = _position - point;
    diff = q * diff;
    _position = point + diff;
    _rotation = q * _rotation;
    markDirty();
  }

  void scaleBy(const Vector3 &factor) {
    _scale = _scale.cwiseProduct(factor);
    markDirty();
  }

  void scaleBy(Scalar factor) {
    _scale *= factor;
    markDirty();
  }

  // ============= Direction Vectors =============

  [[nodiscard]] Vector3 forward() const { return _rotation * Vector3::UnitZ(); }

  [[nodiscard]] Vector3 backward() const { return -forward(); }

  [[nodiscard]] Vector3 right() const { return _rotation * Vector3::UnitX(); }

  [[nodiscard]] Vector3 left() const { return -right(); }

  [[nodiscard]] Vector3 up() const { return _rotation * Vector3::UnitY(); }

  [[nodiscard]] Vector3 down() const { return -up(); }

  // ============= Look At =============

  void lookAt(const Vector3 &target, const Vector3 &up = Vector3::UnitY()) {
    Vector3 forward = (target - _position).normalized();
    _rotation = Quaternion::lookAt(forward, up);
    markDirty();
  }

  void lookAtDirection(const Vector3 &direction,
                       const Vector3 &up = Vector3::UnitY()) {
    _rotation = Quaternion::lookAt(direction.normalized(), up);
    markDirty();
  }

  // ============= Matrix Conversion =============

  [[nodiscard]] const Matrix4 &toMatrix() const {
    if (_matrixDirty) {
      updateMatrix();
    }
    return _matrix;
  }

  [[nodiscard]] const Matrix4 &toInverseMatrix() const {
    if (_inverseMatrixDirty) {
      updateInverseMatrix();
    }
    return _inverseMatrix;
  }

  void decompose(const Matrix4 &matrix) {
    // Extract translation
    _position = Vector3(matrix(0, 3), matrix(1, 3), matrix(2, 3));

    // Extract scale
    Vector3 col0(matrix(0, 0), matrix(1, 0), matrix(2, 0));
    Vector3 col1(matrix(0, 1), matrix(1, 1), matrix(2, 1));
    Vector3 col2(matrix(0, 2), matrix(1, 2), matrix(2, 2));

    _scale = Vector3(col0.norm(), col1.norm(), col2.norm());

    // Remove scale from matrix to get rotation
    if (_scale.x() != 0)
      col0 /= _scale.x();
    if (_scale.y() != 0)
      col1 /= _scale.y();
    if (_scale.z() != 0)
      col2 /= _scale.z();

    Matrix3 rotMat;
    rotMat.toEigen() << col0.x(), col1.x(), col2.x(), col0.y(), col1.y(),
        col2.y(), col0.z(), col1.z(), col2.z();

    _rotation = Quaternion(rotMat);
    markDirty();
  }

  // ============= Hierarchy =============

  void setParent(PhTransform *parent) {
    if (_parent) {
      auto it =
          std::find(_parent->_children.begin(), _parent->_children.end(), this);
      if (it != _parent->_children.end()) {
        _parent->_children.erase(it);
      }
    }

    _parent = parent;

    if (_parent) {
      _parent->_children.push_back(this);
    }

    markDirty();
  }

  [[nodiscard]] PhTransform *parent() const { return _parent; }
  [[nodiscard]] const std::vector<PhTransform *> &children() const {
    return _children;
  }

  [[nodiscard]] Matrix4 worldMatrix() const {
    if (_parent) {
      return _parent->worldMatrix() * toMatrix();
    }
    return toMatrix();
  }

  [[nodiscard]] PhTransform worldTransform() const {
    PhTransform result;
    result.decompose(worldMatrix());
    return result;
  }

  [[nodiscard]] Vector3 worldPosition() const {
    if (_parent) {
      return _parent->worldMatrix() *
             Vector4(_position.x(), _position.y(), _position.z(), 1.0f);
    }
    return _position;
  }

  // Convert world position to local
  [[nodiscard]] Vector3 worldToLocal(const Vector3 &worldPoint) const {
    return toInverseMatrix() *
           Vector4(worldPoint.x(), worldPoint.y(), worldPoint.z(), 1.0f);
  }

  // Convert local position to world
  [[nodiscard]] Vector3 localToWorld(const Vector3 &localPoint) const {
    return toMatrix() *
           Vector4(localPoint.x(), localPoint.y(), localPoint.z(), 1.0f);
  }

  // ============= Transform Combination =============

  [[nodiscard]] PhTransform operator*(const PhTransform &other) const {
    PhTransform result;

    // Scale
    result._scale = _scale.cwiseProduct(other._scale);

    // Rotation
    result._rotation = _rotation * other._rotation;

    // Position
    Vector3 scaledPos = _scale.cwiseProduct(other._position);
    result._position = _position + _rotation * scaledPos;

    return result;
  }

  PhTransform &operator*=(const PhTransform &other) {
    *this = *this * other;
    return *this;
  }

  [[nodiscard]] PhTransform inverse() const {
    PhTransform result;

    // Inverse scale
    result._scale =
        Vector3(1.0f / _scale.x(), 1.0f / _scale.y(), 1.0f / _scale.z());

    // Inverse rotation
    result._rotation = _rotation.inverse();

    // Inverse position
    result._position =
        result._rotation * (-_position.cwiseProduct(result._scale));

    return result;
  }

  // ============= Interpolation =============

  [[nodiscard]] PhTransform lerp(const PhTransform &other, Scalar t) const {
    PhTransform result;
    result._position = _position.lerp(other._position, t);
    result._rotation = _rotation.slerp(other._rotation, t);
    result._scale = _scale.lerp(other._scale, t);
    return result;
  }

  // ============= Comparison =============

  [[nodiscard]] bool isApprox(
      const PhTransform &other,
      Scalar epsilon = std::numeric_limits<Scalar>::epsilon() * 100) const {
    return _position.isApprox(other._position, epsilon) &&
           _rotation.isApprox(other._rotation, epsilon) &&
           _scale.isApprox(other._scale, epsilon);
  }

  // ============= Callbacks =============

  void setOnChangedCallback(std::function<void()> callback) {
    _onChanged = callback;
  }

  // ============= Static Factory Methods =============

  static PhTransform Identity() { return PhTransform(); }

  static PhTransform Translation(const Vector3 &position) {
    return PhTransform(position);
  }

  static PhTransform Rotation(const Quaternion &rotation) {
    return PhTransform(Vector3::Zero(), rotation);
  }

  static PhTransform Scale(const Vector3 &scale) {
    return PhTransform(Vector3::Zero(), Quaternion::Identity(), scale);
  }

  static PhTransform Scale(Scalar uniformScale) {
    return Scale(Vector3::Ones() * uniformScale);
  }

private:
  void updateMatrix() const {
    // T * R * S
    Matrix4 T = Matrix4::Identity();
    T(0, 3) = _position.x();
    T(1, 3) = _position.y();
    T(2, 3) = _position.z();

    Matrix4 R = _rotation.toMatrix4();

    Matrix4 S = Matrix4::Identity();
    S(0, 0) = _scale.x();
    S(1, 1) = _scale.y();
    S(2, 2) = _scale.z();

    _matrix = T * R * S;
    _matrixDirty = false;
  }

  void updateInverseMatrix() const {
    // S^-1 * R^-1 * T^-1
    Matrix4 Tinv = Matrix4::Identity();
    Tinv(0, 3) = -_position.x();
    Tinv(1, 3) = -_position.y();
    Tinv(2, 3) = -_position.z();

    Matrix4 Rinv = _rotation.inverse().toMatrix4();

    Matrix4 Sinv = Matrix4::Identity();
    Sinv(0, 0) = 1.0f / _scale.x();
    Sinv(1, 1) = 1.0f / _scale.y();
    Sinv(2, 2) = 1.0f / _scale.z();

    _inverseMatrix = Sinv * Rinv * Tinv;
    _inverseMatrixDirty = false;
  }
};
