#include "terminal_detector.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <iostream>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

TerminalInfo TerminalDetector::detect(TerminalIO &terminal) {
  TerminalInfo info = {0};

  info.supports_sixel = checkSixelSupport(terminal);
  info.supports_kitty = checkKittySupport(terminal);

  int cols, rows;
  getTerminalSize(cols, rows, terminal);

  if (info.supports_sixel || info.supports_kitty) {
    querySixelGeometry(info.width, info.height, terminal);

    if (cols > 0 && rows > 0 && info.width > 0 && info.height > 0) {
      info.cell_width = info.width / cols;
      info.cell_height = info.height / rows;

      // Reserve one row to prevent scrolling after sixel output
      // This prevents the blank line issue in Windows Terminal and others
      info.height = info.height - info.cell_height;
    }
  }

  // Ensure we have sensible defaults to avoid division by zero in renderers
  // especially when --force-sixel is used in a non-supporting terminal
  if (info.cell_width <= 0) info.cell_width = 10;
  if (info.cell_height <= 0) info.cell_height = 20;
  if (info.width <= 0) info.width = cols * info.cell_width;
  if (info.height <= 0) info.height = rows * info.cell_height;

  return info;
}

bool TerminalDetector::checkSixelSupport(TerminalIO &terminal) {
  // Check if stdin is actually a terminal
  if (!isatty(terminal.input())) {
    return false;
  }

  // Check TERM environment variable for known sixel-capable terminals
  const char *term = getenv("TERM");
  if (term) {
    std::string term_str(term);
    // yaft supports sixel but doesn't report it via DA1
    if (term_str.find("yaft") == 0) {
      return true;
    }
  }

  // Try to query Sixel support via device attributes
  struct termios old_tio, new_tio;
  if (tcgetattr(terminal.input(), &old_tio) != 0) {
    return false;
  }

  new_tio = old_tio;
  new_tio.c_lflag &= ~(ICANON | ECHO);
  tcsetattr(terminal.input(), TCSANOW, &new_tio);

  // Query device attributes (DA1)
  std::fprintf(terminal.file(), "\033[c");
  std::fflush(terminal.file());

  char response[128] = {0};
  fd_set fds;
  struct timeval tv;
  FD_ZERO(&fds);
  FD_SET(terminal.input(), &fds);
  tv.tv_sec = 0;
  tv.tv_usec = 200000; // 200ms timeout

  bool supported = false;
  ssize_t got = 0;
  while (select(terminal.input() + 1, &fds, NULL, NULL, &tv) > 0) {
    ssize_t n = read(terminal.input(), &response[got], sizeof(response) - got - 1);
    if (n < 0) { break; }
    got += n;
    if (got > 0) {
      // Check for Sixel support in device attributes
      // DA1 response with ";4;" or ";4c" indicates Sixel support
      supported =
          (strstr(response, ";4;") != NULL || strstr(response, ";4c") != NULL);
    }
  }

  tcsetattr(terminal.input(), TCSANOW, &old_tio);

  // Clear any remaining input
  tcflush(terminal.input(), TCIFLUSH);

  return supported;
}

bool TerminalDetector::checkKittySupport(TerminalIO &terminal) {
  // Check if stdin is actually a terminal
  if (!isatty(terminal.input())) {
    return false;
  }

  // Check TERM environment variable for known kitty-capable terminals
  const char *term = getenv("TERM");
  if (term) {
    std::string term_str(term);
    // Known terminals that support kitty graphics protocol
    if (term_str.find("kitty") != std::string::npos ||
        term_str.find("xterm-kitty") != std::string::npos) {
      return true;
    }
  }

  // Check TERM_PROGRAM for ghostty and wezterm
  const char *term_program = getenv("TERM_PROGRAM");
  if (term_program) {
    std::string program(term_program);
    if (program.find("ghostty") != std::string::npos ||
        program.find("WezTerm") != std::string::npos) {
      return true;
    }
  }

  // Try to query kitty graphics protocol support
  struct termios old_tio, new_tio;
  if (tcgetattr(terminal.input(), &old_tio) != 0) {
    return false;
  }

  new_tio = old_tio;
  new_tio.c_lflag &= ~(ICANON | ECHO);
  tcsetattr(terminal.input(), TCSANOW, &new_tio);

  // Send a query action with a small 1x1 image to test support
  std::fprintf(terminal.file(), "\033_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\033\\");
  std::fflush(terminal.file());

  char response[512] = {0};
  fd_set fds;
  struct timeval tv;
  FD_ZERO(&fds);
  FD_SET(terminal.input(), &fds);
  tv.tv_sec = 0;
  tv.tv_usec = 300000; // 300ms timeout

  bool has_graphics_response = false;
  ssize_t got = 0;

  // Read response with multiple attempts
  for (int attempt = 0; attempt < 3 && !has_graphics_response; attempt++) {
    if (select(terminal.input() + 1, &fds, NULL, NULL, &tv) > 0) {
      ssize_t n = read(terminal.input(), response + got, sizeof(response) - got - 1);
      if (n > 0) {
        got += n;
        // Check for kitty graphics protocol response (OK or error)
        if (strstr(response, "\033_Gi=31") != NULL || 
            strstr(response, "_Gi=31") != NULL) {
          has_graphics_response = true;
        }
      }
    }
    // Reset for next read
    FD_ZERO(&fds);
    FD_SET(terminal.input(), &fds);
    tv.tv_sec = 0;
    tv.tv_usec = 100000;
  }

  tcsetattr(terminal.input(), TCSANOW, &old_tio);
  tcflush(terminal.input(), TCIFLUSH);

  return has_graphics_response;
}

bool TerminalDetector::checkKittyShmSupport(TerminalIO &terminal) {
  if (!isatty(terminal.input()) || !isatty(terminal.output())) {
    return false;
  }

  // Escape hatch: BROW6EL_KITTY_SHM=0 forces direct (base64) transmission
  const char *env = getenv("BROW6EL_KITTY_SHM");
  if (env && strcmp(env, "0") == 0) {
    return false;
  }

  // Create a 1x1 RGB image in shared memory for the terminal to read
  char name[32];
  snprintf(name, sizeof(name), "/b6el-probe-%d", (int)getpid());
  shm_unlink(name);
  int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
  if (fd < 0) {
    return false;
  }
  const unsigned char pixel[3] = {0, 0, 0};
  bool ok = ftruncate(fd, sizeof(pixel)) == 0;
  if (ok) {
    void *map = mmap(nullptr, sizeof(pixel), PROT_WRITE, MAP_SHARED, fd, 0);
    ok = map != MAP_FAILED;
    if (ok) {
      memcpy(map, pixel, sizeof(pixel));
      munmap(map, sizeof(pixel));
    }
  }
  close(fd);
  if (!ok) {
    shm_unlink(name);
    return false;
  }

  // Payload is the base64-encoded shm name
  static const char b64[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string encoded;
  size_t len = strlen(name);
  for (size_t i = 0; i < len; i += 3) {
    uint32_t n = (unsigned char)name[i] << 16;
    if (i + 1 < len) n |= (unsigned char)name[i + 1] << 8;
    if (i + 2 < len) n |= (unsigned char)name[i + 2];
    encoded.push_back(b64[(n >> 18) & 63]);
    encoded.push_back(b64[(n >> 12) & 63]);
    encoded.push_back(i + 1 < len ? b64[(n >> 6) & 63] : '=');
    encoded.push_back(i + 2 < len ? b64[n & 63] : '=');
  }

  struct termios old_tio, new_tio;
  if (tcgetattr(terminal.input(), &old_tio) != 0) {
    shm_unlink(name);
    return false;
  }
  new_tio = old_tio;
  new_tio.c_lflag &= ~(ICANON | ECHO);
  tcsetattr(terminal.input(), TCSANOW, &new_tio);

  // a=q: load and validate without storing; the terminal replies OK or error
  std::fprintf(terminal.file(), "\033_Gi=32,s=1,v=1,a=q,t=s,f=24,S=3;%s\033\\", encoded.c_str());
  std::fflush(terminal.file());

  char response[512] = {0};
  ssize_t got = 0;
  bool answered = false;
  bool supported = false;
  for (int attempt = 0; attempt < 3 && !answered; attempt++) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(terminal.input(), &fds);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = attempt == 0 ? 300000 : 100000;
    if (select(terminal.input() + 1, &fds, NULL, NULL, &tv) <= 0) {
      continue;
    }
    ssize_t n = read(terminal.input(), response + got, sizeof(response) - got - 1);
    if (n <= 0) {
      continue;
    }
    got += n;
    const char *reply = strstr(response, "_Gi=32;");
    if (reply && strstr(reply, "\033\\")) {
      answered = true;
      supported = strncmp(reply + 7, "OK", 2) == 0;
    }
  }

  tcsetattr(terminal.input(), TCSANOW, &old_tio);
  tcflush(terminal.input(), TCIFLUSH);

  // The terminal is supposed to unlink after reading; make sure it's gone
  shm_unlink(name);

  return supported;
}

void TerminalDetector::querySixelGeometry(int &width, int &height, TerminalIO &terminal) {
  struct termios old_tio, new_tio;
  tcgetattr(terminal.input(), &old_tio);
  new_tio = old_tio;
  new_tio.c_lflag &= ~(ICANON | ECHO);
  tcsetattr(terminal.input(), TCSANOW, &new_tio);

  // Method 1: Try Sixel geometry query (works on mlterm, xterm)
  std::fprintf(terminal.file(), "\033[?2;1;0S");
  std::fflush(terminal.file());

  char response[128] = {0};
  fd_set fds;
  struct timeval tv;
  FD_ZERO(&fds);
  FD_SET(terminal.input(), &fds);
  tv.tv_sec = 0;
  tv.tv_usec = 100000;

  bool got_response = false;
  ssize_t got = 0;
  while (select(terminal.input() + 1, &fds, NULL, NULL, &tv) > 0) {
    ssize_t n = read(terminal.input(), &response[got], sizeof(response) - got - 1);
    if (n < 0) { break; }
    got += n;
    if (got > 0 && sscanf(response, "\033[?2;0;%d;%dS", &width, &height) == 2) {
      if (width > 0 && height > 0) {
        got_response = true;
      }
    }
  }

  // Method 2: Try XTerm window size query (works on Windows Terminal, many
  // others)
  if (!got_response) {
    tcflush(terminal.input(), TCIFLUSH);
    memset(response, 0, sizeof(response));

    std::fprintf(terminal.file(), "\033[14t");
    std::fflush(terminal.file());

    FD_ZERO(&fds);
    FD_SET(terminal.input(), &fds);
    tv.tv_sec = 0;
    tv.tv_usec = 100000;

    ssize_t got = 0;
    while (select(terminal.input() + 1, &fds, NULL, NULL, &tv) > 0) {
      ssize_t n = read(terminal.input(), &response[got], sizeof(response) - got - 1);
      if (n < 0) { break; }
      got += n;
      if (got > 0) {
        int h = 0, w = 0;
        if (sscanf(response, "\033[4;%d;%dt", &h, &w) == 2) {
          if (w > 0 && h > 0) {
            width = w;
            height = h;
            got_response = true;
          }
        }
      }
    }
  }

  // Method 3: Try ioctl pixel dimensions (if available)
  if (!got_response) {
    struct winsize w;
    if (ioctl(terminal.output(), TIOCGWINSZ, &w) == 0) {
      if (w.ws_xpixel > 0 && w.ws_ypixel > 0) {
        width = w.ws_xpixel;
        height = w.ws_ypixel;
        got_response = true;
      }
    }
  }

  tcsetattr(terminal.input(), TCSANOW, &old_tio);
  tcflush(terminal.input(), TCIFLUSH);

  // Fallback: Use better defaults for modern terminals
  if (!got_response || width <= 0 || height <= 0) {
    int cols, rows;
    getTerminalSize(cols, rows, terminal);
    // Modern terminals typically use 10x20 pixel cells (not 8x16)
    width = cols * 10;
    height = rows * 20;
  }
}

void TerminalDetector::getTerminalSize(int &cols, int &rows, TerminalIO &terminal) {
  struct winsize w;
  if (ioctl(terminal.output(), TIOCGWINSZ, &w) == 0) {
    cols = w.ws_col;
    rows = w.ws_row;
  } else {
    cols = 80;
    rows = 24;
  }
}