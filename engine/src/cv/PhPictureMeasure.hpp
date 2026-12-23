#pragma once

#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <memory>
#include <vector>

// What a picture comes to as numbers, each made to be asked for every frame of
// a video. Colours are as seen on screen, 0 to 1; a picture of one or two
// floats (a depth) has its numbers as they are.

// How much of a picture is how bright.
struct PhPictureHistogram {
  // Brightness, red, green and blue: the share of the picture that is within
  // each step from the lowest level to the highest. What is beyond them is in
  // the first and the last. Each adds up to 1.
  std::array<std::vector<double>, 4> shares;
  PhColor color; // the mean
  // Of the brightness.
  double mean = 0.0;
  double median = 0.0;
  double contrast = 0.0; // the standard deviation
  double darkest = 0.0;
  double brightest = 0.0;
  // False of no picture, or one that is all see-through: all is 0 then.
  bool isValid = false;
};

struct PhPictureHistogramOptions {
  int steps = 16;
  double lowest = 0.0;
  double highest = 1.0;
  // Of the darkest and of the brightest, how much of the picture to pass over:
  // a few bright pixels are no bright picture.
  double ignored = 0.01;
};

// See-through pixels count for as much as is seen of them. A large picture is
// read at 512 places across and down.
PH_API PhPictureHistogram phPictureHistogram(
    const PhImage &image, const PhPictureHistogramOptions &options);
// The three colours over one another, each step as high as its share, the
// highest of them all to the top.
PH_API std::shared_ptr<PhImage>
phDrawHistogram(const PhPictureHistogram &histogram, int width, int height);

// How coarse or fine what is in a picture is, and which way it runs: the
// picture as waves across it (a Fourier transform), of its brightness.
struct PhPictureSpectrum {
  // Waves twice as fine from one to the next: 1 to 2 of them along the
  // picture's longer side, 2 to 4, 4 to 8 and so on. Each is how much contrast
  // they make, as PhPictureHistogram::contrast has it.
  std::vector<double> bands;
  // Where in those the contrast is: 0 all in the first, 1 all in the last.
  double fineness = 0.0;
  // The way its lines run, 0 to 180 degrees counterclockwise from the right,
  // and how much they do: 0 no way more than another, 1 all the same.
  double angle = 0.0;
  double directed = 0.0;
  // The waves: the coarsest in the middle and finer outwards, each in the
  // direction it goes; brighter is stronger, by 80 dB from black to white.
  std::shared_ptr<PhImage> image;
  bool isValid = false;
};

class PH_API PhPictureSpectrumMeter {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPictureSpectrumMeter();
  ~PhPictureSpectrumMeter();

  static constexpr int kSmallest = 32;
  static constexpr int kLargest = 512;
  static int bandsOf(int size);

  // `size` is how many pixels a side the picture is brought to first, a power
  // of two: half of that is the finest there is. A smaller picture stays as it
  // is, and has nothing in the finer bands.
  PhPictureSpectrum measure(const PhImage &image, int size, bool draws);
};
