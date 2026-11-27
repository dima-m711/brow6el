#pragma once

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <ostream>
#include <stdexcept>
#include <streambuf>
#include <sys/ioctl.h>
#include <unistd.h>

class TerminalOutputBuffer : public std::streambuf {
public:
  explicit TerminalOutputBuffer(FILE *file) : file_(file) {}

protected:
  std::streamsize xsputn(const char *data, std::streamsize size) override {
    return std::fwrite(data, 1, size, file_);
  }
  int_type overflow(int_type ch) override {
    if (traits_type::eq_int_type(ch, traits_type::eof()))
      return traits_type::not_eof(ch);
    return std::fputc(traits_type::to_char_type(ch), file_) == EOF
               ? traits_type::eof() : ch;
  }
  int sync() override { return std::fflush(file_); }

private:
  FILE *file_;
};

class TerminalIO {
public:
  explicit TerminalIO(int input = STDIN_FILENO, int output = STDOUT_FILENO)
      : input_(::dup(input)), file_(openOutput(output)), buffer_(file_), out(&buffer_) {
    if (input_ < 0 || !file_) {
      if (input_ >= 0) ::close(input_);
      if (file_) std::fclose(file_);
      throw std::runtime_error("Could not duplicate terminal descriptors");
    }
    fcntl(input_, F_SETFD, FD_CLOEXEC);
    fcntl(this->output(), F_SETFD, FD_CLOEXEC);
  }
  ~TerminalIO() {
    out.flush();
    std::fclose(file_);
    ::close(input_);
  }
  TerminalIO(const TerminalIO &) = delete;
  TerminalIO &operator=(const TerminalIO &) = delete;

  int input() const { return input_; }
  int output() const { return ::fileno(file_); }
  FILE *file() const { return file_; }
  winsize size() const {
    winsize result{};
    ::ioctl(output(), TIOCGWINSZ, &result);
    return result;
  }
  bool kittyShm = false;
  bool kittyPartial = true;
  std::mutex mutex;

private:
  static FILE *openOutput(int output) {
    int fd = ::dup(output);
    if (fd < 0) return nullptr;
    FILE *file = ::fdopen(fd, "w");
    if (!file) ::close(fd);
    return file;
  }
  int input_;
  FILE *file_;
  TerminalOutputBuffer buffer_;

public:
  std::ostream out;
};
