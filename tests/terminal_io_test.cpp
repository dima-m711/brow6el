#include "../src/terminal_io.h"
#include <cassert>
#include <string>

int main() {
  int a[2], b[2];
  assert(pipe(a) == 0);
  assert(pipe(b) == 0);
  {
    TerminalIO first(a[0], a[1]);
    TerminalIO second(b[0], b[1]);
    close(a[1]);
    close(b[1]);
    first.out << "first " << 42 << std::flush;
    second.out << "second" << std::flush;
    std::fprintf(first.file(), "!");
    std::fflush(first.file());
    char buffer[64]{};
    auto size = read(a[0], buffer, sizeof(buffer));
    assert(std::string(buffer, size) == "first 42!");
    size = read(b[0], buffer, sizeof(buffer));
    assert(std::string(buffer, size) == "second");
  }
  char buffer[1];
  assert(read(a[0], buffer, sizeof(buffer)) == 0);
  assert(read(b[0], buffer, sizeof(buffer)) == 0);
  close(a[0]);
  close(b[0]);
  bool threw = false;
  try { TerminalIO invalid(-1, -1); }
  catch (const std::runtime_error &) { threw = true; }
  assert(threw);
}
