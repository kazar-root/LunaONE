// SPDX-License-Identifier: GPL-3.0-only
// LunaONE for KNULLI handhelds (Anbernic RG35XX Plus and the other H700
// models): the library of Google TV in full screen, driven by the built-in
// controls, then the game. Started from KNULLI's Ports menu by LunaONE.sh.
#include "canvas.hpp"
#include "player.hpp"
#include "system.hpp"

#include "../desktop/runtime.hpp"
#include "../desktop/sdl_controllers.hpp"
#include "core/app_paths.hpp"
#include "core/http_client.hpp"
#include "core/i18n.hpp"
#include "core/playback_preferences.hpp"
#include "core/runtime_journal.hpp"
#include "ui/library_scene.hpp"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace
{
using lunanx::ui::Font;
using lunanx::ui::InputDevice;
using lunanx::ui::Move;
namespace knulli = lunaone::knulli;

std::atomic<bool> terminated {false};

std::string ProgramFolder()
{
    std::error_code error;
    const auto path = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::string(".") : path.parent_path().string();
}

// KNULLI (like Batocera) keeps the built-in controls in EmulationStation's
// es_input.cfg. When SDL has no mapping for them, one is made from it, as
// KNULLI does for its emulators: EmulationStation's "a" is the right-hand
// button, SDL's "a" the bottom one.
std::string MappingFromEmulationStation(const std::string& guid, const std::string& name)
{
    std::string text;
    for (const char* path : {"/userdata/system/configs/emulationstation/es_input.cfg",
                             "/userdata/system/.emulationstation/es_input.cfg"})
    {
        std::ifstream file(path);
        if (file)
        {
            text.assign(std::istreambuf_iterator<char>(file), {});
            break;
        }
    }
    if (text.empty()) return {};
    const auto attribute = [](const std::string& tag, const std::string& key) {
        const std::regex pattern(key + "=\"([^\"]*)\"");
        std::smatch match;
        return std::regex_search(tag, match, pattern) ? match[1].str() : std::string();
    };
    const std::regex config_pattern("<inputConfig([^>]*)>([\\s\\S]*?)</inputConfig>");
    const std::regex input_pattern("<input([^>]*)/>");
    std::string best_body;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), config_pattern); it != std::sregex_iterator(); ++it)
    {
        const std::string head = (*it)[1].str();
        if (attribute(head, "type") != "joystick") continue;
        if (attribute(head, "deviceGUID") == guid)
        {
            best_body = (*it)[2].str();
            break;
        }
        if (best_body.empty() && attribute(head, "deviceName") == name) best_body = (*it)[2].str();
    }
    if (best_body.empty()) return {};
    const std::map<std::string, std::string> names {
        {"a", "b"}, {"b", "a"}, {"x", "y"}, {"y", "x"}, {"start", "start"}, {"select", "back"}, {"hotkey", "guide"},
        {"pageup", "leftshoulder"}, {"pagedown", "rightshoulder"}, {"l2", "lefttrigger"}, {"r2", "righttrigger"},
        {"l3", "leftstick"}, {"r3", "rightstick"}, {"up", "dpup"}, {"down", "dpdown"}, {"left", "dpleft"},
        {"right", "dpright"}, {"joystick1left", "leftx"}, {"joystick1up", "lefty"}, {"joystick2left", "rightx"},
        {"joystick2up", "righty"}};
    std::map<std::string, std::string> bindings;
    std::string select_binding;
    for (auto it = std::sregex_iterator(best_body.begin(), best_body.end(), input_pattern); it != std::sregex_iterator(); ++it)
    {
        const std::string tag = (*it)[1].str();
        const auto found = names.find(attribute(tag, "name"));
        if (found == names.end()) continue;
        const std::string type = attribute(tag, "type"), id = attribute(tag, "id"), value = attribute(tag, "value");
        std::string binding;
        if (type == "button") binding = "b" + id;
        else if (type == "hat") binding = "h" + id + "." + value;
        else if (type == "axis")
        {
            const bool stick = found->second.ends_with("x") || found->second.ends_with("y");
            const bool negative = !value.empty() && value[0] == '-';
            // Stick axes: their "left" and "up" are negative; triggers and
            // D-pads on an axis: one direction of it.
            binding = stick ? "a" + id + (negative ? "" : "~") : (negative ? "-a" : "+a") + id;
        }
        else continue;
        if (found->second == "back") select_binding = binding;
        bindings[found->second] = binding;
    }
    // A hotkey that is SELECT itself would make SELECT the guide button too.
    if (bindings.contains("guide") && bindings["guide"] == select_binding) bindings.erase("guide");
    if (!bindings.contains("a") || !bindings.contains("b")) return {};
    std::string mapping = guid + "," + (name.empty() ? std::string("Handheld") : name) + ",";
    for (const auto& [key, value] : bindings) mapping += key + ":" + value + ",";
    return mapping + "platform:Linux,";
}

class Handheld final : public lunanx::ui::SceneHost
{
  public:
    Handheld(SDL_Window* window, SDL_Renderer* renderer, std::string folder)
        : window_(window), renderer_(renderer), folder_(std::move(folder)), fonts_(folder_), scene_(*this)
    {
        if (!fonts_.Ready()) lunanx::LogRuntimeEvent("knulli", "fonts_missing", folder_ + "/fonts");
        // The interface is drawn on the GPU through SDL's renderer when it is
        // OpenGL ES; the software rasteriser stays for a software renderer and
        // as a runtime fallback. LUNAONE_UI_CPU=1 forces it, LUNAONE_UI_GPU=0
        // disables the GPU path.
        SDL_RendererInfo renderer_info {};
        SDL_GetRendererInfo(renderer_, &renderer_info);
        const std::string name = renderer_info.name ? renderer_info.name : "";
        gpu_ui_ = name == "opengles2" && std::getenv("LUNAONE_UI_CPU") == nullptr &&
                  !(std::getenv("LUNAONE_UI_GPU") && std::string(std::getenv("LUNAONE_UI_GPU")) == "0");
    }

    ~Handheld() override
    {
        {
            std::lock_guard lock(images_mutex_);
            stopping_ = true;
        }
        images_ready_.notify_all();
        if (images_.joinable()) images_.join();
        if (controller_) SDL_GameControllerClose(controller_);
        if (texture_) SDL_DestroyTexture(texture_);
    }

    void Run()
    {
        LoadMappings();
        images_ = std::thread([this] { LoadImages(); });
        logo_ = knulli::LoadImageFile(folder_ + "/LunaONE.png");
        scene_.Start();
        SDL_StartTextInput();
        StartSnapshot();
        auto next_clock = std::chrono::steady_clock::now();
        while (running_ && !terminated.load())
        {
            if (snapshot_ && std::chrono::steady_clock::now() >= snapshot_at_)
            {
                SaveSnapshot();
                break;
            }
            const auto frame_start = std::chrono::steady_clock::now();
            SDL_Event event;
            while (SDL_PollEvent(&event)) Handle(event);
            RunPosted();
            OpenController();
            lunanx::input::GamepadState state;
            if (controller_)
            {
                state = lunaone::desktop::ReadControllerState(controller_);
                if (leave_.Update(controller_, state))
                {
                    // MENU, or SELECT + START held: back to KNULLI.
                    running_ = false;
                    break;
                }
                scene_.Gamepad(&state, family_);
            }
            else
            {
                scene_.Gamepad(nullptr, lunanx::input::ControllerFamily::Xbox);
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= next_clock)
            {
                next_clock = now + std::chrono::seconds(30);
                dirty_ = true;
            }
            if (dirty_ || scene_.Animating()) Draw();
            // Presenting (the renderer is created with SDL_RENDERER_PRESENTVSYNC)
            // already waits for the display's vblank, so a drawn frame paces the
            // loop itself. Sleeping a fixed 16 ms on top of that made each
            // iteration about two vblanks long, so the interface ran at ~30 fps
            // with uneven gaps. Hold the loop near 60 Hz only for whatever time
            // the frame did not already spend.
            const auto spent = std::chrono::steady_clock::now() - frame_start;
            const auto budget = std::chrono::milliseconds(16);
            if (spent < budget)
                SDL_Delay(static_cast<Uint32>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(budget - spent).count()));
        }
    }

    // SceneHost
    void Post(std::function<void()> task) override
    {
        std::lock_guard lock(posted_mutex_);
        posted_.push_back(std::move(task));
    }

    void Redraw() override { dirty_ = true; }

    float TextWidth(const std::string& text, float size, Font font) override { return fonts_.Width(text, size, font); }

    float TextHeight(const std::string& text, float size, Font font, float width) override
    {
        return static_cast<float>(fonts_.Wrap(text, size, font, width).size()) * fonts_.LineHeight(size, font);
    }

    bool ImageReady(const std::string& address) override
    {
        if (address == "lunaone:logo") return logo_.width > 0;
        if (const auto found = images_cache_.find(address); found != images_cache_.end()) return found->second != nullptr;
        // A texture on the GPU is enough to draw it, even once the decoded
        // picture has been released, so the picture is not fetched again.
        if (gpu_ui_ && ui_gpu_ && knulli::HasTexture(address)) return true;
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
        knulli::Screen screen {window_, renderer_, fonts_, folder_};
        struct Back
        {
            Handheld* self;
            ~Back()
            {
                // The buttons still held when the game ended do not act in the library.
                self->leave_.Reset();
                self->dirty_ = true;
            }
        } back {this};
        knulli::Play(screen, client, game);
    }

    // No sticks for L3 + R3 + RB on these handhelds.
    std::string ExitShortcut(lunanx::input::ControllerFamily) override { return "MENU / SELECT + START (1 s)"; }
    std::string OverlayShortcut(lunanx::input::ControllerFamily) override { return "SELECT + START"; }
    // A USB keyboard and mouse also play, as on a computer.
    bool KeyboardInGame() override { return true; }
    // A software decoder, and a small 4:3 screen: the interface 20 % larger.
    bool DeblockingChoice() override { return true; }
    bool GpuUiChoice() override { return true; }
    bool ArtworkCacheChoice() override { return true; }
    float InterfaceScale() override { return 1.2f; }
    bool Fullscreen() override { return true; }
    void SetFullscreen(bool) override {}
    // No web browser: the sign-in uses the QR code, scanned with a phone.
    void OpenUrl(const std::string&) override {}
    void Quit() override { running_ = false; }

    std::string SystemStatus() override
    {
        const std::time_t now = std::time(nullptr);
        char clock[16] = {};
        std::strftime(clock, sizeof(clock), "%H:%M", std::localtime(&now));
        std::string status = clock;
        if (const auto network = knulli::NetworkLabel(); !network.empty()) status += " · " + network;
        if (const int battery = knulli::BatteryPercent(); battery >= 0) status += " · " + std::to_string(battery) + "%";
        return status;
    }

  private:
    // Development aid, with SDL_VIDEODRIVER=offscreen: LUNAONE_SNAPSHOT=<file.bmp>
    // saves what the screen shows after LUNAONE_SNAPSHOT_SECONDS (default 8).
    // LUNAONE_SNAPSHOT_DEMO=1 shows a few public covers without an account, and
    // LUNAONE_SNAPSHOT_KEYS=right,down,enter... moves first.
    void StartSnapshot()
    {
        const char* path = std::getenv("LUNAONE_SNAPSHOT");
        if (!path) return;
        snapshot_ = true;
        snapshot_path_ = path;
        const char* seconds = std::getenv("LUNAONE_SNAPSHOT_SECONDS");
        snapshot_at_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds ? std::max(1, std::atoi(seconds)) : 8);
        if (std::getenv("LUNAONE_SNAPSHOT_DEMO"))
        {
            std::vector<lunanx::luna::Game> games;
            const char* const covers[] = {"B1aAZe7VMLL", "91vEktb7H7L", "B18bK8qu3vL", "A1B8RfQ6+-L", "B1zPBo+nagL",
                                          "C1jur-SHZhL", "91KENrzYk8L", "91xr3LEUJQL", "81wxZcCl3dL", "81RPs7YObdL"};
            for (int i = 0; i < 10; ++i)
            {
                lunanx::luna::Game game;
                game.title = "Demo " + std::to_string(i + 1);
                game.asin = "D" + std::to_string(i);
                game.image_portrait = std::string("https://m.media-amazon.com/images/I/") + covers[i] + ".png";
                game.image_landscape = "https://m.media-amazon.com/images/I/D1p70L4uifL.png";
                game.publisher = "Publisher";
                game.genres = {"Action", "Aventure"};
                games.push_back(std::move(game));
            }
            scene_.ShowGames(std::make_shared<lunanx::luna::LunaClient>(lunanx::luna::CookieJar {}), std::move(games));
        }
        if (const char* keys = std::getenv("LUNAONE_SNAPSHOT_KEYS"))
        {
            const std::map<std::string, Move> names {{"up", Move::Up}, {"down", Move::Down}, {"left", Move::Left},
                {"right", Move::Right}, {"enter", Move::Activate}, {"back", Move::Back}, {"menu", Move::Menu}};
            std::string list = keys;
            for (std::size_t start = 0; start <= list.size();)
            {
                const auto end = std::min(list.find(',', start), list.size());
                if (const auto found = names.find(list.substr(start, end - start)); found != names.end())
                    scene_.Navigate(found->second, InputDevice::Gamepad);
                start = end + 1;
            }
        }
    }

    void SaveSnapshot()
    {
        // Draw a last frame and read the framebuffer back, so the snapshot shows
        // what the GPU path drew as well as the software one.
        capture_ = true;
        Draw();
        capture_ = false;
    }

    void SavePixels()
    {
        int width = 0, height = 0;
        SDL_GetRendererOutputSize(renderer_, &width, &height);
        if (width <= 0 || height <= 0) return;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * height);
        if (SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, pixels.data(), width * 4) != 0) return;
        if (SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), width, height, 32, width * 4,
                                                                     SDL_PIXELFORMAT_ARGB8888))
        {
            SDL_SaveBMP(surface, snapshot_path_.c_str());
            SDL_FreeSurface(surface);
        }
    }

    // The mappings shipped beside the program, then the handheld's own from
    // EmulationStation for a controller SDL does not know.
    void LoadMappings()
    {
        const auto file = folder_ + "/gamecontrollerdb.txt";
        if (std::filesystem::exists(file)) SDL_GameControllerAddMappingsFromFile(file.c_str());
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
        {
            char guid[64] = {};
            SDL_JoystickGetGUIDString(SDL_JoystickGetDeviceGUID(i), guid, sizeof guid);
            const char* name = SDL_JoystickNameForIndex(i);
            lunanx::LogRuntimeEvent("knulli", "joystick", std::string("guid=") + guid + " name=" + (name ? name : "") +
                                                              " mapped=" + (SDL_IsGameController(i) ? "1" : "0"));
            if (SDL_IsGameController(i)) continue;
            const auto mapping = MappingFromEmulationStation(guid, name ? name : "");
            if (!mapping.empty() && SDL_GameControllerAddMapping(mapping.c_str()) >= 0)
                lunanx::LogRuntimeEvent("knulli", "mapping_from_es_input", mapping);
        }
    }

    void OpenController()
    {
        if (controller_ && !SDL_GameControllerGetAttached(controller_))
        {
            SDL_GameControllerClose(controller_);
            controller_ = nullptr;
        }
        if (controller_) return;
        for (int i = 0; i < SDL_NumJoysticks() && !controller_; ++i)
            if (SDL_IsGameController(i) && (controller_ = SDL_GameControllerOpen(i)))
            {
                family_ = lunaone::desktop::ControllerFamilyOf(controller_);
                leave_.Reset();
            }
    }

    void Handle(const SDL_Event& event)
    {
        switch (event.type)
        {
        case SDL_QUIT:
            running_ = false;
            break;
        case SDL_CONTROLLERDEVICEADDED:
        case SDL_JOYDEVICEADDED:
            LoadMappings();
            break;
        case SDL_WINDOWEVENT:
            dirty_ = true;
            break;
        case SDL_TEXTINPUT:
            if (scene_.Typing()) scene_.TypeText(event.text.text);
            break;
        case SDL_KEYDOWN:
        {
            // Handhelds whose buttons type keys, and a USB keyboard.
            const auto key = event.key.keysym.sym;
            if (key == SDLK_ESCAPE) { if (!scene_.Escape()) running_ = false; }
            else if (key == SDLK_BACKSPACE) scene_.Backspace();
            else if (key == SDLK_LEFT) scene_.Navigate(Move::Left, InputDevice::Keyboard);
            else if (key == SDLK_RIGHT) scene_.Navigate(Move::Right, InputDevice::Keyboard);
            else if (key == SDLK_UP) scene_.Navigate(Move::Up, InputDevice::Keyboard);
            else if (key == SDLK_DOWN) scene_.Navigate(Move::Down, InputDevice::Keyboard);
            else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) scene_.Navigate(Move::Activate, InputDevice::Keyboard);
            dirty_ = true;
            break;
        }
        default:
            break;
        }
    }

    void RunPosted()
    {
        std::deque<std::function<void()>> tasks;
        {
            std::lock_guard lock(posted_mutex_);
            tasks.swap(posted_);
        }
        for (auto& task : tasks)
        {
            try { task(); }
            catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
        }
    }

    void Draw()
    {
        dirty_ = false;
        ++frame_;
        const auto preferences = lunanx::LoadPlaybackPreferences();
        ui_gpu_ = preferences.ui_gpu;
        artwork_cache_mb_ = preferences.artwork_cache_mb;
        int width = 0, height = 0;
        SDL_GetRendererOutputSize(renderer_, &width, &height);
        if (width <= 0 || height <= 0) return;
        const auto image = [this](const std::string& address, int w, int h) { return Image(address, w, h); };
        const auto paints = scene_.Draw(static_cast<float>(width), static_cast<float>(height));
        // The interface is drawn on the GPU through SDL's renderer when it can
        // (OpenGL ES) and the setting is on; otherwise the software rasteriser
        // fills a Canvas that is uploaded as one texture. LUNAONE_UI_CPU=1
        // forces the software path, and the GPU path falls back for good the
        // first frame it cannot take.
        if (gpu_ui_ && ui_gpu_)
        {
            SDL_SetRenderDrawColor(renderer_, 0x10, 0x0d, 0x1d, 255);
            SDL_RenderClear(renderer_);
            if (knulli::RenderGpu(renderer_, fonts_, paints, image, width, height))
            {
                if (capture_) SavePixels();
                SDL_RenderPresent(renderer_);
                return;
            }
            gpu_ui_ = false;
        }
        if (!canvas_ || canvas_->Width() != width || canvas_->Height() != height)
        {
            canvas_ = std::make_unique<knulli::Canvas>(width, height);
            if (texture_) SDL_DestroyTexture(texture_);
            texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height);
        }
        canvas_->Clear(0xff100d1d);
        knulli::Render(*canvas_, fonts_, paints, image);
        if (!texture_) return;
        SDL_UpdateTexture(texture_, nullptr, canvas_->Pixels(), width * 4);
        SDL_RenderClear(renderer_);
        SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
        if (capture_) SavePixels();
        SDL_RenderPresent(renderer_);
    }

    // A picture by address, at the size it is drawn when asked: resized once
    // and kept, so that drawing copies it pixel for pixel.
    const knulli::Bitmap* Image(const std::string& address, int width, int height)
    {
        const knulli::Bitmap* original = nullptr;
        if (address == "lunaone:logo") original = logo_.width > 0 ? &logo_ : nullptr;
        else if (const auto found = images_cache_.find(address); found != images_cache_.end() && found->second)
        {
            images_used_[address] = frame_;
            original = found->second.get();
        }
        if (!original || width <= 0 || height <= 0 || (width == original->width && height == original->height))
            return original;
        const auto key = address + "@" + std::to_string(width) + "x" + std::to_string(height);
        if (const auto found = sized_.find(key); found != sized_.end()) return &found->second;
        // Keep a screen or two of resized art, not sixty entries: a backdrop
        // entry is several megabytes, so a count alone would let a long session
        // hold hundreds of them.
        constexpr std::size_t kMaximumSizedBytes = 24 * 1024 * 1024;
        const std::size_t bytes = static_cast<std::size_t>(width) * height * sizeof(std::uint32_t);
        if (sized_bytes_ + bytes > kMaximumSizedBytes)
        {
            sized_.clear();
            sized_bytes_ = 0;
        }
        sized_bytes_ += bytes;
        return &sized_.emplace(key, knulli::Resize(*original, width, height)).first->second;
    }

    // Keep the decoded originals under a byte budget, dropping the ones drawn
    // longest ago first. On the GPU path the pictures that have been drawn live
    // on as textures, so an original is only needed to build one: this stays
    // small, and a picture is fetched again only once its texture is gone too.
    void TrimImages()
    {
        // The size the player chose for the decoded artwork, in MB.
        const std::size_t budget =
            static_cast<std::size_t>(std::clamp(artwork_cache_mb_, 8, 256)) * 1024 * 1024;
        while (images_bytes_ > budget)
        {
            auto oldest = images_cache_.end();
            std::uint64_t least = ~std::uint64_t(0);
            for (auto it = images_cache_.begin(); it != images_cache_.end(); ++it)
            {
                if (!it->second) continue;
                const auto used = images_used_.find(it->first);
                const std::uint64_t when = used != images_used_.end() ? used->second : 0;
                if (when < least)
                {
                    least = when;
                    oldest = it;
                }
            }
            if (oldest == images_cache_.end()) break;
            images_bytes_ -= static_cast<std::size_t>(oldest->second->width) * oldest->second->height * sizeof(std::uint32_t);
            requested_.erase(oldest->first);
            images_used_.erase(oldest->first);
            images_cache_.erase(oldest);
        }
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
            std::shared_ptr<knulli::Bitmap> picture;
            try
            {
                const auto host = address.substr(8, address.find('/', 8) - 8);
                if (address.starts_with("https://") &&
                    (host.ends_with(".media-amazon.com") || host.ends_with(".images-amazon.com")))
                {
                    const auto response = lunanx::HttpClient {}.Get(address, "LunaONE", {}, 3, 8);
                    if (response.status_code == 200 && response.body.size() < 8 * 1024 * 1024)
                    {
                        auto bitmap = knulli::DecodeImage(response.body);
                        // Large artwork is kept at most at the screen's size.
                        if (bitmap.width > 1280)
                            bitmap = knulli::Resize(bitmap, 1280, std::max(1, bitmap.height * 1280 / bitmap.width));
                        if (bitmap.width > 0) picture = std::make_shared<knulli::Bitmap>(std::move(bitmap));
                    }
                }
            }
            catch (const std::exception&) {}
            Post([this, address, picture] {
                if (const auto found = images_cache_.find(address); found != images_cache_.end() && found->second)
                    images_bytes_ -=
                        static_cast<std::size_t>(found->second->width) * found->second->height * sizeof(std::uint32_t);
                if (picture)
                    images_bytes_ += static_cast<std::size_t>(picture->width) * picture->height * sizeof(std::uint32_t);
                images_cache_[address] = picture;
                images_used_[address] = frame_;
                TrimImages();
                dirty_ = true;
            });
        }
    }

    SDL_Window* window_;
    SDL_Renderer* renderer_;
    std::string folder_;
    knulli::Fonts fonts_;
    lunanx::ui::LibraryScene scene_;
    std::unique_ptr<knulli::Canvas> canvas_;
    SDL_Texture* texture_ = nullptr;
    knulli::Bitmap logo_;
    bool running_ = true, dirty_ = true;
    // Draw the interface on the GPU (SDL renderer) instead of the software rasteriser.
    bool gpu_ui_ = false;
    // The "Interface sur le GPU" setting, read once a frame.
    bool ui_gpu_ = true;
    // The "Cache des jaquettes" setting, in MB, read once a frame.
    int artwork_cache_mb_ = 48;
    bool capture_ = false;
    bool snapshot_ = false;
    std::string snapshot_path_;
    std::chrono::steady_clock::time_point snapshot_at_ {};
    SDL_GameController* controller_ = nullptr;
    lunanx::input::ControllerFamily family_ = lunanx::input::ControllerFamily::Xbox;
    knulli::LeaveButtons leave_;
    std::mutex posted_mutex_;
    std::deque<std::function<void()>> posted_;
    std::map<std::string, std::shared_ptr<knulli::Bitmap>> images_cache_;
    std::map<std::string, std::uint64_t> images_used_;
    std::size_t images_bytes_ = 0;
    std::uint64_t frame_ = 0;
    std::map<std::string, knulli::Bitmap> sized_;
    std::size_t sized_bytes_ = 0;
    std::set<std::string> requested_;
    std::deque<std::string> queue_;
    std::mutex images_mutex_;
    std::condition_variable images_ready_;
    bool stopping_ = false;
    std::thread images_;
};

// The first start on the handheld: the lightest profile to decode
// (Baseline, 720p, 30 FPS, 5 Mbit/s); the settings can change it.
void FirstStartDefaults()
{
    const auto file = std::filesystem::path(lunanx::AppHomePath()) / "playback_preferences.txt";
    if (std::filesystem::exists(file)) return;
    auto settings = lunanx::LoadPlaybackPreferences();
    settings.profile = lunanx::QualityProfile::Low;
    settings.automatic = false;
    lunanx::SavePlaybackPreferences(settings);
}
} // namespace

int main()
{
    std::signal(SIGTERM, [](int) { terminated = true; });
    std::signal(SIGINT, [](int) { terminated = true; });
    try
    {
        const lunaone::desktop::AccountLock lock;
        const lunaone::desktop::CurlRuntime curl;
        lunanx::InitializeRuntimeJournal("LunaONE-" + std::string(lunanx::InstalledVersion()) + "-knulli");
        FirstStartDefaults();
        lunaone::desktop::SetControllerHints();
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0)
            throw std::runtime_error(std::string("SDL: ") + SDL_GetError());
        SDL_DisplayMode mode {};
        const bool known = SDL_GetCurrentDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0;
        int width = known ? mode.w : 640, height = known ? mode.h : 480;
        if (std::getenv("LUNAONE_SNAPSHOT"))
        {
            // The RG35XX Plus's screen.
            width = 640;
            height = 480;
        }
        lunanx::LogRuntimeEvent("knulli", "display", std::to_string(width) + "x" + std::to_string(height) + " driver=" +
                                                         (SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?"));
        // The automatic mode then asks for 720p at 30 frames a second.
        lunanx::SetDeviceDisplay({height, 30});
        SDL_Window* window = SDL_CreateWindow("LunaONE", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, width, height,
                                              SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN);
        if (!window) throw std::runtime_error(std::string("SDL window: ") + SDL_GetError());
        SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer) throw std::runtime_error(std::string("SDL renderer: ") + SDL_GetError());
        SDL_RendererInfo info {};
        SDL_GetRendererInfo(renderer, &info);
        lunanx::LogRuntimeEvent("knulli", "renderer", info.name ? info.name : "?");
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
        SDL_ShowCursor(SDL_DISABLE);
        {
            Handheld handheld(window, renderer, ProgramFolder());
            handheld.Run();
        }
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "LunaONE: " << error.what() << '\n';
        try { lunanx::LogRuntimeEvent("knulli", "fatal", error.what()); }
        catch (...) {}
        return 1;
    }
}
