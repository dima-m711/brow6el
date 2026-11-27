#pragma once

#include <string>
#include "terminal_io.h"

struct TerminalInfo {
  int width;
  int height;
  int cell_width;
  int cell_height;
  bool supports_sixel;
  bool supports_kitty;
};

class TerminalDetector {
public:
  static TerminalInfo detect() { TerminalIO terminal; return detect(terminal); }
  static TerminalInfo detect(TerminalIO &terminal);
  // Ask the terminal whether it can read Kitty images from POSIX shared
  // memory (t=s). Only valid before the input handler starts reading stdin.
  static bool checkKittyShmSupport() { TerminalIO terminal; return checkKittyShmSupport(terminal); }
  static bool checkKittyShmSupport(TerminalIO &terminal);

private:
  static bool checkSixelSupport(TerminalIO &terminal);
  static bool checkKittySupport(TerminalIO &terminal);
  static void querySixelGeometry(int &width, int &height, TerminalIO &terminal);
  static void getTerminalSize(int &cols, int &rows, TerminalIO &terminal);
};
