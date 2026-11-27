#pragma once

#include "browser_client.h"
#include "input_handler.h"
#include "terminal_detector.h"
#include "include/cef_request_context.h"
#include <memory>

class PageSession {
public:
  PageSession(std::shared_ptr<TerminalIO> terminal, TerminalInfo info,
              const std::string &url, CefRefPtr<CefRequestContext> context);
  ~PageSession();
  void tick();
  void resize(TerminalInfo info);
  void resizeFromTerminal();
  InputHandler *input() const { return input_.get(); }
  void close();
  bool closed() const;
  bool ready() const { return input_ != nullptr; }
  bool failed() const { return failed_; }

private:
  std::shared_ptr<TerminalIO> terminal_;
  TerminalInfo info_;
  CefRefPtr<BrowserClient> client_;
  std::unique_ptr<InputHandler> input_;
  bool closing_ = false;
  bool failed_ = false;
};
