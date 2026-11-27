#pragma once

#include <cstdint>
#include <string>

namespace attach {
constexpr uint32_t kMagic = 0x42364131;
constexpr uint32_t kMaxUrl = 32768;
constexpr uint32_t kKitty = 1;
constexpr uint32_t kSixel = 2;
constexpr uint32_t kShm = 4;
constexpr uint32_t kPartial = 8;

struct Request {
  uint32_t magic = kMagic;
  uint32_t size = 0;
  int32_t width = 0;
  int32_t height = 0;
  int32_t cellWidth = 0;
  int32_t cellHeight = 0;
  uint32_t flags = 0;
};

bool valid(const Request &request);
std::string runtimeDirectory(const std::string &profile);
bool sameUser(int socket);
bool sendRequest(int socket, const Request &request, const std::string &url,
                 int input, int output);
bool receiveRequest(int socket, Request &request, std::string &url,
                    int &input, int &output);
}
