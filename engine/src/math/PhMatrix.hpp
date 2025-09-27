#pragma once

#include <Eigen/Dense>
#include <cassert>
#include <iostream>

// Forward declarations
template <typename Scalar, int Rows, int Cols> class PhMatrix;

// Type aliases for common matrices
template <typename T = float> using PhMatrix2 = PhMatrix<T, 2, 2>;
template <typename T = float> using PhMatrix3 = PhMatrix<T, 3, 3>;
template <typename T = float> using PhMatrix4 = PhMatrix<T, 4, 4>;
template <typename T = float>
using PhMatrixX = PhMatrix<T, Eigen::Dynamic, Eigen::Dynamic>;

// Specific float/double aliases
using PhMatrix2f = PhMatrix<float, 2, 2>;
using PhMatrix3f = PhMatrix<float, 3, 3>;
using PhMatrix4f = PhMatrix<float, 4, 4>;
using PhMatrixXf = PhMatrix<float, Eigen::Dynamic, Eigen::Dynamic>;

using PhMatrix2d = PhMatrix<double, 2, 2>;
using PhMatrix3d = PhMatrix<double, 3, 3>;
using PhMatrix4d = PhMatrix<double, 4, 4>;
using PhMatrixXd = PhMatrix<double, Eigen::Dynamic, Eigen::Dynamic>;

// Matrix class
template <typename Scalar = float, int Rows = Eigen::Dynamic,
          int Cols = Eigen::Dynamic>
class PhMatrix {
public:
  // Type definitions
  using value_type = Scalar;
  using EigenType = Eigen::Matrix<Scalar, Rows, Cols>;
  using TransposeType = PhMatrix<Scalar, Cols, Rows>;
  template <typename S, int R, int C> friend class PhMatrix;

  // Compile-time properties
  static constexpr int RowsAtCompileTime = Rows;
  static constexpr int ColsAtCompileTime = Cols;
  static constexpr bool IsFixedSize =
      (Rows != Eigen::Dynamic && Cols != Eigen::Dynamic);
  static constexpr bool IsDynamic = !IsFixedSize;
  static constexpr bool IsVector = (Cols == 1);
  static constexpr bool IsRowVector = (Rows == 1);
  static constexpr bool IsSquare = (Rows == Cols && Rows != Eigen::Dynamic);

protected: // Changed from private to allow PhVector access
  EigenType _data;

public:
  // ============= Constructors =============

  // Default constructor
  PhMatrix()
    requires IsFixedSize
      : _data{} {
    _data.setZero();
  }

  PhMatrix()
    requires IsDynamic
      : _data{0, 0} {}

  // Size constructor for dynamic matrices
  PhMatrix(int rows, int cols)
    requires IsDynamic
      : _data(rows, cols) {
    _data.setZero();
  }

  // Single size constructor for dynamic vectors
  explicit PhMatrix(int size)
    requires(IsDynamic && IsVector)
      : _data(size, 1) {
    _data.setZero();
  }

  // From Eigen matrix
  explicit PhMatrix(const EigenType &eigen) : _data(eigen) {}
  PhMatrix(EigenType &&eigen) : _data(std::move(eigen)) {}

  // Initializer list for fixed size
  PhMatrix(std::initializer_list<Scalar> list)
    requires IsFixedSize
  {
    assert(list.size() == Rows * Cols);
    std::copy(list.begin(), list.end(), _data.data());
  }

  // ============= Eigen Interop =============

  [[nodiscard]] const EigenType &toEigen() const { return _data; }
  [[nodiscard]] EigenType &toEigen() { return _data; }

  // Implicit conversion for convenience (use with caution)
  [[nodiscard]] operator const EigenType &() const { return _data; }
  [[nodiscard]] operator EigenType &() { return _data; }

  // ============= Size Methods =============

  [[nodiscard]] int rows() const { return _data.rows(); }
  [[nodiscard]] int cols() const { return _data.cols(); }
  [[nodiscard]] int size() const { return _data.size(); }

  void resize(int rows, int cols)
    requires IsDynamic
  {
    _data.resize(rows, cols);
  }

  void conservativeResize(int rows, int cols)
    requires IsDynamic
  {
    _data.conservativeResize(rows, cols);
  }

  // ============= Element Access =============

  Scalar &operator()(int row, int col) { return _data(row, col); }

  const Scalar &operator()(int row, int col) const { return _data(row, col); }

  Scalar &operator()(int index)
    requires IsVector
  {
    return _data(index);
  }

  const Scalar &operator()(int index) const
    requires IsVector
  {
    return _data(index);
  }

  Scalar &operator[](int index)
    requires IsVector
  {
    return _data(index);
  }

  const Scalar &operator[](int index) const
    requires IsVector
  {
    return _data(index);
  }

  auto operator<<(const Scalar &value) -> decltype(_data.operator<<(value)) {
    return _data.operator<<(value);
  }

  // ============= Row/Column Access =============

  auto row(int index) { return _data.row(index); }

  auto row(int index) const { return _data.row(index); }

  auto col(int index) { return _data.col(index); }

  auto col(int index) const { return _data.col(index); }

  // ============= Initialization Methods =============

  void setZero() { _data.setZero(); }
  void setOnes() { _data.setOnes(); }
  void setConstant(Scalar value) { _data.setConstant(value); }
  void setRandom() { _data.setRandom(); }

  void setIdentity()
    requires IsSquare
  {
    _data.setIdentity();
  }

  // ============= Static Factory Methods =============

  static PhMatrix Zero(int rows, int cols)
    requires IsDynamic
  {
    PhMatrix result(rows, cols);
    result.setZero();
    return result;
  }

  static PhMatrix Zero()
    requires IsFixedSize
  {
    PhMatrix result;
    result.setZero();
    return result;
  }

  static PhMatrix Identity(int size)
    requires IsDynamic
  {
    PhMatrix result(size, size);
    result.setIdentity();
    return result;
  }

  static PhMatrix Identity()
    requires IsSquare
  {
    PhMatrix result;
    result.setIdentity();
    return result;
  }

  static PhMatrix Random(int rows, int cols)
    requires IsDynamic
  {
    PhMatrix result(rows, cols);
    result.setRandom();
    return result;
  }

  static PhMatrix Random()
    requires IsFixedSize
  {
    PhMatrix result;
    result.setRandom();
    return result;
  }

  // ============= Basic Operations =============

  [[nodiscard]] PhMatrix operator+(const PhMatrix &other) const {
    PhMatrix result;
    result._data = _data + other._data;
    return result;
  }

  [[nodiscard]] PhMatrix operator-(const PhMatrix &other) const {
    PhMatrix result;
    result._data = _data - other._data;
    return result;
  }

  [[nodiscard]] PhMatrix operator*(Scalar scalar) const {
    PhMatrix result;
    result._data = _data * scalar;
    return result;
  }

  [[nodiscard]] PhMatrix operator/(Scalar scalar) const {
    PhMatrix result;
    result._data = _data / scalar;
    return result;
  }

  // Matrix multiplication
  template <int OCols>
  [[nodiscard]] auto
  operator*(const PhMatrix<Scalar, Cols, OCols> &other) const {
    PhMatrix<Scalar, Rows, OCols> result;
    result._data = _data * other._data;
    return result;
  }

  PhMatrix &operator+=(const PhMatrix &other) {
    _data += other._data;
    return *this;
  }

  PhMatrix &operator-=(const PhMatrix &other) {
    _data -= other._data;
    return *this;
  }

  PhMatrix &operator*=(Scalar scalar) {
    _data *= scalar;
    return *this;
  }

  PhMatrix &operator/=(Scalar scalar) {
    _data /= scalar;
    return *this;
  }

  // ============= Unary Operations =============

  [[nodiscard]] PhMatrix operator-() const {
    PhMatrix result;
    result._data = -_data;
    return result;
  }

  [[nodiscard]] TransposeType transpose() const {
    TransposeType result;
    result._data = _data.transpose();
    return result;
  }

  [[nodiscard]] Scalar determinant() const
    requires IsSquare
  {
    return _data.determinant();
  }

  [[nodiscard]] PhMatrix inverse() const
    requires IsSquare
  {
    PhMatrix result;
    result._data = _data.inverse();
    return result;
  }

  [[nodiscard]] Scalar trace() const
    requires IsSquare
  {
    return _data.trace();
  }

  // ============= Norms =============

  [[nodiscard]] Scalar norm() const { return _data.norm(); }
  [[nodiscard]] Scalar squaredNorm() const { return _data.squaredNorm(); }
  [[nodiscard]] Scalar lpNorm(int p) const { return _data.lpNorm(p); }

  void normalize()
    requires IsVector
  {
    _data.normalize();
  }

  [[nodiscard]] PhMatrix normalized() const
    requires IsVector
  {
    PhMatrix result;
    result._data = _data.normalized();
    return result;
  }

  // ============= Comparison =============

  [[nodiscard]] bool operator==(const PhMatrix &other) const {
    return _data == other._data;
  }

  [[nodiscard]] bool operator!=(const PhMatrix &other) const {
    return _data != other._data;
  }

  [[nodiscard]] bool isApprox(
      const PhMatrix &other,
      Scalar precision = Eigen::NumTraits<Scalar>::dummy_precision()) const {
    return _data.isApprox(other._data, precision);
  }

  [[nodiscard]] bool
  isZero(Scalar precision = Eigen::NumTraits<Scalar>::dummy_precision()) const {
    return _data.isZero(precision);
  }

  [[nodiscard]] bool isIdentity(
      Scalar precision = Eigen::NumTraits<Scalar>::dummy_precision()) const
    requires IsSquare
  {
    return _data.isIdentity(precision);
  }

  // ============= Block Operations =============

  template <int BlockRows, int BlockCols>
  [[nodiscard]] auto block(int startRow, int startCol) const {
    PhMatrix<Scalar, BlockRows, BlockCols> result;
    result._data =
        _data.template block<BlockRows, BlockCols>(startRow, startCol);
    return result;
  }

  [[nodiscard]] auto block(int startRow, int startCol, int blockRows,
                           int blockCols) const {
    PhMatrix<Scalar, Eigen::Dynamic, Eigen::Dynamic> result(blockRows,
                                                            blockCols);
    result._data = _data.block(startRow, startCol, blockRows, blockCols);
    return result;
  }

  // ============= Component-wise Operations =============

  [[nodiscard]] PhMatrix cwiseProduct(const PhMatrix &other) const {
    PhMatrix result;
    result._data = _data.cwiseProduct(other._data);
    return result;
  }

  [[nodiscard]] PhMatrix cwiseQuotient(const PhMatrix &other) const {
    PhMatrix result;
    result._data = _data.cwiseQuotient(other._data);
    return result;
  }

  [[nodiscard]] PhMatrix cwiseAbs() const {
    PhMatrix result;
    result._data = _data.cwiseAbs();
    return result;
  }

  [[nodiscard]] PhMatrix cwiseSqrt() const {
    PhMatrix result;
    result._data = _data.cwiseSqrt();
    return result;
  }

  // ============= Reduction Operations =============

  [[nodiscard]] Scalar sum() const { return _data.sum(); }
  [[nodiscard]] Scalar mean() const { return _data.mean(); }
  [[nodiscard]] Scalar minCoeff() const { return _data.minCoeff(); }
  [[nodiscard]] Scalar maxCoeff() const { return _data.maxCoeff(); }

  // ============= Utility =============

  [[nodiscard]] Scalar *data() { return _data.data(); }
  [[nodiscard]] const Scalar *data() const { return _data.data(); }

  // Stream output
  friend std::ostream &operator<<(std::ostream &os, const PhMatrix &mat) {
    os << mat._data;
    return os;
  }
};

// ============= Non-member operators =============

template <typename Scalar, int Rows, int Cols>
[[nodiscard]] PhMatrix<Scalar, Rows, Cols>
operator*(Scalar scalar, const PhMatrix<Scalar, Rows, Cols> &mat) {
  return mat * scalar;
}
