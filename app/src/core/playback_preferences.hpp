// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "input/luna_client_messages.hpp"
#include "input/touch_gamepad.hpp"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace lunanx
{
inline constexpr std::array PlaybackHeights{720, 1080, 1440, 2160};
inline constexpr std::array PlaybackBitrates{5, 10, 15, 20, 25};
inline constexpr std::array PlaybackFrameRates{30, 60};
// Opacity of the on-screen controller, in percent.
inline constexpr auto TouchOpacities = input::kTouchOpacities;
// Size of the on-screen controller, in percent.
inline constexpr auto TouchSizes = input::kTouchSizes;
// Opacity of its show/hide and « ABC » buttons, in percent, from 0.
inline constexpr auto TouchButtonOpacities = input::kTouchButtonOpacities;
// Size of the interface's text, in percent: larger on a small screen.
inline constexpr std::array TextSizes{80, 90, 100, 110, 120, 130};
// Sensitivity of the mouse and of the sticks, in percent: 25 % to 200 %.
inline constexpr std::array Sensitivities{25, 50, 75, 100, 125, 150, 175, 200};
// Size and opacity of the on-screen keyboard over a game, in percent (as
// ui::kKeyboardSizes and ui::kKeyboardOpacities).
inline constexpr std::array KeyboardSizes{40, 50, 60, 70, 80, 90, 100};
inline constexpr std::array KeyboardOpacities{20, 30, 40, 50, 60, 70, 80, 90, 100};

enum class PlaybackDecoder { Automatic, Hardware, Software };
// How the keyboard and the mouse play in a game. Automatic: as a keyboard and
// a mouse in the games Luna lists for them, as a controller in the others.
enum class KeyboardMode { Automatic = 0, Controller = 1, KeyboardMouse = 2 };
// Whether the keyboard and the mouse act as a controller in a game that
// accepts the inputs Luna lists (supportedInputTypes); unknown: a controller.
bool KeyboardAsController(KeyboardMode mode, const std::vector<std::string>& input_types);
// Spatial picture filter of LunaNX and NxNow: smooths low-contrast compression
// blocks and restores bounded edge detail. Standard and Strong use their
// Adaptive and Clarity strengths.
enum class PlaybackFilter { Off, Standard, Strong };
struct PictureFilterStrength
{
    float denoise;
    float sharpen;
};
PictureFilterStrength PictureFilter(PlaybackFilter filter);
// Bitrate mode. The stored values 2 and 3 were the former Clarity and
// Original priorities; they are read back as Automatic.
enum class PlaybackPriority { Automatic = 0, Stable = 1, Maximum = 4 };
inline constexpr std::array PlaybackPriorities{PlaybackPriority::Automatic, PlaybackPriority::Stable,
                                              PlaybackPriority::Maximum};
// Quality profile: the H.264 profile, the picture and the sound chosen
// together, from a weak connection (Low) to a wired one (Ultra). None leaves
// them to the automatic mode or to the custom rows.
enum class QualityProfile { None = 0, Low = 1, Medium = 2, High = 3, Ultra = 4 };
inline constexpr std::array QualityProfiles{QualityProfile::Low, QualityProfile::Medium, QualityProfile::High,
                                           QualityProfile::Ultra};
// The H.264 profile a session offers first; Constrained Baseline stays
// offered next to Main and High so the server can always fall back to it.
enum class H264Profile { ConstrainedBaseline, Main, High };
H264Profile OfferedH264Profile(QualityProfile profile, H264Profile platform_default);
// Stable never asks for more than this, whatever the maximum bitrate setting.
inline constexpr int StableBitrateCeilingMbps = 10;
const char* PlaybackPriorityLabel(PlaybackPriority priority);

struct PlaybackPreferences
{
    int height = 1080;
    int mbps = 20;
    PlaybackPriority priority = PlaybackPriority::Automatic;
    int fps = 60;
    int volume = 100;
    int buffer_ms = 40;
    bool audio = true;
    // Controller options, applied to every report sent to the game.
    bool swap_ab = false;
    bool swap_xy = false;
    bool invert_left_y = false;
    // The D-pad moves the left stick: for handhelds without sticks.
    bool dpad_as_stick = false;
    // In a game, the keyboard acts as a controller (arrows and ZQSD move,
    // Space is A…), beside a connected controller, which keeps priority; or
    // every key and the mouse go to the game as they are, for the games made
    // for them; or, by default, whichever the game accepts.
    KeyboardMode keyboard_mode = KeyboardMode::Automatic;
    // On-screen keyboard shown and hidden with L1 + L2 + R1 + R2.
    bool virtual_keyboard = true;
    // Its size and opacity in percent, and where it was moved: x from the
    // left (0) to the right (100), y from the top (0) to the bottom (100) of
    // the room around it. Also changed in the game, and kept from there.
    int keyboard_size = 100;
    int keyboard_opacity = 100;
    int keyboard_x = 50;
    int keyboard_y = 100;
    // The « ABC » button of the on-screen controller, which opens that
    // keyboard. Hidden, L1 + L2 + R1 + R2 still opens and closes it.
    bool keyboard_button = true;
    // Opacities of the show/hide button of the on-screen controller and of
    // « ABC ». At 0 % they are out of sight but still answer a finger.
    int touch_toggle_opacity = 60;
    int keyboard_button_opacity = 60;
    // The text of the library and settings, in percent of its usual size.
    int text_size = 100;
    // Video optimization, on by default; Settings › Advanced settings turns
    // them off. The deblocking filter of H.264 (no block artifacts); off, a
    // software decoder skips it to save time (Windows, Linux, FreeBSD,
    // KNULLI). The low latency mode: each picture shown as soon as it is
    // decoded (slice threads, MF_LOW_LATENCY, VideoToolbox real time,
    // Android's low-latency keys).
    bool deblocking = true;
    bool low_delay = true;
    // Draw the interface on the GPU (SDL's OpenGL ES renderer) instead of the
    // software rasteriser, which cannot hold 60 fps on the RK3566 handhelds. On
    // by default; a software renderer falls back to the rasteriser anyway.
    bool ui_gpu = true;
    // KNULLI/RK3566: how much memory the decoded artwork may hold, in MB. The
    // pictures that are drawn live on as GPU textures, so this only bounds the
    // decoded copies; a higher value re-loads art less while browsing.
    int artwork_cache_mb = 48;
    // How far the mouse and the sticks move the game, in percent of what
    // they send: below 100 % slower and finer, above faster.
    int mouse_sensitivity = 100;
    int stick_sensitivity = 100;
    // iPhone, iPad and Android: the on-screen controller during a game. Off,
    // nothing of it shows, not even its show/hide button.
    bool touch_controls = true;
    int touch_opacity = 60;
    int touch_size = 100;
    // Where its parts were moved and how they were resized in its editor
    // (TouchGamepad::SaveLayout); empty for the usual layout.
    std::string touch_layout;
    bool diagnostics = false;
    bool simple_library = false;
    std::string region = "Auto";
    std::string language;
    std::string market;
    PlaybackDecoder decoder = PlaybackDecoder::Automatic;
    PlaybackFilter filter = PlaybackFilter::Standard;
    // Resolution, frame rate, bitrate and mode follow the device instead of
    // the four values above. LoadPlaybackPreferences turns it on for a new
    // installation and for settings that were never changed.
    bool automatic = false;
    // Desktop players: catalog and games fill the screen without borders.
    bool fullscreen = false;
    // Low: Baseline, 720p 30 FPS, 5 Mbit/s, Stable, 60 ms of audio.
    // Medium: Main, 720p 60 FPS, 10 Mbit/s, Automatic.
    // High: High, 1080p 60 FPS, 20 Mbit/s, Luna's best quality.
    // Ultra: High, 1080p 60 FPS, 25 Mbit/s with a 15 Mbit/s floor, Luna's
    // best quality, full-rate Opus and 60 ms of audio. Meant for a wired
    // connection: over Wi-Fi the picture lags.
    QualityProfile profile = QualityProfile::None;
};

// The screen the player shows the stream on, in physical pixels. A player
// reports it before it starts a session; 0 means unknown.
struct DeviceDisplay
{
    int height = 0;
    int refresh_hz = 0;
};
void SetDeviceDisplay(DeviceDisplay display);
DeviceDisplay CurrentDeviceDisplay();
// Resolution, frame rate, bitrate and mode chosen by the automatic mode. Luna
// streams at most 1080p, so a larger screen gets 1080p and the interface,
// drawn at the screen's own resolution, stays separate from the stream.
PlaybackPreferences AutomaticVideo(PlaybackPreferences settings, DeviceDisplay display);
// The values a session uses: those of the profile, or the automatic ones when
// the mode is on. The profile itself is kept for the session.
PlaybackPreferences ResolvedPlaybackPreferences(const PlaybackPreferences& settings);

// Settings screens group the rows: general ones, the controller, and the
// technical rows under « Réglages avancés ».
enum class PlaybackSection { General, Controller, Advanced };

struct PlaybackChoice
{
    PlaybackSection section;
    std::string title;
    std::vector<std::string> labels;
    std::size_t selected;
    std::function<void(PlaybackPreferences&, std::size_t)> apply;
    // The sub-heading it sits under in its section (translated), or empty.
    std::string group = {};
    // A line under the row that says what it does (translated), or empty.
    std::string note = {};
};

bool ValidPlaybackPreferences(const PlaybackPreferences& settings);
PlaybackPreferences LoadPlaybackPreferences();
bool SavePlaybackPreferences(const PlaybackPreferences& settings);
input::DisplayRequest PlaybackDisplay(const PlaybackPreferences& settings);
// The decoder, picture filter, full-screen, on-screen controller, text size,
// low latency and deblocking rows are listed only by the players that honour
// them. The keyboard rows come with the mouse sensitivity.
std::vector<PlaybackChoice> PlaybackChoices(const PlaybackPreferences& settings, bool decoder_choice = false,
                                            bool filter_choice = false, bool fullscreen_choice = false,
                                            bool touch_choice = false, bool keyboard_choice = true,
                                            bool text_size_choice = false, bool low_latency_choice = false,
                                            bool deblocking_choice = false, bool mouse_choice = true,
                                            bool gpu_ui_choice = false, bool artwork_cache_choice = false);
const char* PlaybackSectionTitle(PlaybackSection section);
}
