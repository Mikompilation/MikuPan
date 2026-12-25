#include "mikupan/mikupan_region.h"
#include "mikupan_config.h"

#include "debug/mikupan_logging.h"
#include "mikupan/io/mikupan_file.h"
#include "mikupan/save/mikupan_save_paths.h"

#include <SDL3/SDL_filesystem.h>
#ifdef __ANDROID__
#include <SDL3/SDL_system.h>
#endif

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>
#include <exception>

#include "inipp.h"


MIKUPAN_NAMESPACE_BEGIN

namespace
{
using Ini = inipp::Ini<char>;

bool PathExistsNoThrow(const std::filesystem::path& path, const char *context)
{
    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    if (error)
    {
        info_log("Failed to check %s %s: %s",
                 context,
                 MikuPanSave::PathGenericUtf8(path).c_str(),
                 error.message().c_str());
        return false;
    }

    return exists;
}

bool CreateDirectoriesNoThrow(const std::filesystem::path& path,
                              const char *context)
{
    std::error_code error;
    std::filesystem::create_directories(path, error);
    if (error)
    {
        info_log("Failed to create %s %s: %s",
                 context,
                 MikuPanSave::PathGenericUtf8(path).c_str(),
                 error.message().c_str());
        return false;
    }

    return true;
}

std::filesystem::path GetDefaultConfigurationPath()
{
    char *base = SDL_GetPrefPath("Mikompilation", "MikuPan");
    if (base != nullptr && base[0] != '\0')
    {
        // SDL names the folder in UTF-8; a path made from a plain char string
        // would be read in the ANSI code page by MSVC.
        const std::filesystem::path path = std::filesystem::u8path(base);
        SDL_free(base);
        return path / "mikupan.ini";
    }

    if (base != nullptr)
    {
        SDL_free(base);
    }

    return std::filesystem::path("MikuPan") / "mikupan.ini";
}

std::filesystem::path GetDefaultConfigurationDirectory()
{
    return GetDefaultConfigurationPath().parent_path();
}

template <typename T>
std::string ConfigValueToString(T value)
{
    std::ostringstream stream;
    stream << value;
    return stream.str();
}

template <>
std::string ConfigValueToString(float value)
{
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3) << value;
    return stream.str();
}

template <typename T>
void SetValue(Ini& ini, const char *section, const char *key, T value)
{
    ini.sections[section][key] = ConfigValueToString(value);
}

template <typename T>
void ApplyValue(const Ini& ini, const char *section, const char *key, T& dst)
{
    const auto sec = ini.sections.find(section);
    if (sec == ini.sections.end())
    {
        return;
    }

    T value = dst;
    if (inipp::get_value(sec->second, key, value))
    {
        dst = value;
    }
    else if (sec->second.find(key) != sec->second.end())
    {
        info_log("Invalid config value ignored: [%s] %s", section, key);
    }
}

void ApplyString(const Ini& ini, const char *section, const char *key,
                 char *dst, size_t dst_size)
{
    const auto sec = ini.sections.find(section);
    if (sec == ini.sections.end())
    {
        return;
    }

    const auto entry = sec->second.find(key);
    if (entry == sec->second.end())
    {
        return;
    }

    std::strncpy(dst, entry->second.c_str(), dst_size - 1);
    dst[dst_size - 1] = '\0';
}

bool TryLoadConfigurationFile(const std::filesystem::path& path)
{
    if (!PathExistsNoThrow(path, "configuration file"))
    {
        return false;
    }

    std::ifstream stream(path);
    if (!stream.is_open())
    {
        info_log("Failed to open configuration file %s",
                 MikuPanSave::PathGenericUtf8(path).c_str());
        return false;
    }

    Ini ini;
    ini.parse(stream);
    ini.strip_trailing_comments();
    ini.default_section(ini.sections["DEFAULT"]);
    ini.interpolate();

    if (!ini.errors.empty())
    {
        for (const auto& line : ini.errors)
        {
            info_log("Configuration parse error in %s: %s",
                     MikuPanSave::PathGenericUtf8(path).c_str(), line.c_str());
        }
    }

    ApplyValue(ini, "renderer.window", "width", mikupan_configuration.renderer.window.width);
    ApplyValue(ini, "renderer.window", "height", mikupan_configuration.renderer.window.height);
    ApplyValue(ini, "renderer.render", "width", mikupan_configuration.renderer.render.width);
    ApplyValue(ini, "renderer.render", "height", mikupan_configuration.renderer.render.height);
    ApplyValue(ini, "renderer.render", "mode", mikupan_configuration.renderer.render_mode);
    ApplyValue(ini, "renderer.render", "scale_percent", mikupan_configuration.renderer.render_scale_percent);
    ApplyValue(ini, "renderer", "is_fullscreen", mikupan_configuration.renderer.is_fullscreen);
    ApplyValue(ini, "renderer", "window_mode", mikupan_configuration.renderer.window_mode);
    ApplyValue(ini, "renderer", "vsync", mikupan_configuration.renderer.vsync);
    ApplyValue(ini, "renderer", "lighting_mode", mikupan_configuration.renderer.lighting_mode);
    ApplyValue(ini, "renderer", "msaa_index", mikupan_configuration.renderer.msaa_index);
    ApplyValue(ini, "renderer", "shadow_resolution", mikupan_configuration.renderer.shadow_resolution);
    ApplyValue(ini, "renderer", "brightness", mikupan_configuration.renderer.brightness);
    ApplyValue(ini, "renderer", "gamma", mikupan_configuration.renderer.gamma);
    ApplyValue(ini, "renderer", "contrast", mikupan_configuration.renderer.contrast);
    ApplyValue(ini, "renderer", "shadow_depth", mikupan_configuration.renderer.shadow_depth);
    ApplyValue(ini, "renderer", "hdr_enabled", mikupan_configuration.renderer.hdr_enabled);
    ApplyValue(ini, "renderer", "hdr_paper_white", mikupan_configuration.renderer.hdr_paper_white);
    ApplyValue(ini, "renderer", "hdr_peak_luminance", mikupan_configuration.renderer.hdr_peak_luminance);
    ApplyValue(ini, "renderer", "dither_mode", mikupan_configuration.renderer.dither_mode);
    ApplyValue(ini, "renderer", "noise_mode", mikupan_configuration.renderer.noise_mode);
    ApplyValue(ini, "renderer", "smooth_2d", mikupan_configuration.renderer.smooth_2d);
    ApplyString(ini, "renderer", "gpu_driver",
                mikupan_configuration.renderer.gpu_driver,
                sizeof(mikupan_configuration.renderer.gpu_driver));
    ApplyValue(ini, "renderer", "gpu_debug", mikupan_configuration.renderer.gpu_debug);
    ApplyValue(ini, "renderer", "finder_viewport_mask_mode",
               mikupan_configuration.renderer.finder_viewport_mask_mode);
    ApplyValue(ini, "renderer", "hd_font_textures",
               mikupan_configuration.renderer.hd_font_textures);
    ApplyValue(ini, "renderer", "aspect_mode",
               mikupan_configuration.renderer.aspect_mode);
    ApplyValue(ini, "renderer", "aspect_custom",
               mikupan_configuration.renderer.aspect_custom);
    ApplyValue(ini, "crt", "enabled", mikupan_configuration.crt.enabled);
    ApplyValue(ini, "crt", "strength", mikupan_configuration.crt.strength);
    ApplyValue(ini, "crt", "curvature", mikupan_configuration.crt.curvature);
    ApplyValue(ini, "crt", "overscan", mikupan_configuration.crt.overscan);
    ApplyValue(ini, "crt", "scanline_strength", mikupan_configuration.crt.scanline_strength);
    ApplyValue(ini, "crt", "scanline_scale", mikupan_configuration.crt.scanline_scale);
    ApplyValue(ini, "crt", "scanline_thickness", mikupan_configuration.crt.scanline_thickness);
    ApplyValue(ini, "crt", "mask_strength", mikupan_configuration.crt.mask_strength);
    ApplyValue(ini, "crt", "mask_scale", mikupan_configuration.crt.mask_scale);
    ApplyValue(ini, "crt", "vignette_strength", mikupan_configuration.crt.vignette_strength);
    ApplyValue(ini, "crt", "vignette_size", mikupan_configuration.crt.vignette_size);
    ApplyValue(ini, "crt", "chroma_offset", mikupan_configuration.crt.chroma_offset);
    ApplyValue(ini, "crt", "blend_strength", mikupan_configuration.crt.blend_strength);
    ApplyValue(ini, "crt", "blend_radius", mikupan_configuration.crt.blend_radius);
    ApplyValue(ini, "crt", "noise_strength", mikupan_configuration.crt.noise_strength);
    ApplyValue(ini, "crt", "flicker_strength", mikupan_configuration.crt.flicker_strength);
    ApplyValue(ini, "crt", "glow_strength", mikupan_configuration.crt.glow_strength);
    ApplyValue(ini, "audio", "master", mikupan_configuration.audio.master);
    ApplyValue(ini, "ui", "selected_theme", mikupan_configuration.selected_theme);
    ApplyValue(ini, "ui", "selected_font", mikupan_configuration.selected_font);
    ApplyValue(ini, "ui", "font_scale", mikupan_configuration.font_scale);
    ApplyValue(ini, "ui", "show_fps", mikupan_configuration.show_fps);
    ApplyValue(ini, "ui", "minimap_enabled",
               mikupan_configuration.minimap_enabled);
    ApplyValue(ini, "ui", "cursor_auto_hide_enabled",
               mikupan_configuration.cursor_auto_hide_enabled);
    ApplyValue(ini, "gameplay", "flashlight_style",
               mikupan_configuration.flashlight_style);
    ApplyValue(ini, "gameplay", "number_door_fix_localization",
               mikupan_configuration.number_door_fix_localization);
    ApplyValue(ini, "gameplay", "keep_finder_raised_for_apparitions",
               mikupan_configuration.keep_finder_raised_for_apparitions);
    ApplyValue(ini, "ui", "title_room_background",
               mikupan_configuration.title_room_background);
    ApplyValue(ini, "ui", "title_dither",
               mikupan_configuration.title_dither);
    ApplyValue(ini, "gameplay", "text_mods_enabled",
               mikupan_configuration.text_mods_enabled);
    ApplyValue(ini, "gameplay", "album_photo_png_export_enabled",
               mikupan_configuration.album_photo_png_export_enabled);
    ApplyValue(ini, "third_person_camera", "enabled",
               mikupan_configuration.third_person_camera.enabled);
    ApplyValue(ini, "third_person_camera", "distance",
               mikupan_configuration.third_person_camera.distance);
    ApplyValue(ini, "third_person_camera", "height",
               mikupan_configuration.third_person_camera.height);
    ApplyValue(ini, "third_person_camera", "side",
               mikupan_configuration.third_person_camera.side);
    ApplyValue(ini, "third_person_camera", "look_ahead",
               mikupan_configuration.third_person_camera.look_ahead);
    ApplyValue(ini, "third_person_camera", "interest_height",
               mikupan_configuration.third_person_camera.interest_height);
    ApplyValue(ini, "third_person_camera", "fov_deg",
               mikupan_configuration.third_person_camera.fov_deg);
    ApplyValue(ini, "first_person_camera", "enabled",
               mikupan_configuration.first_person_camera.enabled);
    ApplyValue(ini, "first_person_camera", "r3_toggle_enabled",
               mikupan_configuration.first_person_camera.r3_toggle_enabled);
    ApplyValue(ini, "first_person_camera", "auto_run_enabled",
               mikupan_configuration.first_person_camera.auto_run_enabled);
    ApplyValue(ini, "first_person_camera", "eye_height",
               mikupan_configuration.first_person_camera.eye_height);
    ApplyValue(ini, "first_person_camera", "eye_forward",
               mikupan_configuration.first_person_camera.eye_forward);
    ApplyValue(ini, "first_person_camera", "look_distance",
               mikupan_configuration.first_person_camera.look_distance);
    ApplyValue(ini, "first_person_camera", "fov_deg",
               mikupan_configuration.first_person_camera.fov_deg);
    ApplyValue(ini, "first_person_camera", "stick_yaw_speed_deg",
               mikupan_configuration.first_person_camera.stick_yaw_speed_deg);
    ApplyValue(ini, "first_person_camera", "stick_pitch_speed_deg",
               mikupan_configuration.first_person_camera.stick_pitch_speed_deg);
    ApplyValue(ini, "input", "selected_gamepad_index",
               mikupan_configuration.input.selected_gamepad_index);
    ApplyValue(ini, "input", "rumble_enabled",
               mikupan_configuration.input.rumble_enabled);
    ApplyValue(ini, "input", "finder_gyro_enabled",
               mikupan_configuration.input.finder_gyro.enabled);
    ApplyValue(ini, "input", "finder_gyro_sensitivity",
               mikupan_configuration.input.finder_gyro.sensitivity);
    ApplyValue(ini, "input", "finder_gyro_invert_x",
               mikupan_configuration.input.finder_gyro.invert_x);
    ApplyValue(ini, "input", "finder_gyro_invert_y",
               mikupan_configuration.input.finder_gyro.invert_y);
    ApplyValue(ini, "input", "finder_gyro_turn_axis",
               mikupan_configuration.input.finder_gyro.turn_axis);
    ApplyValue(ini, "input", "bindings_saved",
               mikupan_configuration.input.bindings_saved);
    for (int i = 0; i < 16; i++)
    {
        const std::string base = "btn" + std::to_string(i) + "_";
        ApplyValue(ini, "input", (base + "kind").c_str(),
                   mikupan_configuration.input.controller_kind[i]);
        ApplyValue(ini, "input", (base + "code").c_str(),
                   mikupan_configuration.input.controller_code[i]);
        ApplyValue(ini, "input", (base + "kb").c_str(),
                   mikupan_configuration.input.keyboard_scancode[i]);
    }
    for (int i = 0; i < 4; i++)
    {
        const std::string base = "stick" + std::to_string(i) + "_";
        ApplyValue(ini, "input", (base + "axis").c_str(),
                   mikupan_configuration.input.stick_axis[i]);
        ApplyValue(ini, "input", (base + "invert").c_str(),
                   mikupan_configuration.input.stick_invert[i]);
        ApplyValue(ini, "input", (base + "kbneg").c_str(),
                   mikupan_configuration.input.stick_kb_neg[i]);
        ApplyValue(ini, "input", (base + "kbpos").c_str(),
                   mikupan_configuration.input.stick_kb_pos[i]);
    }
    ApplyValue(ini, "input.action_profile", "saved",
               mikupan_configuration.input.action_profile_saved);
    ApplyValue(ini, "input.action_profile", "layout",
               mikupan_configuration.input.action_profile_layout);
    ApplyValue(ini, "input.action_profile", "enabled",
               mikupan_configuration.input.action_profile_enabled);
    ApplyValue(ini, "input.action_profile", "subjective_move",
               mikupan_configuration.input.action_profile_subjective_move);
    ApplyValue(ini, "input.action_profile", "dpad_subjective_move",
               mikupan_configuration.input.action_profile_dpad_subjective_move);
    ApplyValue(ini, "input.action_profile", "stick_subjective_move",
               mikupan_configuration.input.action_profile_stick_subjective_move);
    ApplyValue(ini, "input", "movement_style_override_enabled",
               mikupan_configuration.input.movement_style_override_enabled);
    ApplyValue(ini, "input.action_profile", "finder_reverse_y",
               mikupan_configuration.input.action_profile_finder_reverse_y);
    ApplyValue(ini, "input.action_profile", "finder_swap_sticks",
               mikupan_configuration.input.action_profile_finder_swap_sticks);
    ApplyValue(ini, "input", "finder_dpad_film_swap_enabled",
               mikupan_configuration.input.finder_dpad_film_swap_enabled);
    ApplyValue(ini, "input", "mirror_stone_hud_enabled",
               mikupan_configuration.input.mirror_stone_hud_enabled);
    ApplyValue(ini, "input", "improved_movement_collisions_enabled",
               mikupan_configuration.input.improved_movement_collisions_enabled);
    ApplyValue(ini, "input", "finder_mouse_enabled",
               mikupan_configuration.input.finder_mouse_enabled);
    ApplyValue(ini, "input", "finder_mouse_sensitivity",
               mikupan_configuration.input.finder_mouse_sensitivity);
    ApplyValue(ini, "input", "special_bindings_saved",
               mikupan_configuration.input.special_bindings_saved);
    ApplyValue(ini, "input", "special_bindings_count",
               mikupan_configuration.input.special_bindings_count);
    ApplyValue(ini, "input", "camera_activation_mode",
               mikupan_configuration.input.camera_activation_mode);
    for (int i = 0; i < 6; i++)
    {
        const std::string base = "special" + std::to_string(i) + "_";
        ApplyValue(ini, "input", (base + "kind").c_str(),
                   mikupan_configuration.input.special_bind_kind[i]);
        ApplyValue(ini, "input", (base + "code").c_str(),
                   mikupan_configuration.input.special_bind_code[i]);
    }
    for (int i = 0; i < 16; i++)
    {
        ApplyValue(ini, "input.action_profile",
                   ("normal_action" + std::to_string(i)).c_str(),
                   mikupan_configuration.input.action_profile_normal[i]);
        ApplyValue(ini, "input.action_profile",
                   ("finder_action" + std::to_string(i)).c_str(),
                   mikupan_configuration.input.action_profile_finder[i]);
    }

    ApplyString(ini, "paths", "data_folder", mikupan_configuration.data_folder,
                sizeof(mikupan_configuration.data_folder));
    ApplyString(ini, "paths", "iso_path", mikupan_configuration.iso_path,
                sizeof(mikupan_configuration.iso_path));
    ApplyString(ini, "paths", "img_hd_path", mikupan_configuration.img_hd_path,
                sizeof(mikupan_configuration.img_hd_path));
    ApplyString(ini, "paths", "img_bd_path", mikupan_configuration.img_bd_path,
                sizeof(mikupan_configuration.img_bd_path));
    ApplyValue(ini, "undub", "enabled", mikupan_configuration.undub_enabled);
    ApplyString(ini, "undub", "disc_path",
                mikupan_configuration.undub_disc_path,
                sizeof(mikupan_configuration.undub_disc_path));

    info_log("Loaded configuration from %s", MikuPanSave::PathGenericUtf8(path).c_str());
    return true;
}

bool TrySaveConfigurationFile(const std::filesystem::path& path)
{
    const auto parent = path.parent_path();
    if (!parent.empty() && !PathExistsNoThrow(parent, "configuration directory"))
    {
        if (!CreateDirectoriesNoThrow(parent, "configuration directory"))
        {
            return false;
        }
    }

    try
    {
    std::ofstream stream(path, std::ios::trunc);
    if (!stream.is_open())
    {
        info_log("Failed to open configuration file for writing %s",
                 MikuPanSave::PathGenericUtf8(path).c_str());
        return false;
    }

    Ini ini;
    SetValue(ini, "renderer.window", "width", mikupan_configuration.renderer.window.width);
    SetValue(ini, "renderer.window", "height", mikupan_configuration.renderer.window.height);
    SetValue(ini, "renderer.render", "width", mikupan_configuration.renderer.render.width);
    SetValue(ini, "renderer.render", "height", mikupan_configuration.renderer.render.height);
    SetValue(ini, "renderer.render", "mode", mikupan_configuration.renderer.render_mode);
    SetValue(ini, "renderer.render", "scale_percent", mikupan_configuration.renderer.render_scale_percent);
    SetValue(ini, "renderer", "is_fullscreen", mikupan_configuration.renderer.is_fullscreen);
    SetValue(ini, "renderer", "window_mode", mikupan_configuration.renderer.window_mode);
    SetValue(ini, "renderer", "vsync", mikupan_configuration.renderer.vsync);
    SetValue(ini, "renderer", "lighting_mode", mikupan_configuration.renderer.lighting_mode);
    SetValue(ini, "renderer", "msaa_index", mikupan_configuration.renderer.msaa_index);
    SetValue(ini, "renderer", "shadow_resolution", mikupan_configuration.renderer.shadow_resolution);
    SetValue(ini, "renderer", "brightness", mikupan_configuration.renderer.brightness);
    SetValue(ini, "renderer", "gamma", mikupan_configuration.renderer.gamma);
    SetValue(ini, "renderer", "contrast", mikupan_configuration.renderer.contrast);
    SetValue(ini, "renderer", "shadow_depth", mikupan_configuration.renderer.shadow_depth);
    SetValue(ini, "renderer", "hdr_enabled", mikupan_configuration.renderer.hdr_enabled);
    SetValue(ini, "renderer", "hdr_paper_white", mikupan_configuration.renderer.hdr_paper_white);
    SetValue(ini, "renderer", "hdr_peak_luminance", mikupan_configuration.renderer.hdr_peak_luminance);
    SetValue(ini, "renderer", "dither_mode", mikupan_configuration.renderer.dither_mode);
    SetValue(ini, "renderer", "noise_mode", mikupan_configuration.renderer.noise_mode);
    SetValue(ini, "renderer", "smooth_2d", mikupan_configuration.renderer.smooth_2d);
    ini.sections["renderer"]["gpu_driver"] =
        mikupan_configuration.renderer.gpu_driver;
    SetValue(ini, "renderer", "gpu_debug", mikupan_configuration.renderer.gpu_debug);
    SetValue(ini, "renderer", "finder_viewport_mask_mode",
             mikupan_configuration.renderer.finder_viewport_mask_mode);
    SetValue(ini, "renderer", "hd_font_textures",
             mikupan_configuration.renderer.hd_font_textures);
    SetValue(ini, "renderer", "aspect_mode",
             mikupan_configuration.renderer.aspect_mode);
    SetValue(ini, "renderer", "aspect_custom",
             mikupan_configuration.renderer.aspect_custom);
    SetValue(ini, "crt", "enabled", mikupan_configuration.crt.enabled);
    SetValue(ini, "crt", "strength", mikupan_configuration.crt.strength);
    SetValue(ini, "crt", "curvature", mikupan_configuration.crt.curvature);
    SetValue(ini, "crt", "overscan", mikupan_configuration.crt.overscan);
    SetValue(ini, "crt", "scanline_strength", mikupan_configuration.crt.scanline_strength);
    SetValue(ini, "crt", "scanline_scale", mikupan_configuration.crt.scanline_scale);
    SetValue(ini, "crt", "scanline_thickness", mikupan_configuration.crt.scanline_thickness);
    SetValue(ini, "crt", "mask_strength", mikupan_configuration.crt.mask_strength);
    SetValue(ini, "crt", "mask_scale", mikupan_configuration.crt.mask_scale);
    SetValue(ini, "crt", "vignette_strength", mikupan_configuration.crt.vignette_strength);
    SetValue(ini, "crt", "vignette_size", mikupan_configuration.crt.vignette_size);
    SetValue(ini, "crt", "chroma_offset", mikupan_configuration.crt.chroma_offset);
    SetValue(ini, "crt", "blend_strength", mikupan_configuration.crt.blend_strength);
    SetValue(ini, "crt", "blend_radius", mikupan_configuration.crt.blend_radius);
    SetValue(ini, "crt", "noise_strength", mikupan_configuration.crt.noise_strength);
    SetValue(ini, "crt", "flicker_strength", mikupan_configuration.crt.flicker_strength);
    SetValue(ini, "crt", "glow_strength", mikupan_configuration.crt.glow_strength);
    SetValue(ini, "audio", "master", mikupan_configuration.audio.master);
    SetValue(ini, "ui", "selected_theme", mikupan_configuration.selected_theme);
    SetValue(ini, "ui", "selected_font", mikupan_configuration.selected_font);
    SetValue(ini, "ui", "font_scale", mikupan_configuration.font_scale);
    SetValue(ini, "ui", "show_fps", mikupan_configuration.show_fps);
    SetValue(ini, "ui", "minimap_enabled",
             mikupan_configuration.minimap_enabled);
    SetValue(ini, "ui", "cursor_auto_hide_enabled",
             mikupan_configuration.cursor_auto_hide_enabled);
    SetValue(ini, "gameplay", "flashlight_style",
             mikupan_configuration.flashlight_style);
    SetValue(ini, "gameplay", "number_door_fix_localization",
             mikupan_configuration.number_door_fix_localization);
    SetValue(ini, "gameplay", "keep_finder_raised_for_apparitions",
             mikupan_configuration.keep_finder_raised_for_apparitions);
    SetValue(ini, "ui", "title_room_background",
             mikupan_configuration.title_room_background);
    SetValue(ini, "ui", "title_dither",
             mikupan_configuration.title_dither);
    SetValue(ini, "gameplay", "text_mods_enabled",
             mikupan_configuration.text_mods_enabled);
    SetValue(ini, "gameplay", "album_photo_png_export_enabled",
             mikupan_configuration.album_photo_png_export_enabled);
    SetValue(ini, "third_person_camera", "enabled",
             mikupan_configuration.third_person_camera.enabled);
    SetValue(ini, "third_person_camera", "distance",
             mikupan_configuration.third_person_camera.distance);
    SetValue(ini, "third_person_camera", "height",
             mikupan_configuration.third_person_camera.height);
    SetValue(ini, "third_person_camera", "side",
             mikupan_configuration.third_person_camera.side);
    SetValue(ini, "third_person_camera", "look_ahead",
             mikupan_configuration.third_person_camera.look_ahead);
    SetValue(ini, "third_person_camera", "interest_height",
             mikupan_configuration.third_person_camera.interest_height);
    SetValue(ini, "third_person_camera", "fov_deg",
             mikupan_configuration.third_person_camera.fov_deg);
    SetValue(ini, "first_person_camera", "enabled",
             mikupan_configuration.first_person_camera.enabled);
    SetValue(ini, "first_person_camera", "r3_toggle_enabled",
             mikupan_configuration.first_person_camera.r3_toggle_enabled);
    SetValue(ini, "first_person_camera", "auto_run_enabled",
             mikupan_configuration.first_person_camera.auto_run_enabled);
    SetValue(ini, "first_person_camera", "eye_height",
             mikupan_configuration.first_person_camera.eye_height);
    SetValue(ini, "first_person_camera", "eye_forward",
             mikupan_configuration.first_person_camera.eye_forward);
    SetValue(ini, "first_person_camera", "look_distance",
             mikupan_configuration.first_person_camera.look_distance);
    SetValue(ini, "first_person_camera", "fov_deg",
             mikupan_configuration.first_person_camera.fov_deg);
    SetValue(ini, "first_person_camera", "stick_yaw_speed_deg",
             mikupan_configuration.first_person_camera.stick_yaw_speed_deg);
    SetValue(ini, "first_person_camera", "stick_pitch_speed_deg",
             mikupan_configuration.first_person_camera.stick_pitch_speed_deg);
    SetValue(ini, "input", "selected_gamepad_index",
             mikupan_configuration.input.selected_gamepad_index);
    SetValue(ini, "input", "rumble_enabled",
             mikupan_configuration.input.rumble_enabled);
    SetValue(ini, "input", "finder_gyro_enabled",
             mikupan_configuration.input.finder_gyro.enabled);
    SetValue(ini, "input", "finder_gyro_sensitivity",
             mikupan_configuration.input.finder_gyro.sensitivity);
    SetValue(ini, "input", "finder_gyro_invert_x",
             mikupan_configuration.input.finder_gyro.invert_x);
    SetValue(ini, "input", "finder_gyro_invert_y",
             mikupan_configuration.input.finder_gyro.invert_y);
    SetValue(ini, "input", "finder_gyro_turn_axis",
             mikupan_configuration.input.finder_gyro.turn_axis);
    SetValue(ini, "input", "bindings_saved",
             mikupan_configuration.input.bindings_saved);
    if (mikupan_configuration.input.bindings_saved)
    {
        for (int i = 0; i < 16; i++)
        {
            const std::string base = "btn" + std::to_string(i) + "_";
            SetValue(ini, "input", (base + "kind").c_str(),
                     mikupan_configuration.input.controller_kind[i]);
            SetValue(ini, "input", (base + "code").c_str(),
                     mikupan_configuration.input.controller_code[i]);
            SetValue(ini, "input", (base + "kb").c_str(),
                     mikupan_configuration.input.keyboard_scancode[i]);
        }
        for (int i = 0; i < 4; i++)
        {
            const std::string base = "stick" + std::to_string(i) + "_";
            SetValue(ini, "input", (base + "axis").c_str(),
                     mikupan_configuration.input.stick_axis[i]);
            SetValue(ini, "input", (base + "invert").c_str(),
                     mikupan_configuration.input.stick_invert[i]);
            SetValue(ini, "input", (base + "kbneg").c_str(),
                     mikupan_configuration.input.stick_kb_neg[i]);
            SetValue(ini, "input", (base + "kbpos").c_str(),
                     mikupan_configuration.input.stick_kb_pos[i]);
        }
        SetValue(ini, "input.action_profile", "saved",
                 mikupan_configuration.input.action_profile_saved);
        SetValue(ini, "input.action_profile", "layout",
                 mikupan_configuration.input.action_profile_layout);
        SetValue(ini, "input.action_profile", "enabled",
                 mikupan_configuration.input.action_profile_enabled);
        SetValue(ini, "input.action_profile", "subjective_move",
                 mikupan_configuration.input.action_profile_subjective_move);
        SetValue(ini, "input.action_profile", "dpad_subjective_move",
                 mikupan_configuration.input.action_profile_dpad_subjective_move);
        SetValue(ini, "input.action_profile", "stick_subjective_move",
                 mikupan_configuration.input.action_profile_stick_subjective_move);
        SetValue(ini, "input", "movement_style_override_enabled",
                 mikupan_configuration.input.movement_style_override_enabled);
        SetValue(ini, "input.action_profile", "finder_reverse_y",
                 mikupan_configuration.input.action_profile_finder_reverse_y);
        SetValue(ini, "input.action_profile", "finder_swap_sticks",
                 mikupan_configuration.input.action_profile_finder_swap_sticks);
        SetValue(ini, "input", "finder_dpad_film_swap_enabled",
                 mikupan_configuration.input.finder_dpad_film_swap_enabled);
        SetValue(ini, "input", "mirror_stone_hud_enabled",
                 mikupan_configuration.input.mirror_stone_hud_enabled);
        SetValue(ini, "input", "improved_movement_collisions_enabled",
                 mikupan_configuration.input.improved_movement_collisions_enabled);
        SetValue(ini, "input", "finder_mouse_enabled",
                 mikupan_configuration.input.finder_mouse_enabled);
        SetValue(ini, "input", "finder_mouse_sensitivity",
                 mikupan_configuration.input.finder_mouse_sensitivity);
        SetValue(ini, "input", "special_bindings_saved",
                 mikupan_configuration.input.special_bindings_saved);
        SetValue(ini, "input", "special_bindings_count",
                 mikupan_configuration.input.special_bindings_count);
        SetValue(ini, "input", "camera_activation_mode",
                 mikupan_configuration.input.camera_activation_mode);
        for (int i = 0; i < 6; i++)
        {
            const std::string base = "special" + std::to_string(i) + "_";
            SetValue(ini, "input", (base + "kind").c_str(),
                     mikupan_configuration.input.special_bind_kind[i]);
            SetValue(ini, "input", (base + "code").c_str(),
                     mikupan_configuration.input.special_bind_code[i]);
        }
        for (int i = 0; i < 16; i++)
        {
            SetValue(ini, "input.action_profile",
                     ("normal_action" + std::to_string(i)).c_str(),
                     mikupan_configuration.input.action_profile_normal[i]);
            SetValue(ini, "input.action_profile",
                     ("finder_action" + std::to_string(i)).c_str(),
                     mikupan_configuration.input.action_profile_finder[i]);
        }
    }

    ini.sections["paths"]["data_folder"] = mikupan_configuration.data_folder;
    ini.sections["paths"]["iso_path"] = mikupan_configuration.iso_path;
    ini.sections["paths"]["img_hd_path"] = mikupan_configuration.img_hd_path;
    ini.sections["paths"]["img_bd_path"] = mikupan_configuration.img_bd_path;
    SetValue(ini, "undub", "enabled", mikupan_configuration.undub_enabled);
    ini.sections["undub"]["disc_path"] = mikupan_configuration.undub_disc_path;

    ini.generate(stream);
    if (!stream.good())
    {
        info_log("Failed to write configuration file %s", MikuPanSave::PathGenericUtf8(path).c_str());
        return false;
    }

    stream.close();

    if (!stream.good())
    {
        info_log("Failed to write configuration file %s", MikuPanSave::PathGenericUtf8(path).c_str());
        return false;
    }

    info_log("Saved configuration to %s", MikuPanSave::PathGenericUtf8(path).c_str());
    return true;
    }
    catch (const std::exception& error)
    {
        info_log("Failed to save configuration file %s: %s",
                 MikuPanSave::PathGenericUtf8(path).c_str(), error.what());
        return false;
    }
    catch (...)
    {
        info_log("Failed to save configuration file %s",
                 MikuPanSave::PathGenericUtf8(path).c_str());
        return false;
    }
}
}

MIKUPAN_EXTERN_C void MikuPan_LoadConfiguration(const char *filename)
{
    if (filename != nullptr && filename[0] != '\0')
    {
        TryLoadConfigurationFile(std::filesystem::u8path(filename));
    }
    else
    {
        const std::filesystem::path default_path = GetDefaultConfigurationPath();
        info_log("Default configuration path: %s",
                 MikuPanSave::PathGenericUtf8(default_path).c_str());
        if (!TryLoadConfigurationFile(default_path))
        {
            TryLoadConfigurationFile("mikupan.ini");
        }
    }

    if (mikupan_configuration.data_folder[0] == '\0')
    {
#ifdef __ANDROID__
        const char *base = SDL_GetAndroidExternalStoragePath();
        if (base == nullptr || base[0] == '\0')
        {
            base = SDL_GetAndroidInternalStoragePath();
        }
#else
        const char *base = MikuPan_GetBaseDirectory();
#endif
        if (base != nullptr)
        {
            std::strncpy(mikupan_configuration.data_folder, base,
                         sizeof(mikupan_configuration.data_folder) - 1);
            mikupan_configuration.data_folder
                [sizeof(mikupan_configuration.data_folder) - 1] = '\0';
        }
    }

    MikuPan_ConfigurationValidate();
}

MIKUPAN_EXTERN_C int MikuPan_SaveConfiguration(const char *filename)
{
    MikuPan_ConfigurationValidate();

    if (filename != nullptr && filename[0] != '\0')
    {
        return TrySaveConfigurationFile(std::filesystem::u8path(filename)) ? 1 : 0;
    }

    const std::filesystem::path default_path = GetDefaultConfigurationPath();
    info_log("Default configuration path: %s",
             MikuPanSave::PathGenericUtf8(default_path).c_str());
    return TrySaveConfigurationFile(default_path) ? 1 : 0;
}

MIKUPAN_EXTERN_C int MikuPan_ResolveUserPath(const char *path, char *buffer,
                                        size_t buffer_size)
{
    if (path == nullptr || buffer == nullptr || buffer_size == 0)
    {
        return 0;
    }

    std::filesystem::path relative_path;
    for (const auto& part : std::filesystem::u8path(path).relative_path())
    {
        if (part.empty() || part == "." || part == "..")
        {
            continue;
        }

        relative_path /= part;
    }

    const std::filesystem::path resolved_path =
        (GetDefaultConfigurationDirectory() / relative_path).lexically_normal();
    const std::filesystem::path parent = resolved_path.parent_path();
    if (!parent.empty() && !PathExistsNoThrow(parent, "user data directory"))
    {
        if (!CreateDirectoriesNoThrow(parent, "user data directory"))
        {
            return 0;
        }
    }

    const std::string resolved = MikuPanSave::PathGenericUtf8(resolved_path);

    if (resolved.size() + 1 > buffer_size)
    {
        info_log("User path too long: %s", resolved.c_str());
        return 0;
    }

    std::strcpy(buffer, resolved.c_str());
    return 1;
}

MIKUPAN_NAMESPACE_END
