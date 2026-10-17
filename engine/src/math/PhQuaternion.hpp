#pragma once

#include "PhMath.hpp"
#include "PhMatrix.hpp"
#include "PhRandom.hpp"
#include "PhVector.hpp"
#include <Eigen/Geometry>
#include <limits>

// Forward declaration
template <typename Scalar> class PhQuaternion;

// Type aliases
using PhQuaternionf = PhQuaternion<float>;
using PhQuaterniond = PhQuaternion<double>;

template <typename Scalar = float> class PhQuaternion {
public:
  using value_type = Scalar;
  using EigenType = Eigen::Quaternion<Scalar>;
  using Vector3 = PhVector3<Scalar>;
  using Matrix3 = PhMatrix3<Scalar>;
  using Matrix4 = PhMatrix4<Scalar>;
  using AngleAxis = Eigen::AngleAxis<Scalar>;

private:
  EigenType _data; // Eigen stores as [x, y, z, w] internally

public:
  // Default constructor - identity quaternion
  PhQuaternion() : _data(Scalar(1), Scalar(0), Scalar(0), Scalar(0)) {}

  // From components (w, x, y, z)
  PhQuaternion(Scalar w, Scalar x, Scalar y, Scalar z) : _data(w, x, y, z) {}

  // From Eigen quaternion
  explicit PhQuaternion(const EigenType &eigen) : _data(eigen) {}
  PhQuaternion(EigenType &&eigen) : _data(std::move(eigen)) {}

  // From rotation matrix
  explicit PhQuaternion(const Matrix3 &rotationMatrix)
      : _data(rotationMatrix.toEigen()) {}

  // From axis-angle
  PhQuaternion(const Vector3 &axis, Scalar angle)
      : _data(AngleAxis(angle, axis.toEigen())) {}

  // From Euler angles (ZYX convention by default)
  static PhQuaternion fromEuler(Scalar roll, Scalar pitch, Scalar yaw) {
    // Roll (X), Pitch (Y), Yaw (Z)
    AngleAxis rollAngle(roll, Eigen::Vector3<Scalar>::UnitX());
    AngleAxis pitchAngle(pitch, Eigen::Vector3<Scalar>::UnitY());
    AngleAxis yawAngle(yaw, Eigen::Vector3<Scalar>::UnitZ());

    PhQuaternion result;
    result._data = yawAngle * pitchAngle * rollAngle;
    return result;
  }

  // From two vectors (rotation from v1 to v2)
  static PhQuaternion fromTwoVectors(const Vector3 &from, const Vector3 &to) {
    PhQuaternion result;
    result._data = EigenType::FromTwoVectors(from.toEigen(), to.toEigen());
    return result;
  }

  [[nodiscard]] const EigenType &toEigen() const { return _data; }
  [[nodiscard]] EigenType &toEigen() { return _data; }

  [[nodiscard]] Scalar w() const { return _data.w(); }
  [[nodiscard]] Scalar x() const { return _data.x(); }
  [[nodiscard]] Scalar y() const { return _data.y(); }
  [[nodiscard]] Scalar z() const { return _data.z(); }

  Scalar &w() { return _data.w(); }
  Scalar &x() { return _data.x(); }
  Scalar &y() { return _data.y(); }
  Scalar &z() { return _data.z(); }

  [[nodiscard]] Vector3 vec() const {
    return Vector3(_data.x(), _data.y(), _data.z());
  }

  [[nodiscard]] Scalar scalar() const { return _data.w(); }

  [[nodiscard]] Matrix3 toRotationMatrix() const {
    Matrix3 result;
    result.toEigen() = _data.toRotationMatrix();
    return result;
  }

  [[nodiscard]] Matrix4 toMatrix4() const {
    Matrix4 result = Matrix4::Identity();
    result.toEigen().template block<3, 3>(0, 0) = _data.toRotationMatrix();
    return result;
  }

  // Get axis-angle representation
  [[nodiscard]] std::pair<Vector3, Scalar> toAxisAngle() const {
    AngleAxis aa(_data);
    return {Vector3(aa.axis()), aa.angle()};
  }

  [[nodiscard]] Vector3 axis() const {
    if (std::abs(w()) >= Scalar(1)) {
      return Vector3::UnitX(); // Arbitrary axis for no rotation
    }

    Scalar s = std::sqrt(Scalar(1) - w() * w());
    if (s < std::numeric_limits<Scalar>::epsilon()) {
      return Vector3::UnitX();
    }

    return Vector3(x() / s, y() / s, z() / s);
  }

  [[nodiscard]] Scalar angle() const {
    return Scalar(2) * std::acos(std::clamp(w(), Scalar(-1), Scalar(1)));
  }

  // Euler angles (ZYX convention)
  [[nodiscard]] Vector3 toEuler() const {
    auto mat = _data.toRotationMatrix();

    Scalar roll = std::atan2(mat(2, 1), mat(2, 2));
    Scalar pitch = std::atan2(
        -mat(2, 0), std::sqrt(mat(2, 1) * mat(2, 1) + mat(2, 2) * mat(2, 2)));
    Scalar yaw = std::atan2(mat(1, 0), mat(0, 0));

    return Vector3(roll, pitch, yaw);
  }

  // Euler angles for a Y-up world, as the editor shows them: (x, y, z) in
  // radians, applied about Z, then X, then Y (R = Ry * Rx * Rz, Unity's
  // order). Y is outermost, so turning about the vertical never locks; the
  // lock is at X = +-90 (looking straight up or down).
  static PhQuaternion fromEulerYXZ(const Vector3 &angles) {
    PhQuaternion result;
    result._data =
        AngleAxis(angles.y(), Eigen::Vector3<Scalar>::UnitY()) *
        AngleAxis(angles.x(), Eigen::Vector3<Scalar>::UnitX()) *
        AngleAxis(angles.z(), Eigen::Vector3<Scalar>::UnitZ());
    return result;
  }

  // The inverse of fromEulerYXZ, with x in [-90, 90] degrees. At the lock
  // only y - z (x = 90) or y + z (x = -90) is determined; z is taken as 0.
  [[nodiscard]] Vector3 toEulerYXZ() const {
    const auto m = _data.normalized().toRotationMatrix();
    const Scalar sx = std::clamp(-m(1, 2), Scalar(-1), Scalar(1));
    const Scalar x = std::asin(sx);
    if (std::abs(sx) > Scalar(1) - Scalar(1e-6))
      return Vector3(x, std::atan2(-m(2, 0), m(0, 0)), Scalar(0));
    return Vector3(x, std::atan2(m(0, 2), m(2, 2)),
                   std::atan2(m(1, 0), m(1, 1)));
  }

  [[nodiscard]] PhQuaternion conjugate() const {
    PhQuaternion result;
    result._data = _data.conjugate();
    return result;
  }

  [[nodiscard]] PhQuaternion inverse() const {
    PhQuaternion result;
    result._data = _data.inverse();
    return result;
  }

  [[nodiscard]] Scalar norm() const { return _data.norm(); }

  [[nodiscard]] Scalar squaredNorm() const { return _data.squaredNorm(); }

  void normalize() { _data.normalize(); }

  [[nodiscard]] PhQuaternion normalized() const {
    PhQuaternion result;
    result._data = _data.normalized();
    return result;
  }

  [[nodiscard]] PhQuaternion operator*(const PhQuaternion &other) const {
    PhQuaternion result;
    result._data = _data * other._data;
    return result;
  }

  PhQuaternion &operator*=(const PhQuaternion &other) {
    _data *= other._data;
    return *this;
  }

  // Rotate vector
  [[nodiscard]] Vector3 operator*(const Vector3 &v) const {
    Vector3 result;
    result.toEigen() = _data * v.toEigen();
    return result;
  }

  [[nodiscard]] Vector3 rotate(const Vector3 &v) const { return *this * v; }

  [[nodiscard]] Vector3 rotateInverse(const Vector3 &v) const {
    return conjugate() * v;
  }

  [[nodiscard]] PhQuaternion slerp(const PhQuaternion &other, Scalar t) const {
    PhQuaternion result;
    result._data = _data.slerp(t, other._data);
    return result;
  }

  // Normalized linear interpolation (faster than slerp)
  [[nodiscard]] PhQuaternion nlerp(const PhQuaternion &other, Scalar t) const {
    PhQuaternion result;

    // Check if quaternions are in the same hemisphere
    Scalar dot = _data.dot(other._data);
    PhQuaternion target = other;

    if (dot < 0) {
      target._data = EigenType(-other.w(), -other.x(), -other.y(), -other.z());
      dot = -dot;
    }

    // Linear interpolation
    result._data =
        EigenType(w() + t * (target.w() - w()), x() + t * (target.x() - x()),
                  y() + t * (target.y() - y()), z() + t * (target.z() - z()));

    result.normalize();
    return result;
  }

  // Squad (spherical cubic) interpolation
  static PhQuaternion squad(const PhQuaternion &q0, const PhQuaternion &q1,
                            const PhQuaternion &s0, const PhQuaternion &s1,
                            Scalar t) {
    return q0.slerp(q1, t).slerp(s0.slerp(s1, t), 2 * t * (1 - t));
  }

  [[nodiscard]] bool operator==(const PhQuaternion &other) const {
    return _data.isApprox(other._data);
  }

  [[nodiscard]] bool operator!=(const PhQuaternion &other) const {
    return !(*this == other);
  }

  [[nodiscard]] bool isApprox(
      const PhQuaternion &other,
      Scalar precision = std::numeric_limits<Scalar>::epsilon() * 10) const {
    return _data.isApprox(other._data, precision) ||
           _data.isApprox(
               EigenType(-other.w(), -other.x(), -other.y(), -other.z()),
               precision);
  }

  [[nodiscard]] bool isIdentity(
      Scalar precision = std::numeric_limits<Scalar>::epsilon() * 10) const {
    return isApprox(Identity(), precision);
  }

  [[nodiscard]] Scalar dot(const PhQuaternion &other) const {
    return _data.dot(other._data);
  }

  [[nodiscard]] Scalar angularDistance(const PhQuaternion &other) const {
    Scalar d = std::abs(dot(other));
    d = std::min(d, Scalar(1));
    return Scalar(2) * std::acos(d);
  }

  // Exponential map
  [[nodiscard]] PhQuaternion exp() const {
    Vector3 v = vec();
    Scalar theta = v.norm();

    if (theta < std::numeric_limits<Scalar>::epsilon()) {
      return PhQuaternion(std::exp(w()), v.x(), v.y(), v.z());
    }

    Scalar sinTheta = std::sin(theta);
    Scalar cosTheta = std::cos(theta);
    Scalar expW = std::exp(w());

    Vector3 vNorm = v / theta;
    return PhQuaternion(expW * cosTheta, expW * sinTheta * vNorm.x(),
                        expW * sinTheta * vNorm.y(),
                        expW * sinTheta * vNorm.z());
  }

  // Logarithm map
  [[nodiscard]] PhQuaternion log() const {
    Scalar qNorm = norm();
    Vector3 v = vec();
    Scalar vNorm = v.norm();

    if (vNorm < std::numeric_limits<Scalar>::epsilon()) {
      return PhQuaternion(std::log(qNorm), 0, 0, 0);
    }

    Scalar theta = std::atan2(vNorm, w());
    Vector3 vUnit = v / vNorm;

    return PhQuaternion(std::log(qNorm), theta * vUnit.x(), theta * vUnit.y(),
                        theta * vUnit.z());
  }

  // Power function
  [[nodiscard]] PhQuaternion pow(Scalar exponent) const {
    return (log() * exponent).exp();
  }

  static PhQuaternion Identity() { return PhQuaternion(); }

  static PhQuaternion Random() {
    // Generate uniform random quaternion
    Scalar u1 = PhRandom::rand01<Scalar>();
    Scalar u2 = PhRandom::rand01<Scalar>() * PH_TAU<Scalar>;
    Scalar u3 = PhRandom::rand01<Scalar>() * PH_TAU<Scalar>;

    Scalar sqrtU1 = std::sqrt(u1);
    Scalar sqrt1MinusU1 = std::sqrt(1 - u1);

    return PhQuaternion(sqrt1MinusU1 * std::sin(u2),
                        sqrt1MinusU1 * std::cos(u2), sqrtU1 * std::sin(u3),
                        sqrtU1 * std::cos(u3));
  }

  // Look-at rotation
  static PhQuaternion lookAt(const Vector3 &forward,
                             const Vector3 &up = Vector3::UnitY()) {
    Vector3 f = forward.normalized();
    Vector3 r = cross(up, f);
    // When the up reference is parallel to the view direction (looking straight
    // up or down), the right axis collapses. Fall back to a non-parallel up so
    // the rotation stays valid instead of producing NaNs.
    if (r.norm() < Scalar(1e-6)) {
      Vector3 alt = std::abs(f.z()) < Scalar(0.999) ? Vector3::UnitZ()
                                                    : Vector3::UnitX();
      r = cross(alt, f);
    }
    r = r.normalized();
    Vector3 u = cross(f, r);

    Matrix3 m;
    m.toEigen() << r.x(), u.x(), f.x(), r.y(), u.y(), f.y(), r.z(), u.z(),
        f.z();

    return PhQuaternion(m);
  }

  friend std::ostream &operator<<(std::ostream &os, const PhQuaternion &q) {
    os << "(" << q.w() << ", " << q.x() << "i, " << q.y() << "j, " << q.z()
       << "k)";
    return os;
  }
};

template <typename Scalar>
[[nodiscard]] PhQuaternion<Scalar> operator*(Scalar scalar,
                                             const PhQuaternion<Scalar> &q) {
  return PhQuaternion<Scalar>(scalar * q.w(), scalar * q.x(), scalar * q.y(),
                              scalar * q.z());
}
