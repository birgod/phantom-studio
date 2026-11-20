// OpenCV 5 dropped Mat_'s comma initializer -- (cv::Mat_<double>(3, 3) << a,
// b, c, ...) -- which RTAB-Map writes throughout. This puts back what it did,
// for RTAB-Map's own build only (force-included by the recipe): the values
// fill the matrix row by row, and the result converts to the Mat_ or the Mat
// it was written into.
#pragma once

// Force-included into every file, some of which (utilite) see no OpenCV.
#if __has_include(<opencv2/core.hpp>)
#include <opencv2/core.hpp>
#endif

#if defined(CV_VERSION_MAJOR) && CV_VERSION_MAJOR >= 5

namespace cv {

template <typename T> class MatCommaInitializer_ {
public:
  explicit MatCommaInitializer_(Mat_<T> *m) : _it(m) {}
  template <typename T2> MatCommaInitializer_ &operator,(T2 value) {
    CV_Assert(_it < reinterpret_cast<const Mat_<T> *>(_it.m)->end());
    *_it = saturate_cast<T>(value);
    ++_it;
    return *this;
  }
  operator Mat_<T>() const { return Mat_<T>(*_it.m); }
  operator Mat() const { return Mat(*_it.m); }

private:
  MatIterator_<T> _it;
};

template <typename T, typename T2>
MatCommaInitializer_<T> operator<<(const Mat_<T> &m, T2 value) {
  MatCommaInitializer_<T> init(const_cast<Mat_<T> *>(&m));
  return (init, value);
}

} // namespace cv

#endif
