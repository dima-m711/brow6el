#include "attach_protocol.h"
#include <array>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace attach {

bool valid(const Request &r) {
  return r.magic == kMagic && r.size > 0 && r.size <= kMaxUrl &&
         r.width > 0 && r.width <= 16384 && r.height > 0 && r.height <= 16384 &&
         r.cellWidth > 0 && r.cellWidth <= 512 &&
         r.cellHeight > 0 && r.cellHeight <= 512 &&
         (r.flags & (kKitty | kSixel)) && !(r.flags & ~uint32_t{15});
}

std::string runtimeDirectory(const std::string &profile) {
  const auto canonical = std::filesystem::weakly_canonical(profile).string();
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char ch : canonical) {
    hash ^= ch;
    hash *= 1099511628211ULL;
  }
  std::ostringstream path;
  path << "/tmp/brow6el-" << getuid() << '-' << std::hex << hash;
  const auto dir = path.str();
  if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST)
    throw std::runtime_error("Could not create attach directory");
  struct stat st{};
  if (lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) ||
      st.st_uid != getuid() || (st.st_mode & 077) != 0)
    throw std::runtime_error("Attach directory must be owned by this user and mode 0700");
  return dir;
}

bool sameUser(int socket) {
#ifdef __APPLE__
  uid_t uid;
  gid_t gid;
  return getpeereid(socket, &uid, &gid) == 0 && uid == getuid();
#else
  struct ucred credentials{};
  socklen_t size = sizeof(credentials);
  return getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
         credentials.uid == getuid();
#endif
}

static bool readAll(int socket, void *buffer, size_t size) {
  auto *bytes = static_cast<char *>(buffer);
  while (size) {
    ssize_t n = recv(socket, bytes, size, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    bytes += n;
    size -= n;
  }
  return true;
}

bool sendRequest(int socket, const Request &r, const std::string &url,
                 int input, int output) {
  if (!valid(r) || r.size != url.size() || url.find('\0') != std::string::npos)
    return false;
  alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int) * 2)> control{};
  iovec vector{const_cast<Request *>(&r), sizeof(r)};
  msghdr message{};
  message.msg_iov = &vector;
  message.msg_iovlen = 1;
  message.msg_control = control.data();
  message.msg_controllen = control.size();
  auto *cmsg = CMSG_FIRSTHDR(&message);
  cmsg->cmsg_level = SOL_SOCKET;
  cmsg->cmsg_type = SCM_RIGHTS;
  cmsg->cmsg_len = CMSG_LEN(sizeof(int) * 2);
  int fds[]{input, output};
  memcpy(CMSG_DATA(cmsg), fds, sizeof(fds));
  ssize_t sent;
  do { sent = sendmsg(socket, &message, 0); } while (sent < 0 && errno == EINTR);
  if (sent != sizeof(r)) return false;
  size_t offset = 0;
  while (offset < url.size()) {
    ssize_t n = send(socket, url.data() + offset, url.size() - offset, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    offset += n;
  }
  return true;
}

bool receiveRequest(int socket, Request &r, std::string &url,
                    int &input, int &output) {
  input = output = -1;
  if (!sameUser(socket)) return false;
  alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int) * 8)> control{};
  iovec vector{&r, sizeof(r)};
  msghdr message{};
  message.msg_iov = &vector;
  message.msg_iovlen = 1;
  message.msg_control = control.data();
  message.msg_controllen = control.size();
  ssize_t received;
  do { received = recvmsg(socket, &message, 0); } while (received < 0 && errno == EINTR);
  if (received <= 0) return false;
  std::array<int, 8> descriptors{};
  size_t count = 0;
  for (auto *cmsg = CMSG_FIRSTHDR(&message); cmsg; cmsg = CMSG_NXTHDR(&message, cmsg)) {
    if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) continue;
    const size_t n = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
    for (size_t i = 0; i < n; ++i) {
      int fd;
      memcpy(&fd, CMSG_DATA(cmsg) + i * sizeof(int), sizeof(fd));
      if (count < descriptors.size()) descriptors[count++] = fd;
      else close(fd);
    }
  }
  bool ok = received > 0 && !(message.msg_flags & (MSG_CTRUNC | MSG_TRUNC));
  if (ok && static_cast<size_t>(received) < sizeof(r))
    ok = readAll(socket, reinterpret_cast<char *>(&r) + received, sizeof(r) - received);
  ok = ok && valid(r) && count == 2;
  if (ok) {
    url.resize(r.size);
    ok = readAll(socket, url.data(), url.size()) && url.find('\0') == std::string::npos &&
         isatty(descriptors[0]) && isatty(descriptors[1]);
  }
  if (!ok) {
    for (size_t i = 0; i < count; ++i) close(descriptors[i]);
    return false;
  }
  input = descriptors[0];
  output = descriptors[1];
  fcntl(input, F_SETFD, FD_CLOEXEC);
  fcntl(output, F_SETFD, FD_CLOEXEC);
  return true;
}
}
