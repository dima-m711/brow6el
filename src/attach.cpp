#include "attach.h"
#include "attach_protocol.h"
#include "page_session.h"
#include "platform_paths.h"
#include "profile_config.h"
#include "include/cef_app.h"
#include "include/cef_cookie.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
volatile sig_atomic_t interrupted = 0;
volatile sig_atomic_t resized = 0;
void interruptedHandler(int signal) { interrupted = signal; }
void resizedHandler(int) { resized = 1; }

struct Descriptor {
  int fd;
  explicit Descriptor(int value = -1) : fd(value) {}
  ~Descriptor() { if (fd >= 0) ::close(fd); }
  Descriptor(const Descriptor &) = delete;
  Descriptor &operator=(const Descriptor &) = delete;
};

int socketFd() {
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef __APPLE__
  int enabled = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#endif
  return fd;
}

sockaddr_un addressFor(const std::string &path) {
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (path.size() >= sizeof(address.sun_path))
    throw std::runtime_error("Attach socket path is too long");
  memcpy(address.sun_path, path.c_str(), path.size() + 1);
  return address;
}

int connectTo(const std::string &path) {
  int fd = socketFd();
  if (fd < 0) return -1;
  auto address = addressFor(path);
  if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
      !attach::sameUser(fd)) {
    close(fd);
    return -1;
  }
  return fd;
}

void startServer(const std::string &directory) {
  pid_t child = fork();
  if (child < 0) throw std::runtime_error("Could not start browser server");
  if (child == 0) {
    if (setsid() < 0) _exit(1);
    pid_t daemon = fork();
    if (daemon < 0) _exit(1);
    if (daemon > 0) _exit(0);
    int log = open((directory + "/server.log").c_str(), O_CREAT | O_APPEND | O_WRONLY | O_NOFOLLOW, 0600);
    int input = open("/dev/null", O_RDONLY);
    if (log < 0 || input < 0) _exit(1);
    dup2(input, STDIN_FILENO);
    dup2(log, STDOUT_FILENO);
    dup2(log, STDERR_FILENO);
    if (input > 2) close(input);
    if (log > 2) close(log);
    const std::string executable = platform::executablePath();
    execl(executable.c_str(), executable.c_str(), "--serve", "--persistent", "--force-kitty", nullptr);
    _exit(127);
  }
  while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
}

int connectOrStart(const std::string &directory) {
  Descriptor startup(open((directory + "/startup.lock").c_str(), O_CREAT | O_RDWR | O_NOFOLLOW, 0600));
  if (startup.fd < 0) return -1;
  fcntl(startup.fd, F_SETFD, FD_CLOEXEC);
  if (flock(startup.fd, LOCK_EX) != 0) return -1;
  const auto path = directory + "/attach.sock";
  int fd = connectTo(path);
  if (fd >= 0) return fd;
  startServer(directory);
  const auto deadline = Clock::now() + std::chrono::seconds(25);
  while (!interrupted && fd < 0 && Clock::now() < deadline) {
    usleep(100000);
    fd = connectTo(path);
  }
  return fd;
}

bool writeStatus(int socket, int status) {
  return send(socket, &status, sizeof(status), 0) == sizeof(status);
}

bool readStatus(int socket, int &status) {
  size_t got = 0;
  while (got < sizeof(status)) {
    ssize_t n = recv(socket, reinterpret_cast<char *>(&status) + got, sizeof(status) - got, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    got += n;
  }
  return true;
}

void socketTimeout(int socket, int seconds) {
  timeval timeout{seconds, 0};
  setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
  setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}

int attachClient(const std::string &profile, const std::string &url, bool forceKitty) {
  interrupted = 0;
  resized = 0;
  signal(SIGPIPE, SIG_IGN);
  signal(SIGWINCH, resizedHandler);
  for (int sig : {SIGTERM, SIGINT, SIGHUP}) signal(sig, interruptedHandler);
  const std::string directory = attach::runtimeDirectory(profile);
  TerminalIO terminal;
  auto info = TerminalDetector::detect(terminal);
  if (forceKitty) info.supports_kitty = true;
  attach::Request request;
  request.size = url.size();
  request.width = info.width;
  request.height = info.height;
  request.cellWidth = info.cell_width;
  request.cellHeight = info.cell_height;
  request.flags = (info.supports_kitty ? attach::kKitty : 0) |
                  (info.supports_sixel ? attach::kSixel : 0);
  if (info.supports_kitty && TerminalDetector::checkKittyShmSupport(terminal))
    request.flags |= attach::kShm;
  const char *partial = getenv("BROW6EL_KITTY_PARTIAL");
  if (!partial || strcmp(partial, "0") != 0) request.flags |= attach::kPartial;
  termios original{};
  if (tcgetattr(terminal.input(), &original) != 0) return 1;
  int fd = connectOrStart(directory);
  Descriptor socket(fd);
  if (fd < 0) {
    std::cerr << "Could not connect to the browser server. See " << directory << "/server.log\n";
    return 1;
  }
  socketTimeout(fd, 20);
  int status = 1;
  bool accepted = attach::sendRequest(fd, request, url, terminal.input(), terminal.output()) &&
                  readStatus(fd, status) && status == 0;
  if (!accepted) {
    std::cerr << "Browser server rejected the attachment (terminal or protocol mismatch).\n";
    return 1;
  }
  bool completed = false;
  while (!interrupted) {
    if (resized) {
      resized = 0;
      if (send(fd, "r", 1, 0) != 1) break;
    }
    pollfd event{fd, POLLIN, 0};
    int result = poll(&event, 1, 100);
    if (result < 0 && errno == EINTR) continue;
    if (result < 0) break;
    if (event.revents & (POLLIN | POLLHUP | POLLERR)) {
      completed = readStatus(fd, status);
      break;
    }
  }
  if (interrupted) {
    send(fd, "c", 1, 0);
    socketTimeout(fd, 5);
    completed = readStatus(fd, status);
  }
  tcsetattr(terminal.input(), TCSANOW, &original);
  terminal.out << "\033[?1003l\033[?1006l\033[?25h\033[0m" << std::flush;
  if (!completed) {
    std::cerr << "Browser server disconnected. Open this page again.\n";
    return 1;
  }
  return status;
}

struct Connection {
  int socket;
  std::unique_ptr<PageSession> page;
};
}

std::optional<int> runAttachCommand(int argc, char **argv) {
  bool attachMode = false;
  bool forceKitty = false;
  std::string url;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--help" || arg == "-h" || arg == "--version" || arg == "-v") return std::nullopt;
    if (arg == "--attach") attachMode = true;
    if (arg == "--force-kitty") forceKitty = true;
    if (!arg.empty() && arg[0] != '-') url = arg;
  }
  if (!attachMode) return std::nullopt;
  try {
    auto &config = ProfileConfig::getInstance();
    config.overrideMode("persistent");
    auto profile = config.createProfileDirectory();
    if (profile.empty()) return 1;
    std::filesystem::create_directories(profile + "/cache");
    if (url.empty()) url = config.getDefaultUrl();
    return attachClient(profile, url, forceKitty);
  } catch (const std::exception &error) {
    std::cerr << "brow6el attach: " << error.what() << '\n';
    return 1;
  }
}

int runBrowserServer(const std::string &profile, CefRefPtr<CefRequestContext> context) {
  interrupted = 0;
  signal(SIGPIPE, SIG_IGN);
  for (int sig : {SIGTERM, SIGINT, SIGHUP}) signal(sig, interruptedHandler);
  const auto directory = attach::runtimeDirectory(profile);
  Descriptor lock(open((directory + "/server.lock").c_str(), O_CREAT | O_RDWR | O_NOFOLLOW, 0600));
  if (lock.fd < 0 || flock(lock.fd, LOCK_EX | LOCK_NB) != 0) return 1;
  fcntl(lock.fd, F_SETFD, FD_CLOEXEC);
  const std::string path = directory + "/attach.sock";
  auto address = addressFor(path);
  Descriptor listener(socketFd());
  if (listener.fd < 0) return 1;
  unlink(path.c_str());
  if (bind(listener.fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
      chmod(path.c_str(), 0600) != 0 || listen(listener.fd, 16) != 0) return 1;
  fcntl(listener.fd, F_SETFL, O_NONBLOCK);
  const char *idle = getenv("BROW6EL_IDLE_SECONDS");
  const int idleSeconds = idle ? std::clamp(atoi(idle), 1, 3600) : 30;
  auto emptySince = Clock::now();
  auto lastFlush = Clock::now();
  std::vector<Connection> pages;
  while (!interrupted || !pages.empty()) {
    if (interrupted) {
      for (auto &connection : pages) connection.page->close();
    } else if (int socket = accept(listener.fd, nullptr, nullptr); socket >= 0) {
      fcntl(socket, F_SETFD, FD_CLOEXEC);
      socketTimeout(socket, 1);
      attach::Request request;
      std::string url;
      int input = -1, output = -1;
      bool accepted = pages.size() < 32 && attach::receiveRequest(socket, request, url, input, output);
      if (accepted) {
        Descriptor in(input), out(output);
        auto terminal = std::make_shared<TerminalIO>(input, output);
        terminal->kittyShm = request.flags & attach::kShm;
        terminal->kittyPartial = request.flags & attach::kPartial;
        TerminalInfo info{request.width, request.height, request.cellWidth,
                          request.cellHeight, bool(request.flags & attach::kSixel),
                          bool(request.flags & attach::kKitty)};
        auto page = std::make_unique<PageSession>(terminal, info, url, context);
        accepted = !page->failed() && writeStatus(socket, 0);
        if (!accepted) page->close();
        pages.push_back({socket, std::move(page)});
        emptySince = Clock::now();
      } else {
        writeStatus(socket, 1);
        close(socket);
      }
    }
    for (auto it = pages.begin(); it != pages.end();) {
      char controls[128];
      ssize_t n = recv(it->socket, controls, sizeof(controls), MSG_DONTWAIT);
      if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
        it->page->close();
      if (n > 0) {
        for (ssize_t i = 0; i < n; ++i) {
          if (controls[i] == 'c') it->page->close();
          else if (controls[i] == 'r') it->page->resizeFromTerminal();
          else it->page->close();
        }
      }
      it->page->tick();
      if (it->page->closed()) {
        int status = it->page->failed() ? 1 : 0;
        it->page.reset();
        writeStatus(it->socket, status);
        close(it->socket);
        it = pages.erase(it);
        if (pages.empty()) emptySince = Clock::now();
      } else ++it;
    }
    CefDoMessageLoopWork();
    if (Clock::now() - lastFlush > std::chrono::seconds(30)) {
      context->GetCookieManager(nullptr)->FlushStore(nullptr);
      lastFlush = Clock::now();
    }
    if (pages.empty() && (interrupted || Clock::now() - emptySince > std::chrono::seconds(idleSeconds))) break;
    usleep(16666);
  }
  unlink(path.c_str());
  return 0;
}
