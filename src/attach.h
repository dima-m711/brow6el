#pragma once

#include "include/cef_request_context.h"
#include <optional>
#include <string>

std::optional<int> runAttachCommand(int argc, char **argv);
int runBrowserServer(const std::string &profile,
                     CefRefPtr<CefRequestContext> context);
