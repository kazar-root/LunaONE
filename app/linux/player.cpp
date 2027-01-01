// SPDX-License-Identifier: GPL-3.0-only
#include "player.hpp"
#include "fullscreen.hpp"
#include "../desktop/sdl_controllers.hpp"
#include "../desktop/touch_pad.hpp"
#include "ui/game_keyboard.hpp"
#include "artwork.hpp"
#include "platform.hpp"
#include "keyboard_mouse.hpp"
#include "stream/launch_status.hpp"
#include "core/i18n.hpp"
#include "stream/performance_overlay.hpp"
#include "core/playback_preferences.hpp"
#include "stream/audio/AudioLatencyPolicy.hpp"
#include "stream/audio/OpusRecovery.hpp"
#include "stream/audio/PcmBuffer.hpp"
#include "stream/DecodeQueuePolicy.hpp"
#include "webrtc/luna_stream_session.hpp"

#include <SDL.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif
#include <opus.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <thread>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

namespace lunaone::linux_desktop
{
namespace
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using namespace lunanx::input;

// A thread that is asked to stop and joined at the end of its scope, as
// std::jthread. FreeBSD 14.4, 15.0 and 15.1 ship libc++ 19, which keeps
// std::jthread experimental.
class ScopedThread
{
  public:
    template <class Function>
    explicit ScopedThread(Function function)
        : thread_([this, function = std::move(function)]() mutable { function(stop_); })
    {
    }
    ScopedThread(const ScopedThread&) = delete;
    ScopedThread& operator=(const ScopedThread&) = delete;
    ~ScopedThread() { Stop(); }

    void Stop()
    {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }

  private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

struct Frame
{
    int width{}, height{};
    std::vector<std::uint8_t> pixels;
};

// H.264 in software. Settings › Advanced settings › Video optimization, both
// on by default: the deblocking filter (off, it is skipped to save time, at
// the cost of block artifacts until the next keyframe), and the low latency
// mode (slice threads, each picture out as soon as it is decoded; off, frame
// threads add a picture of delay for more throughput).
class Decoder
{
  public:
    Decoder(int fps, bool deblocking, bool low_delay) : queue_limit_(lunanx::video::MaximumBurstAccessUnits(fps))
    {
        context_ = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
        if (context_)
        {
            context_->thread_count = 2;
            if (low_delay)
            {
                context_->thread_type = FF_THREAD_SLICE;
                context_->flags |= AV_CODEC_FLAG_LOW_DELAY;
            }
            else
            {
                context_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
            }
            if (!deblocking) context_->skip_loop_filter = AVDISCARD_ALL;
        }
        if (!context_ || !picture_ || !packet_ || avcodec_open2(context_, nullptr, nullptr) < 0)
        {
            Release();
            throw std::runtime_error("H.264 decoder unavailable.");
        }
        try { worker_ = std::thread([this] { Decode(); }); }
        catch (...) { Release(); throw; }
    }

    ~Decoder()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_one();
        worker_.join();
        Release();
    }

    bool Submit(std::span<const std::uint8_t> bytes)
    {
        const auto now = Clock::now();
        std::lock_guard lock(mutex_);
        if (queue_.size() >= queue_limit_ ||
            bytes.size() > lunanx::video::MaximumBurstQueueBytes - queued_bytes_ ||
            (!queue_.empty() && now - queue_.front().arrival >
                std::chrono::milliseconds(lunanx::video::MaximumBurstQueueDelayMs)))
            ResetQueue();
        if (bytes.size() > lunanx::video::MaximumBurstQueueBytes ||
            (needs_idr_ && !lunanx::video::IsH264Keyframe(bytes)))
            return false;
        queue_.push_back({{bytes.begin(), bytes.end()}, now, generation_, needs_idr_});
        queued_bytes_ += bytes.size();
        needs_idr_ = false;
        wake_.notify_one();
        return true;
    }

    std::shared_ptr<Frame> TakeFrame()
    {
        std::lock_guard lock(mutex_);
        return std::exchange(latest_, {});
    }

  private:
    struct Unit
    {
        std::vector<std::uint8_t> bytes;
        Clock::time_point arrival;
        std::uint64_t generation;
        bool reset;
    };

    void ResetQueue()
    {
        queue_.clear();
        queued_bytes_ = 0;
        ++generation_;
        needs_idr_ = true;
    }

    void Decode()
    {
        for (;;)
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            auto unit = std::move(queue_.front());
            queue_.pop_front();
            queued_bytes_ -= unit.bytes.size();
            lock.unlock();
            if (unit.reset) avcodec_flush_buffers(context_);
            bool decoded = false;
            try { decoded = DecodeUnit(unit); }
            catch (const std::exception&) {}
            if (!decoded)
            {
                lock.lock();
                if (unit.generation == generation_) ResetQueue();
            }
        }
    }

    bool DecodeUnit(const Unit& unit)
    {
        const auto& bytes = unit.bytes;
        av_packet_unref(packet_);
        if (av_new_packet(packet_, static_cast<int>(bytes.size())) < 0)
            return false;
        std::memcpy(packet_->data, bytes.data(), bytes.size());
        if (avcodec_send_packet(context_, packet_) < 0)
            return false;
        while (avcodec_receive_frame(context_, picture_) >= 0)
        {
            const int width = picture_->width, height = picture_->height;
            if (width < 1 || height < 1 || width > 4096 || height > 2304)
                return false;
            scale_ = sws_getCachedContext(scale_, width, height, static_cast<AVPixelFormat>(picture_->format),
                                          width, height, AV_PIX_FMT_BGRA, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
            if (!scale_)
                return false;
            auto output = std::make_shared<Frame>();
            output->width = width;
            output->height = height;
            output->pixels.resize(static_cast<std::size_t>(width * height) * 4);
            std::uint8_t* planes[] {output->pixels.data()};
            const int strides[] {width * 4};
            sws_scale(scale_, picture_->data, picture_->linesize, 0, height, planes, strides);
            std::lock_guard lock(mutex_);
            if (unit.generation == generation_) latest_ = std::move(output);
        }
        return true;
    }

    void Release()
    {
        if (scale_) sws_freeContext(scale_);
        av_packet_free(&packet_);
        av_frame_free(&picture_);
        avcodec_free_context(&context_);
    }

    AVCodecContext* context_{};
    AVFrame* picture_ = av_frame_alloc();
    AVPacket* packet_ = av_packet_alloc();
    SwsContext* scale_{};
    std::mutex mutex_;
    std::shared_ptr<Frame> latest_;
    std::condition_variable wake_;
    std::deque<Unit> queue_;
    const std::size_t queue_limit_;
    std::size_t queued_bytes_ = 0;
    std::uint64_t generation_ = 0;
    bool needs_idr_ = true, stopping_ = false;
    std::thread worker_;
};

class AudioAndInput
{
  public:
    explicit AudioAndInput(const lunanx::PlaybackPreferences& settings)
        : volume_(settings.volume), buffer_(settings.buffer_ms)
    {
        lunaone::desktop::SetControllerHints();
        if (SDL_Init((settings.audio ? SDL_INIT_AUDIO : 0) | SDL_INIT_GAMECONTROLLER) < 0)
            SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
        SDL_AudioSpec requested{};
        requested.freq = 48'000;
        requested.format = AUDIO_S16SYS;
        requested.channels = 2;
        requested.samples = 512;
        requested.callback = RenderAudio;
        requested.userdata = this;
        if (decoder_ && settings.audio)
            audio_ = SDL_OpenAudioDevice(nullptr, 0, &requested, nullptr, 0);
    }

    ~AudioAndInput()
    {
        if (audio_) SDL_CloseAudioDevice(audio_);
        slots_.Close();
        if (decoder_) opus_decoder_destroy(decoder_);
        SDL_Quit();
    }

    void Submit(std::span<const std::uint8_t> packet, std::uint16_t sequence)
    {
        if (!audio_)
            return;
        const int samples = recovery_.Decode(decoder_, packet, sequence, pcm_);
        if (samples <= 0)
            return;
        lunanx::audio::ApplyVolume({pcm_.data(), static_cast<std::size_t>(samples) * 2}, volume_);
        const auto queued = buffer_.Submit({pcm_.data(), static_cast<std::size_t>(samples) * 2});
        if (!unpaused_ && queued >= buffer_.Target())
        {
            SDL_PauseAudioDevice(audio_, 0);
            unpaused_ = true;
        }
    }

    lunanx::input::GamepadSlots Read()
    {
        SDL_PumpEvents();
        const auto pads = slots_.Read();
        if (slots_.First()) family_ = slots_.Family();
        return pads;
    }

    bool Connected() const { return slots_.First() != nullptr; }
    ControllerFamily Family() const { return family_; }

  private:
    static void RenderAudio(void* userdata, Uint8* bytes, int length)
    {
        auto& self = *static_cast<AudioAndInput*>(userdata);
        self.buffer_.Render({reinterpret_cast<std::int16_t*>(bytes), static_cast<std::size_t>(length) / 2});
    }

    lunaone::desktop::SdlGamepadSlots slots_;
    ControllerFamily family_ = ControllerFamily::Xbox;
    const int volume_;
    lunanx::audio::PcmBuffer buffer_;
    SDL_AudioDeviceID audio_{};
    OpusDecoder* decoder_ = opus_decoder_create(48000, 2, nullptr);
    std::array<std::int16_t, 5760 * 2> pcm_{};
    lunanx::audio::OpusRecovery recovery_;
    bool unpaused_ = false;
};

#if !defined(__FreeBSD__)
std::string NetworkLabel()
{
    std::ifstream routes("/proc/net/route");
    std::string name, destination, line;
    std::getline(routes, line);
    while (routes >> name >> destination)
    {
        std::getline(routes, line);
        if (destination != "00000000") continue;
        if (name.starts_with("wwan") || name.starts_with("rmnet")) return "Mobile";
        std::error_code error;
        const std::filesystem::path interface = "/sys/class/net/" + name;
        if (std::filesystem::exists(interface / "wireless", error) ||
            std::filesystem::exists(interface / "phy80211", error))
            return "Wi-Fi";
        std::ifstream type(interface / "type");
        int link_type = 0;
        if ((type >> link_type) && link_type == 1) return "LAN";
    }
    return {};
}

int BatteryPercent()
{
    std::error_code error;
    auto entries = std::filesystem::directory_iterator("/sys/class/power_supply", error);
    for (const auto& entry : entries)
    {
        std::ifstream type(entry.path() / "type");
        std::string value;
        if (!(type >> value) || value != "Battery") continue;
        std::ifstream capacity(entry.path() / "capacity");
        int percentage = -1;
        if (capacity >> percentage) return percentage;
    }
    return -1;
}
#endif

// The on-screen controller drawn with Cairo, its text with Pango.
class CairoCanvas final : public lunaone::desktop::TouchCanvas
{
  public:
    explicit CairoCanvas(cairo_t* cr) : cr_(cr), layout_(pango_cairo_create_layout(cr))
    {
        cairo_set_line_join(cr_, CAIRO_LINE_JOIN_ROUND);
        cairo_set_line_cap(cr_, CAIRO_LINE_CAP_ROUND);
    }
    ~CairoCanvas() override { g_object_unref(layout_); }
    CairoCanvas(const CairoCanvas&) = delete;
    CairoCanvas& operator=(const CairoCanvas&) = delete;

    void Circle(float x, float y, float radius, std::uint32_t fill, std::uint32_t stroke, float line) override
    {
        cairo_new_path(cr_);
        cairo_arc(cr_, x, y, radius, 0, 2 * G_PI);
        Finish(fill, stroke, line);
    }

    void RoundRect(float left, float top, float width, float height, float radius, std::uint32_t fill,
                   std::uint32_t stroke, float line) override
    {
        const double r = std::min({static_cast<double>(radius), width / 2.0, height / 2.0});
        cairo_new_path(cr_);
        if (r <= 0)
        {
            cairo_rectangle(cr_, left, top, width, height);
        }
        else
        {
            cairo_arc(cr_, left + width - r, top + r, r, -G_PI / 2, 0);
            cairo_arc(cr_, left + width - r, top + height - r, r, 0, G_PI / 2);
            cairo_arc(cr_, left + r, top + height - r, r, G_PI / 2, G_PI);
            cairo_arc(cr_, left + r, top + r, r, G_PI, 3 * G_PI / 2);
            cairo_close_path(cr_);
        }
        Finish(fill, stroke, line);
    }

    void Polygon(const std::vector<float>& points, std::uint32_t fill, std::uint32_t stroke, float line) override
    {
        cairo_new_path(cr_);
        for (std::size_t i = 0; i + 1 < points.size(); i += 2)
            (i == 0 ? cairo_move_to : cairo_line_to)(cr_, points[i], points[i + 1]);
        cairo_close_path(cr_);
        Finish(fill, stroke, line);
    }

    void Line(float x1, float y1, float x2, float y2, std::uint32_t color, float line) override
    {
        cairo_new_path(cr_);
        cairo_move_to(cr_, x1, y1);
        cairo_line_to(cr_, x2, y2);
        Finish(0, color, line);
    }

    float TextWidth(const std::string& text, float size) override
    {
        Prepare(text, size);
        PangoRectangle logical {};
        pango_layout_get_pixel_extents(layout_, nullptr, &logical);
        return static_cast<float>(logical.width);
    }

    void Text(const std::string& text, float x, float y, float size, std::uint32_t color) override
    {
        Prepare(text, size);
        PangoRectangle logical {};
        pango_layout_get_pixel_extents(layout_, nullptr, &logical);
        Color(color);
        cairo_move_to(cr_, x - logical.width / 2.0, y - logical.height / 2.0);
        pango_cairo_show_layout(cr_, layout_);
    }

  private:
    void Color(std::uint32_t argb)
    {
        cairo_set_source_rgba(cr_, ((argb >> 16) & 255) / 255.0, ((argb >> 8) & 255) / 255.0, (argb & 255) / 255.0,
                              ((argb >> 24) & 255) / 255.0);
    }

    void Finish(std::uint32_t fill, std::uint32_t stroke, float line)
    {
        const bool edge = (stroke >> 24) != 0 && line > 0;
        if ((fill >> 24) != 0)
        {
            Color(fill);
            if (edge) cairo_fill_preserve(cr_);
            else cairo_fill(cr_);
        }
        if (edge)
        {
            Color(stroke);
            cairo_set_line_width(cr_, line);
            cairo_stroke(cr_);
        }
        cairo_new_path(cr_);
    }

    void Prepare(const std::string& text, float size)
    {
        auto* font = pango_font_description_from_string("Sans Bold");
        pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
        pango_layout_set_font_description(layout_, font);
        pango_font_description_free(font);
        pango_layout_set_text(layout_, text.c_str(), -1);
    }

    cairo_t* cr_;
    PangoLayout* layout_;
};

// A pointer event that GTK made from a finger on a touch screen.
bool FromTouchScreen(GdkEvent* event)
{
    auto* device = gdk_event_get_source_device(event);
    return device && gdk_device_get_source(device) == GDK_SOURCE_TOUCHSCREEN;
}

// The mouse, as a finger on the on-screen keyboard.
constexpr std::uint64_t kMouseFinger = ~std::uint64_t{0};

struct Presentation
{
    GtkWidget* window; GtkWidget* video; GtkWidget* hud; GtkWidget* status;
    GtkWidget* launch; GtkWidget* logo; GtkWidget* cover;
    std::array<GtkWidget*, 3> progress;
    Decoder& decoder; AudioAndInput& input; lunanx::LunaStreamSession& session;
    std::mutex& status_mutex; std::string& status_line;
    std::shared_ptr<Frame> frame;
    lunanx::PerformanceOverlay overlay;
    Clock::time_point hud_at{};
    std::uint64_t displayed = 0;
    bool updated = false;
    int launch_stage = 1, launch_pulse = 0;
    Clock::time_point launch_began = Clock::now();
    GtkWidget* cancel = nullptr;
    std::atomic<bool> launching{true};
    // « Êtes-vous sûr ? » of the launch screen, and the controller's answer
    // to it: 1 for A (Oui), 2 for B (Non, or the question when none is shown).
    GtkWidget* confirm = nullptr;
    std::atomic<int> launch_answer{0};
    // The labels of the pad in hand, for that question.
    std::atomic<ControllerFamily> family{ControllerFamily::Xbox};
    std::atomic<bool>* exit_requested = nullptr;
    // The mouse in the game: captured for games that ask for it, unless
    // Ctrl+Alt+Shift+Z freed it; the last position gives movements.
    bool captured = false, freed = false, focused = true, have_mouse = false;
    // The desktop refused the grab: not retried every tick, only on a click.
    bool grab_refused = false;
    double mouse_x = 0, mouse_y = 0, wheel_x = 0, wheel_y = 0;
    // The on-screen controller on a touch screen, unless turned off in the
    // settings: the fingers it holds, and the finger used as the mouse.
    std::unique_ptr<lunaone::desktop::TouchPad> touch;
    std::set<GdkEventSequence*> touch_fingers;
    GdkEventSequence* mouse_finger = nullptr;
    std::atomic<bool> pad_connected{false};
    // The on-screen keyboard's last revision drawn (View + Menu),
    // whether it shows, the fingers on it, and the left button held on it.
    std::uint64_t keyboard_revision = 0;
    bool keyboard_shown = false, keyboard_click = false;
    std::set<GdkEventSequence*> keyboard_fingers;
    // The game's pointer (null when it hides it), the revision and scale it
    // was made for, and what the picture shows: 0 the arrow, 1 nothing, 2 it.
    std::shared_ptr<GdkCursor> game_cursor;
    bool have_game_cursor = false;
    std::uint64_t cursor_revision = 0;
    int cursor_scale = 0, cursor_kind = -1;

    // Keyboard and mouse go to the game once it shows, as on Luna's web client.
    bool Playing() const { return !launching.load() && frame != nullptr; }
};

// Position in percent of the picture, which the canvas keeps in shape and centered.
std::pair<double, double> Percent(const Presentation& player, double x, double y)
{
    const double width = gtk_widget_get_allocated_width(player.video);
    const double height = gtk_widget_get_allocated_height(player.video);
    const double frame_width = player.frame ? player.frame->width : 16, frame_height = player.frame ? player.frame->height : 9;
    const double factor = std::min(width / frame_width, height / frame_height);
    const double shown_width = frame_width * factor, shown_height = frame_height * factor;
    if (shown_width <= 0 || shown_height <= 0) return {50, 50};
    return {(x - (width - shown_width) / 2) / shown_width * 100, (y - (height - shown_height) / 2) / shown_height * 100};
}

// X11 lets LunaONE bring the hidden pointer back to the middle of the picture,
// so that it never stops at a screen edge. Wayland does not allow it.
void Recenter(Presentation& player)
{
#ifdef GDK_WINDOWING_X11
    auto display = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(display)) return;
    auto window = gtk_widget_get_window(player.video);
    if (!window) return;
    int left = 0, top = 0;
    gdk_window_get_origin(window, &left, &top);
    const int x = gtk_widget_get_allocated_width(player.video) / 2, y = gtk_widget_get_allocated_height(player.video) / 2;
    gdk_device_warp(gdk_seat_get_pointer(gdk_display_get_default_seat(display)), gdk_window_get_screen(window),
                    left + x, top + y);
    player.mouse_x = x;
    player.mouse_y = y;
    player.have_mouse = true;
#else
    (void)player;
#endif
}

// A captured mouse is hidden, grabbed by the game window and only reports
// movements, as first-person games ask.
void Capture(Presentation& player, bool capture)
{
    if (player.captured == capture || !player.window) return;
    auto display = gdk_display_get_default();
    auto seat = gdk_display_get_default_seat(display);
    if (!capture)
    {
        gdk_seat_ungrab(seat);
        player.captured = false;
        return;
    }
    auto window = gtk_widget_get_window(player.video);
    if (!window || player.grab_refused) return;
    auto cursor = gdk_cursor_new_for_display(display, GDK_BLANK_CURSOR);
    const bool grabbed = gdk_seat_grab(seat, window, GDK_SEAT_CAPABILITY_ALL_POINTING, TRUE, cursor, nullptr,
                                       nullptr, nullptr) == GDK_GRAB_SUCCESS;
    if (cursor) g_object_unref(cursor);
    player.grab_refused = !grabbed;
    if (!grabbed) return;
    player.captured = true;
    Recenter(player);
}

// The game's pointer at the size Luna's web client gives it: one pixel of the
// image per logical pixel of the screen.
GdkCursor* MakeCursor(GdkDisplay* display, const lunanx::input::CursorImage& image, int scale)
{
    auto pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, image.width, image.height);
    if (!pixbuf) return nullptr;
    const int stride = gdk_pixbuf_get_rowstride(pixbuf);
    auto* pixels = gdk_pixbuf_get_pixels(pixbuf);
    const std::size_t row = static_cast<std::size_t>(image.width) * 4;
    for (int y = 0; y < image.height; ++y)
        std::memcpy(pixels + static_cast<std::size_t>(y) * stride, image.rgba.data() + y * row, row);
    GdkCursor* cursor = nullptr;
    if (scale > 1)
        if (auto large = gdk_pixbuf_scale_simple(pixbuf, image.width * scale, image.height * scale, GDK_INTERP_NEAREST))
        {
            auto surface = gdk_cairo_surface_create_from_pixbuf(large, scale, nullptr);
            cursor = gdk_cursor_new_from_surface(display, surface, image.hotspot_x, image.hotspot_y);
            cairo_surface_destroy(surface);
            g_object_unref(large);
        }
    if (!cursor) cursor = gdk_cursor_new_from_pixbuf(display, pixbuf, image.hotspot_x, image.hotspot_y);
    g_object_unref(pixbuf);
    return cursor;
}

// The pointer over the game: none while a controller is in hand or the
// on-screen controller shows (a captured mouse is hidden by its grab);
// otherwise the game's own, as Luna sends it (none when the game hides it),
// or the arrow until it comes. The mouse works either way.
void UpdateCursor(Presentation& player)
{
    auto window = player.video ? gtk_widget_get_window(player.video) : nullptr;
    if (!window || !player.Playing()) return;
    auto display = gdk_window_get_display(window);
    const int scale = gdk_window_get_scale_factor(window);
    const auto revision = player.session.CursorRevision();
    bool changed = false;
    if (revision != player.cursor_revision || scale != player.cursor_scale)
    {
        player.cursor_revision = revision;
        player.cursor_scale = scale;
        const auto image = player.session.GameCursor();
        player.have_game_cursor = image != nullptr;
        player.game_cursor.reset();
        if (image && !image->transparent)
            if (auto cursor = MakeCursor(display, *image, scale)) player.game_cursor.reset(cursor, g_object_unref);
        changed = true;
    }
    const bool hidden = player.pad_connected.load() || (player.touch && player.touch->Shown());
    const int kind = hidden ? 1 : !player.have_game_cursor ? 0 : player.game_cursor ? 2 : 1;
    if (!changed && kind == player.cursor_kind) return;
    player.cursor_kind = kind;
    auto blank = kind == 1 ? gdk_cursor_new_for_display(display, GDK_BLANK_CURSOR) : nullptr;
    gdk_window_set_cursor(window, kind == 2 ? player.game_cursor.get() : blank);
    if (blank) g_object_unref(blank);
}

// A finger outside the on-screen controller is the mouse: it presses where
// it lands, drags, and lets go when it lifts. 0 lands, 1 moves, 2 lifts.
void TouchMouse(Presentation& player, double x, double y, int phase)
{
    const double dx = phase != 0 && player.have_mouse ? x - player.mouse_x : 0;
    const double dy = phase != 0 && player.have_mouse ? y - player.mouse_y : 0;
    player.mouse_x = x;
    player.mouse_y = y;
    player.have_mouse = true;
    const auto [x_percent, y_percent] = Percent(player, x, y);
    player.session.SendMouseMotion(static_cast<int>(std::lround(dx)), static_cast<int>(std::lround(dy)), x_percent,
                                   y_percent);
    if (phase != 1)
        player.session.SendMouseButton(lunanx::input::kMouseLeft, phase == 0);
}

// The on-screen controller fills the window; it stays thumb-sized on a large screen.
void LayoutTouch(Presentation& player)
{
    if (player.touch)
        player.touch->Layout(static_cast<float>(gtk_widget_get_allocated_width(player.video)),
                             static_cast<float>(gtk_widget_get_allocated_height(player.video)), 3.0f);
}

// Keys still held when the window loses focus would stay held in the game.
void LoseFocus(Presentation& player)
{
    player.session.ReleaseKeyboardMouse();
    Capture(player, false);
}

// A and B as LunaONE's own screens read them: by the letters on the pad.
lunanx::input::ControllerOptions MenuButtons(lunanx::input::ControllerFamily family)
{
    const auto preferences = lunanx::LoadPlaybackPreferences();
    return lunanx::input::MenuButtons(family == lunanx::input::ControllerFamily::Nintendo, preferences.swap_ab,
                                      preferences.swap_xy);
}

// « Oui » leaves, « Non » (the default) stays on the launch screen.
void ConfirmCancel(Presentation& player)
{
    if (player.confirm || !player.window || !player.launching.load()) return;
    auto* dialog = gtk_message_dialog_new(GTK_WINDOW(player.window),
        static_cast<GtkDialogFlags>(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT), GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_NONE, "%s", lunanx::Tr("Annuler le lancement du jeu").c_str());
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
        (lunanx::Tr("Êtes-vous sûr ?") + "\n\n" + lunanx::TrFormat("{} : Oui    {} : Non",
            {PadButtonName(player.family, MenuButtons(player.family).swap_ab ? PadButton::B : PadButton::A),
             PadButtonName(player.family, MenuButtons(player.family).swap_ab ? PadButton::A : PadButton::B)})).c_str());
    gtk_dialog_add_button(GTK_DIALOG(dialog), lunanx::Tr("Non").c_str(), GTK_RESPONSE_NO);
    gtk_dialog_add_button(GTK_DIALOG(dialog), lunanx::Tr("Oui").c_str(), GTK_RESPONSE_YES);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_NO);
    g_signal_connect(dialog, "destroy", G_CALLBACK((+[](GtkWidget*, gpointer data) {
        static_cast<Presentation*>(data)->confirm = nullptr;
    })), &player);
    g_signal_connect(dialog, "response", G_CALLBACK((+[](GtkDialog* self, int response, gpointer data) {
        auto& player = *static_cast<Presentation*>(data);
        gtk_widget_destroy(GTK_WIDGET(self));
        if (response == GTK_RESPONSE_YES && player.window) gtk_widget_destroy(player.window);
    })), &player);
    player.confirm = dialog;
    gtk_widget_show_all(dialog);
}
}

void Play(GtkWindow* parent, const lunanx::luna::LunaClient& client, lunanx::luna::Game game)
{
    // The automatic mode's values when it is on.
    const auto settings = lunanx::ResolvedPlaybackPreferences(lunanx::LoadPlaybackPreferences());
    Decoder decoder(settings.fps, settings.deblocking, settings.low_delay);
    AudioAndInput input(settings);
    std::mutex status_mutex;
    std::string status_line;
    Pic launch_cover;
    auto window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), ("LunaONE · " + game.title).c_str());
    gtk_window_set_default_size(GTK_WINDOW(window), 1024, 576);
    gtk_window_set_transient_for(GTK_WINDOW(window), parent);
    // Not modal: GNOME turns a modal window into a dialog, which cannot go
    // full screen. The library ignores the mouse and keyboard until the game ends.
    gtk_widget_set_sensitive(GTK_WIDGET(parent), FALSE);
    struct Library
    {
        GtkWindow* window;
        ~Library()
        {
            gtk_widget_set_sensitive(GTK_WIDGET(window), TRUE);
            gtk_window_present(window);
        }
    } library{parent};
    auto overlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(window), overlay);
    auto canvas = gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(overlay), canvas);
    auto logo = gtk_image_new();
    if (auto image = gdk_pixbuf_new_from_file_at_scale(LogoPath().c_str(), 46, 46, TRUE, nullptr))
    {
        gtk_image_set_from_pixbuf(GTK_IMAGE(logo), image);
        g_object_unref(image);
    }
    gtk_widget_set_halign(logo, GTK_ALIGN_START);
    gtk_widget_set_valign(logo, GTK_ALIGN_START);
    gtk_widget_set_margin_start(logo, 20);
    gtk_widget_set_margin_top(logo, 16);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), logo);
    auto loading = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_halign(loading, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(loading, GTK_ALIGN_CENTER);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), loading);
    auto cover = gtk_image_new();
    gtk_widget_set_size_request(cover, 146, 192);
    gtk_box_pack_start(GTK_BOX(loading), cover, FALSE, FALSE, 0);
    auto name = gtk_label_new(game.title.c_str());
    gtk_box_pack_start(GTK_BOX(loading), name, FALSE, FALSE, 0);
    auto status = gtk_label_new(lunanx::LaunchStatusText({}, 1).c_str());
    gtk_box_pack_start(GTK_BOX(loading), status, FALSE, FALSE, 0);
    auto progress_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(progress_row, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(loading), progress_row, FALSE, FALSE, 0);
    std::array<GtkWidget*, 3> progress;
    for (std::size_t i = 0; i < progress.size(); ++i)
    {
        progress[i] = gtk_label_new("■");
        gtk_widget_set_opacity(progress[i], i == 0 ? 1 : .25);
        gtk_box_pack_start(GTK_BOX(progress_row), progress[i], FALSE, FALSE, 0);
    }
    ScopedThread artwork([&status_mutex, &launch_cover,
        url = game.image_portrait.empty() ? game.image_landscape : game.image_portrait](const std::atomic<bool>&) {
        try
        {
            if (auto downloaded = Artwork(url, 146, 192))
            {
                std::lock_guard lock(status_mutex);
                launch_cover = std::move(downloaded);
            }
        }
        catch (const std::exception&) {}
    });
    auto hud = gtk_label_new("");
    gtk_widget_set_halign(hud, GTK_ALIGN_END); gtk_widget_set_valign(hud, GTK_ALIGN_START);
    for (auto widget : {hud})
    {
        gtk_widget_set_margin_start(widget, 12);
        gtk_widget_set_margin_end(widget, 12);
        gtk_widget_set_margin_top(widget, 12);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), widget);
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(hud), "hud");
    gtk_style_context_add_class(gtk_widget_get_style_context(status), "hud");
    lunanx::LunaStreamSession session(client, std::move(game), {
        [&](auto bytes, auto) { return decoder.Submit(bytes); },
        [&](auto bytes, auto sequence) { input.Submit(bytes, sequence); },
        [&](const auto& text) { std::lock_guard lock(status_mutex); status_line = text; }});
    Presentation state{window, canvas, hud, status, loading, logo, cover, progress, decoder, input, session,
                       status_mutex, status_line, {}, lunanx::PerformanceOverlay(settings.diagnostics)};
    // Bottom right of the launch screen: back to the catalog before the game starts.
    auto cancel_launch = gtk_button_new_with_label(lunanx::Tr("Annuler le lancement du jeu").c_str());
    gtk_widget_set_halign(cancel_launch, GTK_ALIGN_END);
    gtk_widget_set_valign(cancel_launch, GTK_ALIGN_END);
    gtk_widget_set_margin_end(cancel_launch, 28);
    gtk_widget_set_margin_bottom(cancel_launch, 28);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), cancel_launch);
    g_signal_connect(cancel_launch, "clicked", G_CALLBACK((+[](GtkButton*, gpointer data) {
        ConfirmCancel(*static_cast<Presentation*>(data));
    })), &state);
    state.cancel = cancel_launch;
    // The on-screen controller, on a touch screen, unless the settings turned it off.
    if (settings.touch_controls && HasTouchScreen())
        state.touch = std::make_unique<lunaone::desktop::TouchPad>(settings);
    std::atomic<bool> exit_requested{false};
    state.exit_requested = &exit_requested;
    struct LaunchTimer { Presentation& player; Pic& folded_cover; std::atomic<bool>& exit_requested; };
    LaunchTimer timer_data{state, launch_cover, exit_requested};
    const auto on_close = g_signal_connect(window, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
        static_cast<Presentation*>(data)->window = nullptr;
        gtk_main_quit();
    }), &state);
    // F11 switches the borderless full screen; the choice is remembered for
    // the next game. Before the game shows, Esc leaves full screen, and in a
    // window ends the game. Then every key goes to the game, but
    // Ctrl+Alt+Shift+Q or Space + Esc leaves it and Ctrl+Alt+Shift+Z frees the
    // mouse. Arrows also hold the W, A, S or D key of their place.
    g_signal_connect(window, "key-press-event", G_CALLBACK((+[](GtkWidget* widget, GdkEventKey* event, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        const auto state = gdk_window_get_state(gtk_widget_get_window(widget));
        const bool fullscreen = (state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
        const bool playing = player.Playing();
        if (event->keyval == GDK_KEY_F11 || (!playing && event->keyval == GDK_KEY_Escape && fullscreen))
        {
            if (fullscreen) gtk_window_unfullscreen(GTK_WINDOW(widget));
            else gtk_window_fullscreen(GTK_WINDOW(widget));
            auto preferences = lunanx::LoadPlaybackPreferences();
            preferences.fullscreen = !fullscreen;
            lunanx::SavePlaybackPreferences(preferences);
            return TRUE;
        }
        if (!playing)
        {
            if (event->keyval != GDK_KEY_Escape) return FALSE;
            gtk_widget_destroy(widget);
            return TRUE;
        }
        if (IsLunaShortcut(event, 'q'))
        {
            if (player.exit_requested) player.exit_requested->store(true);
            return TRUE;
        }
        if (IsLunaShortcut(event, 'z'))
        {
            player.freed = player.captured;
            if (player.freed) Capture(player, false);
            return TRUE;
        }
        std::string key;
        lunanx::input::KeyLocation location;
        if (!LunaKey(event, key, location)) return FALSE;
        // Space + Escape leaves the game, as Ctrl+Alt+Shift+Q does.
        if (player.session.SendKey(key, location, true) && player.exit_requested)
            player.exit_requested->store(true);
        return TRUE;
    })), &state);
    g_signal_connect(window, "key-release-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* event, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        std::string key;
        lunanx::input::KeyLocation location;
        if (!player.Playing() || !LunaKey(event, key, location)) return FALSE;
        player.session.SendKey(key, location, false);
        return TRUE;
    })), &state);
    g_signal_connect(window, "focus-out-event", G_CALLBACK((+[](GtkWidget*, GdkEventFocus*, gpointer data) -> gboolean {
        LoseFocus(*static_cast<Presentation*>(data));
        return FALSE;
    })), &state);
    gtk_widget_add_events(canvas, GDK_POINTER_MOTION_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                  GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_TOUCH_MASK);
    // With the on-screen controller, LunaONE reads the fingers itself: those
    // on its controls play, the first one elsewhere is the mouse.
    g_signal_connect(canvas, "touch-event", G_CALLBACK((+[](GtkWidget* widget, GdkEventTouch* event, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        if (!player.touch) return FALSE;
        const auto finger = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(event->sequence));
        const bool owned = player.touch_fingers.count(event->sequence) != 0;
        const auto x = static_cast<float>(event->x), y = static_cast<float>(event->y);
        const auto width = static_cast<float>(gtk_widget_get_allocated_width(widget));
        const auto height = static_cast<float>(gtk_widget_get_allocated_height(widget));
        using KeyboardTouch = lunanx::LunaStreamSession::KeyboardTouch;
        // A finger on the on-screen keyboard is its own until it lifts.
        if (player.keyboard_fingers.count(event->sequence) && event->type != GDK_TOUCH_BEGIN)
        {
            const auto phase = event->type == GDK_TOUCH_UPDATE ? KeyboardTouch::Move
                               : event->type == GDK_TOUCH_END  ? KeyboardTouch::Up
                                                               : KeyboardTouch::Cancel;
            player.session.TouchKeyboard(phase, finger, x, y, width, height);
            if (phase != KeyboardTouch::Move) player.keyboard_fingers.erase(event->sequence);
            gtk_widget_queue_draw(widget);
            return TRUE;
        }
        switch (event->type)
        {
        case GDK_TOUCH_BEGIN:
            if (!player.Playing()) return TRUE;
            // A finger on the on-screen keyboard: a key types as it lands.
            if (player.session.TouchKeyboard(KeyboardTouch::Down, finger, x, y, width, height))
            {
                player.keyboard_fingers.insert(event->sequence);
                break;
            }
            LayoutTouch(player);
            if (player.touch->Begin(finger, static_cast<float>(event->x), static_cast<float>(event->y)))
                player.touch_fingers.insert(event->sequence);
            else if (!player.mouse_finger)
            {
                player.mouse_finger = event->sequence;
                TouchMouse(player, event->x, event->y, 0);
            }
            break;
        case GDK_TOUCH_UPDATE:
            if (owned) player.touch->Move(finger, static_cast<float>(event->x), static_cast<float>(event->y));
            else if (event->sequence == player.mouse_finger && player.Playing()) TouchMouse(player, event->x, event->y, 1);
            break;
        case GDK_TOUCH_END:
        case GDK_TOUCH_CANCEL:
            if (owned)
            {
                if (event->type == GDK_TOUCH_END)
                {
                    player.touch->Move(finger, static_cast<float>(event->x), static_cast<float>(event->y));
                    player.touch->End(finger);
                }
                else
                {
                    player.touch->Drop(finger);
                }
                player.touch_fingers.erase(event->sequence);
            }
            else if (event->sequence == player.mouse_finger)
            {
                player.mouse_finger = nullptr;
                if (player.Playing()) TouchMouse(player, event->x, event->y, 2);
            }
            break;
        default:
            return FALSE;
        }
        gtk_widget_queue_draw(widget);
        return TRUE;
    })), &state);
    g_signal_connect(canvas, "motion-notify-event", G_CALLBACK((+[](GtkWidget* widget, GdkEventMotion* event, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        // The fingers are read as touches.
        if (player.touch && FromTouchScreen(reinterpret_cast<GdkEvent*>(event))) return TRUE;
        if (player.keyboard_click)
        {
            player.session.TouchKeyboard(lunanx::LunaStreamSession::KeyboardTouch::Move, kMouseFinger,
                                         static_cast<float>(event->x), static_cast<float>(event->y),
                                         static_cast<float>(gtk_widget_get_allocated_width(widget)),
                                         static_cast<float>(gtk_widget_get_allocated_height(widget)));
            return TRUE;
        }
        const double dx = player.have_mouse ? event->x - player.mouse_x : 0;
        const double dy = player.have_mouse ? event->y - player.mouse_y : 0;
        player.mouse_x = event->x;
        player.mouse_y = event->y;
        player.have_mouse = true;
        if (!player.Playing()) return FALSE;
        if (player.captured && (dx != 0 || dy != 0)) Recenter(player);
        const auto [x_percent, y_percent] = Percent(player, event->x, event->y);
        player.session.SendMouseMotion(static_cast<int>(std::lround(dx)), static_cast<int>(std::lround(dy)),
                                       x_percent, y_percent);
        return TRUE;
    })), &state);
    const auto button = +[](GtkWidget* widget, GdkEventButton* event, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        // The fingers are read as touches.
        if (player.touch && FromTouchScreen(reinterpret_cast<GdkEvent*>(event))) return TRUE;
        // GTK repeats double and triple clicks as extra events: the game counts clicks itself.
        if (!player.Playing() || (event->type != GDK_BUTTON_PRESS && event->type != GDK_BUTTON_RELEASE)) return FALSE;
        const bool down = event->type == GDK_BUTTON_PRESS;
        // The left button on the on-screen keyboard: its keys, − and +, held
        // 3 s to move it. The game gets none of it.
        if (event->button == 1 && ((down && !player.captured && player.keyboard_shown) || (!down && player.keyboard_click)))
        {
            using KeyboardTouch = lunanx::LunaStreamSession::KeyboardTouch;
            const bool hit = player.session.TouchKeyboard(
                down ? KeyboardTouch::Down : KeyboardTouch::Up, kMouseFinger, static_cast<float>(event->x),
                static_cast<float>(event->y), static_cast<float>(gtk_widget_get_allocated_width(widget)),
                static_cast<float>(gtk_widget_get_allocated_height(widget)));
            if (!down || hit)
            {
                player.keyboard_click = down;
                return TRUE;
            }
        }
        // A game with a captured mouse takes it back with the click.
        if (down && player.session.PointerRelative() && !player.captured)
        {
            player.freed = player.grab_refused = false;
            Capture(player, true);
            if (player.captured) return TRUE;
        }
        if (const int number = LunaMouseButton(event->button)) player.session.SendMouseButton(number, down);
        return TRUE;
    };
    g_signal_connect(canvas, "button-press-event", G_CALLBACK(button), &state);
    g_signal_connect(canvas, "button-release-event", G_CALLBACK(button), &state);
    g_signal_connect(canvas, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* event, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        if (!player.Playing()) return FALSE;
        // Luna counts 120 per notch, positive down or right; smooth scrolling counts 1 per notch.
        double dx = 0, dy = 0;
        switch (event->direction)
        {
        case GDK_SCROLL_UP: dy = -1; break;
        case GDK_SCROLL_DOWN: dy = 1; break;
        case GDK_SCROLL_LEFT: dx = -1; break;
        case GDK_SCROLL_RIGHT: dx = 1; break;
        default: gdk_event_get_scroll_deltas(reinterpret_cast<GdkEvent*>(event), &dx, &dy); break;
        }
        player.wheel_x += dx;
        player.wheel_y += dy;
        const int notches_x = static_cast<int>(std::trunc(player.wheel_x));
        const int notches_y = static_cast<int>(std::trunc(player.wheel_y));
        player.wheel_x -= notches_x;
        player.wheel_y -= notches_y;
        player.session.SendMouseWheel(notches_x * lunanx::input::kWheelNotch, notches_y * lunanx::input::kWheelNotch);
        return TRUE;
    })), &state);
    g_signal_connect(window, "window-state-event", G_CALLBACK((+[](GtkWidget* widget, GdkEventWindowState* event, gpointer) -> gboolean {
        if (!MaximizeRequested(event)) return FALSE;
        gtk_window_unmaximize(GTK_WINDOW(widget));
        gtk_window_fullscreen(GTK_WINDOW(widget));
        auto preferences = lunanx::LoadPlaybackPreferences();
        preferences.fullscreen = true;
        lunanx::SavePlaybackPreferences(preferences);
        return FALSE;
    })), nullptr);
    if (settings.fullscreen || GamingMode()) gtk_window_fullscreen(GTK_WINDOW(window));
    const ScreenAwake awake;
    g_signal_connect(canvas, "draw", G_CALLBACK((+[](GtkWidget* widget, cairo_t* cr, gpointer data) -> gboolean {
        auto& player = *static_cast<Presentation*>(data);
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
        const auto& frame = player.frame;
        if (!frame) return FALSE;
        const double width = gtk_widget_get_allocated_width(widget), height = gtk_widget_get_allocated_height(widget);
        const double factor = std::min(width / frame->width, height / frame->height);
        cairo_save(cr);
        cairo_translate(cr, (width - factor * frame->width) / 2, (height - factor * frame->height) / 2);
        cairo_scale(cr, factor, factor);
        auto surface = cairo_image_surface_create_for_data(frame->pixels.data(), CAIRO_FORMAT_RGB24,
                                                            frame->width, frame->height, frame->width * 4);
        cairo_set_source_surface(cr, surface, 0, 0);
        // Cairo's own choice takes 7 times longer to reduce 1080p to the Steam
        // Deck's 800 lines, too long for 60 pictures per second.
        if (factor >= .5) cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_paint(cr);
        cairo_surface_destroy(surface);
        cairo_restore(cr);
        // The on-screen controller over the game.
        if (player.touch && player.Playing())
        {
            LayoutTouch(player);
            CairoCanvas pad(cr);
            player.touch->Paint(pad);
        }
        // The on-screen keyboard over both.
        if (const auto keyboard = player.Playing() ? player.session.Keyboard() : std::nullopt)
        {
            CairoCanvas keys(cr);
            lunanx::ui::PaintGameKeyboard(keys, *keyboard, static_cast<float>(width), static_cast<float>(height));
        }
        if (std::exchange(player.updated, false)) ++player.displayed;
        return FALSE;
    })), &state);
    gtk_widget_show_all(window);
    gtk_widget_hide(hud);
    session.SetArrowMovementKeys(ArrowMovementKeys());
    session.Start();
    // SDL offers no change callback for controller state. Read it on a thread
    // of its own every 2 ms rather than from the GTK timer, which also draws.
    // Declared after the session and SDL owner so that it stops before them.
    ScopedThread controller([&input, &session, &state, &exit_requested](const std::atomic<bool>& stop) {
        std::uint32_t previous = 0;
        while (!stop)
        {
            const auto pads = input.Read();
            auto pad = pads[0].value_or(GamepadState {});
            // The on-screen controller adds its buttons and sticks, and steps
            // aside while a controller is in hand.
            state.pad_connected = input.Connected();
            const auto held = pad;
            if (state.touch) pad = lunanx::input::MergeGamepads(pad, state.touch->State());
            const std::uint32_t pressed = held.buttons & ~previous;
            previous = held.buttons;
            // LB + RB + View: the technical info; View + Menu held 5 seconds: the game is left.
            const auto sent = state.overlay.Update(pad);
            if (state.overlay.TakeLeave())
            {
                exit_requested = true;
                return;
            }
            // Launch screen: B asks « Êtes-vous sûr ? », where A answers Oui
            // and B Non. The GTK timer acts on it.
            if (state.launching.load() && (pressed & (lunanx::input::kA | lunanx::input::kB)))
                state.launch_answer =
                    (lunanx::input::MenuPressed(static_cast<std::uint16_t>(pressed), MenuButtons(state.family)) &
                     lunanx::input::kA) ? 1 : 2;
            state.family = input.Family();
            if (input.Connected()) session.SetControllerFamily(input.Family());
            session.SetControllerConnected(input.Connected());
            session.SetGamepad(sent);
            for (std::size_t slot = 1; slot < pads.size(); ++slot)
                session.SetExtraGamepad(slot, pads[slot]);
            std::this_thread::sleep_for(2ms);
        }
    });
    // Picks up each decoded picture within 2 ms (8 ms before).
    const auto timer = g_timeout_add(2, +[](gpointer data) -> gboolean {
        auto& launch = *static_cast<LaunchTimer*>(data);
        auto& player = launch.player;
        if (player.session.Finished())
        {
            gtk_main_quit();
            return G_SOURCE_CONTINUE;
        }
        if (const int answer = player.launch_answer.exchange(0); answer && player.launching.load())
        {
            if (player.confirm)
                gtk_dialog_response(GTK_DIALOG(player.confirm), answer == 1 ? GTK_RESPONSE_YES : GTK_RESPONSE_NO);
            else if (answer == 2)
                ConfirmCancel(player);
            if (!player.window) return G_SOURCE_CONTINUE;
        }
        if (auto frame = player.decoder.TakeFrame())
        {
            player.frame = std::move(frame);
            player.updated = true;
            gtk_widget_hide(player.launch);
            gtk_widget_hide(player.logo);
            if (player.cancel) gtk_widget_hide(player.cancel);
            player.launching = false;
            // The game started: a pending confirmation means « Non ».
            if (player.confirm) gtk_dialog_response(GTK_DIALOG(player.confirm), GTK_RESPONSE_NO);
            gtk_widget_queue_draw(player.video);
        }
        else if (!player.frame)
        {
            std::lock_guard lock(player.status_mutex);
            if (launch.folded_cover)
            {
                gtk_image_set_from_pixbuf(GTK_IMAGE(player.cover), launch.folded_cover.get());
                launch.folded_cover.reset();
            }
            if (!player.status_line.empty())
            {
                const int stage = lunanx::LaunchStage(player.status_line);
                if (stage >= player.launch_stage)
                {
                    player.launch_stage = stage;
                    const auto message = lunanx::LaunchStatusText(player.status_line, stage);
                    gtk_label_set_text(GTK_LABEL(player.status), message.c_str());
                }
            }
        }
        if (launch.exit_requested.load())
        {
            gtk_main_quit();
            return G_SOURCE_CONTINUE;
        }
        if (player.window)
        {
            const bool focused = gtk_window_is_active(GTK_WINDOW(player.window));
            if (!focused && player.focused) LoseFocus(player);
            player.focused = focused;
            const bool relative = player.session.PointerRelative();
            if (!relative) player.freed = player.grab_refused = false;
            // The on-screen keyboard frees the mouse, to click its keys.
            Capture(player, focused && relative && !player.freed && player.Playing() && !player.keyboard_shown);
            UpdateCursor(player);
        }
        if (const auto revision = player.session.KeyboardRevision(); revision != player.keyboard_revision)
        {
            player.keyboard_revision = revision;
            player.keyboard_shown = player.session.Keyboard().has_value();
            gtk_widget_queue_draw(player.video);
        }
        if (player.touch)
        {
            bool changed = player.touch->SetControllerConnected(player.pad_connected.load());
            changed = player.touch->Hold() || changed;
            if (changed && player.Playing()) gtk_widget_queue_draw(player.video);
        }
        player.overlay.Sample({player.session.Stats().received_bytes, player.displayed});
        const auto now = Clock::now();
        if (!player.frame)
        {
            const auto pulse = lunanx::LaunchPulseIndex(now - player.launch_began);
            if (pulse != player.launch_pulse)
            {
                player.launch_pulse = pulse;
                for (std::size_t i = 0; i < player.progress.size(); ++i)
                    gtk_widget_set_opacity(player.progress[i], static_cast<int>(i) == pulse ? 1 : .25);
            }
        }
        if (player.overlay.Visible() && (!gtk_widget_get_visible(player.hud) || now >= player.hud_at))
        {
            gtk_label_set_text(GTK_LABEL(player.hud), player.overlay.Format(NetworkLabel(), BatteryPercent(), player.frame ? player.frame->height : 0).c_str());
            player.hud_at = now + 1s;
        }
        gtk_widget_set_visible(player.hud, player.overlay.Visible());
        return G_SOURCE_CONTINUE;
    }, &timer_data);
    gtk_main();
    Capture(state, false);
    g_source_remove(timer);
    controller.Stop();
    if (state.window)
    {
        g_signal_handler_disconnect(state.window, on_close);
        gtk_widget_destroy(state.window);
    }
    session.Stop(true);
    if (const auto error = session.Error(); !error.empty())
        throw std::runtime_error(error);
}
}
