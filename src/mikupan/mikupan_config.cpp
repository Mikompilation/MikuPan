#include "mikupan/mikupan_region.h"
#include "mikupan_config.h"
#include "mikupan_utils.h"
#include "mikupan/io/mikupan_finder_gyro.h"

#define MIKUPAN_CONFIG_THEME_COUNT 7
#define MIKUPAN_CONFIG_FONT_COUNT 3
#define MIKUPAN_CONFIG_DEFAULT_WINDOW_WIDTH 1280
#define MIKUPAN_CONFIG_DEFAULT_WINDOW_HEIGHT 720
#define MIKUPAN_CONFIG_MSAA_COUNT 4
#define MIKUPAN_CONFIG_DEFAULT_MSAA_INDEX 3


MIKUPAN_NAMESPACE_BEGIN

MikuPan_Config mikupan_configuration = {
    {
        {
            1280,
            720
        },
        {
            640,
            448
        },
        MIKUPAN_RENDER_RESOLUTION_FIXED,
        100,
        0,
        0,
        1,
        0,
        2,
        256,
        1.0f,
        1.0f,
        1.0f,
        1.0f,
        0,
        203.0f,
        1000.0f,
        0,
        "",
        0,
        MIKUPAN_FINDER_VIEWPORT_MASK_BLUR,
        1,
        MIKUPAN_ASPECT_AUTO,
        16.0f / 9.0f,
        1,
        MIKUPAN_NOISE_ORIGINAL
    },
    {
        0,
        1.0f,
        0.08f,
        0.02f,
        0.18f,
        1.0f,
        1.6f,
        0.22f,
        1.0f,
        0.25f,
        0.78f,
        0.75f,
        0.15f,
        0.75f,
        0.02f,
        0.02f,
        0.08f
    },
    {
        0.8f
    },
    2,
    1,
    1.0f,
    0,
    0,
    1,
    MIKUPAN_FLASHLIGHT_STYLE_PS2,
    0,
    0,
    1,
    1,
    0,
    {
        0,
        900.0f,
        520.0f,
        120.0f,
        1100.0f,
        360.0f,
        51.0f
    },
    {
        0,
        1,
        1,
        650.0f,
        -100.0f,
        1000.0f,
        60.0f,
        2.4f,
        2.0f
    },
    {
        -1,
        1,
        {
            1,
            MIKUPAN_FINDER_GYRO_SENSITIVITY_DEFAULT,
            0,
            0,
            MIKUPAN_FINDER_GYRO_TURN_YAW
        }
    },
    "",
    1
};

static int MikuPan_ConfigClampIndex(int value, int count, int fallback)
{
    if (value < 0 || value >= count)
    {
        return fallback;
    }

    return value;
}

static void MikuPan_ConfigurationValidateRenderer(
    MikuPan_ConfigRenderer* renderer)
{
    if (renderer->window.width <= 0)
    {
        renderer->window.width = MIKUPAN_CONFIG_DEFAULT_WINDOW_WIDTH;
    }

    if (renderer->window.height <= 0)
    {
        renderer->window.height = MIKUPAN_CONFIG_DEFAULT_WINDOW_HEIGHT;
    }

    if (renderer->render.width <= 0)
    {
        renderer->render.width = PS2_RESOLUTION_X_INT;
    }

    if (renderer->render.height <= 0)
    {
        renderer->render.height = PS2_RESOLUTION_Y_INT;
    }

    if (renderer->render_mode < MIKUPAN_RENDER_RESOLUTION_FIXED
        || renderer->render_mode > MIKUPAN_RENDER_RESOLUTION_WINDOW_SCALE)
    {
        renderer->render_mode = MIKUPAN_RENDER_RESOLUTION_FIXED;
    }

    renderer->render_scale_percent =
        MikuPan_ClampInt(renderer->render_scale_percent, 25, 200);


    if (renderer->window_mode == MIKUPAN_WINDOW_WINDOWED
        && renderer->is_fullscreen)
    {
        renderer->window_mode = MIKUPAN_WINDOW_BORDERLESS;
    }

    /* Exclusive fullscreen was removed from the options. 
    * Keep accepting the old config value, but migrate it
    * to borderless fullscreen. */
    if (renderer->window_mode == MIKUPAN_WINDOW_FULLSCREEN)
    {
        renderer->window_mode = MIKUPAN_WINDOW_BORDERLESS;
    }

    if (renderer->window_mode != MIKUPAN_WINDOW_WINDOWED
        && renderer->window_mode != MIKUPAN_WINDOW_BORDERLESS)
    {
        renderer->window_mode = MIKUPAN_WINDOW_WINDOWED;
    }

    renderer->is_fullscreen =
        (renderer->window_mode != MIKUPAN_WINDOW_WINDOWED);
    renderer->vsync = renderer->vsync ? 1 : 0;

    if (renderer->lighting_mode < 0 || renderer->lighting_mode > 1)
    {
        renderer->lighting_mode = 0;
    }

    if (renderer->msaa_index < 0
        || renderer->msaa_index >= MIKUPAN_CONFIG_MSAA_COUNT)
    {
        renderer->msaa_index = MIKUPAN_CONFIG_DEFAULT_MSAA_INDEX;
    }

    if (renderer->render_mode == MIKUPAN_RENDER_RESOLUTION_WINDOW_SCALE
        && renderer->render_scale_percent > 100)
    {
        renderer->msaa_index = 0;
    }

    if (renderer->shadow_resolution <= 0)
    {
        renderer->shadow_resolution = 256;
    }

    if (renderer->brightness < 0.0f || renderer->brightness > 2.0f)
    {
        renderer->brightness = 1.0f;
    }

    if (renderer->gamma < 0.1f || renderer->gamma > 2.0f)
    {
        renderer->gamma = 1.0f;
    }

    if (renderer->contrast < 0.0f || renderer->contrast > 2.0f)
    {
        renderer->contrast = 1.0f;
    }

    if (renderer->shadow_depth < 0.0f || renderer->shadow_depth > 2.0f)
    {
        renderer->shadow_depth = 1.0f;
    }

    renderer->hdr_enabled = renderer->hdr_enabled ? 1 : 0;
    renderer->hdr_paper_white =
        MikuPan_ClampFloat(renderer->hdr_paper_white, 80.0f, 400.0f);
    renderer->hdr_peak_luminance =
        MikuPan_ClampFloat(renderer->hdr_peak_luminance, 100.0f, 4000.0f);
    if (renderer->hdr_peak_luminance < renderer->hdr_paper_white)
    {
        renderer->hdr_peak_luminance = renderer->hdr_paper_white;
    }

    /* Older test builds used 1=Linear and 2=Soft. Both now collapse to Soft. */
    renderer->dither_mode = renderer->dither_mode <= 0 ? 0 : 1;
    renderer->noise_mode = MikuPan_ConfigClampIndex(
        renderer->noise_mode, MIKUPAN_NOISE_MODE_COUNT, MIKUPAN_NOISE_ORIGINAL);
    renderer->smooth_2d = renderer->smooth_2d ? 1 : 0;
    renderer->hd_font_textures = renderer->hd_font_textures ? 1 : 0;

    renderer->gpu_debug = renderer->gpu_debug ? 1 : 0;
    renderer->finder_viewport_mask_mode =
        renderer->finder_viewport_mask_mode == MIKUPAN_FINDER_VIEWPORT_MASK_BLACK
            ? MIKUPAN_FINDER_VIEWPORT_MASK_BLACK
            : MIKUPAN_FINDER_VIEWPORT_MASK_BLUR;

    if (renderer->aspect_mode < MIKUPAN_ASPECT_AUTO
        || renderer->aspect_mode > MIKUPAN_ASPECT_CUSTOM)
    {
        renderer->aspect_mode = MIKUPAN_ASPECT_AUTO;
    }

    if (!MikuPan_IsFiniteFloat(renderer->aspect_custom))
    {
        renderer->aspect_custom = 16.0f / 9.0f;
    }
    renderer->aspect_custom =
        MikuPan_ClampFloat(renderer->aspect_custom, 1.0f, 4.0f);
}

static void MikuPan_ConfigurationValidateCrt(MikuPan_ConfigCrt* crt)
{
    crt->enabled = crt->enabled ? 1 : 0;
    crt->strength = MikuPan_ClampFloat(crt->strength, 0.0f, 1.0f);
    crt->curvature = MikuPan_ClampFloat(crt->curvature, 0.0f, 0.30f);
    crt->overscan = MikuPan_ClampFloat(crt->overscan, 0.0f, 0.12f);
    crt->scanline_strength =
        MikuPan_ClampFloat(crt->scanline_strength, 0.0f, 1.0f);
    crt->scanline_scale = MikuPan_ClampFloat(crt->scanline_scale, 0.25f, 3.0f);
    crt->scanline_thickness =
        MikuPan_ClampFloat(crt->scanline_thickness, 0.5f, 4.0f);
    crt->mask_strength = MikuPan_ClampFloat(crt->mask_strength, 0.0f, 1.0f);
    crt->mask_scale = MikuPan_ClampFloat(crt->mask_scale, 0.5f, 4.0f);
    crt->vignette_strength =
        MikuPan_ClampFloat(crt->vignette_strength, 0.0f, 1.0f);
    crt->vignette_size = MikuPan_ClampFloat(crt->vignette_size, 0.25f, 1.25f);
    crt->chroma_offset = MikuPan_ClampFloat(crt->chroma_offset, 0.0f, 3.0f);
    crt->blend_strength = MikuPan_ClampFloat(crt->blend_strength, 0.0f, 1.0f);
    crt->blend_radius = MikuPan_ClampFloat(crt->blend_radius, 0.0f, 3.0f);
    crt->noise_strength = MikuPan_ClampFloat(crt->noise_strength, 0.0f, 0.15f);
    crt->flicker_strength =
        MikuPan_ClampFloat(crt->flicker_strength, 0.0f, 0.10f);
    crt->glow_strength = MikuPan_ClampFloat(crt->glow_strength, 0.0f, 0.50f);
}

static void MikuPan_ConfigurationValidateAudio(MikuPan_ConfigAudio* audio)
{
    audio->master = MikuPan_ClampFloat(audio->master, 0.0f, 1.0f);
}

static void MikuPan_ConfigurationValidateThirdPersonCamera(
    MikuPan_ConfigThirdPersonCamera* tps)
{
    tps->enabled = tps->enabled ? 1 : 0;
    tps->distance = MikuPan_ClampFloat(tps->distance, 100.0f, 2500.0f);
    tps->height = MikuPan_ClampFloat(tps->height, 0.0f, 1400.0f);
    tps->side = MikuPan_ClampFloat(tps->side, -600.0f, 600.0f);
    tps->look_ahead = MikuPan_ClampFloat(tps->look_ahead, 100.0f, 2500.0f);
    tps->interest_height =
        MikuPan_ClampFloat(tps->interest_height, -400.0f, 1200.0f);
    tps->fov_deg = MikuPan_ClampFloat(tps->fov_deg, 20.0f, 90.0f);
}

static void MikuPan_ConfigurationValidateFirstPersonCamera(
    MikuPan_ConfigFirstPersonCamera* fps)
{
    fps->enabled = fps->enabled ? 1 : 0;
    fps->r3_toggle_enabled = fps->r3_toggle_enabled ? 1 : 0;
    fps->auto_run_enabled = fps->auto_run_enabled ? 1 : 0;
    fps->eye_height = MikuPan_ClampFloat(fps->eye_height, 350.0f, 900.0f);
    fps->eye_forward = MikuPan_ClampFloat(fps->eye_forward, -100.0f, 200.0f);
    fps->look_distance =
        MikuPan_ClampFloat(fps->look_distance, 250.0f, 2500.0f);
    fps->fov_deg = MikuPan_ClampFloat(fps->fov_deg, 20.0f, 90.0f);
    fps->stick_yaw_speed_deg =
        MikuPan_ClampFloat(fps->stick_yaw_speed_deg, 0.1f, 8.0f);
    fps->stick_pitch_speed_deg =
        MikuPan_ClampFloat(fps->stick_pitch_speed_deg, 0.1f, 8.0f);
}

static void MikuPan_ConfigurationValidateInput(MikuPan_ConfigInput* input)
{
    input->rumble_enabled = input->rumble_enabled ? 1 : 0;
    input->bindings_saved = input->bindings_saved ? 1 : 0;
    input->action_profile_saved = input->action_profile_saved ? 1 : 0;
    input->action_profile_enabled = input->action_profile_enabled ? 1 : 0;
    input->action_profile_subjective_move =
        input->action_profile_subjective_move ? 1 : 0;
    input->action_profile_dpad_subjective_move =
        input->action_profile_dpad_subjective_move ? 1 : 0;
    input->action_profile_stick_subjective_move =
        input->action_profile_stick_subjective_move ? 1 : 0;
    input->movement_style_override_enabled =
        input->movement_style_override_enabled ? 1 : 0;
    input->action_profile_finder_reverse_y =
        input->action_profile_finder_reverse_y ? 1 : 0;
    input->action_profile_finder_swap_sticks =
        input->action_profile_finder_swap_sticks ? 1 : 0;
    input->finder_dpad_film_swap_enabled =
        input->finder_dpad_film_swap_enabled ? 1 : 0;
    input->mirror_stone_hud_enabled =
        input->mirror_stone_hud_enabled ? 1 : 0;
    input->improved_movement_collisions_enabled =
        input->improved_movement_collisions_enabled ? 1 : 0;
    input->finder_mouse_enabled = input->finder_mouse_enabled ? 1 : 0;
    input->special_bindings_saved = input->special_bindings_saved ? 1 : 0;
    input->special_bindings_count =
        MikuPan_ClampInt(input->special_bindings_count, 0, 6);
    input->camera_activation_mode =
        MikuPan_ClampInt(input->camera_activation_mode, 0, 1);

    for (int i = 0; i < 6; i++)
    {
        input->special_bind_kind[i] =
            MikuPan_ClampInt(input->special_bind_kind[i], 0, 3);
    }

    if (input->finder_mouse_sensitivity < 0.0f)
    {
        input->finder_mouse_sensitivity = 0.0f;
    }

    input->finder_gyro.enabled = input->finder_gyro.enabled ? 1 : 0;
    /* Written so a NaN from a hand-edited file lands on the floor too. */
    if (!(input->finder_gyro.sensitivity >= MIKUPAN_FINDER_GYRO_SENSITIVITY_MIN))
    {
        input->finder_gyro.sensitivity = MIKUPAN_FINDER_GYRO_SENSITIVITY_MIN;
    }
    else if (input->finder_gyro.sensitivity > MIKUPAN_FINDER_GYRO_SENSITIVITY_MAX)
    {
        input->finder_gyro.sensitivity = MIKUPAN_FINDER_GYRO_SENSITIVITY_MAX;
    }
    input->finder_gyro.invert_x = input->finder_gyro.invert_x ? 1 : 0;
    input->finder_gyro.invert_y = input->finder_gyro.invert_y ? 1 : 0;
    if (input->finder_gyro.turn_axis != MIKUPAN_FINDER_GYRO_TURN_ROLL)
    {
        input->finder_gyro.turn_axis = MIKUPAN_FINDER_GYRO_TURN_YAW;
    }
}

void MikuPan_ConfigurationValidate(void)
{
    MikuPan_ConfigurationValidateRenderer(&mikupan_configuration.renderer);
    MikuPan_ConfigurationValidateCrt(&mikupan_configuration.crt);
    MikuPan_ConfigurationValidateAudio(&mikupan_configuration.audio);
    MikuPan_ConfigurationValidateThirdPersonCamera(
        &mikupan_configuration.third_person_camera);
    MikuPan_ConfigurationValidateFirstPersonCamera(
        &mikupan_configuration.first_person_camera);
    MikuPan_ConfigurationValidateInput(&mikupan_configuration.input);

    mikupan_configuration.selected_theme =
        MikuPan_ConfigClampIndex(mikupan_configuration.selected_theme,
                                 MIKUPAN_CONFIG_THEME_COUNT, 0);
    mikupan_configuration.selected_font =
        MikuPan_ConfigClampIndex(mikupan_configuration.selected_font,
                                 MIKUPAN_CONFIG_FONT_COUNT, 1);
    mikupan_configuration.font_scale =
        MikuPan_ClampFloat(mikupan_configuration.font_scale, 0.5f, 3.0f);
    mikupan_configuration.show_fps = mikupan_configuration.show_fps ? 1 : 0;
    mikupan_configuration.minimap_enabled =
        mikupan_configuration.minimap_enabled ? 1 : 0;
    mikupan_configuration.cursor_auto_hide_enabled =
        mikupan_configuration.cursor_auto_hide_enabled ? 1 : 0;
    mikupan_configuration.album_photo_png_export_enabled =
        mikupan_configuration.album_photo_png_export_enabled ? 1 : 0;
    if (mikupan_configuration.flashlight_style < MIKUPAN_FLASHLIGHT_STYLE_PS2
        || mikupan_configuration.flashlight_style > MIKUPAN_FLASHLIGHT_STYLE_OFF)
    {
        mikupan_configuration.flashlight_style = MIKUPAN_FLASHLIGHT_STYLE_PS2;
    }
    mikupan_configuration.number_door_fix_localization =
        mikupan_configuration.number_door_fix_localization ? 1 : 0;
    mikupan_configuration.keep_finder_raised_for_apparitions =
        mikupan_configuration.keep_finder_raised_for_apparitions ? 1 : 0;
    mikupan_configuration.title_room_background =
        mikupan_configuration.title_room_background ? 1 : 0;
    mikupan_configuration.title_dither =
        mikupan_configuration.title_dither ? 1 : 0;
    mikupan_configuration.text_mods_enabled =
        mikupan_configuration.text_mods_enabled ? 1 : 0;
    mikupan_configuration.undub_enabled =
        mikupan_configuration.undub_enabled ? 1 : 0;
}

MIKUPAN_NAMESPACE_END
