#include "../src/attach_protocol.h"
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

int main() {
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  assert(attach::sameUser(sockets[0]));
  int master = posix_openpt(O_RDWR | O_NOCTTY);
  assert(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
  int slave = open(ptsname(master), O_RDWR | O_NOCTTY);
  assert(slave >= 0);
  const std::string url = "https://example.test/";
  attach::Request request;
  request.size = url.size();
  request.width = 1200;
  request.height = 780;
  request.cellWidth = 10;
  request.cellHeight = 20;
  request.flags = attach::kKitty;
  assert(attach::valid(request));
  assert(attach::sendRequest(sockets[0], request, url, slave, slave));
  attach::Request received;
  std::string page;
  int input, output;
  assert(attach::receiveRequest(sockets[1], received, page, input, output));
  assert(input != slave && output != slave && isatty(input) && isatty(output));
  assert(page == url);
  assert(fcntl(input, F_GETFD) & FD_CLOEXEC);
  close(input);
  close(output);

  auto malformed = request;
  malformed.magic = 0;
  assert(!attach::valid(malformed));
  malformed = request;
  malformed.size = attach::kMaxUrl + 1;
  assert(!attach::valid(malformed));
  malformed = request;
  malformed.cellWidth = 0;
  assert(!attach::valid(malformed));
  malformed = request;
  malformed.width = 1000000;
  assert(!attach::valid(malformed));

  assert(send(sockets[0], &request, sizeof(request), 0) == sizeof(request));
  assert(!attach::receiveRequest(sockets[1], received, page, input, output));
  assert(input == -1 && output == -1);

  int notTerminal = open("/dev/null", O_RDWR);
  assert(attach::sendRequest(sockets[0], request, url, notTerminal, notTerminal));
  assert(!attach::receiveRequest(sockets[1], received, page, input, output));
  close(notTerminal);
  timeval timeout{0, 20000};
  assert(setsockopt(sockets[1], SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
  assert(!attach::receiveRequest(sockets[1], received, page, input, output));
  close(slave);
  close(master);
  close(sockets[0]);
  close(sockets[1]);

  char directory[] = "/tmp/b6-protocol-test-XXXXXX";
  assert(mkdtemp(directory));
  auto runtime = attach::runtimeDirectory(directory);
  assert(runtime == attach::runtimeDirectory(std::string(directory) + "/."));
  struct stat st{};
  assert(lstat(runtime.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);
  assert(chmod(runtime.c_str(), 0755) == 0);
  bool refused = false;
  try { attach::runtimeDirectory(directory); }
  catch (const std::runtime_error &) { refused = true; }
  assert(chmod(runtime.c_str(), 0700) == 0);
  assert(refused);
}
