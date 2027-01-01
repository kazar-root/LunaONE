// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <filesystem>
#include <string>

struct _GDBusConnection;

namespace lunaone::linux_desktop
{
std::filesystem::path LogoPath();
// A touch screen is connected: the players then offer the on-screen controller.
bool HasTouchScreen();
// Steam's Gaming Mode (Steam Deck and other consoles under gamescope): one
// application at a time, always over the whole screen.
bool GamingMode();
// Opens a web page in the browser, without the AppImage's own variables.
bool OpenInBrowser(const std::string& address);

// Keeps the screen on while a game plays: a controller is no activity for the
// desktop, which would dim and lock the screen.
class ScreenAwake
{
  public:
    ScreenAwake();
    ~ScreenAwake();
    ScreenAwake(const ScreenAwake&) = delete;
    ScreenAwake& operator=(const ScreenAwake&) = delete;

  private:
    _GDBusConnection* bus_ = nullptr;
    unsigned cookie_ = 0;
};

#if defined(__FreeBSD__)
std::string NetworkLabel();
int BatteryPercent();
#endif
}
