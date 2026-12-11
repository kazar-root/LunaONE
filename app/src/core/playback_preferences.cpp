// SPDX-License-Identifier: GPL-3.0-only

#include "playback_preferences.hpp"
#include "app_paths.hpp"
#include "atomic_file_replace.hpp"
#include "i18n.hpp"
#include "luna/amazon_auth.hpp"
#include "stream/video_quality_policy.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <sstream>

namespace lunanx
{
namespace
{
std::mutex storage_lock;
constexpr std::array Decoders{PlaybackDecoder::Automatic, PlaybackDecoder::Hardware, PlaybackDecoder::Software};
constexpr std::array Filters{PlaybackFilter::Off, PlaybackFilter::Standard, PlaybackFilter::Strong};
constexpr std::array Buffers{30, 40, 60, 100};
constexpr std::array Volumes{33, 67, 100, 133};
constexpr std::array Regions{"Auto", "eu-west-3", "eu-west-2", "eu-central-1", "eu-central-2", "eu-south-1",
    "eu-south-2", "eu-north-1", "us-east-1", "us-east-2", "us-west-1", "us-west-2"};

std::string Path() { return AppHomePath() + "/playback_preferences.txt"; }

// Written last on line 2. Files without it predate V0.1, where every client
// starts on the automatic quality: Luna adapts the stream to what it measures,
// and the user may change it afterwards in the settings.
constexpr int kQualityDefaults = 1;
// Written after the keyboard mode, before the sensitivities. Files without it
// predate V1.5, where the video optimization was off (and only KNULLI had
// its rows): they get it on, its new default.
constexpr int kVideoTuningDefaults = 1;

template<class Range, class T>
bool Contains(const Range& values, const T& value)
{
    return std::ranges::find(values, value) != std::ranges::end(values);
}

// The on-screen controller's own layout is one word in the file: letters,
// digits and = , ; - only.
bool ValidTouchLayout(const std::string& layout)
{
    return layout.size() <= 2048 && std::ranges::all_of(layout, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '=' || c == ',' || c == ';' || c == '-';
    });
}
}

const char* PlaybackPriorityLabel(PlaybackPriority priority)
{
    switch (priority)
    {
    case PlaybackPriority::Stable: return "Stable";
    case PlaybackPriority::Maximum: return "Qualité maximale";
    default: return "Automatique";
    }
}

bool KeyboardAsController(KeyboardMode mode, const std::vector<std::string>& input_types)
{
    if (mode != KeyboardMode::Automatic)
        return mode == KeyboardMode::Controller;
    return std::ranges::find(input_types, "MOUSE_AND_KEYBOARD") == input_types.end();
}

PictureFilterStrength PictureFilter(PlaybackFilter filter)
{
    if (filter == PlaybackFilter::Off)
        return {0.0f, 0.0f};
    const auto tuning = video::ResolveQualityTuning(filter == PlaybackFilter::Strong ? "Clarity" : "Adaptive");
    return {tuning.denoise_strength, tuning.sharpen_strength};
}

H264Profile OfferedH264Profile(QualityProfile profile, H264Profile platform_default)
{
    switch (profile)
    {
    case QualityProfile::Low: return H264Profile::ConstrainedBaseline;
    case QualityProfile::Medium: return H264Profile::Main;
    case QualityProfile::High:
    case QualityProfile::Ultra: return H264Profile::High;
    default: return platform_default;
    }
}

bool ValidPlaybackPreferences(const PlaybackPreferences& settings)
{
    const auto& markets = luna::AmazonMarkets();
    return Contains(PlaybackHeights, settings.height) && Contains(PlaybackBitrates, settings.mbps) &&
           Contains(PlaybackPriorities, settings.priority) && Contains(PlaybackFrameRates, settings.fps) &&
           Contains(Buffers, settings.buffer_ms) && Contains(Volumes, settings.volume) &&
           Contains(Regions, settings.region) && Contains(Decoders, settings.decoder) &&
           Contains(Filters, settings.filter) && Contains(TouchOpacities, settings.touch_opacity) &&
           Contains(TouchSizes, settings.touch_size) && ValidTouchLayout(settings.touch_layout) &&
           Contains(TouchButtonOpacities, settings.touch_toggle_opacity) &&
           Contains(TouchButtonOpacities, settings.keyboard_button_opacity) && Contains(TextSizes, settings.text_size) &&
           Contains(Sensitivities, settings.mouse_sensitivity) && Contains(Sensitivities, settings.stick_sensitivity) &&
           Contains(KeyboardSizes, settings.keyboard_size) && Contains(KeyboardOpacities, settings.keyboard_opacity) &&
           settings.keyboard_x >= 0 && settings.keyboard_x <= 100 && settings.keyboard_y >= 0 &&
           settings.keyboard_y <= 100 &&
           (settings.profile == QualityProfile::None || Contains(QualityProfiles, settings.profile)) &&
           (settings.language.empty() || IsSupportedUiLanguage(settings.language)) &&
           (settings.market.empty() || std::ranges::any_of(markets, [&](const auto& market) {
               return market.code == settings.market;
           }));
}

namespace
{
std::atomic<int> device_height {0};
std::atomic<int> device_refresh {0};

// Settings saved before the automatic mode that still hold the defaults.
bool UntouchedVideo(const PlaybackPreferences& settings)
{
    const PlaybackPreferences defaults;
    return settings.height == defaults.height && settings.mbps == defaults.mbps &&
           settings.priority == defaults.priority && settings.fps == defaults.fps;
}
}

void SetDeviceDisplay(DeviceDisplay display)
{
    device_height.store(std::max(0, display.height));
    device_refresh.store(std::max(0, display.refresh_hz));
}

DeviceDisplay CurrentDeviceDisplay() { return {device_height.load(), device_refresh.load()}; }

PlaybackPreferences AutomaticVideo(PlaybackPreferences settings, DeviceDisplay display)
{
    // The configuration measured on the Mac: 1080p, 60 FPS, a 25 Mbit/s
    // ceiling and the Maximum mode, whose floor stays low.
    settings.height = display.height > 0 && display.height < 1000 ? 720 : 1080;
    settings.fps = display.refresh_hz > 0 && display.refresh_hz < 50 ? 30 : 60;
    settings.mbps = 25;
    settings.priority = PlaybackPriority::Maximum;
    return settings;
}

PlaybackPreferences ResolvedPlaybackPreferences(const PlaybackPreferences& settings)
{
    if (settings.profile != QualityProfile::None)
    {
        struct Preset
        {
            int height, fps, mbps;
            PlaybackPriority priority;
            int min_buffer_ms;
        };
        const auto preset = settings.profile == QualityProfile::Low ? Preset{720, 30, 5, PlaybackPriority::Stable, 60} :
            settings.profile == QualityProfile::Medium ? Preset{720, 60, 10, PlaybackPriority::Automatic, 40} :
            settings.profile == QualityProfile::High ? Preset{1080, 60, 20, PlaybackPriority::Maximum, 40} :
                                                        Preset{1080, 60, 25, PlaybackPriority::Maximum, 60};
        auto resolved = settings;
        resolved.height = preset.height;
        resolved.fps = preset.fps;
        resolved.mbps = preset.mbps;
        resolved.priority = preset.priority;
        resolved.buffer_ms = std::max(resolved.buffer_ms, preset.min_buffer_ms);
        resolved.automatic = false;
        return resolved;
    }
    if (!settings.automatic) return settings;
    auto resolved = AutomaticVideo(settings, CurrentDeviceDisplay());
    resolved.automatic = false;
    return resolved;
}

namespace
{
// Video, frame rate and audio buffer back to « Automatique ».
PlaybackPreferences AutomaticQuality(PlaybackPreferences settings)
{
    const PlaybackPreferences defaults;
    settings.automatic = true;
    settings.profile = QualityProfile::None;
    settings.buffer_ms = defaults.buffer_ms;
    return settings;
}
}

PlaybackPreferences LoadPlaybackPreferences()
{
    std::lock_guard lock(storage_lock);
    std::ifstream file(Path());
    std::string line;
    std::getline(file, line);
    std::istringstream first(line);
    PlaybackPreferences settings;
    settings.automatic = true;
    if (!(first >> settings.height >> settings.mbps) || !ValidPlaybackPreferences(settings)) return settings;
    settings.automatic = false;
    int priority = 0;
    if (first >> priority)
    {
        // 2 and 3 were Clarity and Original, which became Automatic.
        if (priority == 2 || priority == 3) priority = static_cast<int>(PlaybackPriority::Automatic);
        if (Contains(PlaybackPriorities, static_cast<PlaybackPriority>(priority)))
            settings.priority = static_cast<PlaybackPriority>(priority);
    }
    settings.automatic = UntouchedVideo(settings);

    auto extended = settings;
    std::string language, market;
    // The fifth value was a single A/B + X/Y swap: it now swaps A/B, and X/Y
    // too when the file predates the separate X/Y row.
    if (file >> extended.fps >> extended.volume >> extended.buffer_ms >> extended.audio >> extended.swap_ab
             >> extended.diagnostics >> extended.simple_library >> extended.region >> language >> market)
    {
        if (language != "-") extended.language = language;
        if (market != "-") extended.market = market;
        extended.swap_xy = extended.swap_ab;
        extended.automatic = UntouchedVideo(extended);
        int decoder = 0;
        if (file >> decoder && Contains(Decoders, static_cast<PlaybackDecoder>(decoder)))
        {
            extended.decoder = static_cast<PlaybackDecoder>(decoder);
            // Files written before the picture filter keep its default.
            int filter = 0;
            if (file >> filter && Contains(Filters, static_cast<PlaybackFilter>(filter)))
            {
                extended.filter = static_cast<PlaybackFilter>(filter);
                // Then the controller rows, the automatic mode and full screen.
                bool swap_xy = false, invert = false, automatic = false, fullscreen = false;
                if (file >> swap_xy >> invert >> automatic >> fullscreen)
                {
                    extended.swap_xy = swap_xy;
                    extended.invert_left_y = invert;
                    extended.automatic = automatic;
                    extended.fullscreen = fullscreen;
                    bool keyboard = true, ultra = false;
                    if (file >> keyboard) extended.virtual_keyboard = keyboard;
                    // The former Ultra switch, then the quality profile.
                    if (file >> ultra && ultra) extended.profile = QualityProfile::Ultra;
                    int profile = 0, defaults = 0;
                    if (file >> profile && (profile == 0 || Contains(QualityProfiles, static_cast<QualityProfile>(profile))))
                        extended.profile = static_cast<QualityProfile>(profile);
                    if (file >> defaults && defaults >= kQualityDefaults)
                    {
                        bool touch = true;
                        int opacity = 0;
                        if (file >> touch) extended.touch_controls = touch;
                        if (file >> opacity && Contains(TouchOpacities, opacity)) extended.touch_opacity = opacity;
                        // Then its size and its own layout ("-": the usual one).
                        int size = 0;
                        std::string layout;
                        if (file >> size && Contains(TouchSizes, size)) extended.touch_size = size;
                        if (file >> layout && layout != "-" && ValidTouchLayout(layout)) extended.touch_layout = layout;
                        // Then the D-pad as the left stick.
                        bool dpad = false;
                        if (file >> dpad) extended.dpad_as_stick = dpad;
                        // Then the keyboard as a controller (on when absent),
                        // which the keyboard mode at the end of the line
                        // replaces: on became Automatic, off Keyboard and mouse.
                        bool keyboard = true;
                        if (file >> keyboard && !keyboard) extended.keyboard_mode = KeyboardMode::KeyboardMouse;
                        // Then the « ABC » button of the on-screen controller.
                        bool button = true;
                        if (file >> button) extended.keyboard_button = button;
                        // Then the opacities of show/hide and « ABC ».
                        int toggle_opacity = 0, keyboard_opacity = 0;
                        if (file >> toggle_opacity && Contains(TouchButtonOpacities, toggle_opacity))
                            extended.touch_toggle_opacity = toggle_opacity;
                        if (file >> keyboard_opacity && Contains(TouchButtonOpacities, keyboard_opacity))
                            extended.keyboard_button_opacity = keyboard_opacity;
                        // Then the size of the text.
                        int text_size = 0;
                        if (file >> text_size && Contains(TextSizes, text_size)) extended.text_size = text_size;
                        // Then the deblocking filter and the low latency mode.
                        bool deblocking = true, low_delay = true;
                        if (file >> deblocking) extended.deblocking = deblocking;
                        if (file >> low_delay) extended.low_delay = low_delay;
                        // Then the keyboard mode.
                        int keyboard_mode = 0;
                        if (file >> keyboard_mode && keyboard_mode >= 0 && keyboard_mode <= 2)
                            extended.keyboard_mode = static_cast<KeyboardMode>(keyboard_mode);
                        // Then the sensitivities, after the mark of the video
                        // optimization's new default.
                        int tuning = 0;
                        if (file >> tuning && tuning >= kVideoTuningDefaults)
                        {
                            int mouse = 0, stick = 0;
                            if (file >> mouse && Contains(Sensitivities, mouse)) extended.mouse_sensitivity = mouse;
                            if (file >> stick && Contains(Sensitivities, stick)) extended.stick_sensitivity = stick;
                            // Then the on-screen keyboard's size, opacity and place.
                            int size = 0, opacity = 0, x = -1, y = -1;
                            if (file >> size && Contains(KeyboardSizes, size)) extended.keyboard_size = size;
                            if (file >> opacity && Contains(KeyboardOpacities, opacity))
                                extended.keyboard_opacity = opacity;
                            if (file >> x >> y && x >= 0 && x <= 100 && y >= 0 && y <= 100)
                            {
                                extended.keyboard_x = x;
                                extended.keyboard_y = y;
                            }
                            // Then the GPU interface switch (on when absent).
                            bool ui_gpu = true;
                            if (file >> ui_gpu) extended.ui_gpu = ui_gpu;
                            // Then the decoded-artwork cache size (48 MB when absent).
                            int artwork_mb = 48;
                            if (file >> artwork_mb && artwork_mb > 0) extended.artwork_cache_mb = artwork_mb;
                        }
                        else
                        {
                            extended.deblocking = extended.low_delay = true;
                        }
                        return ValidPlaybackPreferences(extended) ? extended : settings;
                    }
                }
            }
        }
        if (ValidPlaybackPreferences(extended)) return AutomaticQuality(extended);
    }
    return AutomaticQuality(settings);
}

bool SavePlaybackPreferences(const PlaybackPreferences& settings)
{
    if (!ValidPlaybackPreferences(settings)) return false;
    {
        std::lock_guard lock(storage_lock);
        PrepareAppStorage();
        std::ostringstream file;
        file << settings.height << ' ' << settings.mbps << ' ' << static_cast<int>(settings.priority) << '\n'
             << settings.fps << ' ' << settings.volume << ' ' << settings.buffer_ms << ' ' << settings.audio << ' '
             << settings.swap_ab << ' ' << settings.diagnostics << ' ' << settings.simple_library << ' '
             << settings.region << ' ' << (settings.language.empty() ? "-" : settings.language) << ' '
             << (settings.market.empty() ? "-" : settings.market) << ' ' << static_cast<int>(settings.decoder) << ' '
             << static_cast<int>(settings.filter) << ' ' << settings.swap_xy << ' ' << settings.invert_left_y << ' '
             << settings.automatic << ' ' << settings.fullscreen << ' ' << settings.virtual_keyboard << ' '
             << (settings.profile == QualityProfile::Ultra) << ' ' << static_cast<int>(settings.profile) << ' '
             << kQualityDefaults << ' ' << settings.touch_controls << ' ' << settings.touch_opacity << ' '
             << settings.touch_size << ' ' << (settings.touch_layout.empty() ? "-" : settings.touch_layout) << ' '
             << settings.dpad_as_stick << ' ' << (settings.keyboard_mode != KeyboardMode::KeyboardMouse) << ' '
             << settings.keyboard_button
             << ' ' << settings.touch_toggle_opacity << ' ' << settings.keyboard_button_opacity << ' '
             << settings.text_size << ' ' << settings.deblocking << ' ' << settings.low_delay << ' '
             << static_cast<int>(settings.keyboard_mode) << ' ' << kVideoTuningDefaults << ' '
             << settings.mouse_sensitivity << ' ' << settings.stick_sensitivity << ' ' << settings.keyboard_size << ' '
             << settings.keyboard_opacity << ' ' << settings.keyboard_x << ' ' << settings.keyboard_y << ' '
             << settings.ui_gpu << ' ' << settings.artwork_cache_mb << '\n';
        if (!WriteFileAtomically(Path(), file.str())) return false;
    }
    if (!settings.language.empty()) SetUiLanguage(settings.language);
    return true;
}

input::DisplayRequest PlaybackDisplay(const PlaybackPreferences& requested)
{
    const auto& chosen = ValidPlaybackPreferences(requested) ? requested : PlaybackPreferences{};
    const auto settings = ResolvedPlaybackPreferences(chosen);
    const auto priority = settings.priority;
    const int mbps = priority == PlaybackPriority::Stable ? std::min(settings.mbps, StableBitrateCeilingMbps)
                                                          : settings.mbps;
    const auto bitrate = static_cast<std::uint32_t>(mbps * 1'000'000);
    // Maximum starts at the ceiling. Automatic starts at 60 % and climbs to
    // it within seconds; Stable starts at 65 % of its lower ceiling.
    const std::uint32_t start = priority == PlaybackPriority::Maximum ? bitrate :
        bitrate / 100 * (priority == PlaybackPriority::Stable ? 65 : 60);
    // The floor stays low in the other profiles. The server paces packets out
    // at its own estimate; a higher floor lets fast scenes encode above it,
    // and over Wi-Fi those pictures queued for one to three seconds at the
    // sender before they left. Ultra keeps the 15 Mbit/s floor of the Mac run
    // of 2026-11-20 at 21:47: Luna's encoder then streamed 10 to 14 Mbit/s
    // instead of about 6, for a sharp picture on a wired connection.
    //
    // Without a higher floor, Luna's encoder stays near 6 Mbit/s whatever the
    // ceiling, so « Qualité maximale » chosen in the custom rows asks for 60 %
    // of the ceiling, at most the 15 Mbit/s of Ultra: the bitrate setting then
    // shows on the picture, the settings screen saying that a wired
    // connection suits it best. The automatic mode and the other profiles
    // keep the low floor.
    const bool custom_maximum = chosen.profile == QualityProfile::None && !chosen.automatic &&
                                priority == PlaybackPriority::Maximum;
    const std::uint32_t floor = settings.profile == QualityProfile::Ultra ? 15'000'000u
                              : custom_maximum ? std::min(15'000'000u, bitrate / 10 * 6)
                                               : std::min(4'000'000u, bitrate / 2);
    return {settings.height * 16 / 9, settings.height, settings.fps, floor, bitrate, start};
}

const char* PlaybackSectionTitle(PlaybackSection section)
{
    switch (section)
    {
    case PlaybackSection::Controller: return "Manette";
    case PlaybackSection::Advanced: return "Réglages avancés";
    default: return "Général";
    }
}

std::vector<PlaybackChoice> PlaybackChoices(const PlaybackPreferences& settings, bool decoder_choice,
                                            bool filter_choice, bool fullscreen_choice, bool touch_choice,
                                            bool keyboard_choice, bool text_size_choice, bool low_latency_choice,
                                            bool deblocking_choice, bool mouse_choice, bool gpu_ui_choice,
                                            bool artwork_cache_choice)
{
    std::vector<PlaybackChoice> choices;
    auto section = PlaybackSection::General;
    const auto append = [&]<class T>(const char* title, T PlaybackPreferences::*field,
                                    std::vector<T> values, std::vector<std::string> labels) {
        const auto selected = std::ranges::find(values, settings.*field) - values.begin();
        choices.push_back({section, Tr(title), std::move(labels), static_cast<std::size_t>(selected),
            [field, values = std::move(values)](PlaybackPreferences& value, std::size_t index) {
                value.*field = values.at(index);
            }});
    };
    const auto numbers = [&](const char* label, int PlaybackPreferences::*field, const auto& values, const char* unit) {
        std::vector<std::string> labels;
        for (auto n : values) labels.push_back(std::to_string(n) + unit);
        append(label, field, std::vector<int>(values.begin(), values.end()), std::move(labels));
    };
    const auto toggle = [&](const char* label, bool PlaybackPreferences::*field, const char* off, const char* on) {
        append(label, field, {false, true}, {Tr(off), Tr(on)});
    };
    // Resolution, frame rate, bitrate and mode show the values the automatic
    // mode uses on this device. Changing one keeps the others as they are
    // and leaves the automatic mode.
    const auto effective = ResolvedPlaybackPreferences(settings);
    const auto video = [&]<class T>(const char* title, T PlaybackPreferences::*field,
                                   std::vector<T> values, std::vector<std::string> labels) {
        const auto selected = std::ranges::find(values, effective.*field) - values.begin();
        choices.push_back({section, Tr(title), std::move(labels), static_cast<std::size_t>(selected),
            [field, values = std::move(values)](PlaybackPreferences& value, std::size_t index) {
                value = ResolvedPlaybackPreferences(value);
                value.profile = QualityProfile::None;
                value.*field = values.at(index);
            }});
    };
    const auto video_numbers = [&](const char* label, int PlaybackPreferences::*field, const auto& values,
                                   const char* unit) {
        std::vector<std::string> labels;
        for (auto n : values) labels.push_back(std::to_string(n) + unit);
        video(label, field, std::vector<int>(values.begin(), values.end()), std::move(labels));
    };

    std::vector<std::string> codes{""}, names{Tr("Automatique")};
    for (const auto& language : UiLanguageOptions())
    {
        codes.emplace_back(language.code);
        names.emplace_back(language.name);
    }
    append("Langue", &PlaybackPreferences::language, std::move(codes), std::move(names));
    codes = {""};
    names = {Tr("Automatique")};
    for (const auto& market : luna::AmazonMarkets())
    {
        codes.push_back(market.code);
        names.push_back(market.native_name);
    }
    append("Compte Amazon", &PlaybackPreferences::market, std::move(codes), std::move(names));
    toggle("Affichage de la bibliothèque", &PlaybackPreferences::simple_library, "Jaquettes", "Liste simple");
    // Larger text for a small screen (a phone, a handheld), or smaller to fit more.
    if (text_size_choice)
        append("Taille du texte", &PlaybackPreferences::text_size, std::vector<int>(TextSizes.begin(), TextSizes.end()),
               {"−20 %", "−10 %", Tr("Normale"), "+10 %", "+20 %", "+30 %"});
    if (fullscreen_choice)
        toggle("Affichage", &PlaybackPreferences::fullscreen, "Fenêtre", "Plein écran");
    // One row for the H.264 profile, picture and sound: Automatique, the four
    // profiles, or Personnalisé once a technical row was changed.
    {
        const std::size_t selected = settings.profile != QualityProfile::None ? static_cast<std::size_t>(settings.profile) :
                                     settings.automatic ? 0u : 5u;
        choices.push_back({section, Tr("Profil de qualité"),
            {Tr("Automatique"), Tr("Faible (Baseline)"), Tr("Moyen (Main)"), Tr("Élevé (High)"), Tr("Ultra (High)"),
             Tr("Personnalisé")},
            selected, [](PlaybackPreferences& value, std::size_t index) {
                if (index >= 1 && index <= 4)
                {
                    value.profile = static_cast<QualityProfile>(index);
                    value.automatic = false;
                    return;
                }
                // Custom starts from the values in use.
                value = ResolvedPlaybackPreferences(value);
                value.profile = QualityProfile::None;
                value.automatic = index == 0;
            }});
    }
    toggle("Son", &PlaybackPreferences::audio, "Désactivé", "Activé");
    numbers("Volume", &PlaybackPreferences::volume, Volumes, " %");

    // The controller's rows, under sub-headings: buttons and sticks, the
    // keyboard and mouse, the touch controller, then the on-screen keyboard.
    section = PlaybackSection::Controller;
    std::size_t grouped = choices.size();
    const auto group = [&](const char* title) {
        for (; grouped < choices.size(); ++grouped) choices[grouped].group = Tr(title);
    };
    toggle("Intervertir A/B", &PlaybackPreferences::swap_ab, "Non", "Oui");
    toggle("Intervertir X/Y", &PlaybackPreferences::swap_xy, "Non", "Oui");
    toggle("Inverser l’axe Y du joystick gauche", &PlaybackPreferences::invert_left_y, "Non", "Oui");
    toggle("Croix directionnelle comme joystick gauche", &PlaybackPreferences::dpad_as_stick, "Non", "Oui");
    numbers("Sensibilité des joysticks", &PlaybackPreferences::stick_sensitivity, Sensitivities, " %");
    choices.back().note = Tr("Moins de 100 % : plus lent et plus précis ; plus de 100 % : plus rapide.");
    group("Boutons et joysticks");
    if (keyboard_choice)
    {
        append("Clavier en jeu", &PlaybackPreferences::keyboard_mode,
               std::vector<KeyboardMode> {KeyboardMode::Automatic, KeyboardMode::Controller, KeyboardMode::KeyboardMouse},
               {Tr("Automatique"), Tr("Comme une manette"), Tr("Clavier et souris")});
        choices.back().note = Tr("Automatique : clavier et souris dans les jeux qui les acceptent, sinon comme une manette.");
    }
    if (keyboard_choice && mouse_choice)
    {
        numbers("Sensibilité de la souris", &PlaybackPreferences::mouse_sensitivity, Sensitivities, " %");
        choices.back().note = Tr("Moins de 100 % : plus lent et plus précis ; plus de 100 % : plus rapide.");
    }
    group("Clavier et souris");
    if (touch_choice)
    {
        toggle("Manette tactile", &PlaybackPreferences::touch_controls, "Désactivée", "Activée");
        numbers("Opacité de la manette tactile", &PlaybackPreferences::touch_opacity, TouchOpacities, " %");
        numbers("Taille de la manette tactile", &PlaybackPreferences::touch_size, TouchSizes, " %");
        // The places and sizes chosen in the game's editor; choosing the
        // usual layout forgets them.
        choices.push_back({section, Tr("Disposition de la manette tactile"), {Tr("D’origine"), Tr("Personnalisée")},
            settings.touch_layout.empty() ? 0u : 1u, [](PlaybackPreferences& value, std::size_t index) {
                if (index == 0) value.touch_layout.clear();
            }});
        // Its show/hide button, down to 0 %: out of sight, but still there
        // under the finger.
        numbers("Opacité du bouton Manette", &PlaybackPreferences::touch_toggle_opacity, TouchButtonOpacities, " %");
        group("Manette tactile");
    }
    toggle("Clavier virtuel", &PlaybackPreferences::virtual_keyboard, "Désactivé", "Activé");
    choices.back().note = Tr("Le clavier violet, pour écrire dans les jeux avec la manette, les doigts ou la souris. "
                             "Maintiens 3 secondes sa ligne de texte ou son bord pour le déplacer.");
    if (touch_choice)
    {
        // « ABC » on the touch controller: hidden, L1 + L2 + R1 + R2 still
        // opens the keyboard. Its opacity is set in the controller's editor.
        toggle("Bouton du clavier virtuel", &PlaybackPreferences::keyboard_button, "Masqué", "Affiché");
    }
    // Its size and opacity, also changed in the game; the place it was moved
    // to, which the usual one replaces.
    numbers("Taille du clavier virtuel", &PlaybackPreferences::keyboard_size, KeyboardSizes, " %");
    choices.back().note = Tr("Plus petit, le jeu se voit davantage au-dessus.");
    numbers("Opacité du clavier virtuel", &PlaybackPreferences::keyboard_opacity, KeyboardOpacities, " %");
    choices.back().note = Tr("Le jeu se voit à travers ; les lettres des touches restent lisibles.");
    {
        const PlaybackPreferences defaults;
        const bool moved = settings.keyboard_x != defaults.keyboard_x || settings.keyboard_y != defaults.keyboard_y;
        choices.push_back({section, Tr("Position du clavier virtuel"), {Tr("D’origine"), Tr("Personnalisée")},
            moved ? 1u : 0u, [](PlaybackPreferences& value, std::size_t index) {
                if (index != 0) return;
                const PlaybackPreferences usual;
                value.keyboard_x = usual.keyboard_x;
                value.keyboard_y = usual.keyboard_y;
            }});
    }
    group("Clavier virtuel");

    section = PlaybackSection::Advanced;
    video_numbers("Résolution", &PlaybackPreferences::height, PlaybackHeights, "p");
    video_numbers("Images par seconde", &PlaybackPreferences::fps, PlaybackFrameRates, " FPS");
    video_numbers("Débit vidéo maximal", &PlaybackPreferences::mbps, PlaybackBitrates, " Mbps");
    std::vector<std::string> priorities;
    for (const auto mode : PlaybackPriorities) priorities.push_back(Tr(PlaybackPriorityLabel(mode)));
    video("Mode de débit", &PlaybackPreferences::priority,
        std::vector<PlaybackPriority>(PlaybackPriorities.begin(), PlaybackPriorities.end()), std::move(priorities));
    choices.back().note = Tr("Luna envoie souvent près de 6 Mbit/s. Qualité maximale lui demande au moins 60 % du débit "
                             "maximal : image plus nette, connexion filaire conseillée.");
    if (decoder_choice)
        append("Décodage vidéo", &PlaybackPreferences::decoder,
            std::vector<PlaybackDecoder>(Decoders.begin(), Decoders.end()),
            {Tr("Automatique"), Tr("Matériel"), Tr("Logiciel")});
    if (filter_choice)
        append("Filtre d’image", &PlaybackPreferences::filter,
            std::vector<PlaybackFilter>(Filters.begin(), Filters.end()),
            {Tr("Désactivé"), Tr("Standard"), Tr("Renforcé")});
    append("Région du serveur", &PlaybackPreferences::region,
        std::vector<std::string>(Regions.begin(), Regions.end()), std::vector<std::string>(Regions.begin(), Regions.end()));
    numbers("Tampon audio", &PlaybackPreferences::buffer_ms, Buffers, " ms");
    toggle("Infos techniques en jeu", &PlaybackPreferences::diagnostics, "Désactivé", "Activé");
    // The interface's drawing: the GPU where the player has one (60 fps on the
    // RK3566), otherwise the software rasteriser.
    if (gpu_ui_choice)
    {
        toggle("Interface sur le GPU", &PlaybackPreferences::ui_gpu, "Désactivé", "Activé");
        choices.back().note = Tr("Dessine l’interface avec le processeur graphique : bien plus fluide. À désactiver si l’affichage est incorrect.");
    }
    // How much memory the decoded artwork may hold: the pictures that are drawn
    // live on as GPU textures, so a lower value trades re-loads for memory.
    if (artwork_cache_choice)
    {
        const std::vector<int> megabytes {24, 48, 64, 96, 128};
        numbers("Cache des jaquettes", &PlaybackPreferences::artwork_cache_mb, megabytes, " MB");
        choices.back().note = Tr("Mémoire gardée pour les jaquettes décodées : plus la valeur est haute, moins l’interface recharge d’images en parcourant la bibliothèque.");
    }
    // Video optimization, under its own heading, on by default. Kronos256
    // found that both make the picture cleaner and smoother on some Anbernic
    // and RK3566 handhelds, whose decoder had them off. The deblocking filter
    // only where the decoder can skip it.
    const auto tuned = choices.size();
    if (deblocking_choice)
    {
        toggle("Filtre de déblocage", &PlaybackPreferences::deblocking, "Désactivé", "Activé");
        choices.back().note = Tr("Réduit les artefacts visuels de compression.");
    }
    if (low_latency_choice)
    {
        toggle("Mode faible latence", &PlaybackPreferences::low_delay, "Désactivé", "Activé");
        choices.back().note = Tr("Active le mode de faible latence.");
    }
    for (auto row = choices.begin() + static_cast<std::ptrdiff_t>(tuned); row != choices.end(); ++row)
        row->group = Tr("Optimisation vidéo");
    return choices;
}
}
