#pragma once

#include <core/PhImage.hpp>
#include <cv/PhFaceProvider.hpp>

#include <memory>
#include <string>
#include <vector>

#include <dlib/image_processing/full_object_detection.h>
#include <dlib/matrix.h>
#include <dlib/pixel.h>

// What the dlib steps share.

// An RGB8 picture as dlib's image.
dlib::matrix<dlib::rgb_pixel> phDlibImage(const PhImage &picture);

// How many times a picture is doubled for dlib's detectors (which see faces of
// about 80 pixels and up) to find faces as small as asked, at most twice.
int phDlibDoublings(const PhFaceStepOptions &options);
// The picture doubled so many times, and a box found in it brought back.
void phDlibDouble(dlib::matrix<dlib::rgb_pixel> &picture, int times);
dlib::rectangle phDlibUndouble(const dlib::rectangle &box, int times);

dlib::rectangle phDlibBox(const PhFace &face);
void phSetFaceBox(PhFace &face, const dlib::rectangle &box);

// A face's points as dlib's shape predictor gave them, in its order. Null when
// they are not dlib's (YuNet's five).
std::unique_ptr<dlib::full_object_detection> phDlibShape(const PhFace &face);
// dlib's shape as a face's points, in the engine's order.
void phSetFaceShape(PhFace &face, const dlib::full_object_detection &shape);

std::unique_ptr<PhFaceStep>
phCreateDlibCnnDetector(const std::string &model,
                        const PhFaceStepOptions &options, std::string &error);
std::unique_ptr<PhFaceStep> phCreateDlibRecogniser(const std::string &model,
                                                   std::string &error);
