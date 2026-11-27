#include "page_session.h"
#include "profile_config.h"

PageSession::PageSession(std::shared_ptr<TerminalIO> terminal, TerminalInfo info,
                         const std::string &url, CefRefPtr<CefRequestContext> context)
    : terminal_(std::move(terminal)), info_(info) {
  auto &config = ProfileConfig::getInstance();
  if (config.getCellWidth() > 0) info_.cell_width = config.getCellWidth();
  if (config.getCellHeight() > 0) info_.cell_height = config.getCellHeight();
  client_ = new BrowserClient(info_.width, info_.height, info_.cell_width,
                             info_.cell_height, info_.supports_sixel,
                             info_.supports_kitty, terminal_);
  client_->SetTiledRenderingEnabled(config.isTiledRenderingEnabled());
  client_->SetShowInternalConsoleLogs(config.showInternalConsoleLogs());
  CefWindowInfo window;
  window.SetAsWindowless(0);
  CefBrowserSettings settings;
  settings.windowless_frame_rate = 30;
  if (!CefBrowserHost::CreateBrowser(window, client_, url, settings, nullptr, context)) {
    failed_ = true;
    closing_ = true;
  }
}

PageSession::~PageSession() {
  if (input_) input_->stop();
  if (client_) client_->setInputHandler(nullptr);
  input_.reset();
  client_ = nullptr;
  terminal_->out << "\033]0;\007\033[0m\033[2J\033[H\033[?25h" << std::flush;
}

void PageSession::tick() {
  if (failed_ || client_->IsClosing()) return;
  auto browser = client_->GetBrowser();
  if (!browser) return;
  if (closing_) {
    browser->GetHost()->CloseBrowser(true);
    return;
  }
  if (!input_) {
    input_ = std::make_unique<InputHandler>(browser,
        info_.width / info_.cell_width, info_.height / info_.cell_height,
        info_.cell_width, info_.cell_height, info_.width, info_.height, terminal_);
    input_->setZoomLevel(browser->GetHost()->GetZoomLevel());
    input_->setBrowserClient(client_.get());
    client_->setInputHandler(input_.get());
    input_->setTiledRenderingEnabled(ProfileConfig::getInstance().isTiledRenderingEnabled());
    client_->SetInputMode(input_->getModeName());
    browser->GetHost()->SetFocus(true);
    input_->start();
  }
  if (input_->wantsClose()) close();
}

void PageSession::resize(TerminalInfo info) {
  if (closing_ || closed() || info.width <= 0 || info.height <= 0 ||
      info.cell_width <= 0 || info.cell_height <= 0) return;
  info_ = info;
  client_->Resize(info.width, info.height, info.cell_width, info.cell_height);
  if (input_) input_->updateDimensions(info.width / info.cell_width,
      info.height / info.cell_height, info.cell_width, info.cell_height,
      info.width, info.height);
  if (auto browser = client_->GetBrowser()) {
    browser->GetHost()->WasResized();
    browser->GetHost()->Invalidate(PET_VIEW);
  }
}

void PageSession::resizeFromTerminal() {
  auto size = terminal_->size();
  if (size.ws_col == 0 || size.ws_row < 2) return;
  auto info = info_;
  if (size.ws_xpixel > 0) info.cell_width = std::max(1, size.ws_xpixel / size.ws_col);
  if (size.ws_ypixel > 0) info.cell_height = std::max(1, size.ws_ypixel / size.ws_row);
  info.width = size.ws_col * info.cell_width;
  info.height = (size.ws_row - 1) * info.cell_height;
  if (info.width > 16384 || info.height > 16384) return;
  resize(info);
}

void PageSession::close() {
  if (closing_) return;
  closing_ = true;
  if (input_) input_->stop();
  client_->setInputHandler(nullptr);
  client_->GetStatusBar()->setShutdownMode();
  if (auto browser = client_->GetBrowser()) browser->GetHost()->CloseBrowser(true);
}

bool PageSession::closed() const { return failed_ || client_->IsClosing(); }
