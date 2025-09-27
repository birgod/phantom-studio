#pragma once

#include "PhMatrix.hpp"
#include <Eigen/Dense>
#include <cmath>

// Forward declarations
template <typename Scalar, int Size> class PhVector;

// Type aliases
template <typename T = float> using PhVector2 = PhVector<T, 2>;
template <typename T = float> using PhVector3 = PhVector<T, 3>;
template <typename T = float> using PhVector4 = PhVector<T, 4>;
template <typename T = float> using PhVectorX = PhVector<T, Eigen::Dynamic>;

using PhVector2f = PhVector<float, 2>;
using PhVector3f = PhVector<float, 3>;
using PhVector4f = PhVector<float, 4>;
using PhVectorXf = PhVector<float, Eigen::Dynamic>;

using PhVector2d = PhVector<double, 2>;
using PhVector3d = PhVector<double, 3>;
using PhVector4d = PhVector<double, 4>;
using PhVectorXd = PhVector<double, Eigen::Dynamic>;

using PhVector2i = PhVector<int, 2>;
using PhVector3i = PhVector<int, 3>;
using PhVector4i = PhVector<int, 4>;

// Vector class
template <typename Scalar = float, int Size = Eigen::Dynamic>
class PhVector : public PhMatrix<Scalar, Size, 1> {
public:
  using Base = PhMatrix<Scalar, Size, 1>;
  using EigenType = Eigen::Matrix<Scalar, Size, 1>;
  using value_type = Scalar;

  static constexpr int SizeAtCompileTime = Size;
  static constexpr bool IsFixedSize = (Size != Eigen::Dynamic);
  static constexpr bool IsDynamic = !IsFixedSize;

  // ============= Constructors =============
  using Base::Base; // Inherit base constructors

  // Default constructor
  PhVector() : Base() {}

  // Size constructor for dynamic vectors
  explicit PhVector(int size)
    requires IsDynamic
      : Base(size) {}

  // 2D vector constructor
  PhVector(Scalar x, Scalar y)
    requires(Size == 2)
  {
    (*this)[0] = x;
    (*this)[1] = y;
  }

  // 3D vector constructor
  PhVector(Scalar x, Scalar y, Scalar z)
    requires(Size == 3)
  {
    (*this)[0] = x;
    (*this)[1] = y;
    (*this)[2] = z;
  }

  // 4D vector constructor
  PhVector(Scalar x, Scalar y, Scalar z, Scalar w)
    requires(Size == 4)
  {
    (*this)[0] = x;
    (*this)[1] = y;
    (*this)[2] = z;
    (*this)[3] = w;
  }

  // From Eigen vector
  explicit PhVector(const EigenType &eigen) : Base(eigen) {}
  PhVector(EigenType &&eigen) : Base(std::move(eigen)) {}

  // From PhMatrix (column vector)
  explicit PhVector(const Base &matrix) : Base(matrix) {}

  // ============= Component Access =============

  Scalar &x()
    requires(Size >= 1)
  {
    return (*this)[0];
  }
  const Scalar &x() const
    requires(Size >= 1)
  {
    return (*this)[0];
  }

  Scalar &y()
    requires(Size >= 2)
  {
    return (*this)[1];
  }
  const Scalar &y() const
    requires(Size >= 2)
  {
    return (*this)[1];
  }

  Scalar &z()
    requires(Size >= 3)
  {
    return (*this)[2];
  }
  const Scalar &z() const
    requires(Size >= 3)
  {
    return (*this)[2];
  }

  Scalar &w()
    requires(Size >= 4)
  {
    return (*this)[3];
  }
  const Scalar &w() const
    requires(Size >= 4)
  {
    return (*this)[3];
  }

  // ============= Vector Operations =============

  [[nodiscard]] Scalar dot(const PhVector &other) const {
    return this->toEigen().dot(other.toEigen());
  }

  [[nodiscard]] PhVector cross(const PhVector &other) const
    requires(Size == 3)
  {
    PhVector result;
    result.toEigen() = this->toEigen().cross(other.toEigen());
    return result;
  }

  [[nodiscard]] Scalar length() const { return this->norm(); }

  [[nodiscard]] Scalar lengthSquared() const { return this->squaredNorm(); }

  [[nodiscard]] PhVector normalized() const {
    PhVector result;
    result.toEigen() = this->toEigen().normalized();
    return result;
  }

  void normalize() { Base::normalize(); }

  [[nodiscard]] Scalar distance(const PhVector &other) const {
    return (*this - other).length();
  }

  [[nodiscard]] Scalar distanceSquared(const PhVector &other) const {
    return (*this - other).lengthSquared();
  }

  // ============= Angle Operations =============

  [[nodiscard]] Scalar angle(const PhVector &other) const {
    Scalar cosAngle = dot(other) / (length() * other.length());
    return std::acos(std::clamp(cosAngle, Scalar(-1), Scalar(1)));
  }

  [[nodiscard]] bool isOrthogonal(const PhVector &other,
                                  Scalar epsilon = Scalar(1e-6)) const {
    return std::abs(dot(other)) < epsilon;
  }

  [[nodiscard]] bool isParallel(
      const PhVector &other,
      Scalar precision = Eigen::NumTraits<Scalar>::dummy_precision()) const {

    Scalar sqNormA = this->squaredNorm();
    Scalar sqNormB = other.squaredNorm();
    Scalar dot = this->dot(other);

    return (dot * dot) >= (sqNormA * sqNormB) * (Scalar(1) - precision);
  }

  // ============= Projection =============

  [[nodiscard]] PhVector project(const PhVector &onto) const {
    Scalar d = onto.dot(onto);
    if (d > Scalar(0)) {
      return onto * (dot(onto) / d);
    }
    return PhVector::Zero();
  }

  [[nodiscard]] PhVector reject(const PhVector &from) const {
    return *this - project(from);
  }

  // ============= Reflection =============

  [[nodiscard]] PhVector reflect(const PhVector &normal) const {
    return *this - normal * (2 * dot(normal));
  }

  [[nodiscard]] PhVector refract(const PhVector &normal, Scalar eta) const {
    Scalar cosI = -dot(normal);
    Scalar sinT2 = eta * eta * (1.0f - cosI * cosI);

    if (sinT2 > 1.0f) {
      return PhVector::Zero(); // Total internal reflection
    }

    Scalar cosT = std::sqrt(1.0f - sinT2);
    return *this * eta + normal * (eta * cosI - cosT);
  }

  // ============= Interpolation =============

  [[nodiscard]] PhVector lerp(const PhVector &other, Scalar t) const {
    return *this + (other - *this) * t;
  }

  [[nodiscard]] PhVector slerp(const PhVector &other, Scalar t) const {
    Scalar theta = angle(other);
    if (theta < Scalar(0.001)) {
      return lerp(other, t);
    }

    Scalar sinTheta = std::sin(theta);
    Scalar a = std::sin((1 - t) * theta) / sinTheta;
    Scalar b = std::sin(t * theta) / sinTheta;

    return *this * a + other * b;
  }

  // ============= 2D Specific Operations =============

  [[nodiscard]] Scalar cross2D(const PhVector &other) const
    requires(Size == 2)
  {
    return x() * other.y() - y() * other.x();
  }

  [[nodiscard]] PhVector perpendicular() const
    requires(Size == 2)
  {
    return PhVector(-y(), x());
  }

  [[nodiscard]] Scalar angle2D() const
    requires(Size == 2)
  {
    return std::atan2(y(), x());
  }

  static PhVector fromAngle(Scalar angle)
    requires(Size == 2)
  {
    return PhVector(std::cos(angle), std::sin(angle));
  }

  // ============= 3D Specific Operations =============

  [[nodiscard]] PhVector orthogonal() const
    requires(Size == 3)
  {
    if (std::abs(x()) < Scalar(0.9)) {
      return cross(PhVector(1, 0, 0));
    }
    return cross(PhVector(0, 1, 0));
  }

  // ============= 4D Specific Operations =============

  [[nodiscard]] PhVector<Scalar, 3> toVec3() const
    requires(Size == 4)
  {
    return PhVector<Scalar, 3>(x(), y(), z());
  }

  [[nodiscard]] PhVector<Scalar, 3> homogenize() const
    requires(Size == 4)
  {
    if (std::abs(w()) > Scalar(0)) {
      return PhVector<Scalar, 3>(x() / w(), y() / w(), z() / w());
    }
    return PhVector<Scalar, 3>(x(), y(), z());
  }

  // ============= Static Factory Methods =============

  static PhVector Zero(int size = Size) {
    if constexpr (IsDynamic) {
      return PhVector(size);
    } else {
      PhVector result;
      result.setZero();
      return result;
    }
  }

  static PhVector Ones(int size = Size) {
    PhVector result = Zero(size);
    result.setOnes();
    return result;
  }

  static PhVector UnitX()
    requires(Size >= 1)
  {
    PhVector result = Zero();
    result.x() = Scalar(1);
    return result;
  }

  static PhVector UnitY()
    requires(Size >= 2)
  {
    PhVector result = Zero();
    result.y() = Scalar(1);
    return result;
  }

  static PhVector UnitZ()
    requires(Size >= 3)
  {
    PhVector result = Zero();
    result.z() = Scalar(1);
    return result;
  }

  static PhVector UnitW()
    requires(Size >= 4)
  {
    PhVector result = Zero();
    result.w() = Scalar(1);
    return result;
  }

  // ============= Operators =============

  [[nodiscard]] PhVector operator+(const PhVector &other) const {
    PhVector result;
    result.toEigen() = this->toEigen() + other.toEigen();
    return result;
  }

  [[nodiscard]] PhVector operator-(const PhVector &other) const {
    PhVector result;
    result.toEigen() = this->toEigen() - other.toEigen();
    return result;
  }

  [[nodiscard]] PhVector operator*(Scalar scalar) const {
    PhVector result;
    result.toEigen() = this->toEigen() * scalar;
    return result;
  }

  [[nodiscard]] PhVector operator/(Scalar scalar) const {
    PhVector result;
    result.toEigen() = this->toEigen() / scalar;
    return result;
  }

  [[nodiscard]] PhVector operator-() const {
    PhVector result;
    result.toEigen() = -this->toEigen();
    return result;
  }

  // Component-wise multiplication
  [[nodiscard]] PhVector cwiseProduct(const PhVector &other) const {
    PhVector result;
    result.toEigen() = this->toEigen().cwiseProduct(other.toEigen());
    return result;
  }

  [[nodiscard]] PhVector cwiseQuotient(const PhVector &other) const {
    PhVector result;
    result.toEigen() = this->toEigen().cwiseQuotient(other.toEigen());
    return result;
  }
};

// ============= Non-member functions =============

template <typename Scalar, int Size>
[[nodiscard]] PhVector<Scalar, Size>
operator*(Scalar scalar, const PhVector<Scalar, Size> &vec) {
  return vec * scalar;
}

template <typename Scalar>
[[nodiscard]] PhVector3<Scalar> cross(const PhVector3<Scalar> &a,
                                      const PhVector3<Scalar> &b) {
  return a.cross(b);
}

template <typename Scalar, int Size>
[[nodiscard]] Scalar dot(const PhVector<Scalar, Size> &a,
                         const PhVector<Scalar, Size> &b) {
  return a.dot(b);
}

template <typename Scalar, int Size>
[[nodiscard]] Scalar distance(const PhVector<Scalar, Size> &a,
                              const PhVector<Scalar, Size> &b) {
  return a.distance(b);
}

template <typename Scalar, int Size>
[[nodiscard]] Scalar angle(const PhVector<Scalar, Size> &a,
                           const PhVector<Scalar, Size> &b) {
  return a.angle(b);
}

template <typename Scalar>
[[nodiscard]] inline PhVector<Scalar, 3>
operator*(const PhMatrix<Scalar, 4, 4> &m, const PhVector<Scalar, 3> &v) {
  PhVector<Scalar, 4> v4(v.x(), v.y(), v.z(), Scalar(1));
  PhVector<Scalar, 4> result4(m * v4);
  return result4.homogenize();
}

template <typename Scalar>
[[nodiscard]] inline PhVector<Scalar, 2>
operator*(const PhMatrix<Scalar, 3, 3> &m, const PhVector<Scalar, 2> &v) {
  PhVector<Scalar, 3> v3(v.x(), v.y(), Scalar(1));
  PhVector<Scalar, 3> result3(m * v3);
  if (std::abs(result3.z()) > std::numeric_limits<Scalar>::epsilon()) {
    return PhVector<Scalar, 2>(result3.x() / result3.z(),
                               result3.y() / result3.z());
  }
  return PhVector<Scalar, 2>(result3.x(), result3.y());
}
