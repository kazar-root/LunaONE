// SPDX-License-Identifier: GPL-3.0-only
// LunaONE for Linux and FreeBSD: the shared Google TV library (ui/library_scene) drawn
// with Cairo and Pango in a GTK window, driven by the mouse, the keyboard or a
// controller read through SDL. Playback is lunaone::linux_desktop::Play.
#include "fullscreen.hpp"
#include "platform.hpp"
#include "player.hpp"
#include "../desktop/runtime.hpp"
#include "../desktop/sdl_controllers.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/playback_preferences.hpp"
#include "input/controller_labels.hpp"
#include "ui/artwork_memory.hpp"
#include "ui/byte_lru.hpp"
#include "ui/image_cache.hpp"
#include "ui/library_scene.hpp"
#include "ui/space_stars.hpp"

#include <SDL.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace
{
using lunanx::ui::Font;
using lunanx::ui::Paint;
using Pic = std::shared_ptr<GdkPixbuf>;

void Color(cairo_t* cr, std::uint32_t argb, float opacity = 1)
{
    cairo_set_source_rgba(cr, ((argb >> 16) & 255) / 255.0, ((argb >> 8) & 255) / 255.0, (argb & 255) / 255.0,
                          ((argb >> 24) & 255) / 255.0 * opacity);
}

void RoundedPath(cairo_t* cr, double x, double y, double w, double h, double r)
{
    r = std::min({r, w / 2, h / 2});
    if (r <= 0)
    {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

using lunaone::linux_desktop::LogoPath;

#if defined(__FreeBSD__)
using lunaone::linux_desktop::BatteryPercent;
using lunaone::linux_desktop::NetworkLabel;
#else
// "Wi-Fi" or "LAN" for the interface of the default route.
std::string NetworkLabel()
{
    std::ifstream routes("/proc/net/route");
    std::string line;
    std::getline(routes, line);
    while (std::getline(routes, line))
    {
        char name[64] = {};
        unsigned long destination = 1;
        if (std::sscanf(line.c_str(), "%63s %lx", name, &destination) == 2 && destination == 0)
            return std::filesystem::exists(std::filesystem::path("/sys/class/net") / name / "wireless") ? "Wi-Fi" : "LAN";
    }
    return {};
}

int BatteryPercent()
{
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/power_supply", error))
        if (entry.path().filename().string().starts_with("BAT"))
        {
            int value = -1;
            std::ifstream(entry.path() / "capacity") >> value;
            if (value >= 0 && value <= 100) return value;
        }
    return -1;
}
#endif

class Desktop final : public lunanx::ui::SceneHost
{
  public:
    Desktop() : scene_(*this)
    {
        images_cache_.on_evict = [this](const std::string& address, Pic&) { requested_.erase(address); };
    }

    ~Desktop() override
    {
        {
            std::lock_guard lock(images_mutex_);
            stopping_ = true;
        }
        images_ready_.notify_all();
        if (images_.joinable()) images_.join();
        if (controller_) SDL_GameControllerClose(controller_);
    }

    void Run()
    {
        window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window_), "LunaONE");
        gtk_window_set_default_size(GTK_WINDOW(window_), 1280, 720);
        gtk_window_set_icon_name(GTK_WINDOW(window_), "lunaone");
        gtk_window_set_icon_from_file(GTK_WINDOW(window_), LogoPath().replace_filename("LunaONEIcon.png").c_str(),
                                      nullptr);
        g_signal_connect(window_, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
        area_ = gtk_drawing_area_new();
        gtk_widget_set_can_focus(area_, TRUE);
        gtk_widget_add_events(area_, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK |
                                         GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
        gtk_container_add(GTK_CONTAINER(window_), area_);
        g_signal_connect(area_, "draw", G_CALLBACK((+[](GtkWidget* widget, cairo_t* cr, gpointer self) -> gboolean {
            static_cast<Desktop*>(self)->Paint(cr, gtk_widget_get_allocated_width(widget),
                                               gtk_widget_get_allocated_height(widget));
            return TRUE;
        })), this);
        g_signal_connect(area_, "button-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventButton* event, gpointer self) -> gboolean {
            if (event->button != 1) return FALSE;
            if (event->type == GDK_BUTTON_PRESS || event->type == GDK_2BUTTON_PRESS)
                static_cast<Desktop*>(self)->scene_.Click(static_cast<float>(event->x), static_cast<float>(event->y),
                                                          event->type == GDK_2BUTTON_PRESS ? 2 : 1);
            return TRUE;
        })), this);
        g_signal_connect(area_, "motion-notify-event", G_CALLBACK((+[](GtkWidget*, GdkEventMotion*, gpointer self) -> gboolean {
            static_cast<Desktop*>(self)->scene_.PointerMoved();
            return FALSE;
        })), this);
        g_signal_connect(area_, "scroll-event", G_CALLBACK((+[](GtkWidget*, GdkEventScroll* event, gpointer self) -> gboolean {
            double dx = 0, dy = 0;
            if (event->direction == GDK_SCROLL_SMOOTH) gdk_event_get_scroll_deltas(reinterpret_cast<GdkEvent*>(event), &dx, &dy);
            else if (event->direction == GDK_SCROLL_UP) dy = -1;
            else if (event->direction == GDK_SCROLL_DOWN) dy = 1;
            else if (event->direction == GDK_SCROLL_LEFT) dx = -1;
            else if (event->direction == GDK_SCROLL_RIGHT) dx = 1;
            // Wheel steps of 40 pixels, scrolled content follows the fingers.
            static_cast<Desktop*>(self)->scene_.Wheel(static_cast<float>(-dx * 40), static_cast<float>(-dy * 40));
            return TRUE;
        })), this);
        g_signal_connect(window_, "key-press-event", G_CALLBACK((+[](GtkWidget*, GdkEventKey* event, gpointer self) -> gboolean {
            return static_cast<Desktop*>(self)->Key(event);
        })), this);
        g_signal_connect(window_, "window-state-event", G_CALLBACK((+[](GtkWidget* widget, GdkEventWindowState* event, gpointer data) -> gboolean {
            auto& self = *static_cast<Desktop*>(data);
            self.fullscreen_ = (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
            if (lunaone::linux_desktop::MaximizeRequested(event))
            {
                gtk_window_unmaximize(GTK_WINDOW(widget));
                self.scene_.ToggleFullscreen();
            }
            self.Redraw();
            return FALSE;
        })), this);
        // Controller, clock and animations: a 60 Hz tick.
        g_timeout_add(16, +[](gpointer self) -> gboolean {
            static_cast<Desktop*>(self)->Tick();
            return G_SOURCE_CONTINUE;
        }, this);
        OpenControllers();
        images_ = std::thread([this] { LoadImages(); });
        gtk_widget_show_all(window_);
        gtk_widget_grab_focus(area_);
        // Steam's Gaming Mode has no windows: always the whole screen there.
        if (lunaone::linux_desktop::GamingMode() || lunanx::LoadPlaybackPreferences().fullscreen)
            gtk_window_fullscreen(GTK_WINDOW(window_));
        ReportDisplay();
        for (const int signal : {SIGINT, SIGTERM, SIGHUP})
            g_unix_signal_add(signal, +[](gpointer self) -> gboolean {
                static_cast<Desktop*>(self)->Stop();
                return G_SOURCE_CONTINUE;
            }, this);
        scene_.Start();
        gtk_main();
    }

    // SceneHost
    void Post(std::function<void()> task) override
    {
        g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer data) -> gboolean {
            try { (*static_cast<std::function<void()>*>(data))(); }
            catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
            return G_SOURCE_REMOVE;
        }, new std::function<void()>(std::move(task)), +[](gpointer data) { delete static_cast<std::function<void()>*>(data); });
    }

    void Redraw() override
    {
        if (area_) gtk_widget_queue_draw(area_);
    }

    float TextWidth(const std::string& text, float size, Font font) override
    {
        auto layout = Layout(text, size, font, -1, false);
        int width = 0, height = 0;
        pango_layout_get_pixel_size(layout.get(), &width, &height);
        return static_cast<float>(width);
    }

    float TextHeight(const std::string& text, float size, Font font, float width) override
    {
        auto layout = Layout(text, size, font, width, true);
        int w = 0, height = 0;
        pango_layout_get_pixel_size(layout.get(), &w, &height);
        return static_cast<float>(height);
    }

    bool ImageReady(const std::string& address) override
    {
        if (address == "lunaone:logo")
        {
            if (!logo_tried_)
            {
                logo_tried_ = true;
                if (GdkPixbuf* logo = gdk_pixbuf_new_from_file(LogoPath().c_str(), nullptr))
                    logo_ = Pic(logo, g_object_unref);
            }
            return logo_ != nullptr;
        }
        if (images_cache_.Find(address)) return true;
        if (requested_.insert(address).second)
        {
            {
                std::lock_guard lock(images_mutex_);
                queue_.push_back(address);
            }
            images_ready_.notify_one();
        }
        return false;
    }

    void Play(const lunanx::luna::LunaClient& client, const lunanx::luna::Game& game) override
    {
        // The player opens SDL for itself and shuts it down when the game ends.
        if (controller_) SDL_GameControllerClose(controller_);
        controller_ = nullptr;
        SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
        in_game_ = true;
        struct Reopen
        {
            Desktop* self;
            ~Reopen()
            {
                self->in_game_ = false;
                if (self->ending_) self->Post([desktop = self] { desktop->Quit(); });
                self->OpenControllers();
                gtk_widget_grab_focus(self->area_);
            }
        } reopen{this};
        lunaone::linux_desktop::Play(GTK_WINDOW(window_), client, game);
    }

    bool Fullscreen() override { return fullscreen_; }
    // A touch screen: the settings offer the on-screen controller, which the
    // player shows over the game.
    bool TouchControls() override { return lunaone::linux_desktop::HasTouchScreen(); }
    // FFmpeg decodes in software: it can skip the deblocking filter.
    bool DeblockingChoice() override { return true; }
    // The decoded artwork is kept under the « Cache des jaquettes » budget.
    bool ArtworkCacheChoice() override { return true; }

    void SetFullscreen(bool fullscreen) override
    {
        if (fullscreen) gtk_window_fullscreen(GTK_WINDOW(window_));
        else gtk_window_unfullscreen(GTK_WINDOW(window_));
        fullscreen_ = fullscreen;
    }

    bool OpenUrl(const std::string& address) override
    {
        // The AppImage starts the browser with the system's own environment.
        if (std::getenv("LUNAONE_APPIMAGE_ENV")) return lunaone::linux_desktop::OpenInBrowser(address);
        return gtk_show_uri_on_window(GTK_WINDOW(window_), address.c_str(), GDK_CURRENT_TIME, nullptr);
    }

    bool CopyText(const std::string& text) override
    {
        auto* clipboard = gtk_widget_get_clipboard(window_, GDK_SELECTION_CLIPBOARD);
        if (!clipboard) return false;
        gtk_clipboard_set_text(clipboard, text.c_str(), -1);
        return true;
    }

    void Quit() override { gtk_widget_destroy(window_); }

    std::string SystemStatus() override
    {
        const std::time_t now = std::time(nullptr);
        char clock[16] = {};
        std::strftime(clock, sizeof(clock), "%H:%M", std::localtime(&now));
        std::string status = clock;
        if (const auto network = NetworkLabel(); !network.empty()) status += " · " + network;
        if (const int battery = BatteryPercent(); battery >= 0) status += " · " + std::to_string(battery) + "%";
        return status;
    }

    // Renders the scene into a PNG without a window, to check the layout.
    void Snapshot(const std::string& path, int seconds)
    {
        // LUNAONE_SNAPSHOT_SIZE=1024x768 renders another shape: tablet, phone.
        int shot_width = 1280, shot_height = 720;
        if (const char* size = std::getenv("LUNAONE_SNAPSHOT_SIZE"))
        {
            int width = 0, height = 0;
            if (std::sscanf(size, "%dx%d", &width, &height) == 2 && width > 0 && height > 0)
            {
                shot_width = width;
                shot_height = height;
            }
        }
        if (const char* language = std::getenv("LUNAONE_SNAPSHOT_LANGUAGE")) lunanx::SetUiLanguage(language);
        auto loop = g_main_loop_new(nullptr, FALSE);
        images_ = std::thread([this] { LoadImages(); });
        scene_.Start();
        // LUNAONE_SNAPSHOT_DEMO=1: a few public covers, without an account.
        if (std::getenv("LUNAONE_SNAPSHOT_DEMO"))
        {
            std::vector<lunanx::luna::Game> games;
            const char* const covers[] = {"B1aAZe7VMLL", "91vEktb7H7L", "B18bK8qu3vL", "A1B8RfQ6+-L", "B1zPBo+nagL",
                                          "C1jur-SHZhL", "91KENrzYk8L", "91xr3LEUJQL", "81wxZcCl3dL", "81RPs7YObdL",
                                          "B1aAZe7VMLL", "91vEktb7H7L"};
            for (int i = 0; i < 12; ++i)
            {
                lunanx::luna::Game game;
                game.title = "Demo " + std::to_string(i + 1);
                game.asin = "D" + std::to_string(i);
                game.image_portrait = std::string("https://m.media-amazon.com/images/I/") + covers[i] + ".png";
                game.image_landscape = "https://m.media-amazon.com/images/I/D1p70L4uifL.png";
                game.publisher = "Publisher";
                game.genres = {"Action", "Aventure"};
                game.description = "Jump into the arena, grab the ball and lead your team to a last-second "
                                   "victory. A fast arcade season with ranked matches, local play and a new "
                                   "stadium every week.";
                games.push_back(std::move(game));
            }
            scene_.ShowGames(std::make_shared<lunanx::luna::LunaClient>(lunanx::luna::CookieJar {}), std::move(games));
        }
        // LUNAONE_SNAPSHOT_KEYS=up,right,enter,…: keys pressed before the render.
        if (const char* keys = std::getenv("LUNAONE_SNAPSHOT_KEYS"))
        {
            using lunanx::ui::Move;
            const std::map<std::string, Move> names {{"up", Move::Up}, {"down", Move::Down}, {"left", Move::Left},
                {"right", Move::Right}, {"enter", Move::Activate}, {"back", Move::Back}, {"menu", Move::Menu},
                {"search", Move::Search}, {"next", Move::NextSection}, {"previous", Move::PreviousSection}};
            std::string list = keys;
            for (std::size_t start = 0; start <= list.size();)
            {
                const auto end = std::min(list.find(',', start), list.size());
                if (const auto found = names.find(list.substr(start, end - start)); found != names.end())
                    scene_.Navigate(found->second, lunanx::ui::InputDevice::Keyboard);
                start = end + 1;
            }
        }
        struct Shot
        {
            Desktop* self;
            std::string path;
            GMainLoop* loop;
            int width, height;
        } shot{this, path, loop, shot_width, shot_height};
        // A frame every half second, as a window would draw, so that the
        // artwork is requested and the backdrop fades in.
        g_timeout_add(500, +[](gpointer data) -> gboolean {
            auto& shot = *static_cast<Shot*>(data);
            auto surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, shot.width, shot.height);
            auto cr = cairo_create(surface);
            shot.self->Paint(cr, shot.width, shot.height);
            cairo_destroy(cr);
            cairo_surface_destroy(surface);
            return G_SOURCE_CONTINUE;
        }, &shot);
        g_timeout_add_seconds(seconds, +[](gpointer data) -> gboolean {
            auto& shot = *static_cast<Shot*>(data);
            auto surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, shot.width, shot.height);
            auto cr = cairo_create(surface);
            shot.self->Paint(cr, shot.width, shot.height);
            cairo_destroy(cr);
            cairo_surface_write_to_png(surface, shot.path.c_str());
            cairo_surface_destroy(surface);
            g_main_loop_quit(shot.loop);
            return G_SOURCE_REMOVE;
        }, &shot);
        g_main_loop_run(loop);
        g_main_loop_unref(loop);
    }

  private:
    std::unique_ptr<PangoLayout, decltype(&g_object_unref)> Layout(const std::string& text, float size, Font font,
                                                                   float width, bool wrap)
    {
        if (!measure_)
        {
            auto surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
            measure_ = cairo_create(surface);
            cairo_surface_destroy(surface);
        }
        std::unique_ptr<PangoLayout, decltype(&g_object_unref)> layout(pango_cairo_create_layout(measure_), g_object_unref);
        Configure(layout.get(), text, size, font, width, wrap);
        return layout;
    }

    static void Configure(PangoLayout* layout, const std::string& text, float size, Font font, float width, bool wrap)
    {
        auto description = pango_font_description_from_string(font == Font::Mono ? "Monospace" : "Sans");
        pango_font_description_set_absolute_size(description, size * PANGO_SCALE);
        pango_font_description_set_weight(description, font == Font::Regular ? PANGO_WEIGHT_NORMAL : PANGO_WEIGHT_BOLD);
        pango_layout_set_font_description(layout, description);
        pango_font_description_free(description);
        pango_layout_set_text(layout, text.c_str(), -1);
        if (width > 0)
        {
            pango_layout_set_width(layout, static_cast<int>(width * PANGO_SCALE));
            if (wrap) pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
            else pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        }
    }

    void Paint(cairo_t* cr, int width, int height)
    {
        // The artwork budget, read again only when the settings were saved.
        if (const auto revision = lunanx::PlaybackPreferencesRevision(); revision != preferences_revision_)
        {
            preferences_revision_ = revision;
            images_cache_.SetBudget(
                lunanx::ui::CurrentArtworkBudget(lunanx::LoadPlaybackPreferences().artwork_cache_mb).originals);
        }
        const auto paints = scene_.Draw(static_cast<float>(width), static_cast<float>(height));
        for (const auto& paint : paints)
        {
            const auto& box = paint.box;
            switch (paint.kind)
            {
            case Paint::Kind::Rect:
                if ((paint.color >> 24) != 0)
                {
                    RoundedPath(cr, box.x, box.y, box.w, box.h, paint.radius);
                    Color(cr, paint.color, paint.opacity);
                    cairo_fill(cr);
                }
                if (paint.stroke > 0)
                {
                    const double inset = paint.stroke / 2;
                    RoundedPath(cr, box.x + inset, box.y + inset, box.w - 2 * inset, box.h - 2 * inset,
                                std::max(0.0, paint.radius - inset));
                    Color(cr, paint.stroke_color, paint.opacity);
                    cairo_set_line_width(cr, paint.stroke);
                    cairo_stroke(cr);
                }
                break;
            case Paint::Kind::Text:
            {
                auto layout = pango_cairo_create_layout(cr);
                Configure(layout, paint.text, paint.size, paint.font, paint.box.w, paint.wrap);
                pango_layout_set_alignment(layout, paint.align == lunanx::ui::Align::Center ? PANGO_ALIGN_CENTER :
                                                   paint.align == lunanx::ui::Align::Right  ? PANGO_ALIGN_RIGHT
                                                                                            : PANGO_ALIGN_LEFT);
                int w = 0, h = 0;
                pango_layout_get_pixel_size(layout, &w, &h);
                cairo_save(cr);
                cairo_rectangle(cr, box.x - 2, box.y - 2, box.w + 4, box.h + 4);
                cairo_clip(cr);
                cairo_move_to(cr, box.x, paint.middle ? box.y + (box.h - h) / 2 : box.y);
                Color(cr, paint.color, paint.opacity);
                pango_cairo_show_layout(cr, layout);
                cairo_restore(cr);
                g_object_unref(layout);
                break;
            }
            case Paint::Kind::Image:
            {
                const Pic* found = paint.text == "lunaone:logo" ? &logo_ : images_cache_.Find(paint.text);
                if (!found || !*found) break;
                GdkPixbuf* image = found->get();
                const double iw = gdk_pixbuf_get_width(image), ih = gdk_pixbuf_get_height(image);
                const double scale = paint.fit ? std::min(box.w / iw, box.h / ih) : std::max(box.w / iw, box.h / ih);
                cairo_save(cr);
                RoundedPath(cr, box.x, box.y, box.w, box.h, paint.radius);
                cairo_clip(cr);
                cairo_translate(cr, box.x + (box.w - iw * scale) / 2, box.y + (box.h - ih * scale) / 2);
                cairo_scale(cr, scale, scale);
                gdk_cairo_set_source_pixbuf(cr, image, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
                cairo_paint_with_alpha(cr, paint.opacity);
                cairo_restore(cr);
                break;
            }
            case Paint::Kind::Path:
            {
                if (paint.points.size() < 2) break;
                cairo_new_path(cr);
                for (std::size_t i = 0; i < paint.points.size(); ++i)
                    (i ? cairo_line_to : cairo_move_to)(cr, paint.points[i].x, paint.points[i].y);
                if (paint.closed) cairo_close_path(cr);
                if (paint.closed && (paint.color >> 24) != 0)
                {
                    Color(cr, paint.color, paint.opacity);
                    cairo_fill_preserve(cr);
                }
                if (paint.stroke > 0 && (paint.stroke_color >> 24) != 0)
                {
                    Color(cr, paint.stroke_color, paint.opacity);
                    cairo_set_line_width(cr, paint.stroke);
                    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                    cairo_stroke(cr);
                }
                cairo_new_path(cr);
                break;
            }
            case Paint::Kind::Icon:
            {
                const double side = std::min(box.w, box.h), unit = side / 24;
                cairo_save(cr);
                cairo_translate(cr, box.x + (box.w - side) / 2, box.y + (box.h - side) / 2);
                cairo_set_line_width(cr, 1.85 * unit);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                Color(cr, paint.color, paint.opacity);
                for (const auto& stroke : lunanx::ui::IconStrokes(paint.text))
                {
                    for (std::size_t i = 0; i < stroke.size(); ++i)
                        (i ? cairo_line_to : cairo_move_to)(cr, stroke[i].x * unit, stroke[i].y * unit);
                    cairo_stroke(cr);
                }
                cairo_restore(cr);
                break;
            }
            case Paint::Kind::Shade:
            {
                // LibraryScreen's shade, top to bottom.
                auto gradient = cairo_pattern_create_linear(0, box.y, 0, box.y + box.h);
                const std::uint32_t stops[] = {0xbd110f1d, 0x55100d1c, 0x28100c17, 0xd8090612, 0xff090611};
                for (int i = 0; i < 5; ++i)
                    cairo_pattern_add_color_stop_rgba(gradient, i / 4.0, ((stops[i] >> 16) & 255) / 255.0,
                                                      ((stops[i] >> 8) & 255) / 255.0, (stops[i] & 255) / 255.0,
                                                      (stops[i] >> 24) / 255.0);
                cairo_rectangle(cr, box.x, box.y, box.w, box.h);
                cairo_set_source(cr, gradient);
                cairo_fill(cr);
                cairo_pattern_destroy(gradient);
                break;
            }
            case Paint::Kind::Space:
            {
                // The starfield, shown only inside the box.
                if (width != stars_width_ || height != stars_height_)
                {
                    stars_ = lunanx::ui::SpaceStars(static_cast<float>(width), static_cast<float>(height));
                    stars_width_ = width;
                    stars_height_ = height;
                }
                cairo_save(cr);
                cairo_rectangle(cr, box.x, box.y, box.w, box.h);
                cairo_clip(cr);
                Color(cr, lunanx::ui::kSpaceSky, 1);
                cairo_paint(cr);
                for (const auto& star : stars_)
                {
                    cairo_new_sub_path(cr);
                    cairo_arc(cr, star.x, star.y, star.radius, 0, 2 * 3.14159265358979);
                    Color(cr, star.color, 1);
                    cairo_fill(cr);
                }
                cairo_restore(cr);
                break;
            }
            case Paint::Kind::Backdrop:
            {
                // The sign-in screen: the logo's violet deepening to night blue, with two glows.
                const auto stop = [](cairo_pattern_t* pattern, double offset, std::uint32_t argb) {
                    cairo_pattern_add_color_stop_rgba(pattern, offset, ((argb >> 16) & 255) / 255.0,
                                                      ((argb >> 8) & 255) / 255.0, (argb & 255) / 255.0,
                                                      (argb >> 24) / 255.0);
                };
                auto gradient = cairo_pattern_create_linear(box.x, box.y, box.x + box.w, box.y + box.h);
                stop(gradient, 0, 0xff3a1f9a);
                stop(gradient, .55, 0xff1b1150);
                stop(gradient, 1, 0xff0c0820);
                cairo_rectangle(cr, box.x, box.y, box.w, box.h);
                cairo_set_source(cr, gradient);
                cairo_fill(cr);
                cairo_pattern_destroy(gradient);
                const struct { double x, y, radius; std::uint32_t color; } glows[] = {
                    {.82, .18, .45, 0x707c4dff}, {.08, .92, .4, 0x40b06bff}};
                for (const auto& glow : glows)
                {
                    const double cx = box.x + glow.x * box.w, cy = box.y + glow.y * box.h, radius = glow.radius * box.w;
                    auto light = cairo_pattern_create_radial(cx, cy, 0, cx, cy, radius);
                    stop(light, 0, glow.color);
                    stop(light, 1, glow.color & 0x00ffffff);
                    cairo_rectangle(cr, box.x, box.y, box.w, box.h);
                    cairo_set_source(cr, light);
                    cairo_fill(cr);
                    cairo_pattern_destroy(light);
                }
                break;
            }
            }
        }
    }

    gboolean Key(GdkEventKey* event)
    {
        using lunanx::ui::InputDevice;
        using lunanx::ui::Move;
        const auto key = event->keyval;
        const bool control = event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK);
        if (key == GDK_KEY_F11)
        {
            scene_.ToggleFullscreen();
            return TRUE;
        }
        if (key == GDK_KEY_Escape)
        {
            // Esc closes a panel, otherwise leaves full screen for the window.
            if (!scene_.Escape() && fullscreen_) scene_.ToggleFullscreen();
            return TRUE;
        }
        if (key == GDK_KEY_BackSpace)
        {
            scene_.Backspace();
            return TRUE;
        }
        const std::pair<guint, Move> moves[] = {{GDK_KEY_Left, Move::Left}, {GDK_KEY_Right, Move::Right},
                                                {GDK_KEY_Up, Move::Up}, {GDK_KEY_Down, Move::Down},
                                                {GDK_KEY_Return, Move::Activate}, {GDK_KEY_KP_Enter, Move::Activate}};
        for (const auto& [code, move] : moves)
            if (key == code)
            {
                scene_.Navigate(move, InputDevice::Keyboard);
                return TRUE;
            }
        if (scene_.Typing() && !control)
        {
            const gunichar character = gdk_keyval_to_unicode(key);
            if (character >= 0x20)
            {
                char text[8] = {};
                g_unichar_to_utf8(character, text);
                scene_.TypeText(text);
                return TRUE;
            }
        }
        if (key == GDK_KEY_space)
        {
            scene_.Navigate(Move::Activate, InputDevice::Keyboard);
            return TRUE;
        }
        return FALSE;
    }

    // The system or Steam (« Exit game ») asks LunaONE to end: a game in
    // progress first stops on Luna, as when its window closes.
    void Stop()
    {
        if (std::exchange(ending_, true)) return;
        if (in_game_) gtk_main_quit();
        else Quit();
    }

    void OpenControllers()
    {
        // SDL would turn a request to end into an event that nobody reads.
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
        lunaone::desktop::SetControllerHints();
        if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) std::cerr << "SDL: " << SDL_GetError() << '\n';
    }

    void Tick()
    {
        // The controller drives the catalog while the window is in front.
        SDL_GameControllerUpdate();
        if (controller_ && !SDL_GameControllerGetAttached(controller_))
        {
            SDL_GameControllerClose(controller_);
            controller_ = nullptr;
        }
        if (!controller_)
            if (const int index = lunaone::desktop::FindGamepad();
                index >= 0 && (controller_ = SDL_GameControllerOpen(index)))
                family_ = lunaone::desktop::ControllerFamilyOf(controller_);
        if (controller_ && gtk_window_is_active(GTK_WINDOW(window_)))
        {
            const auto state = lunaone::desktop::ReadControllerState(controller_);
            scene_.Gamepad(&state, family_);
        }
        else scene_.Gamepad(nullptr, lunanx::input::ControllerFamily::Xbox);
        const auto now = std::chrono::steady_clock::now();
        if (scene_.Animating() || now >= next_clock_)
        {
            if (now >= next_clock_) next_clock_ = now + std::chrono::seconds(30);
            Redraw();
        }
    }

    void ReportDisplay()
    {
        auto display = gdk_display_get_default();
        auto monitor = display ? gdk_display_get_monitor_at_window(display, gtk_widget_get_window(window_)) : nullptr;
        if (!monitor) return;
        GdkRectangle geometry;
        gdk_monitor_get_geometry(monitor, &geometry);
        lunanx::SetDeviceDisplay({geometry.height * gdk_monitor_get_scale_factor(monitor),
                                  gdk_monitor_get_refresh_rate(monitor) / 1000});
    }

    // Artwork from Amazon's image hosts, decoded off the interface thread.
    void LoadImages()
    {
        for (;;)
        {
            std::string address;
            {
                std::unique_lock lock(images_mutex_);
                images_ready_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                address = std::move(queue_.front());
                queue_.pop_front();
            }
            Pic picture;
            try
            {
                // From the disk cache, or downloaded and kept there.
                const auto bytes = lunanx::ui::ImageBytes(address);
                if (!bytes.empty())
                {
                    std::unique_ptr<GdkPixbufLoader, decltype(&g_object_unref)> loader(gdk_pixbuf_loader_new(), &g_object_unref);
                    if (gdk_pixbuf_loader_write(loader.get(), reinterpret_cast<const guchar*>(bytes.data()), bytes.size(),
                                                nullptr) &&
                        gdk_pixbuf_loader_close(loader.get(), nullptr))
                        if (auto bitmap = gdk_pixbuf_loader_get_pixbuf(loader.get()))
                            picture = Pic(GDK_PIXBUF(g_object_ref(bitmap)), g_object_unref);
                    if (!picture) lunanx::ui::ForgetImage(address);
                }
            }
            catch (const std::exception&) {}
            Post([this, address, picture] {
                // A picture that could not be had stays requested: not retried.
                if (picture)
                    images_cache_.Put(address, picture,
                                      static_cast<std::size_t>(gdk_pixbuf_get_rowstride(picture.get())) *
                                          gdk_pixbuf_get_height(picture.get()));
                Redraw();
            });
        }
    }

    lunanx::ui::LibraryScene scene_;
    GtkWidget* window_ = nullptr;
    GtkWidget* area_ = nullptr;
    cairo_t* measure_ = nullptr;
    bool fullscreen_ = false;
    bool in_game_ = false, ending_ = false;
    SDL_GameController* controller_ = nullptr;
    lunanx::input::ControllerFamily family_ = lunanx::input::ControllerFamily::Xbox;
    std::chrono::steady_clock::time_point next_clock_ {};
    // The decoded artwork, least recently drawn out first; an evicted picture
    // is fetched again (from the disk cache) when it is next shown.
    lunanx::ui::ByteLru<Pic> images_cache_ {48u << 20};
    unsigned preferences_revision_ = ~0u;
    Pic logo_;
    bool logo_tried_ = false;
    // The starfield for the current size.
    std::vector<lunanx::ui::Star> stars_;
    int stars_width_ = 0, stars_height_ = 0;
    std::set<std::string> requested_;
    std::deque<std::string> queue_;
    std::mutex images_mutex_;
    std::condition_variable images_ready_;
    bool stopping_ = false;
    std::thread images_;
};
} // namespace

int main(int argc, char** argv)
{
    try
    {
        const lunaone::desktop::AccountLock lock;
        const lunaone::desktop::CurlRuntime curl;
        // Development aid: LUNAONE_SNAPSHOT=<file.png> renders the catalog
        // without a display, after LUNAONE_SNAPSHOT_SECONDS (default 8).
        if (const char* snapshot = std::getenv("LUNAONE_SNAPSHOT"))
        {
            const char* seconds = std::getenv("LUNAONE_SNAPSHOT_SECONDS");
            Desktop{}.Snapshot(snapshot, seconds ? std::max(1, std::atoi(seconds)) : 8);
            return 0;
        }
        if (!gtk_init_check(&argc, &argv)) throw std::runtime_error("Could not open the graphical display.");
        Desktop{}.Run();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "LunaONE: " << error.what() << '\n';
        return 1;
    }
}
