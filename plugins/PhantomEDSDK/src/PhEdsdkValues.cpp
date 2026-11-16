#include "PhEdsdkValues.hpp"

#include <device/stillcamera/PhStillCamera.hpp>

#include <format>
#include <map>

namespace {

std::string hex(uint32_t code) { return std::format("0x{:x}", code); }

std::string lookup(const std::map<uint32_t, const char *> &table,
                   uint32_t code) {
  auto it = table.find(code);
  return it == table.end() ? hex(code) : std::string(it->second);
}

const std::map<uint32_t, const char *> kIso = {
    {0x00, "Auto"},   {0x28, "6"},      {0x30, "12"},     {0x38, "25"},
    {0x40, "50"},     {0x48, "100"},    {0x4b, "125"},    {0x4d, "160"},
    {0x50, "200"},    {0x53, "250"},    {0x55, "320"},    {0x58, "400"},
    {0x5b, "500"},    {0x5d, "640"},    {0x60, "800"},    {0x63, "1000"},
    {0x65, "1250"},   {0x68, "1600"},   {0x6b, "2000"},   {0x6d, "2500"},
    {0x70, "3200"},   {0x73, "4000"},   {0x75, "5000"},   {0x78, "6400"},
    {0x7b, "8000"},   {0x7d, "10000"},  {0x80, "12800"},  {0x83, "16000"},
    {0x85, "20000"},  {0x88, "25600"},  {0x8b, "32000"},  {0x8d, "40000"},
    {0x90, "51200"},  {0x93, "64000"},  {0x95, "80000"},  {0x98, "102400"},
    {0xa0, "204800"}, {0xa8, "409600"}, {0xb0, "819200"},
};

// Whole numbers without ".0": what libgphoto2 says for the same body.
const std::map<uint32_t, const char *> kAperture = {
    {0x00, "auto"}, {0xff, "auto"}, {0x08, "1"},   {0x0b, "1.1"}, {0x0c, "1.2"},
    {0x0d, "1.2"},  {0x10, "1.4"},  {0x13, "1.6"}, {0x14, "1.8"}, {0x15, "1.8"},
    {0x18, "2"},    {0x1b, "2.2"},  {0x1c, "2.5"}, {0x1d, "2.5"}, {0x20, "2.8"},
    {0x23, "3.2"},  {0x80, "3.3"},  {0x85, "3.4"}, {0x24, "3.5"}, {0x25, "3.5"},
    {0x28, "4"},    {0x2b, "4.5"},  {0x2c, "4.5"}, {0x2d, "5"},   {0x30, "5.6"},
    {0x33, "6.3"},  {0x34, "6.7"},  {0x35, "7.1"}, {0x38, "8"},   {0x3b, "9"},
    {0x3c, "9.5"},  {0x3d, "10"},   {0x40, "11"},  {0x43, "13"},  {0x44, "13"},
    {0x45, "14"},   {0x48, "16"},   {0x4b, "18"},  {0x4c, "19"},  {0x4d, "20"},
    {0x50, "22"},   {0x53, "25"},   {0x54, "27"},  {0x55, "29"},  {0x58, "32"},
    {0x5b, "36"},   {0x5c, "38"},   {0x5d, "40"},  {0x60, "45"},  {0x63, "51"},
    {0x64, "54"},   {0x65, "57"},   {0x68, "64"},  {0x6b, "72"},  {0x6c, "76"},
    {0x6d, "80"},   {0x70, "91"},
};

// The body's 30'' and 0''5 are 30 and 0.5; 125 is 1/125.
const std::map<uint32_t, const char *> kShutterSpeed = {
    {0x00, "auto"},    {0x04, "auto"},    {0x0c, "bulb"},    {0x10, "30"},
    {0x13, "25"},      {0x14, "20"},      {0x15, "20"},      {0x18, "15"},
    {0x1b, "13"},      {0x1c, "10"},      {0x1d, "10"},      {0x20, "8"},
    {0x23, "6"},       {0x24, "6"},       {0x25, "5"},       {0x28, "4"},
    {0x2b, "3.2"},     {0x2c, "3"},       {0x2d, "2.5"},     {0x30, "2"},
    {0x33, "1.6"},     {0x34, "1.5"},     {0x35, "1.3"},     {0x38, "1"},
    {0x3b, "0.8"},     {0x3c, "0.7"},     {0x3d, "0.6"},     {0x40, "0.5"},
    {0x43, "0.4"},     {0x44, "0.3"},     {0x45, "0.3"},     {0x48, "1/4"},
    {0x4b, "1/5"},     {0x4c, "1/6"},     {0x4d, "1/6"},     {0x50, "1/8"},
    {0x53, "1/10"},    {0x54, "1/10"},    {0x55, "1/13"},    {0x58, "1/15"},
    {0x5b, "1/20"},    {0x5c, "1/20"},    {0x5d, "1/25"},    {0x60, "1/30"},
    {0x63, "1/40"},    {0x64, "1/45"},    {0x65, "1/50"},    {0x68, "1/60"},
    {0x6b, "1/80"},    {0x6c, "1/90"},    {0x6d, "1/100"},   {0x70, "1/125"},
    {0x73, "1/160"},   {0x74, "1/180"},   {0x75, "1/200"},   {0x78, "1/250"},
    {0x7b, "1/320"},   {0x7c, "1/350"},   {0x7d, "1/400"},   {0x80, "1/500"},
    {0x83, "1/640"},   {0x84, "1/750"},   {0x85, "1/800"},   {0x88, "1/1000"},
    {0x8b, "1/1250"},  {0x8c, "1/1500"},  {0x8d, "1/1600"},  {0x90, "1/2000"},
    {0x93, "1/2500"},  {0x94, "1/3000"},  {0x95, "1/3200"},  {0x98, "1/4000"},
    {0x9b, "1/5000"},  {0x9c, "1/6000"},  {0x9d, "1/6400"},  {0xa0, "1/8000"},
    {0xa3, "1/10000"}, {0xa5, "1/12800"}, {0xa8, "1/16000"},
};

const std::map<uint32_t, const char *> kWhiteBalance = {
    {0, "Auto"},      {1, "Daylight"},      {2, "Cloudy"},
    {3, "Tungsten"},  {4, "Fluorescent"},   {5, "Flash"},
    {6, "Manual"},    {8, "Shade"},         {9, "Color Temperature"},
    {15, "Manual 2"}, {16, "Manual 3"},     {18, "Manual 4"},
    {19, "Manual 5"}, {23, "Auto (White)"},
};

const std::map<uint32_t, const char *> kAeMode = {
    {0, "P"},          {1, "Tv"},
    {2, "Av"},         {3, "M"},
    {4, "Bulb"},       {5, "A-DEP"},
    {6, "DEP"},        {7, "C1"},
    {9, "Green"},      {10, "Night Portrait"},
    {11, "Sports"},    {12, "Portrait"},
    {13, "Landscape"}, {14, "Close-up"},
    {15, "No Flash"},  {16, "C2"},
    {17, "C3"},        {19, "Creative Auto"},
    {20, "Movie"},     {22, "Scene Intelligent Auto"},
    {25, "SCN"},       {55, "Fv"},
};

const std::map<uint32_t, const char *> kDriveMode = {
    {0x00, "Single"},
    {0x01, "Continuous"},
    {0x04, "High Continuous"},
    {0x05, "Low Continuous"},
    {0x06, "Silent Single"},
    {0x07, "Timer Continuous"},
    {0x10, "Timer 10 s"},
    {0x11, "Timer 2 s"},
    {0x12, "High Continuous +"},
    {0x13, "Silent Single"},
    {0x14, "Silent Continuous"},
    {0x15, "Silent High Continuous"},
    {0x16, "Silent Low Continuous"},
};

// Thirds as 3 and 5, a half as 4, in eighths of a stop.
std::string stopsText(uint32_t code) {
  const int value = static_cast<int8_t>(static_cast<uint8_t>(code));
  const int magnitude = value < 0 ? -value : value;
  const int whole = magnitude / 8;
  const int rest = magnitude % 8;
  const double part = rest == 3   ? 1.0 / 3
                      : rest == 4 ? 0.5
                      : rest == 5 ? 2.0 / 3
                                  : 0;
  return phStillStopsText((value < 0 ? -1 : 1) * (whole + part));
}

// One image: size, then type and compression, each in a byte and two nibbles.
std::string oneImage(uint32_t size, uint32_t type, uint32_t compression) {
  // CR2 and CR3 both, and whatever RAW comes next, are not JPEGs.
  if (type != 1 && type != 8)
    return size == 0   ? "RAW"
           : size == 1 ? "M-RAW"
           : size == 2 ? "S-RAW"
                       : "RAW";
  const char *sizes = size == 0    ? "L"
                      : size == 1  ? "M"
                      : size == 2  ? "S"
                      : size == 5  ? "M1"
                      : size == 6  ? "M2"
                      : size == 14 ? "S1"
                      : size == 15 ? "S2"
                      : size == 16 ? "S3"
                                   : "?";
  const char *quality = compression == 2   ? " Normal"
                        : compression == 3 ? " Fine"
                        : compression == 5 ? " Super Fine"
                                           : "";
  return std::format("{} {}{}", sizes, type == 8 ? "HEIF" : "JPEG", quality);
}

std::string imageQuality(uint32_t code) {
  std::string text =
      oneImage((code >> 24) & 0xff, (code >> 20) & 0xf, (code >> 16) & 0xf);
  if (phEdsdkFilesPerShot(code) == 2)
    text += " + " + oneImage((code >> 8) & 0xff, (code >> 4) & 0xf, code & 0xf);
  return text;
}

} // namespace

std::string phEdsdkValueText(PhEdsdkValueKind kind, uint32_t code) {
  switch (kind) {
  case PhEdsdkValueKind::Iso:
    return lookup(kIso, code);
  case PhEdsdkValueKind::Aperture:
    return lookup(kAperture, code);
  case PhEdsdkValueKind::ShutterSpeed:
    return lookup(kShutterSpeed, code);
  case PhEdsdkValueKind::ExposureCompensation:
    return stopsText(code);
  case PhEdsdkValueKind::WhiteBalance:
    return lookup(kWhiteBalance, code);
  case PhEdsdkValueKind::AeMode:
    return lookup(kAeMode, code);
  case PhEdsdkValueKind::DriveMode:
    return lookup(kDriveMode, code);
  case PhEdsdkValueKind::ImageQuality:
    return imageQuality(code);
  case PhEdsdkValueKind::Number:
    break;
  }
  return std::to_string(code);
}

int phEdsdkFilesPerShot(uint32_t imageQuality) {
  // The low half is the second image: size 0xff is none.
  return ((imageQuality >> 8) & 0xff) == 0xff ? 1 : 2;
}

std::string phEdsdkErrorText(uint32_t error) {
  static const std::map<uint32_t, const char *> texts = {
      {0x00000007, "The camera does not support this"},
      {0x00000080, "The camera was not found"},
      {0x00000081, "The camera is busy"},
      {0x00000082, "The camera refused the request"},
      {0x000000C1, "The camera was disconnected"},
      {0x000000C2, "The camera is not compatible"},
      {0x00002003, "The camera's session is not open"},
      {0x0000A101, "The camera's battery is low"},
      {0x0000A102, "The picture is not ready"},
      {0x00008D01, "The camera could not focus"},
      {0x00008D03, "The mirror is up"},
      {0x00008D04, "The sensor is being cleaned"},
      {0x00008D06, "There is no memory card in the camera"},
      {0x00008D07, "The memory card could not be written"},
      {0x00008D08, "The memory card is write protected"},
      {0x00008D09, "The camera is recording a movie"},
      {0x00008D0D,
       "The camera's mode dial does not allow this during live view"},
  };
  auto it = texts.find(error);
  return it == texts.end() ? std::format("EDSDK error 0x{:08x}", error)
                           : std::string(it->second);
}
