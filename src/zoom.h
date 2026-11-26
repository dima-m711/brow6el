#pragma once

#include <algorithm>
#include <cmath>

// browser.conf and zoom.conf speak in zoom factors (2.0 = 200%), while CEF's
// SetZoomLevel takes a Chromium zoom level, whose factor is 1.2^level
// (blink::ZoomLevelToZoomFactor), not 2^level.
namespace zoom {

constexpr double kMinFactor = 0.25;
constexpr double kMaxFactor = 5.0;

inline double levelFor(double factor) {
  return std::log(std::clamp(factor, kMinFactor, kMaxFactor)) / std::log(1.2);
}

inline double factorFor(double level) { return std::pow(1.2, level); }

// Steps the factor, rounded to 1% so repeated steps do not drift.
inline double stepped(double level, double step) {
  double factor = std::round((factorFor(level) + step) * 100.0) / 100.0;
  return levelFor(factor);
}

} // namespace zoom
