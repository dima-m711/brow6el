#include "../src/zoom.h"
#include <cassert>
#include <cmath>

int main() {
  auto close = [](double a, double b) { return std::abs(a - b) < 1e-9; };
  assert(close(zoom::factorFor(zoom::levelFor(2.0)), 2.0));
  assert(close(zoom::factorFor(zoom::levelFor(0.5)), 0.5));
  assert(close(zoom::factorFor(zoom::stepped(zoom::levelFor(2.0), 0.5)), 2.5));
  assert(close(zoom::factorFor(zoom::stepped(zoom::levelFor(0.25), -0.5)), 0.25));
  assert(close(zoom::factorFor(zoom::stepped(zoom::levelFor(5.0), 0.5)), 5.0));
  double level = 0;
  for (int i = 0; i < 20; ++i) {
    level = zoom::stepped(level, 0.1);
    level = zoom::stepped(level, -0.1);
  }
  assert(close(zoom::factorFor(level), 1.0));
}
