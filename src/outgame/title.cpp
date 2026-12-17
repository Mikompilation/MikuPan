#include "mikupan/mikupan_region.h"
#include "common.h"
#include "title.h"

#include "btl_mode/btl_menu.h"
MIKUPAN_NAMESPACE_BEGIN
#include "data/load_door_num.h"
#include "data/load_furn_num.h"
#include "data/room_name.h"
MIKUPAN_NAMESPACE_END
#include "ee/kernel.h"
#include "enums.h"
#include "graphics/graph2d/effect.h"
#include "graphics/graph2d/effect_scr.h"
#include "graphics/graph2d/effect_obj.h"
#include "graphics/graph2d/effect_sub2.h"
#include "graphics/graph2d/g2d_debug.h"
#include "graphics/graph2d/message.h"
#include "graphics/graph2d/tim2.h"
#include "graphics/graph3d/libsg.h"
#include "graphics/graph3d/gra3d.h"
#include "graphics/graph3d/load3d.h"
#include "graphics/graph3d/sgcam.h"
#include "graphics/graph3d/sgdma.h"
#include "graphics/graph3d/sglib.h"
#include "graphics/motion/accessory.h"
#include "graphics/motion/mdlwork.h"
#include "graphics/motion/mime.h"
#include "graphics/mov/movie.h"
#include "graphics/scene/fod.h"
#include "ingame/ig_glob.h"
#include "ingame/map/door_ctl.h"
#include "ingame/map/furn_ctl.h"
#include "ingame/map/furn_eff.h"
#include "ingame/map/furn_spe/furn_spe.h"
#include "ingame/map/map_ctrl.h"
#include "ingame/menu/ig_album.h"
#include "ingame/menu/ig_camra.h"
#include "ingame/menu/ig_glst.h"
#include "ingame/menu/ig_menu.h"
#include "ingame/menu/item.h"
#include "main/gamemain.h"
#include "main/glob.h"
#include "mc/mc_at.h"
#include "mc/mc_main.h"
#include "memory_album.h"
#include "mikupan/gameplay/mikupan_title_scene.h"
#include "mikupan/mikupan_config.h"
#include "mikupan/debug/mikupan_logging_c.h"
#include "mikupan/mikupan_i18n.h"
#include "mikupan/mikupan_memory.h"
#include "mikupan/mikupan_rng.h"
#include "mikupan/rendering/mikupan_renderer.h"
#include "os/eeiop/adpcm/ea_cmd.h"
#include "os/eeiop/adpcm/ea_ctrl.h"
#include "os/eeiop/adpcm/ea_dat.h"
#include "os/eeiop/cdvd/eecdvd.h"
#include "os/eeiop/eese.h"
#include "outgame.h"
MIKUPAN_NAMESPACE_BEGIN

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
MIKUPAN_NAMESPACE_END
#include "cimgui.h"
#include "mikupan/mikupan_utils.h"
#include "mikupan/ui/mikupan_ui.h"
#include "mikupan/ui/mikupan_ui_theme.h"
#include "mikupan/ui/mikupan_rml_mode_select.h"
#include "mikupan/ui/mikupan_rml_options.h"
#include "mikupan/ui/mikupan_rml_save_load.h"
#include "mikupan/ui/mikupan_rml_save_point.h"
#include "mikupan/ui/mikupan_rml_title.h"
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
MIKUPAN_NAMESPACE_BEGIN



int opening_movie_type = 0;
TITLE_WRK title_wrk = {0};
TTL_DSP_WRK ttl_dsp;
OUT_DITHER_STR out_dither = {0};
extern FOD_EFF_PARAM eff_param;

static int exit_prompt_open = 0;
static int exit_prompt_sel = 1;

/* Set while the settings were opened from the original title's "Game Start /
 * Option" page, so closing them returns to that page. */
static int settings_from_mode_sel = 0;

#define PI 3.1415927f
#define DEG2RAD(x) ((float)(x)*PI/180.0f)

static int TitleDebugSelectionMenuActive(void)
{
    return ttl_dsp.mode == 0 &&
        (title_wrk.mode == TITLE_TITLE_SEL || title_wrk.mode == TITLE_MODE_SEL);
}

static int TitleRmlScreenActive(void)
{
    return MikuPan_TitleUseRoomBackground() != 0
           && MikuPan_RmlTitleIsAvailable() != 0;
}

static int TitleRmlMenuCommandSelection(int command)
{
    switch (command)
    {
    case MIKUPAN_RML_TITLE_COMMAND_NEW_GAME:
        return 0;
    case MIKUPAN_RML_TITLE_COMMAND_LOAD_GAME:
        return 1;
    case MIKUPAN_RML_TITLE_COMMAND_ALBUM:
        return 2;
    case MIKUPAN_RML_TITLE_COMMAND_SETTINGS:
        return 3;
    case MIKUPAN_RML_TITLE_COMMAND_EXIT_GAME:
        return 4;
    default:
        return -1;
    }
}

static int TitleRmlVisualSelectionToTitleSelection(int selection)
{
    switch (selection)
    {
    case TITLE_INIT:
        return 0;
    case TITLE_WAIT:
        return 1;
    case TITLE_TITLE:
        return 2;
    default:
        return -1;
    }
}

static int TitleRmlCommandConfirmsOriginalMenuItem(int command)
{
    return command == MIKUPAN_RML_TITLE_COMMAND_NEW_GAME
           || command == MIKUPAN_RML_TITLE_COMMAND_LOAD_GAME
           || command == MIKUPAN_RML_TITLE_COMMAND_ALBUM;
}

/* Both title screens open the RmlUi settings. The title screen can be switched
 * from there, so "selection" is the entry to return to on the RmlUi title. */
static void TitleOpenSettingsMode(int selection)
{
    MikuPan_RmlTitleNotifySettingsOpened(selection);
    ModeSlctInit(3, 5);
    title_wrk.mode = TITLE_TITLE_SEL_BGMREQ;
    OutGameModeChange(OUTGAME_MODE_MODESEL);
    EAdpcmFadeOut(60);
}

static int TitleConfirmSettingsOrExit(int rml_title)
{
    if (rml_title == 0)
    {
        return 0;
    }

    if (title_wrk.csr == 3)
    {
        settings_from_mode_sel = 0;
        TitleOpenSettingsMode(title_wrk.csr);
        SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
        return 1;
    }

    if (title_wrk.csr == 4)
    {
        exit_prompt_open = 1;
        exit_prompt_sel = 1;
        SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
        return 1;
    }

    return 0;
}

#include "data/title_sprt.h" // data 342c90 */ SPRT_DAT title_sprt[11];
#include "data/font_sprt.h" // data 342df0 */ SPRT_DAT font_sprt[20];
#ifdef BUILD_EU_VERSION
#include "data/logotex.h" // static SPRT_DAT logotex[];
#endif

#ifdef BUILD_EU_VERSION
static TITLE_SYS title_sys;
#endif

#ifdef BUILD_EU_VERSION
#define SPRITE_ADDRESS 0xa30000
#define TIM2_ADDRESS 0x1e30000
#define MC_WORK_ADDRESS 0x420000

#define SPRITE_ADDR_1 0x0c80000
#define SPRITE_ADDR_2 0x1d10000
#define SPRITE_ADDR_3 0x1d23680
#define SPRITE_ADDR_4 0x1d54030

#define ALBUM_DESIGN_SIDE_0_ADDRESS 0x1d83000
#define ALBUM_DESIGN_SIDE_1_ADDRESS 0x1dc3470
#else
#define SPRITE_ADDRESS 0xa30000
#define TIM2_ADDRESS 0x1e30000
#define MC_WORK_ADDRESS 0x420000

#define SPRITE_ADDR_1 0x0c80000
#define SPRITE_ADDR_2 0x1d15600
#define SPRITE_ADDR_3 0x1d28c80
#define SPRITE_ADDR_4 0x1d59630

#define ALBUM_DESIGN_SIDE_0_ADDRESS 0x1d88100
#define ALBUM_DESIGN_SIDE_1_ADDRESS 0x1dc8570
#endif

#ifdef BUILD_EU_VERSION

void ChangeTVMode(int mode)
{
    mode = 1;

    if (sys_wrk.pal_disp_mode == mode)
    {
        return;
    }
    sys_wrk.pal_disp_mode = mode;

    if (mode == 0)
    {
        g_db.disp[1].display.DX = 0x290;
        g_db.disp[1].display.DY = 0x68;
        g_db.disp[0].display.DX = 0x290;
        g_db.disp[0].display.DY = 0x68;

        mc_language = mc_language & 0x7f;
    }
    else
    {
        g_db.disp[1].display.DX = 0x27c;
        g_db.disp[1].display.DY = 0x32;
        g_db.disp[0].display.DX = 0x27c;
        g_db.disp[0].display.DY = 0x32;

        mc_language |= 0x80;
    }

    vfunc();

    clearGsMem(0, 0, 0, 640, 448);
    sceGsSyncPath(0, 0);

    vfunc();

    clearGsMem(0, 0, 0, 640, 448);
    sceGsSyncPath(0, 0);

    vfunc();
    vfunc();

    sceGsResetPath();
    sceDmaReset(1);
    sceGsResetGraph(0, SCE_GS_INTERLACE, mode == 0 ? SCE_GS_PAL: SCE_GS_NTSC, SCE_GS_FRAME);

    vfunc();
    vfunc();

    ttl_dsp.no_disp = 0xf;
}
#endif

static void TitleDrawClassicBackground(int use_alpha, u_char alpha)
{
    int i;
    DISP_SPRT ds;

    if (TitleDebugSelectionMenuActive() != 0)
    {
        return;
    }

    if (MikuPan_TitleUseRoomBackground() != 0)
    {
        return;
    }

    for (i = 0; i < 11; i++)
    {
        CopySprDToSpr(&ds, &title_sprt[i]);

        if (use_alpha != 0)
        {
            ds.alpha = alpha;
        }

        DispSprD(&ds);
    }
}

static ImU32 TitleImGuiColor(u_char r, u_char g, u_char b, u_char a)
{
    return ((ImU32)a << 24) | ((ImU32)b << 16) | ((ImU32)g << 8) | r;
}

static float TitleTextWidth(ImFont *font, float font_size, const char *text)
{
    ImVec2 size = ImFont_CalcTextSizeA(
        font, font_size, 100000.0f, 0.0f, text, NULL, NULL);

    return size.x;
}

static float TitleFontSizeForWidth(ImFont *font, const char *text,
                                   float target_width)
{
    float base_size = 100.0f;
    float base_width = TitleTextWidth(font, base_size, text);

    if (base_width <= 0.0f)
    {
        return base_size;
    }

    return base_size * (target_width / base_width);
}

static ImVec2 TitleCenteredTextPos(ImGuiIO *io, ImFont *font, float font_size,
                                   const char *text, float center_y)
{
    ImVec2 size = ImFont_CalcTextSizeA(
        font, font_size, 100000.0f, 0.0f, text, NULL, NULL);

    return ImVec2{
        io->DisplaySize.x * 0.5f - size.x * 0.5f,
        center_y - size.y * 0.5f,
    };
}

static void TitleDrawText(ImDrawList *draw_list, ImFont *font, float font_size,
                          ImVec2 pos, ImU32 color, const char *text,
                          const ImVec4 *clip_rect)
{
    ImDrawList_AddText_FontPtr(
        draw_list, font, font_size, pos, color, text, NULL, 0.0f, clip_rect);
}

static void TitleDrawTextOutline(ImDrawList *draw_list, ImFont *font,
                                 float font_size, ImVec2 pos,
                                 const char *text, float radius,
                                 ImU32 shadow, ImU32 outline)
{
    TitleDrawText(
        draw_list, font, font_size,
        ImVec2{pos.x + radius * 1.4f, pos.y + radius * 1.8f},
        shadow, text, NULL);

    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x - radius, pos.y}, outline, text, NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x + radius, pos.y}, outline, text, NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x, pos.y - radius}, outline, text, NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x, pos.y + radius}, outline, text, NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x - radius, pos.y - radius}, outline, text,
                  NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x + radius, pos.y - radius}, outline, text,
                  NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x - radius, pos.y + radius}, outline, text,
                  NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x + radius, pos.y + radius}, outline, text,
                  NULL);
}

static void TitleDrawBlockLogoLine(ImDrawList *draw_list, ImFont *font,
                                   float font_size, ImVec2 pos,
                                   const char *text, float display_scale)
{
    ImVec2 text_size = ImFont_CalcTextSizeA(
        font, font_size, 100000.0f, 0.0f, text, NULL, NULL);
    float outline_radius = 4.0f * display_scale;
    ImVec4 upper_clip = {
        pos.x - 24.0f * display_scale,
        pos.y - 8.0f * display_scale,
        pos.x + text_size.x + 24.0f * display_scale,
        pos.y + text_size.y * 0.48f,
    };
    ImVec4 middle_clip = {
        pos.x - 24.0f * display_scale,
        pos.y + text_size.y * 0.42f,
        pos.x + text_size.x + 24.0f * display_scale,
        pos.y + text_size.y * 0.78f,
    };
    ImVec4 lower_clip = {
        pos.x - 24.0f * display_scale,
        pos.y + text_size.y * 0.72f,
        pos.x + text_size.x + 24.0f * display_scale,
        pos.y + text_size.y + 8.0f * display_scale,
    };

    TitleDrawTextOutline(
        draw_list, font, font_size, pos, text, outline_radius,
        TitleImGuiColor(4, 0, 8, 210),
        TitleImGuiColor(84, 16, 14, 235));
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x + 2.0f * display_scale, pos.y},
                  TitleImGuiColor(65, 13, 22, 245), text, NULL);
    TitleDrawText(draw_list, font, font_size, pos,
                  TitleImGuiColor(155, 42, 34, 248), text, NULL);
    TitleDrawText(draw_list, font, font_size, pos,
                  TitleImGuiColor(218, 105, 70, 230), text, &upper_clip);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x, pos.y - 1.0f * display_scale},
                  TitleImGuiColor(245, 232, 209, 245), text, &middle_clip);
    TitleDrawText(draw_list, font, font_size, pos,
                  TitleImGuiColor(116, 24, 29, 245), text, &lower_clip);
}

static void TitleDrawSerifSubtitle(ImDrawList *draw_list, ImFont *font,
                                   const char *text, float target_width,
                                   float center_y, float display_scale)
{
    float font_size = TitleFontSizeForWidth(font, text, target_width);
    ImGuiIO *io = igGetIO_Nil();
    ImVec2 pos = TitleCenteredTextPos(io, font, font_size, text, center_y);
    float radius = 2.0f * display_scale;

    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x + radius, pos.y + radius},
                  TitleImGuiColor(0, 0, 0, 190), text, NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x - radius, pos.y},
                  TitleImGuiColor(75, 19, 26, 220), text, NULL);
    TitleDrawText(draw_list, font, font_size,
                  ImVec2{pos.x + radius, pos.y},
                  TitleImGuiColor(75, 19, 26, 220), text, NULL);
    TitleDrawText(draw_list, font, font_size, pos,
                  TitleImGuiColor(222, 198, 184, 245), text, NULL);
}

static void TitleDrawGameTitle(void)
{
    const char *top_text = "FATAL";
    const char *bottom_text = "FRAME";
    const char *story_text = "BASED ON A TRUE STORY.";
    ImGuiIO *io = igGetIO_Nil();
    ImDrawList *draw_list = igGetBackgroundDrawList_Nil();
    ImFont *block_font = MikuPan_GetTitleBlockFont();
    float display_scale = MikuPan_UiThemeGetDisplayScale();
    float target_width;
    float block_size;
    ImVec2 top_pos;
    ImVec2 bottom_pos;

    if (MikuPan_TitleUseRoomBackground() == 0 || TitleRmlScreenActive() != 0)
    {
        return;
    }

    if (block_font == NULL)
    {
        block_font = igGetFont();
    }

    if (block_font == NULL || draw_list == NULL)
    {
        return;
    }

    if (display_scale <= 0.0f)
    {
        display_scale = 1.0f;
    }

    target_width = io->DisplaySize.x * 0.50f;
    block_size = TitleFontSizeForWidth(block_font, top_text, target_width);
    top_pos = TitleCenteredTextPos(
        io, block_font, block_size, top_text, io->DisplaySize.y * 0.26f);
    bottom_pos = TitleCenteredTextPos(
        io, block_font, block_size, bottom_text, io->DisplaySize.y * 0.43f);

    TitleDrawBlockLogoLine(
        draw_list, block_font, block_size, top_pos, top_text, display_scale);
    TitleDrawBlockLogoLine(
        draw_list, block_font, block_size, bottom_pos, bottom_text,
        display_scale);
    TitleDrawSerifSubtitle(
        draw_list, block_font, story_text, io->DisplaySize.x * 0.44f,
        io->DisplaySize.y * 0.59f, display_scale);
}

void TitleCtrl()
{
	static u_int mc_pnum1;
	static u_int mc_pnum2;
	static u_int mc_atyp1;
	static u_int mc_atyp2;
	static u_int mc_slot1;
	static u_int mc_slot2;
	static u_int mc_file1;
	static u_int mc_file2;
	static int title_cnt;

    switch(title_wrk.mode)
    {
    case TITLE_INIT:
        MikuPan_TitleResetSceneColourState();
        ttl_dsp = {};
        exit_prompt_open = 0;

#ifdef BUILD_EU_VERSION
        title_wrk.load_id = LoadReqLanguage(TITLE_E_PK2, SPRITE_ADDRESS);
#else
        title_wrk.load_id = LoadReq(TITLE_PK2, SPRITE_ADDRESS);
#endif
        if (mikupan_configuration.title_room_background != 0)
        {
            MikuPan_TitleBackgroundBeginRoomLoad();
        }

        InitOutDither();
        MakeOutDither();

        title_wrk.mode = TITLE_WAIT;
    break;

    case TITLE_WAIT:
        if (IsLoadEnd(title_wrk.load_id) == 0)
        {
            break;
        }

        if (MikuPan_TitleUseRoomBackground() != 0 && MikuPan_TitleBackgroundRoomReady() == 0)
        {
            break;
        }

        SeStopAll();

        title_wrk.csr = 0;
        ttl_dsp.timer = 0;
        title_wrk.mode = TITLE_TITLE_WAIT;
        title_cnt = 0;
    case TITLE_TITLE_WAIT:
        title_wrk.mode = TITLE_TITLE_WAIT2;

        EAdpcmFadeOut(0x3c);
    case TITLE_TITLE_WAIT2:
        MikuPan_TitleBackgroundDrawRoom();
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDRESS));

        TitleWaitMode();
        DispOutDither();
        MikuPan_TitleBackgroundDebugUi();

        if (IsEndAdpcmFadeOut() != 0)
        {
            MikuPan_TitleAudioPlayBgm(0);

            title_wrk.mode = TITLE_TITLE;
            ttl_dsp.timer = 0;
        }
    break;
    case TITLE_TITLE:
        /* Freeze the attract-mode timeout while the exit prompt is up. */
        if (!exit_prompt_open)
        {
            title_cnt++;
        }

        MikuPan_TitleBackgroundDrawRoom();
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDRESS));
        TitleWaitMode();
        DispOutDither();
        MikuPan_TitleBackgroundDebugUi();
        if (title_cnt >= 60*46 && title_wrk.mode != TITLE_TITLE_SEL_INIT)
        {
            title_wrk.mode = TITLE_MOVIE_STEP1;
            EAdpcmFadeOut(0x3c);
        }
    break;
    case TITLE_MOVIE_STEP1:
        if (IsEndAdpcmFadeOut() != 0)
        {
            title_cnt = 60*3;
            title_wrk.mode = TITLE_MOVIE_STEP2;
        }
    break;
    case TITLE_MOVIE_STEP2:
        if (title_cnt != 0)
        {
            if (--title_cnt != 0)
            {
                break;
            }
        }

        if (opening_movie_type != 0)
        {
            if (MoviePlay(SCENE_NO_9_20_0))
            {
                break;
            }
        }
        else
        {
            if (MoviePlay(SCENE_NO_9_10_0))
            {
                break;
            }
        }

        opening_movie_type = opening_movie_type == 0;
        title_wrk.mode = TITLE_INIT;
    break;
    case TITLE_INIT_FROM_IN_BGMREQ:
        if (IsEndAdpcmFadeOut() != 0)
        {
            MikuPan_TitleAudioPlayBgm(0);

            title_wrk.mode = TITLE_INIT_FROM_IN;
        }
    break;
    case TITLE_INIT_FROM_IN:
        MikuPan_TitleResetSceneColourState();
#ifdef BUILD_EU_VERSION
        title_wrk.load_id = LoadReqLanguage(TITLE_E_PK2, SPRITE_ADDRESS);
#else
        title_wrk.load_id = LoadReq(TITLE_PK2, SPRITE_ADDRESS);
#endif
        /* Kick off on the configured setting, not MikuPan_TitleUseRoomBackground(): the
         * latter reads 0 after a prior watchdog give-up, which would stop us from
         * ever retrying the room background. MikuPan_TitleBackgroundBeginRoomLoad clears the flag. */
        if (mikupan_configuration.title_room_background != 0)
        {
            MikuPan_TitleBackgroundBeginRoomLoad();
        }

        title_wrk.mode = TITLE_WAIT_FROM_IN;
    break;
    case TITLE_WAIT_FROM_IN:
        if (IsLoadEnd(title_wrk.load_id) == 0)
        {
            break;
        }

        if (MikuPan_TitleUseRoomBackground() != 0 && MikuPan_TitleBackgroundRoomReady() == 0)
        {
            break;
        }

        SeStopAll();

        {
            int restored_selection = MikuPan_RmlTitleConsumeSettingsReturnSelection();
            int from_mode_sel = settings_from_mode_sel;
            settings_from_mode_sel = 0;

            if (restored_selection >= 0 && TitleRmlScreenActive() != 0)
            {
                title_wrk.csr = restored_selection;
                title_wrk.mode = TITLE_TITLE_SEL;
                break;
            }

            if (restored_selection >= 0 && from_mode_sel != 0)
            {
                title_wrk.csr = 1;
                title_wrk.mode = TITLE_MODE_SEL;
                break;
            }
        }

        title_wrk.csr = 0;
        title_wrk.mode = TITLE_TITLE_SEL;
    case TITLE_TITLE_SEL_BGMREQ:
        if (IsEndAdpcmFadeOut() != 0)
        {
            MikuPan_TitleAudioPlayBgm(0);

            title_wrk.mode = TITLE_TITLE_SEL_INIT;
        }
    break;
    case TITLE_TITLE_SEL_INIT:
        title_wrk.csr = TitleRmlScreenActive() != 0 ? 0 : 1;
        title_wrk.mode = TITLE_TITLE_SEL;
    case TITLE_TITLE_SEL:
        if (L1_PRESSED() >= 1 && R1_PRESSED()  >= 1)
        {
            ttl_dsp.mode = 0;
        }

        if (ttl_dsp.mode != 0)
        {
            MikuPan_TitleBackgroundDrawRoom();
        }

        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDRESS));

        if (ttl_dsp.mode != 0)
        {
            TitleStartSlctYW(0, 0x80);
        }
        else
        {
            SetFTIM2File(FontTextAddress);
            TitleStartSlct();
        }

        DispOutDither();
        MikuPan_TitleBackgroundDebugUi();
    break;
    case TITLE_LOAD_PRE:
        if (IsLoadEnd(title_wrk.load_id) != 0)
        {
            sys_wrk.load = 1;
            title_wrk.mode = TITLE_MEMCA_LOAD_WAIT;
            title_wrk.sub_mode = 0;
        }
    break;
    case TITLE_MEMCA_LOAD_WAIT:
        if (IsEndAdpcmFadeOut() != 0)
        {
            EAdpcmCmdPlay(0, 1, AB018_STR, 0, GetAdpcmVol(AB018_STR), 0x280, 0xfff, 0);

            title_wrk.mode = TITLE_MEMCA_LOAD;
        }
    break;
    case TITLE_MEMCA_LOAD:
    {
        int load_result = 0;

        if (title_wrk.sub_mode == 0)
        {
            MikuPan_RmlSaveLoadOpenLoad();
            if (MikuPan_RmlSaveLoadIsOpen() != 0)
            {
                title_wrk.sub_mode = 8;
            }
            else
            {
                mcInit(1, (u_int *)MikuPan_GetHostPointer(MC_WORK_ADDRESS), 0);
                title_wrk.sub_mode = 7;
            }
        }

        if (title_wrk.sub_mode == 8)
        {
            BgFusumaYW(0x606060, 0.0f, 128.0f, 0x7d000);
            DispOutDither();

            switch (MikuPan_RmlSaveLoadConsumeResult())
            {
            case MIKUPAN_RML_SAVE_LOAD_RESULT_LOADED:
                load_result = 1;
                break;
            case MIKUPAN_RML_SAVE_LOAD_RESULT_CANCELLED:
                load_result = 2;
                break;
            default:
                break;
            }
        }
        else
        {
            SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_4));
            SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_2));
            SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_3));
            load_result = McAtLoadChk(1);
        }

        switch (load_result)
        {
        case TITLE_WAIT:
            ingame_wrk.stts &= (0x80 | 0x40 | 0x10 | 0x8 | 0x4 | 0x2 | 0x1);
            InitialDmaBuffer();

            if (ingame_wrk.clear_count != 0)
            {
                ModeSlctInit(0, 0);
                OutGameModeChange(OUTGAME_MODE_MODESEL);
            }
            else
            {
                EAdpcmFadeOut(0x3c);
                LoadGameInit();
                ingame_wrk.game = 0;
                GameModeChange(GMC_OUT_MENU_IN);
            }
            break;
        case TITLE_TITLE:
            EAdpcmFadeOut(0x3c);
            title_wrk.mode = TITLE_TITLE_SEL_BGMREQ;
            ingame_wrk.stts &= (0x80 | 0x40 | 0x10 | 0x8 | 0x4 | 0x2 | 0x1);
            InitialDmaBuffer();
            break;
        default:
            break;
        }
    }
    break;
    case TITLE_MODE_SEL_BGMREQ:
        if (IsEndAdpcmFadeOut() != 0)
        {
            MikuPan_TitleAudioPlayBgm(0);

            title_wrk.mode = TITLE_MODE_SEL;
        }
    break;
    case TITLE_MODE_SEL:
        if (ttl_dsp.mode != 0)
        {
            MikuPan_TitleBackgroundDrawRoom();
        }

        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDRESS));

        if (ttl_dsp.mode != 0)
        {
            TitleSelectModeYW(0, 0x80);
        }
        else
        {
            SetFTIM2File(FontTextAddress);
            TitleSelectMode();
        }

        DispOutDither();
        MikuPan_TitleBackgroundDebugUi();
    break;
    case TITLE_DIFF_SEL:
        MikuPan_TitleBackgroundDrawRoom();
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDRESS));
        TitleSelectDifficultyYW();
        MikuPan_TitleBackgroundDebugUi();
    break;
    case TITLE_ALBM_LOAD_PRE:
        if (IsLoadEnd(title_wrk.load_id) != 0)
        {
            sys_wrk.load = 1;

            mc_pnum2 = mc_pnum1 = 0xff;
            mc_atyp2 = mc_atyp1 = 0xff;
            mc_slot2 = mc_slot1 = 0xff;
            mc_file2 = mc_file1 = 0xff;

            mcInit(5, (u_int *)MikuPan_GetHostPointer(MC_WORK_ADDRESS), 0);

            title_wrk.mode = TITLE_ALBM_LOAD0;
        }
    break;
    case TITLE_ALBM_LOAD0:
        if (IsEndAdpcmFadeOut() != 0)
        {
            EAdpcmCmdPlay(0, 1, AB018_STR, 0, GetAdpcmVol(AB018_STR), 0x280, 0xfff, 0);

            title_wrk.mode = TITLE_ALBM_LOAD1;
        }
    break;
    case TITLE_ALBM_LOAD1:
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_4));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_2));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_3));

        switch (McAtLoadChk(2))
        {
        case 0: break;
        case TITLE_WAIT:
            album_save_dat[0] = mc_album_save;
            mc_pnum1 = mc_photo_num;
            mc_atyp1 = mc_album_type;
            mc_slot1 = mc_ctrl.port + 1;
            mc_file1 = mc_ctrl.sel_file + 1;

            memcpy((void *)MikuPan_GetHostPointer(0xE80000), (void *)MikuPan_GetHostPointer(0x5a0000), 0x180000);

            mcInit(6, (u_int *)MikuPan_GetHostPointer(MC_WORK_ADDRESS), 0);

            title_wrk.mode = TITLE_ALBM_LOAD2;
            break;
        case 3: info_log("ここに来るわけがない！ (code shouldnt have reached here!)"); break;
        case TITLE_TITLE:
            EAdpcmFadeOut(0x3c);

            title_wrk.mode = TITLE_TITLE_SEL_BGMREQ;
            break;
        }
    break;
    case TITLE_ALBM_LOAD2:
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_2));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_3));

        switch (McAtLoadChk(2))
        {
        case TITLE_INIT:
            // do nothing ...
        break;
        case TITLE_WAIT:
            album_save_dat[1] = mc_album_save;

            mc_pnum2 = mc_photo_num;
            mc_atyp2 = mc_album_type;
            mc_slot2 = mc_ctrl.port + 1;
            mc_file2 = mc_ctrl.sel_file + 1;
            memcpy((void *)MikuPan_GetHostPointer(0x1000000), (void *)MikuPan_GetHostPointer(0x5a0000), 0x180000);

            MemAlbmInit(1, mc_pnum1, mc_pnum2, mc_atyp1, mc_atyp2, mc_slot1, mc_slot2, mc_file1, mc_file2 & 0xff);

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_FSM_E_PK2, SPRITE_ADDR_1);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_E_PK2, SPRITE_ADDR_2);
#else
                title_wrk.load_id = LoadReq(PL_ALBM_FSM_PK2, SPRITE_ADDR_1);
                title_wrk.load_id = LoadReq(PL_ALBM_PK2, SPRITE_ADDR_2);
#endif

            title_wrk.load_id = AlbmDesignLoad(0, mc_atyp1);
            title_wrk.load_id = AlbmDesignLoad(1, mc_atyp2);

            title_wrk.mode = TITLE_ALBM_MAIN_PRE;
        break;
        case TITLE_TITLE_WAIT:
            mc_pnum2 = 0;
            mc_atyp2 = 5;
            mc_slot2 = 0;
            mc_file2 = 0;

            memcpy((void *)MikuPan_GetHostPointer(0x1000000), (void *)MikuPan_GetHostPointer(0x5a0000), 0x180000);

            MemAlbmInit(1, mc_pnum1, mc_pnum2, mc_atyp1, mc_atyp2, mc_slot1, mc_slot2, mc_file1, mc_file2 & 0xff);
            NewAlbumInit(1);

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_FSM_E_PK2, SPRITE_ADDR_1);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_E_PK2, SPRITE_ADDR_2);
#else
                title_wrk.load_id = LoadReq(PL_ALBM_FSM_PK2, SPRITE_ADDR_1);
                title_wrk.load_id = LoadReq(PL_ALBM_PK2, SPRITE_ADDR_2);
#endif

            title_wrk.load_id = AlbmDesignLoad(0, mc_atyp1);
            title_wrk.load_id = AlbmDesignLoad(1, mc_atyp2);

            title_wrk.mode = TITLE_ALBM_MAIN_PRE;
        break;
        case TITLE_TITLE:
            EAdpcmFadeOut(0x3c);

            title_wrk.mode = TITLE_TITLE_SEL_BGMREQ;
        break;
        }
    break;
    case TITLE_ALBM_MAIN_PRE:
        if (IsLoadEnd(title_wrk.load_id) != 0)
        {
            title_wrk.mode = TITLE_ALBM_MAIN;
        }
    break;
    case TITLE_ALBM_MAIN:
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_1));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_2));

        switch(SweetMemories(1, 0x80))
        {
        case 0: break;
        case TITLE_WAIT:
            memcpy((void *)MikuPan_GetHostPointer(0x5a0000), (void *)MikuPan_GetHostPointer(0xe80000), 0x180000);

            mcInit(2, (u_int *)MikuPan_GetHostAddress(MC_WORK_ADDRESS), 0);

            title_wrk.load_side = 0;

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_SAVE_E_PK2, SPRITE_ADDR_3);
#else
                title_wrk.load_id = LoadReq(PL_PSVP_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReq(PL_SAVE_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReq(PL_ALBM_SAVE_PK2, SPRITE_ADDR_3);
#endif

            title_wrk.mode = TITLE_ALBM_SAVE_PRE;
        break;
        case TITLE_TITLE:
            memcpy((void *)MikuPan_GetHostPointer(0x5a0000), (void *)MikuPan_GetHostPointer(0x1000000), 0x180000);

            mcInit(2, (u_int *)MikuPan_GetHostAddress(MC_WORK_ADDRESS), 0);

            title_wrk.load_side = 1;

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_SAVE_E_PK2, SPRITE_ADDR_3);
#else
                title_wrk.load_id = LoadReq(PL_PSVP_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReq(PL_SAVE_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReq(PL_ALBM_SAVE_PK2, SPRITE_ADDR_3);
#endif

            title_wrk.mode = TITLE_ALBM_SAVE_PRE;
        break;
        case TITLE_TITLE_WAIT:
#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_SAVE_E_PK2, SPRITE_ADDR_3);
#else
                title_wrk.load_id = LoadReq(PL_PSVP_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReq(PL_SAVE_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReq(PL_ALBM_SAVE_PK2, SPRITE_ADDR_3);
#endif

            title_wrk.load_side = 0;

            mcInit(5, (u_int *)MikuPan_GetHostAddress(MC_WORK_ADDRESS), 0);

            title_wrk.mode = TITLE_ALBM_LOAD_MODE_PRE;
        break;
        case TITLE_TITLE_WAIT2:
#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_SAVE_E_PK2, SPRITE_ADDR_3);
#else
                title_wrk.load_id = LoadReq(PL_PSVP_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReq(PL_SAVE_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReq(PL_ALBM_SAVE_PK2, SPRITE_ADDR_3);
#endif

            title_wrk.load_side = 1;

            mcInit(5, (u_int *)MikuPan_GetHostAddress(MC_WORK_ADDRESS), 0);

            title_wrk.mode = TITLE_ALBM_LOAD_MODE_PRE;
        break;
        case TITLE_TITLE_SEL:
            EAdpcmFadeOut(0x3c);

            title_wrk.mode = TITLE_TITLE_SEL_BGMREQ;
            title_wrk.csr = 0;

            ingame_wrk.stts &= (0x80 | 0x40 | 0x10 | 0x8 | 0x4 | 0x2 | 0x1);

            InitialDmaBuffer();
        break;
        }
    break;
    case TITLE_ALBM_LOAD_MODE_PRE:
        if (IsLoadEnd(title_wrk.load_id) != 0)
        {
            title_wrk.mode = TITLE_ALBM_LOAD_MODE;
        }
    break;
    case TITLE_ALBM_LOAD_MODE:
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_4));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_2));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_3));

        switch (McAtLoadChk(2))
        {
        case TITLE_INIT:
            // do nothing ...
        break;
        case TITLE_TITLE_WAIT:
        case TITLE_WAIT:
            if (title_wrk.load_side == 0)
            {
                memcpy((void *)MikuPan_GetHostPointer(0xe80000), (void *)MikuPan_GetHostPointer(0x5a0000), 0x180000);

                mc_pnum1 = mc_photo_num;
                mc_atyp1 = mc_album_type;
                mc_slot1 = mc_ctrl.port + 1;
                mc_file1 = mc_ctrl.sel_file + 1;

                album_save_dat[0] = mc_album_save;

                MemAlbmInit2(0, mc_pnum1, mc_atyp1, mc_slot1, mc_file1);
            }
            else
            {
                memcpy((void *)MikuPan_GetHostPointer(0x1000000), (void *)MikuPan_GetHostPointer(0x5a0000), 0x180000);

                mc_pnum2 = mc_photo_num;
                mc_atyp2 = mc_album_type;
                mc_slot2 = mc_ctrl.port + 1;
                mc_file2 = mc_ctrl.sel_file + 1;
                album_save_dat[1] = mc_album_save;
                MemAlbmInit2(1, mc_pnum2, mc_atyp2, mc_slot2, mc_file2);
            }

            title_wrk.load_id = AlbmDesignLoad(0, mc_atyp1);
            title_wrk.load_id = AlbmDesignLoad(1, mc_atyp2);

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_E_PK2, SPRITE_ADDR_2);
#else
                title_wrk.load_id = LoadReq(PL_ALBM_PK2, SPRITE_ADDR_2);
#endif

            title_wrk.mode = TITLE_ALBM_MAIN_PRE;
        break;
        case TITLE_TITLE:
            MemAlbmInit3();
            AlbmDesignLoad(0, mc_atyp1);
            AlbmDesignLoad(1, mc_atyp2);

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_E_PK2, SPRITE_ADDR_2);
#else
                title_wrk.load_id = LoadReq(PL_ALBM_PK2, SPRITE_ADDR_2);
#endif

            title_wrk.mode = TITLE_ALBM_MAIN_PRE;
        break;
        }
    break;
    case TITLE_ALBM_SAVE_PRE:
        if (IsLoadEnd(title_wrk.load_id) != 0)
        {
            title_wrk.mode = TITLE_ALBM_SAVE;
        }
    break;
    case TITLE_ALBM_SAVE:
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_4));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_2));
        SetSprFile(MikuPan_GetHostAddress(SPRITE_ADDR_3));

        switch (McAtAlbmChk())
        {
        case TITLE_INIT:
            // do nothing ...
        break;
        case TITLE_WAIT:
            if (title_wrk.load_side == 0)
            {
                mc_pnum1 = mc_photo_num;
                mc_atyp1 = mc_album_type;
                mc_slot1 = mc_ctrl.port + 1;
                mc_file1 = mc_ctrl.sel_file + 1;

                MemAlbmInit2(0, mc_pnum1, mc_atyp1, mc_slot1, mc_file1);
            }
            else
            {
                mc_pnum2 = mc_photo_num;
                mc_atyp2 = mc_album_type;
                mc_slot2 = mc_ctrl.port + 1;
                mc_file2 = mc_ctrl.sel_file + 1;
                MemAlbmInit2(1, mc_pnum2, mc_atyp2, mc_slot2, mc_file2);
            }

            AlbmDesignLoad(0, mc_atyp1);
            AlbmDesignLoad(1, mc_atyp2);

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_E_PK2, SPRITE_ADDR_2);
#else
                title_wrk.load_id = LoadReq(PL_ALBM_PK2, SPRITE_ADDR_2);
#endif

            title_wrk.mode = TITLE_ALBM_MAIN_PRE;
        break;
        case TITLE_TITLE:
            MemAlbmInit3();

            AlbmDesignLoad(0, mc_atyp1);
            AlbmDesignLoad(1, mc_atyp2);

#ifdef BUILD_EU_VERSION
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_E_PK2, SPRITE_ADDR_2);
#else
                title_wrk.load_id = LoadReq(PL_ALBM_PK2, SPRITE_ADDR_2);
#endif

            title_wrk.mode = TITLE_ALBM_MAIN_PRE;
        break;
        }
    break;
    case TITLE_MODE_SELECT:
        ModeSlctLoop();
    break;
    }

    if (ttl_dsp.timer < 60*2)
    {
        ttl_dsp.timer++;
    }
    else
    {
        ttl_dsp.timer = 0;
    }
}

static int TitleExitPromptButton(const char *label, int selected)
{
    int clicked;

    if (selected)
    {
        igPushStyleColor_Vec4(ImGuiCol_Button, ImVec4{0.26f, 0.59f, 0.98f, 1.0f});
        igPushStyleColor_Vec4(ImGuiCol_ButtonHovered, ImVec4{0.31f, 0.64f, 1.00f, 1.0f});
        igPushStyleColor_Vec4(ImGuiCol_ButtonActive, ImVec4{0.20f, 0.50f, 0.90f, 1.0f});
    }

    clicked = igButton(label, ImVec2{110.0f, 0.0f}) ? 1 : 0;

    if (selected)
    {
        igPopStyleColor(3);
    }

    return clicked;
}

static void TitleExitPrompt()
{
    ImGuiIO *io;
    ImGuiWindowFlags flags;
    int left;
    int right;
    int confirm;
    int yes_clicked;
    int no_clicked;
    int rml_title;
    int rml_command;
    int rml_selection;

    yes_clicked = 0;
    no_clicked = 0;
    rml_title = TitleRmlScreenActive();

    if (rml_title != 0)
    {
        MikuPan_RmlTitleShowExitPrompt(exit_prompt_sel);

        rml_selection = MikuPan_RmlTitleConsumeSelection();
        if (rml_selection == 0 || rml_selection == 1)
        {
            if (exit_prompt_sel != rml_selection)
            {
                SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
            }
            exit_prompt_sel = rml_selection;
        }

        rml_command = MikuPan_RmlTitleConsumeCommand();
        if (rml_command == MIKUPAN_RML_TITLE_COMMAND_EXIT_YES)
        {
            exit_prompt_sel = 0;
            yes_clicked = 1;
        }
        else if (rml_command == MIKUPAN_RML_TITLE_COMMAND_EXIT_NO)
        {
            exit_prompt_sel = 1;
            no_clicked = 1;
        }
    }
    else
    {
        io = igGetIO_Nil();
        flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
            | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse
            | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize
            | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoNavFocus;

        igSetNextWindowPos(
            ImVec2{io->DisplaySize.x * 0.5f, io->DisplaySize.y * 0.5f},
            ImGuiCond_Always, ImVec2{0.5f, 0.5f});

        igBegin("##title_exit_prompt", NULL, flags);

        igText("Exit the game?");
        igDummy(ImVec2{0.0f, 6.0f});

        yes_clicked = TitleExitPromptButton("Yes", exit_prompt_sel == 0);
        igSameLine(0.0f, 16.0f);
        no_clicked = TitleExitPromptButton("No", exit_prompt_sel == 1);

        igEnd();
    }

    left = (DPAD_LEFT_PRESSED() == 1) || (Ana2PadDirCnt(3) == 1);
    right = (DPAD_RIGHT_PRESSED() == 1) || (Ana2PadDirCnt(1) == 1);

    if (left || right)
    {
        exit_prompt_sel = exit_prompt_sel == 0;
        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }

    if (yes_clicked)
    {
        exit_prompt_sel = 0;
    }
    else if (no_clicked)
    {
        exit_prompt_sel = 1;
    }

    confirm = (CROSS_PRESSED() == 1) || (START_PRESSED() == 1)
              || yes_clicked || no_clicked;

    if (confirm)
    {
        if (exit_prompt_sel == 0)
        {
            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
            MikuPan_RequestQuit();
        }
        else
        {
            exit_prompt_open = 0;
            SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
        }
    }
    else if (TRIANGLE_PRESSED() == 1 || CIRCLE_PRESSED() == 1)
    {
        exit_prompt_open = 0;
        SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
    }
}

void TitleWaitMode()
{
    /* f20 58 */ float alp;
    /* 0x0(sp) */ DISP_SPRT ds;
    int f;
    int rml_title;
    int rml_command;

    TitleDrawClassicBackground(0, 0);
    TitleDrawGameTitle();

    rml_title = TitleRmlScreenActive();

    if (title_wrk.mode == TITLE_TITLE_WAIT)
    {
        if (rml_title != 0)
        {
            MikuPan_RmlTitleShowPress(0.0f);
        }
        return;
    }

    f = ttl_dsp.timer % 120;
    alp = (SgSinf(f / 120.0f * (3.1415927f * 2)) + 1.0f) * 64.0f;

    if (rml_title != 0)
    {
        MikuPan_RmlTitleShowPress(alp / 128.0f);
    }
    else
    {
        CopySprDToSpr(&ds, &font_sprt[17]);

        ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
        ds.alpha = alp;
        ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

        DispSprD(&ds);

        float message_y = PS2_RESOLUTION_Y_FLOAT - PS2_RESOLUTION_Y_FLOAT / 6 + 3;
        float message_x = PS2_RESOLUTION_X_FLOAT / 2 - 120;

        u_char r_message = 77;
        u_char g_message = 63;
        u_char b_message = 68;

        SetASCIIString3(0x10, message_x, message_y, 0, r_message, g_message, b_message, alp, (char *) MikuPan_Translate("PRESS   TO LEAVE"));
        SetASCIIString3(0x10, message_x + (7*12)+2, message_y, 2, r_message, g_message, b_message, alp, (char *) "\xD8");
    }

    ttl_dsp.mode = 0;

    if (exit_prompt_open)
    {
        TitleExitPrompt();
        return;
    }

    rml_command = rml_title != 0 ? MikuPan_RmlTitleConsumeCommand()
                                 : MIKUPAN_RML_TITLE_COMMAND_NONE;

    if (CROSS_PRESSED() == 1 || START_PRESSED() == 1
        || rml_command == MIKUPAN_RML_TITLE_COMMAND_PRESS_START)
    {
        ttl_dsp.mode = 1;

        title_wrk.mode = TITLE_TITLE_SEL_INIT;
        title_wrk.csr = 0;

        SeStartFix(SE_CLIC, 0, 4096, 4096, 0);
    }
    else if (TRIANGLE_PRESSED() == 1)
    {
        /* Open the exit confirmation. The popup is rendered/handled from the
         * next frame so this same TRIANGLE press cannot also cancel it. */
        exit_prompt_open = 1;
        exit_prompt_sel = 1;

        SeStartFix(SE_CLIC, 0, 4096, 4096, 0);
    }
}

void TitleStartSlct()
{
    char *str_o = (char *)"o";
	/* s0 16 */ char *str1 = (char *)"ZERO HOUR";
	/* s1 17 */ char *str2 = (char *)"NEW GAME";
	/* s2 18 */ char *str3 = (char *)"LOAD GAME";
	/* s3 19 */ char *str4 = (char *)"ALBUM";
	/* s4 20 */ char *csr0 = (char *)"MISSION";

    TitleDrawClassicBackground(0, 0);

    SetASCIIString(70.0f, 110.0f, str1);

    SetASCIIString(160.0f, 190.0f, str2);
    SetASCIIString(160.0f, 230.0f, str3);
    SetASCIIString(160.0f, 270.0f, str4);
    SetASCIIString(230.0f, 350.0f, csr0);

    SetInteger2(0, 350.0f, 350.0f, 0, 0x80, 0x80, 0x80, ingame_wrk.msn_no);

    SetASCIIString(120.0f, title_wrk.csr * 40 + 190, str_o);

    if (
        DPAD_RIGHT_PRESSED() == 1 ||
        (DPAD_RIGHT_PRESSED() > 25 && (DPAD_RIGHT_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(1) == 1 ||
        (Ana2PadDirCnt(1) > 25 && (Ana2PadDirCnt(1) % 5) == 1)
    ) {
        ingame_wrk.msn_no++;
    }
    else if (
        DPAD_LEFT_PRESSED() == 1 ||
        (DPAD_LEFT_PRESSED() > 25 && (DPAD_LEFT_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(3) == 1 ||
        (Ana2PadDirCnt(3) > 25 && (Ana2PadDirCnt(3) % 5) == 1))
    {
        if (ingame_wrk.msn_no != 0)
        {
            ingame_wrk.msn_no--;
        }
    }

    if (CROSS_PRESSED() == 1 || START_PRESSED() == 1)
    {
        if (title_wrk.csr != 0x0)
        {
#ifdef BUILD_EU_VERSION
            title_wrk.load_id = LoadReq(PL_BGBG_PK2, 0x1cfefc0);
            title_wrk.load_id = LoadReqLanguage(PL_STTS_E_PK2, 0x1ce0000);
            title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
            title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
            title_wrk.load_id = LoadReq(SV_PHT_PK2, SPRITE_ADDR_3);
#else
            title_wrk.load_id = LoadReq(PL_BGBG_PK2, 0x1d05140);
            title_wrk.load_id = LoadReq(PL_STTS_PK2, 0x1ce0000);
            title_wrk.load_id = LoadReq(PL_PSVP_PK2, SPRITE_ADDR_4);
            title_wrk.load_id = LoadReq(PL_SAVE_PK2, SPRITE_ADDR_2);
            title_wrk.load_id = LoadReq(SV_PHT_PK2, SPRITE_ADDR_3);
#endif

            title_wrk.mode = TITLE_LOAD_PRE;

            EAdpcmFadeOut(0x3c);
        }
        else
        {
            NewGameInit();

            title_wrk.mode = TITLE_MODE_SEL;
            title_wrk.csr = 0;
        }

        SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
    }
    else if (TRIANGLE_PRESSED() == 1)
    {
        ttl_dsp.timer = 0;
        title_wrk.mode = TITLE_TITLE;
        SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_UP_PRESSED() == 1 ||
        (DPAD_UP_PRESSED() > 25 && (DPAD_UP_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(0) == 1 ||
        (Ana2PadDirCnt(0) > 25 && (Ana2PadDirCnt(0) % 5) == 1)
    ) {
        title_wrk.csr = 0;
        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_DOWN_PRESSED() == 1 ||
        (DPAD_DOWN_PRESSED() > 25 && (DPAD_DOWN_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(2) == 1 ||
        (Ana2PadDirCnt(2) > 25 && (Ana2PadDirCnt(2) % 5) == 1)
    ) {
        title_wrk.csr = 1;
        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
}

#ifdef BUILD_EU_VERSION
void TitleStartSlctYW(u_char pad_off, u_char alp_max)
{
    int i;
    u_char mode;
    int adj;
    u_char dsp;
    u_char rgb;
    u_char chr;
    u_char alp;
    u_int textbl[4] = { 8, 0, 7, 20 };
    DISP_SPRT ds;
    int rml_title = 0;

    adj = 28;

    if (TitleRmlScreenActive() != 0)
    {
        int rml_menu_count = 5;
        int rml_selection;
        int rml_command;
        int rml_command_selection;
        int confirm_pressed;
        int down_pressed;
        int up_pressed;

        if (title_wrk.csr >= rml_menu_count)
        {
            title_wrk.csr = 0;
        }

        rml_selection = MikuPan_RmlTitleConsumeSelection();
        if (rml_selection >= 0 && rml_selection < rml_menu_count
            && rml_selection != title_wrk.csr)
        {
            title_wrk.csr = rml_selection;
            SeStartFix(0, 0, 0x1000, 0x1000, 0);
        }

        MikuPan_RmlTitleShowMenu(title_wrk.csr, rml_menu_count);

        if (pad_off != 0)
        {
            return;
        }

        if (MikuPan_RmlTitleIsInputCooldownActive() != 0)
        {
            return;
        }

        if (MikuPan_RmlOptionsIsOpen() != 0)
        {
            return;
        }

        if (exit_prompt_open)
        {
            TitleExitPrompt();
            return;
        }

        rml_command = MikuPan_RmlTitleConsumeCommand();
        rml_command_selection = TitleRmlMenuCommandSelection(rml_command);
        if (rml_command_selection >= 0 && rml_command_selection < rml_menu_count)
        {
            title_wrk.csr = rml_command_selection;
        }

        if (rml_command == MIKUPAN_RML_TITLE_COMMAND_SETTINGS)
        {
            (void) TitleConfirmSettingsOrExit(1);
            return;
        }

        if (rml_command == MIKUPAN_RML_TITLE_COMMAND_EXIT_GAME)
        {
            (void) TitleConfirmSettingsOrExit(1);
            return;
        }

        confirm_pressed = *key_now[5] == 1 || *key_now[0xc] == 1;
        if (confirm_pressed && TitleConfirmSettingsOrExit(1) != 0)
        {
            return;
        }

        if (confirm_pressed || TitleRmlCommandConfirmsOriginalMenuItem(rml_command) != 0)
        {
            ingame_wrk.clear_count = 0;
            ingame_wrk.ghost_cnt = 0;
            ingame_wrk.rg_pht_cnt = 0;
            ingame_wrk.pht_cnt = 0;
            ingame_wrk.high_score = 0;
            ingame_wrk.difficult = 0;

            cribo.costume = 0;
            cribo.clear_info = 0;

            NewgameMenuAlbumInit();

            realtime_scene_flg = 0;

            MovieInitWrk();

            motInitMsn();

            switch (TitleRmlVisualSelectionToTitleSelection(title_wrk.csr))
            {
            case TITLE_INIT:
                NewGameInit();
                EAdpcmFadeOut(60);
                ingame_wrk.game = 0;
                GameModeChange(GMC_OUT_MENU_IN);
                SeStartFix(1, 0, 0x1000, 0x1000, 0);
            break;
            case TITLE_WAIT:
                title_wrk.load_id = LoadReq(PL_BGBG_PK2, 0x1cfefc0);
                title_wrk.load_id = LoadReqLanguage(PL_STTS_E_PK2, 0x1ce0000);
                title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReq(SV_PHT_PK2, SPRITE_ADDR_3);

                ingame_wrk.stts |= 0x20;

                InitialDmaBuffer();

                title_wrk.mode = 6;

                SeStartFix(1, 0, 0x1000, 0x1000, 0);
                EAdpcmFadeOut(60);
            break;
            case TITLE_TITLE:
                title_wrk.load_id = LoadReq(PL_BGBG_PK2, 0x1cfefc0);
                title_wrk.load_id = LoadReqLanguage(PL_STTS_E_PK2, 0x1ce0000);
                title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
                title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
                title_wrk.load_id = LoadReqLanguage(PL_ALBM_SAVE_E_PK2, SPRITE_ADDR_3);

                ingame_wrk.stts |= 0x20;

                InitialDmaBuffer();

                title_wrk.mode = 14;

                SeStartFix(1, 0, 0x1000, 0x1000, 0);
                EAdpcmFadeOut(60);
            break;
            }

            return;
        }

        if (*key_now[4] == 1)
        {
            ttl_dsp.timer = 0;
            title_wrk.mode = TITLE_TITLE;

            SeStartFix(3, 0, 0x1000, 0x1000, 0);
            return;
        }

        down_pressed = *key_now[1] == 1 ||
            (*key_now[1] > 25 && (*key_now[1] % 5) == 1) ||
            Ana2PadDirCnt(2) == 1 ||
            (Ana2PadDirCnt(2) > 25 && (Ana2PadDirCnt(2) % 5) == 1);

        up_pressed = *key_now[0] == 1 ||
            (*key_now[0] > 25 && (*key_now[0] % 5) == 1) ||
            Ana2PadDirCnt(0) == 1 ||
            (Ana2PadDirCnt(0) > 25 && (Ana2PadDirCnt(0) % 5) == 1);

        if (down_pressed)
        {
            if (title_wrk.csr < rml_menu_count - 1)
            {
                title_wrk.csr++;
                SeStartFix(0, 0, 0x1000, 0x1000, 0);
            }
        }
        else if (up_pressed)
        {
            if (title_wrk.csr > 0)
            {
                title_wrk.csr--;
                SeStartFix(0, 0, 0x1000, 0x1000, 0);
            }
        }

        return;
    }

    // TV mode (PAL/NTSC) manual toggle removed from the title menu.
    /*
    if (
        title_wrk.csr == 3 && (
            *key_now[3] == 1 ||
            (*key_now[3] > 25 && (*key_now[3] % 5) == 1) ||
            Ana2PadDirCnt(1) == 1 ||
            (Ana2PadDirCnt(1) > 25 && (Ana2PadDirCnt(1) % 5) == 1)
        )
    )
    {
        ChangeTVMode(1);
        SeStartFix(0, 0, 0x1000, 0x1000, 0);
    } else if (
        title_wrk.csr == 3 && (
            *key_now[2] == 1 ||
            (*key_now[2] > 25 && (*key_now[2] % 5) == 1) ||
            Ana2PadDirCnt(3) == 1 ||
            (Ana2PadDirCnt(3) > 25 && (Ana2PadDirCnt(3) % 5) == 1)
        )
    )
    {
        ChangeTVMode(0);
        SeStartFix(0, 0, 0x1000, 0x1000, 0);
    }
    */

    if (ttl_dsp.no_disp == 0)
    {
        for (i = 0; i < 11; i++)
        {
            CopySprDToSpr(&ds, &title_sprt[i]);

            ds.alpha = alp_max;

            DispSprD(&ds);
        }
    }

    // for (mode = 0; mode < 4; mode++)
    for (mode = 0; mode < 3; mode++)
    {
        if (ttl_dsp.no_disp == 0)
        {
            chr = textbl[mode];
            dsp = mode == title_wrk.csr ? 1 : 0;

            CopySprDToSpr(&ds, &font_sprt[chr]);

            ds.y += mode * adj;

            alp = rgb = dsp * (alp_max / 2) + (alp_max / 2);

            ds.alpha = alp;
            ds.r = rgb;
            ds.g = rgb;
            ds.b = rgb;

            if (dsp != 0)
            {
                ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
            }

            ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

            DispSprD(&ds);

            /*
            if (mode == 3 && title_wrk.csr == 3)
            {
                dsp = sys_wrk.pal_disp_mode == 0;

                CopySprDToSpr(&ds, &font_sprt[21]);

                ds.y += mode * adj;

                alp = rgb = dsp * (alp_max / 2) + (alp_max / 2);

                ds.alpha = alp;
                ds.r = rgb;
                ds.g = rgb;
                ds.b = rgb;

                if (dsp != 0)
                {
                    ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
                }

                DispSprD(&ds);

                dsp = sys_wrk.pal_disp_mode == 1;

                CopySprDToSpr(&ds, &font_sprt[22]);

                ds.y += mode * adj;

                alp = rgb = dsp * (alp_max / 2) + (alp_max / 2);

                ds.alpha = alp;
                ds.r = rgb;
                ds.g = rgb;
                ds.b = rgb;

                if (dsp)
                {
                    ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
                }

                DispSprD(&ds);
            }
            */
        }
    }

    if (pad_off != 0)
    {
        return;
    }

    if (rml_title != 0 && MikuPan_RmlTitleIsInputCooldownActive() != 0)
    {
        return;
    }

    if (*key_now[5] == 1 || *key_now[0xc] == 1)
    {
        ingame_wrk.clear_count = 0;
        ingame_wrk.ghost_cnt = 0;
        ingame_wrk.rg_pht_cnt = 0;
        ingame_wrk.pht_cnt = 0;
        ingame_wrk.high_score = 0;
        ingame_wrk.difficult = 0;

        cribo.costume = 0;
        cribo.clear_info = 0;

        NewgameMenuAlbumInit();

        realtime_scene_flg = 0;

        MovieInitWrk();

        motInitMsn();

        switch (title_wrk.csr)
        {
        case TITLE_INIT:
            NewGameInit();

            title_wrk.mode = TITLE_MODE_SEL;
            title_wrk.csr = 0;

            SeStartFix(1, 0, 0x1000, 0x1000, 0);
        break;
        case TITLE_WAIT:
            title_wrk.load_id = LoadReq(PL_BGBG_PK2, 0x1cfefc0);
            title_wrk.load_id = LoadReqLanguage(PL_STTS_E_PK2, 0x1ce0000);
            title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
            title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
            title_wrk.load_id = LoadReq(SV_PHT_PK2, SPRITE_ADDR_3);

            ingame_wrk.stts |= 0x20;

            InitialDmaBuffer();

            title_wrk.mode = 6;

            SeStartFix(1, 0, 0x1000, 0x1000, 0);
            EAdpcmFadeOut(60);
        break;
        case TITLE_TITLE:
            title_wrk.load_id = LoadReq(PL_BGBG_PK2, 0x1cfefc0);
            title_wrk.load_id = LoadReqLanguage(PL_STTS_E_PK2, 0x1ce0000);
            title_wrk.load_id = LoadReqLanguage(PL_PSVP_E_PK2, SPRITE_ADDR_4);
            title_wrk.load_id = LoadReqLanguage(PL_SAVE_E_PK2, SPRITE_ADDR_2);
            title_wrk.load_id = LoadReqLanguage(PL_ALBM_SAVE_E_PK2, SPRITE_ADDR_3);

            ingame_wrk.stts |= 0x20;

            InitialDmaBuffer();

            title_wrk.mode = 14;

            SeStartFix(1, 0, 0x1000, 0x1000, 0);
            EAdpcmFadeOut(60);
        break;
        }
    }
    else if (*key_now[4] == 1)
    {
        ttl_dsp.timer = 0;
        title_wrk.mode = TITLE_TITLE;

        SeStartFix(3, 0, 0x1000, 0x1000, 0);
    }
    else if (
        *key_now[1] == 1 ||
        (*key_now[1] > 25 && (*key_now[1] % 5) == 1) ||
        Ana2PadDirCnt(2) == 1 ||
        (Ana2PadDirCnt(2) > 25 && (Ana2PadDirCnt(2) % 5) == 1)
    )
    {
        // if (title_wrk.csr < 3)
        if (title_wrk.csr < 2)
        {
            title_wrk.csr++;
        }
        else
        {
            title_wrk.csr = 0;
        }

        SeStartFix(0, 0, 0x1000, 0x1000, 0);
    }
    else if (
        *key_now[0] == 1 ||
        (*key_now[0] > 25 && (*key_now[0] % 5) == 1) ||
        Ana2PadDirCnt(0) == 1 ||
        (Ana2PadDirCnt(0) > 25 && (Ana2PadDirCnt(0) % 5) == 1)
    )
    {
        if (title_wrk.csr > 0)
        {
            title_wrk.csr--;
        }
        else
        {
            // title_wrk.csr = 3;
            title_wrk.csr = 2;
        }

        SeStartFix(0, 0, 0x1000, 0x1000, 0);
    }

    if (ttl_dsp.no_disp != 0)
    {
        ttl_dsp.no_disp--;
    }
}
#else
void TitleStartSlctYW(u_char pad_off, u_char alp_max)
{
	/* s1 17 */ u_char mode;
	/* fp 30 */ u_char adj;
	/* s3 19 */ u_char dsp;
	/* s6 22 */ u_char chr1;
	/* s5 21 */ u_char chr2;
	/* v0 2 */ u_char alp;
	/* s0 16 */ u_char rgb;
	/* 0x0(sp) */ DISP_SPRT ds;
    int rml_title;
    int rml_menu_count;
    int rml_selection;
    int rml_command;
    int rml_command_selection;
    int confirm_pressed;
    int down_pressed;
    int up_pressed;

    rml_title = TitleRmlScreenActive();
    rml_menu_count = rml_title != 0 ? 5 : 3;

    if (title_wrk.csr >= rml_menu_count)
    {
        title_wrk.csr = 0;
    }

    if (rml_title != 0)
    {
        rml_selection = MikuPan_RmlTitleConsumeSelection();
        if (rml_selection >= 0 && rml_selection < rml_menu_count
            && rml_selection != title_wrk.csr)
        {
            title_wrk.csr = rml_selection;
            SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
        }

        MikuPan_RmlTitleShowMenu(title_wrk.csr, rml_menu_count);
    }
    else
    {
        TitleDrawClassicBackground(1, alp_max);

        for (mode = 0; mode < 3; mode++)
        {
            switch (mode)
            {
            case TITLE_INIT:
                chr1 = 8;
                chr2 = 4;

                switch (title_wrk.csr)
                {
                case TITLE_INIT:
                    adj = 0;
                    dsp = 1;
                break;
                case TITLE_WAIT:
                    adj = 0;
                    dsp = 0;
                break;
                case TITLE_TITLE:
                    adj = 0;
                    dsp = 0;
                break;
                }
            break;
            case TITLE_WAIT:
                chr1 = 0;
                chr2 = 5;

                switch (title_wrk.csr)
                {
                case TITLE_INIT:
                    adj = 35;
                    dsp = 0;
                break;
                case TITLE_WAIT:
                    adj = 35;
                    dsp = 1;
                break;
                case TITLE_TITLE:
                    adj = 35;
                    dsp = 0;
                break;
                }
            break;
            case TITLE_TITLE:
                chr1 = 7;
                chr2 = 0xff;

                switch (title_wrk.csr)
                {
                case TITLE_INIT:
                    adj = 70;
                    dsp = 0;
                break;
                case TITLE_WAIT:
                    adj = 70;
                    dsp = 0;
                break;
                case TITLE_TITLE:
                    adj = 70;
                    dsp = 1;
                break;
                }
            break;
            }

            CopySprDToSpr(&ds, &font_sprt[chr1]);

            ds.y += adj;

            alp = rgb = dsp * (alp_max / 2) + (alp_max / 2);

            ds.alpha = alp;
            ds.r = rgb; ds.g = rgb; ds.b = rgb;

            if (dsp != 0)
            {
                ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
            }

            ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

            DispSprD(&ds);

            if (chr2 != 0xff)
            {
                CopySprDToSpr(&ds, &font_sprt[chr2]);

                ds.y += adj;

                alp = rgb;

                ds.alpha = alp;
                ds.r = alp; ds.g = alp; ds.b = alp;

                if (dsp != 0)
                {
                    ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
                }

                ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

                DispSprD(&ds);
            }
        }
    }

    if (pad_off != 0)
    {
        return;
    }

    if (MikuPan_RmlOptionsIsOpen() != 0)
    {
        return;
    }

    if (exit_prompt_open)
    {
        TitleExitPrompt();
        return;
    }

    rml_command = rml_title != 0 ? MikuPan_RmlTitleConsumeCommand()
                                 : MIKUPAN_RML_TITLE_COMMAND_NONE;
    rml_command_selection = TitleRmlMenuCommandSelection(rml_command);
    if (rml_command_selection >= 0 && rml_command_selection < rml_menu_count)
    {
        title_wrk.csr = rml_command_selection;
    }

    if (rml_command == MIKUPAN_RML_TITLE_COMMAND_SETTINGS)
    {
        (void) TitleConfirmSettingsOrExit(rml_title);
        return;
    }

    if (rml_command == MIKUPAN_RML_TITLE_COMMAND_EXIT_GAME)
    {
        (void) TitleConfirmSettingsOrExit(rml_title);
        return;
    }

    confirm_pressed = CROSS_PRESSED() == 1 || START_PRESSED() == 1;
    if (confirm_pressed && TitleConfirmSettingsOrExit(rml_title) != 0)
    {
        return;
    }

    if (confirm_pressed || TitleRmlCommandConfirmsOriginalMenuItem(rml_command) != 0)
    {
        ingame_wrk.clear_count = 0;
        ingame_wrk.ghost_cnt = 0;
        ingame_wrk.rg_pht_cnt = 0;
        ingame_wrk.pht_cnt = 0;
        ingame_wrk.high_score = 0;
        ingame_wrk.difficult = 0;

        cribo.costume = 0;
        cribo.clear_info = 0;

        NewgameMenuAlbumInit();

        realtime_scene_flg = 0;

        MovieInitWrk();

        motInitMsn();

        switch (rml_title != 0 ? TitleRmlVisualSelectionToTitleSelection(title_wrk.csr) : title_wrk.csr)
        {
        case TITLE_INIT:
            NewGameInit();

            if (rml_title == 0)
            {
                /* The original title asks "Game Start / Option" next. */
                title_wrk.mode = TITLE_MODE_SEL;
                title_wrk.csr = 0;

                SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
                break;
            }

            EAdpcmFadeOut(60);
            ingame_wrk.game = 0;
            GameModeChange(GAME_MODE_INIT);
            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
        break;
        case TITLE_WAIT:
            title_wrk.load_id = LoadReq(PL_BGBG_PK2, PL_BGBG_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_STTS_PK2, PL_STTS_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_PSVP_PK2, PL_PSVP_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_SAVE_PK2, PL_SAVE_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(SV_PHT_PK2, SV_PHT_PK2_ADDRESS);

            ingame_wrk.stts |= 0x20;

            InitialDmaBuffer();

            title_wrk.mode = 6;

            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
            EAdpcmFadeOut(60);
        break;
        case TITLE_TITLE:
            title_wrk.load_id = LoadReq(PL_BGBG_PK2, PL_BGBG_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_STTS_PK2, PL_STTS_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_PSVP_PK2, PL_PSVP_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_SAVE_PK2, PL_SAVE_PK2_ADDRESS);
            title_wrk.load_id = LoadReq(PL_ALBM_SAVE_PK2, SV_PHT_PK2_ADDRESS);

            ingame_wrk.stts |= 0x20;

            InitialDmaBuffer();

            title_wrk.mode = 14;

            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
            EAdpcmFadeOut(60);
        break;
        }
    }
    else if (TRIANGLE_PRESSED() == 1)
    {
        ttl_dsp.timer = 0;
        title_wrk.mode = TITLE_TITLE;

        SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
    }
    else
    {
        down_pressed = DPAD_DOWN_PRESSED() == 1 ||
            (DPAD_DOWN_PRESSED() > 25 && (DPAD_DOWN_PRESSED() % 5) == 1) ||
            Ana2PadDirCnt(2) == 1 ||
            (Ana2PadDirCnt(2) > 25 && (Ana2PadDirCnt(2) % 5) == 1);

        up_pressed = DPAD_UP_PRESSED() == 1 ||
            (DPAD_UP_PRESSED() > 25 && (DPAD_UP_PRESSED() % 5) == 1) ||
            Ana2PadDirCnt(0) == 1 ||
            (Ana2PadDirCnt(0) > 25 && (Ana2PadDirCnt(0) % 5) == 1);

        if (down_pressed)
        {
            if (title_wrk.csr < rml_menu_count - 1)
            {
                title_wrk.csr++;
                SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
            }
        }
        else if (up_pressed)
        {
            if (title_wrk.csr > 0)
            {
                title_wrk.csr--;
                SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
            }
        }
    }
}
#endif

void TitleLoadCtrl()
{
    /// does nothing
}

void TitleSelectMode()
{
    /* s1 17 */ int i;
    /* 0x0(sp) */ char *mode_str[11] = {
        (char *)"STORY MODE",
        (char *)"BATTLE MODE",
        (char *)"FREE MODE",
        (char *)"OPTION",
        (char *)"MAP DATA EDIT",
        (char *)"SOUND TEST",
        (char *)"SND TEST",
        (char *)"SCENE TEST",
        (char *)"MOTION TEST",
        (char *)"ROOM SIZE CHECK",
        (char *)"LAYOUT TEST",
    };
    /* s5 21 */ char *csr0 = (char *)"o";

    TitleDrawClassicBackground(0, 0);

    for (i = 0; i < 11; i++)
    {
        SetASCIIString(110.0f, 30 + 40 * i, mode_str[i]);
    }

    SetASCIIString(30.0f, 30 + title_wrk.csr * 40, csr0);


    if (
        DPAD_UP_PRESSED() == 1 ||
        (DPAD_UP_PRESSED() > 25 && (DPAD_UP_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(0) == 1 ||
        (Ana2PadDirCnt(0) > 25 && (Ana2PadDirCnt(0) % 5) == 1)
    )
    {
        if (title_wrk.csr > 0)
        {
            title_wrk.csr--;
        }
        else
        {
            title_wrk.csr = 0xa;
        }

        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_DOWN_PRESSED() == 1 ||
        (DPAD_DOWN_PRESSED() > 25 && (DPAD_DOWN_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(2) == 1 ||
        (Ana2PadDirCnt(2) > 25 && (Ana2PadDirCnt(2) % 5) == 1)
    )
    {
        if (title_wrk.csr < 10)
        {
            title_wrk.csr++;
        }
        else
        {
            title_wrk.csr = 0;
        }

        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
    else if (TRIANGLE_PRESSED() == 1)
    {
        title_wrk.mode = TITLE_TITLE_WAIT;

        SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
    }
    else if (CROSS_PRESSED() == 1)
    {
        switch(title_wrk.csr)
        {
            case TITLE_INIT:
                ingame_wrk.game = 0;

                GameModeChange(GMC_OUT_MENU_IN);
                break;
            case TITLE_WAIT:
                OutGameModeChange(OUTGAME_MODE_BATTLE);
                break;
            case TITLE_TITLE:
                OutGameModeChange(OUTGAME_MODE_FREE);
                break;
            case TITLE_TITLE_WAIT:
                OutGameModeChange(OUTGAME_MODE_OPTION);
                break;
            case 4: // MAP DATA EDIT
                OutGameModeChange(OUTGAME_MODE_MAP_DATA_EDIT);
                break;
            case TITLE_TITLE_SEL:
                OutGameModeChange(OUTGAME_MODE_SOUND_TEST);
                break;
            case TITLE_LOAD_PRE:
                OutGameModeChange(OUTGAME_MODE_SND_TEST);
                break;
            case TITLE_MEMCA_LOAD_WAIT:
                OutGameModeChange(OUTGAME_MODE_SCENE_TEST);
                break;
            case TITLE_MEMCA_LOAD:
                OutGameModeChange(OUTGAME_MODE_MOTION_TEST);
                break;
            case TITLE_MODE_SEL:
                OutGameModeChange(OUTGAME_MODE_ROOM_SIZE_CHECK);
                break;
            case TITLE_DIFF_SEL:
                OutGameModeChange(OUTGAME_MODE_LAYOUT_TEST);
                break;
        }

        SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
    }
}

void TitleSelectModeYW(u_char pad_off, u_char alp_max)
{
	/* s4 20 */ u_char mode;
	/* 0x94(sp) */ u_char adj;
	/* s3 19 */ u_char dsp;
	/* 0x98(sp) */ u_char chr1;
	/* s5 21 */ u_char chr2;
	/* v0 2 */ u_char alp;
	/* s0 16 */ u_char rgb;
	/* 0x0(sp) */ DISP_SPRT ds;

    TitleDrawClassicBackground(1, alp_max);

    for (mode = 0; mode < 2; mode++)
    {
        switch (mode)
        {
        case TITLE_INIT:
            chr1 = 3;
            chr2 = 6;

            switch (title_wrk.csr)
            {
            case TITLE_INIT:
                adj = 17;
                dsp = 1;
            break;
            case TITLE_WAIT:
                adj = 17;
                dsp = 0;
            break;
            case TITLE_TITLE:
                adj = 17;
                dsp = 0;
            break;
            }
        break;
        case TITLE_WAIT:
            chr1 = 9;
            chr2 = 0xff;

            switch (title_wrk.csr)
            {
            case TITLE_INIT:
                adj = 52;
                dsp = 0;
            break;
            case TITLE_WAIT:
                adj = 52;
                dsp = 1;
            break;
            case TITLE_TITLE:
                adj = 52;
                dsp = 0;
            break;
            }
        break;
        }

        CopySprDToSpr(&ds, &font_sprt[chr1]);

        ds.y += adj;

        alp = rgb = dsp * (alp_max / 2) + (alp_max / 2);

        ds.alpha = alp;
        ds.r = rgb; ds.g = rgb; ds.b = rgb;

        if (dsp != 0)
        {
            ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
        }

        ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

        DispSprD(&ds);

        if (chr2 != 0xff)
        {
            CopySprDToSpr(&ds, &font_sprt[chr2]);

            ds.y += adj;

            alp = rgb;

            ds.alpha = alp;
            ds.r = alp; ds.g = alp; ds.b = alp;

            if (dsp != 0)
            {
                ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
            }

            ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

            DispSprD(&ds);
        }
    }

    if (pad_off != 0)
    {
        return;
    }

    if (CROSS_PRESSED() == 1 || START_PRESSED() == 1)
    {
        switch (title_wrk.csr)
        {
        case TITLE_INIT:
            EAdpcmFadeOut(60);
            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);

            ingame_wrk.game = 0;

            GameModeChange(GMC_OUT_MENU_IN);
        break;
        case TITLE_WAIT:
            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
            settings_from_mode_sel = 1;
            TitleOpenSettingsMode(3);
        break;
        }
    }
    else if (TRIANGLE_PRESSED() == 1)
    {
        title_wrk.mode = TITLE_TITLE_SEL_INIT;
        SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_DOWN_PRESSED() == 1 ||
        (DPAD_DOWN_PRESSED() > 25 && (DPAD_DOWN_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(2) == 1 ||
        (Ana2PadDirCnt(2) > 25 && (Ana2PadDirCnt(2) % 5) == 1)
    )
    {
        if (title_wrk.csr == 0)
        {
            title_wrk.csr++;
        }
        else
        {
            title_wrk.csr = 0;
        }

        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_UP_PRESSED() == 1 ||
        (DPAD_UP_PRESSED() > 25 && (DPAD_UP_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(0) == 1 ||
        (Ana2PadDirCnt(0) > 25 && (Ana2PadDirCnt(0) % 5) == 1)
    )
    {
        if (title_wrk.csr > 0)
        {
            title_wrk.csr--;
        }
        else
        {
            title_wrk.csr = 1;
        }

        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
}

void TitleSelectDifficultyYW()
{
	/* s0 16 */ u_char chr;
	/* f0 38 */ float alp;
	/* 0x0(sp) */ DISP_SPRT ds;
    int f;

    TitleDrawClassicBackground(0, 0);

    CopySprDToSpr(&ds, &font_sprt[16]);

    ds.y += 35.0f;
    ds.alpha = 0x40;
    ds.r = 0x40;
    ds.g = 0x40;
    ds.b = 0x40;
    ds.tex1 = 0x161;

    DispSprD(&ds);

    f = ttl_dsp.timer % 120;
    alp = (SgSinf(f / 120.0f * (PI * 2)) + 1.0f) * 64.0f;

    for (chr = 11; chr < 15; chr++)
    {
        CopySprDToSpr(&ds, &font_sprt[chr]);

        if (chr == 12 || chr == 14)
        {
            ds.att |= 0x2;
        }

        ds.alpha = alp;
        ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
        ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

        DispSprD(&ds);
    }

    switch (title_wrk.csr)
    {
    case TITLE_INIT:
        chr = 1;
    break;
    case TITLE_WAIT:
        chr = 10;
    break;
    case TITLE_TITLE:
        chr = 2;
    break;
    }

    CopySprDToSpr(&ds, &font_sprt[chr]);

    ds.alphar = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_ZERO, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
    ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

    DispSprD(&ds);

    if (CROSS_PRESSED() == 1 || *key_now[0xc] == 1)
    {
        title_wrk.mode = TITLE_MODE_SEL;

        SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 0);
    }
    else if (TRIANGLE_PRESSED() == 1)
    {
        title_wrk.mode = TITLE_MODE_SEL;

        SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_RIGHT_PRESSED() == 1 ||
        (DPAD_RIGHT_PRESSED() > 25 && (DPAD_RIGHT_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(1) == 1 ||
        (Ana2PadDirCnt(1) > 25 && (Ana2PadDirCnt(1) % 5) == 1)
    )
    {
        if (title_wrk.csr <= 1)
        {
            title_wrk.csr++;
        }
        else
        {
            title_wrk.csr = 0;
        }

        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
    else if (
        DPAD_LEFT_PRESSED() == 1 ||
        (DPAD_LEFT_PRESSED() > 25 && (DPAD_LEFT_PRESSED() % 5) == 1) ||
        Ana2PadDirCnt(3) == 1 ||
        (Ana2PadDirCnt(3) > 25 && (Ana2PadDirCnt(3) % 5) == 1)
    )
    {
        if (title_wrk.csr > 0)
        {
            title_wrk.csr--;
        }
        else
        {
            title_wrk.csr = 0x2;
        }

        SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 0);
    }
}

void NewGameInit()
{
    if (ttl_dsp.mode != 0)
    {
        ingame_wrk.msn_no = 0;
    }

    sys_wrk.load = 0;

    title_wrk.csr = 0;

    cribo.costume = 0;
    cribo.clear_info = 0;

    mc_msn_flg = 0;

    NewgameMenuRankInit();
    CameraCustomNewgameInit();
    NewgameMenuGlstInit();
    ClearStageWrk();
}

void LoadGameInit()
{
    sys_wrk.load = 1;
    title_wrk.csr = 0;
    ingame_wrk.mode = INGAME_MODE_NOMAL;

    cribo.clear_info &= 0x4;
    cribo.costume = 0;

    LoadgameMenuRankInit();
}

void InitOutDither()
{
    out_dither.cnt = 0.0f;
    out_dither.spd = 8.0f;
    out_dither.alp = 8.0f;
    out_dither.alpmx = 10;
    out_dither.colmx = 0x40;
    out_dither.type = 7;
}

void MakeOutDither()
{
    u_char pat[0x4000];
    u_int pal[0x100];
    int i;
    static sceGsLoadImage gs_limage1;
    static sceGsLoadImage gs_limage2;

    SetVURand(MikuPan_Rand() / (float)MikuPan_RAND_MAX);

    for (i = 0; i < 0x4000; i++)
    {
        pat[i] = out_dither.alpmx * vu0Rand();
    }

    for (i = 0; i < 0x100; i++)
    {
        pal[i] = (u_char)(out_dither.colmx * vu0Rand());
        pal[i] = 0 \
            | i      << 24 \
            | pal[i] << 16 \
            | pal[i] <<  8 \
            | pal[i] <<  0;
    }

    sceGsSetDefLoadImage(&gs_limage1, 0x37fc, 2, SCE_GS_PSMT8, 0, 0, 128, 128);
    sceGsSetDefLoadImage(&gs_limage2, 0x383c, 1, SCE_GS_PSMCT32, 0, 0, 16, 32);

    FlushCache(0);

    sceGsExecLoadImage(&gs_limage1, (u_long128 *)pat);
    sceGsExecLoadImage(&gs_limage2, (u_long128 *)pal);
    
    sceGsSyncPath(0, 0);
}

void DispOutDither()
{
    if (MikuPan_TitleUseDither() == 0)
    {
        return;
    }

    	/* 0x0(sp) */ SPRITE_DATA sd2 = {
        .g_GsTex0 = {
              .TBP0 = 0x37FC,
              .TBW = 0x2,
              .PSM = 0x13,
              .TW = 0x7,
              .TH = 0x7,
              .TCC = 0x1,
              .TFX = 0x0,
              .CBP = 0x383C,
              .CPSM = 0x0,
              .CSM = 0x0,
              .CSA = 0x0,
              .CLD = 0x1,
        },
           .g_nTexSizeW = 0x80,
           .g_nTexSizeH = 0x80,
           .g_bMipmapLv = 0,
           .g_GsMiptbp1 = 0,
           .g_GsMiptbp2 = 0,
           .pos_x = -320.5f,
           .pos_y = -224.5f,
           .pos_z = -4096,
           .size_w = 640.0f,
           .size_h = 448.0f,
           .scale_w = 1.0f,
           .scale_h = 1.0f,
           .clamp_u = 0,
           .clamp_v = 0,
           .rot_center = 0,
           .angle = 0.0f,
           .r = 0x80,
           .g = 0x80,
           .b = 0x80,
           .alpha = 0x80,
           .mask = 0x0,
    };
	/* 0x60(sp) */ DRAW_ENV de2 = {
        .tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0),
        .alpha = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_CD, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0),
        .zbuf = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1),
        .test = SCE_GS_SET_TEST_1(1, SCE_GS_ALPHA_GEQUAL, 0, SCE_GS_AFAIL_KEEP, 0, 0, 1, SCE_GS_DEPTH_GREATER),
        .clamp = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 0, 0, 0, 0),
        .prim = SCE_GIF_SET_TAG(1, SCE_GS_TRUE, SCE_GS_TRUE, SCE_GS_SET_PRIM(SCE_GS_PRIM_SPRITE, 0, 1, 0, 1, 0, 1, 0, 0), SCE_GIF_PACKED, 5)
    };

    switch(out_dither.type)
    {
    case TITLE_WAIT:
        de2.alpha = 0x44;
    break;
    case TITLE_TITLE:
        de2.alpha = 0x48;
    break;
    case TITLE_TITLE_WAIT:
        de2.alpha = 0x41;
    break;
    case TITLE_TITLE_WAIT2:
        sd2.r = 0x80;
        sd2.g = 0x0;
        sd2.b = 0x80;
        de2.alpha = 0x41;
    break;
    case TITLE_TITLE_SEL:
        sd2.r = 0x80;
        sd2.g = 0x80;
        sd2.b = 0x0;
        de2.alpha = 0x41;
    break;
    case TITLE_LOAD_PRE:
        de2.alpha = 0x49;
    break;
    case TITLE_MEMCA_LOAD_WAIT:
        de2.alpha = 0x42;
    break;
    }

    {
        float eff_hw, eff_hh;
        MikuPan_GetFullScreenHalfExtent(&eff_hw, &eff_hh);
        sd2.pos_x = -eff_hw - 0.5f;
        sd2.size_w = eff_hw * 2.0f;

        sd2.clamp_u = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 0, 0, 40, 0);
        sd2.clamp_v = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 0, 0, 32, 0);
        sd2.alpha = (u_char)((SgSinf(DEG2RAD(out_dither.cnt)) + 1.0f) * out_dither.alp);
        SetTexDirectS2(-2, &sd2, &de2, 0);

        sd2.clamp_u = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 64, 0, 44, 0);
        sd2.clamp_v = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 0, 0, 32, 0);
        sd2.alpha = (u_char)((SgSinf(DEG2RAD(out_dither.cnt + 120.0f)) + 1.0f) * out_dither.alp);
        SetTexDirectS2(-2, &sd2, &de2, 0);

        sd2.clamp_u = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 0, 0, 40, 0);
        sd2.clamp_v = SCE_GS_SET_CLAMP_1(SCE_GS_REPEAT, SCE_GS_REPEAT, 64, 0, 36, 0);
        sd2.alpha = (u_char)((SgSinf(DEG2RAD(out_dither.cnt + 240.0f)) + 1.0f) * out_dither.alp);
        SetTexDirectS2(-2, &sd2, &de2, 0);
    }

    out_dither.cnt += out_dither.spd;
}

/*
int AlbmDesignLoad(u_char side, u_char type)
{
    void *addr;
    int load_id;

    if (side == 0)
    {
        addr = MikuPan_GetHostPointer(PL_FNDR_PK2_ADDRESS);
    }

    else if (side == 1)
    {
        addr = MikuPan_GetHostPointer(PL_ALBM_SIDE_1_ADDRESS);
    }

    switch(type)
    {
        case 0:
            load_id = LoadReqToHostPointer(PL_ALBM_BW_PK2, addr);
            break;
        case 1:
            load_id = LoadReqToHostPointer(PL_ALBM_BP_PK2, addr);
            break;
        case 2:
            load_id = LoadReqToHostPointer(PL_ALBM_BR_PK2, addr);
            break;
        case 3:
            load_id = LoadReqToHostPointer(PL_ALBM_BG_PK2, addr);
            break;
        case 4:
            load_id = LoadReqToHostPointer(PL_ALBM_BB_PK2, addr);
            break;
        case 5:
            load_id = LoadReqToHostPointer(PL_ALBM_BO_PK2, addr);
            break;
        default:
            load_id = -1;
            break;
    }

    return load_id;
}
*/

int AlbmDesignLoad(u_char side, u_char type)
{
    u_int addr;
    int load_id;

    if (side == 0)
    {
        addr = ALBUM_DESIGN_SIDE_0_ADDRESS;
    }

    else if (side == 1)
    {
        addr = ALBUM_DESIGN_SIDE_1_ADDRESS;
    }

    switch(type)
    {
        case TITLE_INIT:
#ifdef BUILD_EU_VERSION
            load_id = LoadReqLanguage(PL_ALBM_BW_E_PK2, addr);
#else
            load_id = LoadReq(PL_ALBM_BW_PK2, addr);
#endif
            break;
        case TITLE_WAIT:
#ifdef BUILD_EU_VERSION
            load_id = LoadReqLanguage(PL_ALBM_BP_E_PK2, addr);
#else
            load_id = LoadReq(PL_ALBM_BP_PK2, addr);
#endif
            break;
        case TITLE_TITLE:
#ifdef BUILD_EU_VERSION
            load_id = LoadReqLanguage(PL_ALBM_BR_E_PK2, addr);
#else
            load_id = LoadReq(PL_ALBM_BR_PK2, addr);
#endif
            break;
        case TITLE_TITLE_WAIT:
#ifdef BUILD_EU_VERSION
            load_id = LoadReqLanguage(PL_ALBM_BG_E_PK2, addr);
#else
            load_id = LoadReq(PL_ALBM_BG_PK2, addr);
#endif
            break;
        case TITLE_TITLE_WAIT2:
#ifdef BUILD_EU_VERSION
            load_id = LoadReqLanguage(PL_ALBM_BB_E_PK2, addr);
#else
            load_id = LoadReq(PL_ALBM_BB_PK2, addr);
#endif
            break;
        case TITLE_TITLE_SEL:
#ifdef BUILD_EU_VERSION
            load_id = LoadReqLanguage(PL_ALBM_BO_E_PK2, addr);
#else
            load_id = LoadReq(PL_ALBM_BO_PK2, addr);
#endif
            break;
        default:
            load_id = -1;
            break;
    }

    return load_id;
}

#ifdef BUILD_EU_VERSION
void InitTecmotLogo()
{
    title_sys.logo_flow = 0;
    title_sys.cnt = 0;
    title_sys.alp = 0;
}

int SetTecmoLogo() {
    DISP_SPRT ds;
    int sec1;
    int sec2;
    int sec3;
    int sec4;
    int n;

    sec1 = 60;
    sec2 = 90;
    sec3 = 60;
    sec4 = 30;

    switch (title_sys.logo_flow)
    {
    case TITLE_INIT:
        title_sys.cnt = 0;
        title_sys.alp = 0;
        title_sys.logo_flow = 1;
    case TITLE_WAIT:
        title_sys.alp = title_sys.cnt * 128 / sec1;
        title_sys.cnt++;
        if (title_sys.cnt >= sec1)
        {
            title_sys.cnt = 0;
            title_sys.logo_flow = 2;
        }
    break;
    case TITLE_TITLE:
        title_sys.alp = 128;
        title_sys.cnt++;
        if (title_sys.cnt >= sec2)
        {
            title_sys.cnt = 0;
            title_sys.logo_flow = 3;
        }
    break;
    case TITLE_TITLE_WAIT:
        title_sys.alp = (sec3 - title_sys.cnt) * 128 / sec3;
        title_sys.cnt++;
        if (title_sys.cnt >= sec3)
        {
            title_sys.logo_flow = 4;
            title_sys.cnt = 0;
        }
    break;
    case TITLE_TITLE_WAIT2:
        title_sys.alp = 0;
        title_sys.cnt++;
        if (title_sys.cnt >= sec4) {
            title_sys.cnt = 0;
            title_sys.alp = 0;
            title_sys.logo_flow = 5;
        }
    break;
    case TITLE_TITLE_SEL:
        title_sys.alp = title_sys.cnt * 128 / sec1;
        title_sys.cnt++;
        if (title_sys.cnt >= sec1)
        {
            title_sys.cnt = 0;
            title_sys.logo_flow = 6;
        }
    break;
    case TITLE_LOAD_PRE:
        title_sys.alp = 128;
        title_sys.cnt++;
        if (title_sys.cnt >= sec2)
        {
            title_sys.cnt = 0;
            title_sys.logo_flow = 7;
        }
    break;
    case TITLE_MEMCA_LOAD_WAIT:
        title_sys.alp = (sec3 - title_sys.cnt) * 128 / sec3;
        title_sys.cnt++;
        if (title_sys.cnt >= sec3)
        {
            title_sys.cnt = 0;
            title_sys.logo_flow = 8;
        }
    break;
    case TITLE_MEMCA_LOAD:
        return 1;
    default:
    break;
    }

    SetSprFile3(0x1e90000, 0);

    n = title_sys.logo_flow >= 0 && title_sys.logo_flow < 4 ? 0 : 7;

    CopySprDToSpr(&ds, &logotex[n]);


    ds.zbuf = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1);
    ds.test = SCE_GS_SET_TEST_1(1, SCE_GS_ALPHA_GREATER, 0, SCE_GS_AFAIL_KEEP, 0, 0, 1, SCE_GS_DEPTH_GEQUAL);
    ds.pri = logotex[n].pri;
    ds.z = 0x0fffffff - logotex[n].pri;
    ds.x = logotex[n].x;
    ds.y = logotex[n].y;
    ds.r = 0x60;
    ds.g = 0x60;
    ds.b = 0x60;
    ds.alpha = title_sys.alp;

    DispSprD(&ds);

    return 0;
}

void InitSelectLanguage()
{
    title_sys.lang_sel_flow = 0;
    title_sys.cnt = 0;
    title_sys.alp = 0;
}

int SetSelectLanguage(int cur_pos)
{
    int i;
    DISP_SPRT ds;
    int n;

    switch(title_sys.lang_sel_flow)
    {
    case TITLE_INIT:
        title_sys.load_id = LoadReq(LOGO_PK2, 0x1e90000);
        title_sys.lang_sel_flow = 1;
    case TITLE_WAIT:
        if (IsLoadEnd(title_sys.load_id) != 0)
        {
            title_sys.alp = 0;
            title_sys.cnt = 0;
            title_sys.lang_sel_flow = 2;
        }
    break;
    case TITLE_TITLE:
        if (title_sys.alp + 0x10 < 0x80)
        {
            title_sys.alp += 0x10;
        }
        else
        {
            title_sys.alp = 0x80;
            title_sys.lang_sel_flow = 3;
        }
    break;
    case TITLE_TITLE_WAIT:
        title_sys.alp = 0x80;
    break;
    case TITLE_TITLE_WAIT2:
        if (title_sys.alp - 0x10 > 0)
        {
            title_sys.alp -= 0x10;
        }
        else
        {
            if (IsLoadEnd(init_load_id) != 0)
            {
                title_sys.lang_sel_flow = 5;
                title_sys.alp = 0;
            }
        }
    break;
    case TITLE_TITLE_SEL:
        // do nothing ...
    break;
    }

    if (title_sys.lang_sel_flow > 1)
    {
        if (title_sys.lang_sel_flow == 3)
        {
            if (*key_now[1] == 1)
            {
                SeStartFix(0, 0, 0x1000, 0x1000, 0);

                if (sys_wrk.language < 4)
                {
                    sys_wrk.language++;
                }
                else
                {
                    sys_wrk.language = 0;
                }

                MikuPan_RmlTitleApplyLanguage(sys_wrk.language);
                MikuPan_RmlOptionsApplyLanguage(sys_wrk.language);
                MikuPan_RmlModeSelectApplyLanguage(sys_wrk.language);
                MikuPan_RmlSavePointApplyLanguage(sys_wrk.language);
                MikuPan_RmlSaveLoadApplyLanguage(sys_wrk.language);
            }
            else if (*key_now[0] == 1)
            {
                SeStartFix(0, 0, 0x1000, 0x1000, 0);

                if (sys_wrk.language > 0)
                {
                    sys_wrk.language--;
                }
                else
                {
                    sys_wrk.language = 4;
                }

                MikuPan_RmlTitleApplyLanguage(sys_wrk.language);
                MikuPan_RmlOptionsApplyLanguage(sys_wrk.language);
                MikuPan_RmlModeSelectApplyLanguage(sys_wrk.language);
                MikuPan_RmlSavePointApplyLanguage(sys_wrk.language);
                MikuPan_RmlSaveLoadApplyLanguage(sys_wrk.language);
            }
            else if (*key_now[5] == 1)
            {
                SeStartFix(1, 0, 0x1000, 0x1000, 0);

                title_sys.lang_sel_flow = 4;

                mc_language = mc_language | sys_wrk.language;

                init_load_id = LoadReqLanguage(IG_MSG_E_OBJ, 0x84a000);
            }
        }

        SetSprFile3(0x1e90000, 0);

        n = 1;

        CopySprDToSpr(&ds, &logotex[n]);

        ds.zbuf = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1);
        ds.test = SCE_GS_SET_TEST_1(1, SCE_GS_ALPHA_GREATER, 0, SCE_GS_AFAIL_KEEP, 0, 0, 1, SCE_GS_DEPTH_GEQUAL);
        ds.pri = logotex[n].pri;
        ds.z = 0x0fffffff - logotex[n].pri;
        ds.x = logotex[n].x;
        ds.y = logotex[n].y;
        ds.r = 0x80;
        ds.g = 0x80;
        ds.b = 0x80;
        ds.alpha = title_sys.alp;

        DispSprD(&ds);

        for (i = 0; i < 5; i++)
        {
            n = i + 2;

            CopySprDToSpr(&ds, &logotex[n]);

            ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);
            ds.x = 0x140 - (int)(logotex[n].w / 2);
            ds.y = 0x20 + (i) * 0x50;

            if (cur_pos == i)
            {
                ds.r = 0x80;
                ds.g = 0x80;
                ds.b = 0x80;
            }
            else
            {
                ds.r = 0x20;
                ds.g = 0x20;
                ds.b = 0x20;
            }

            ds.alpha = title_sys.alp;

            DispSprD(&ds);
        }
    }

    return title_sys.lang_sel_flow == 5;
}
#endif

MIKUPAN_NAMESPACE_END
