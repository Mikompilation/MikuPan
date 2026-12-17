#include "mikupan/mikupan_region.h"
#include "common.h"
#include "typedefs.h"
#include "enums.h"
#include "ig_map.h"

#include "graphics/graph2d/effect_sub.h"
#include "graphics/graph2d/message.h"
#include "graphics/graph2d/tim2.h"
#include "graphics/graph2d/tim2_new.h"
#include "graphics/graph3d/sglib.h"
#include "ingame/event/ev_main.h"
#include "ingame/info/inf_disp.h"
#include "ingame/map/door_ctl.h"
#include "ingame/map/map_ctrl.h"
#include "ingame/menu/ig_menu.h"
#include "ingame/menu/ig_spd_menu.h"
#include "ingame/menu/item.h"
#include "main/glob.h"
#include "mikupan/mikupan_config.h"
#include "mikupan/io/mikupan_controller.h"
#include "mikupan/mikupan_memory.h"
#include "mikupan/mikupan_utils.h"
#include "mikupan/rendering/mikupan_gpu.h"
#include "mikupan/rendering/mikupan_renderer.h"
#include "mikupan/ui/mikupan_ui.h"
#include "os/eeiop/eese.h"


MIKUPAN_NAMESPACE_BEGIN

static void MapCntInit();
static void MapCntRenew();
static void MapModeInOut();
static void MapModeInOut2();
static void DspPlyrInMap(u_char alp);
static void MapScoop();
static void MapMove(u_char alp);
static void MikuPan_MapMouseInput(void);
static void MapInfo1(u_char alp);
static void MapInfo2(u_char alp);
static void MapPrint(short int mov_px, short int mov_py, u_char alp, u_char mini);
static void EnsureCommonMapSpriteFileUploaded();
static u_char EnsureMapSpriteTextures();
static void ClearMapSpriteTextures();
static MikuPan_TextureInfo *EnsureMapTextureForLabel(u_short label);
static MikuPan_TextureInfo *FindCachedMapTextureByTex0(uint64_t tex0_value);
static MikuPan_TextureInfo *LookupMapTextureForLabel(u_short label);
static void MiniMapUpdateLayout();
static float MapPos(float pos, u_char mini);
static void MiniMapPanel(u_char alp);
static void MiniMapFrame(u_char alp);
static void MiniMapClipBegin();
static void MiniMapClipEnd();
static void DrawMapExtendedShroud(u_char alp);
static u_short MapExtendedShroudSize(float value);
static void MapPlayer(short int mov_px, short int mov_py, u_char alp, u_char mini);
static void MapChrCtrl(float pos_x, float pos_y, u_char alp);
static void MapChrSet(u_char id, float pos_x, float pos_y, int rgb, u_char alp, float scl, int pri);
static void PutChrForMap(u_short chr_lbl, float pos_x, float pos_y, int rgb, u_char alp, float scl, int pri);
static void PutIcnForMap(u_short chr_lbl, short int pos_x, short int pos_y, short int rot, u_char alp, float scl);
static void PutIcnForMap2(u_char type, float pos_x, float pos_y, short int rot, u_char alp, float scl, u_char sz_ptn);
static void DspLayOut(short int pos_x, short int pos_y, u_char alpha);
static void MapTri(short int pos_x, short int pos_y, u_char alpha);
static u_char MapExstFlr(u_char id, u_char flr);
static void MapExistCHK();
static u_char MapMovableCHK();
static void SetLineStrip(int pri, u_char num, LINE_PRT *prot, u_short alp);
static void SetCircle(int pri, short int xo, short int yo, short int r, u_char dtl, u_char cr, u_char cg, u_char cb, u_char a);

u_char rm_in_flr1[29] = {
     0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13,
    14, 15, 16, 17, 19, 21, 22, 23, 25, 26, 27, 29, 36, 40,
    0xff,
};
u_char rm_in_flr2[12] = {
    3, 8, 9, 14, 17, 18, 20, 24, 35, 38, 41, 0xff,
};

#include "data/map_door_pos.h" // MAP_DOOR_POS map_door_pos[];
#include "data/map_svp_pos.h" // MAP_SVP_POS map_svp_pos[];

u_char rm_in_flr0[8] = { 28, 29, 30, 31, 32, 33, 34, 0xff };
u_char rm_in_flr3[2] = { 20, 0xff };

static FLSH_CORE flsh[3];

static MAP_CTRL map = {0};
static int mikupan_map_mouse_dragging = 0;
static float mikupan_map_drag_x_remainder = 0.0f;
static float mikupan_map_drag_y_remainder = 0.0f;

static void MikuPan_MapMouseInput(void)
{
    MikuPan_LegacyMouseState mouse;
    if (!MikuPan_LegacyMouseGetState(&mouse))
    {
        mikupan_map_mouse_dragging = 0;
        return;
    }

    const int over_map = MikuPan_LegacyMouseHit(20.0f, 82.0f, 600.0f, 270.0f);
    if (mouse.left_pressed && over_map)
    {
        mikupan_map_mouse_dragging = 1;
        mikupan_map_drag_x_remainder = 0.0f;
        mikupan_map_drag_y_remainder = 0.0f;
    }

    if (mikupan_map_mouse_dragging && mouse.left_down && mouse.moved)
    {
        const float scale = map.scl_now > 0 ? map.scl_now : 1.0f;
        mikupan_map_drag_x_remainder += mouse.dx * 10.0f / scale;
        mikupan_map_drag_y_remainder += mouse.dy * 10.0f / scale;
        const int move_x = (int)mikupan_map_drag_x_remainder;
        const int move_y = (int)mikupan_map_drag_y_remainder;
        if (move_x != 0 || move_y != 0)
        {
            map.mvx += move_x;
            map.mvy += move_y;
            mikupan_map_drag_x_remainder -= move_x;
            mikupan_map_drag_y_remainder -= move_y;
            map.line_alp = 100;
        }
    }

    if (mouse.left_released)
    {
        mikupan_map_mouse_dragging = 0;
    }

    if (mouse.right_pressed
        || (mouse.left_pressed && MikuPan_LegacyMouseHit(462.0f, 48.0f, 100.0f, 34.0f)))
    {
        MikuPan_QueueLegacyControllerButton(MIKUPAN_CONTROLLER_TRIANGLE);
    }
    else if (mouse.middle_pressed
             || mouse.wheel_y != 0
             || (mouse.left_pressed && MikuPan_LegacyMouseHit(462.0f, 18.0f, 100.0f, 30.0f)))
    {
        MikuPan_QueueLegacyControllerButton(MIKUPAN_CONTROLLER_CROSS);
    }
    else if (mouse.left_pressed && MikuPan_LegacyMouseHit(280.0f, 18.0f, 48.0f, 45.0f))
    {
        MikuPan_QueueLegacyControllerButton(MIKUPAN_CONTROLLER_L1);
    }
    else if (mouse.left_pressed && MikuPan_LegacyMouseHit(328.0f, 18.0f, 48.0f, 45.0f))
    {
        MikuPan_QueueLegacyControllerButton(MIKUPAN_CONTROLLER_R1);
    }
}


#define PI 3.1415927f

static const int MAP_COMMON_SPRITE_ADDRESS = 0x1ce0000;

#ifdef BUILD_EU_VERSION
static const int MAP_MENU_TOP_SPRITE_ADDRESS = 0x1d10000;
static const int MAP_PLAY_DATA_SPRITE_ADDRESS = 0x1d210c0;
static const int MAP_SPRITE_ADDRESS = 0x1e04000;
#else
static const int MAP_MENU_TOP_SPRITE_ADDRESS = 0x1d15600;
static const int MAP_PLAY_DATA_SPRITE_ADDRESS = 0x1d266c0;
static const int MAP_SPRITE_ADDRESS = PL_SMAP_PK2_ADDRESS;
#endif

/* All in PS2 640x448 units, so the minimap keeps the same share of the screen
 * height at every resolution. */
static const u_short MINIMAP_PANEL_W = 136;
static const u_short MINIMAP_PANEL_H = 136;
static const short int MINIMAP_SCREEN_MARGIN = 16;
static const u_short MINIMAP_FRAME_THICKNESS = 1;
static const u_short MINIMAP_CLIP_W = MINIMAP_PANEL_W - MINIMAP_FRAME_THICKNESS * 2;
static const u_short MINIMAP_CLIP_H = MINIMAP_PANEL_H - MINIMAP_FRAME_THICKNESS * 2;
static const int MINIMAP_CLIP_PACKET_PRI = 0x55000;
static const u_char MINIMAP_ALPHA = 86;
/* Map zoom in tenths, as MAP_CTRL::scl_now; the menu map uses 15 and 30. The
 * whole floor is 512 map units across, so this shows about a third of it. */
static const u_char MINIMAP_SCL_NOW = 8;
static const float MINIMAP_PLAYER_SCL = 1.2f;
/* Top-left corner of the panel, set by MiniMapUpdateLayout(). */
static short int minimap_panel_x = 0;
static short int minimap_panel_y = 0;
static u_char map_common_sprite_file_uploaded = 0;
static u_char map_sprite_textures_ready = 0;
static MikuPan_TextureInfo *map_sprite_textures[MAP_END + 1] = {0};

void NewgameMenuMapInit()
{
    return;
}

void LoadgameMenuMapInit()
{
    return;
}

void IngameMenuMapTextureCacheInit()
{
    EnsureCommonMapSpriteFileUploaded();
    EnsureMapSpriteTextures();
}

void StartMapModeInit()
{
    map.scl_mod = 0;
    map.scl_now = 15;
    map.mvx = map.mvy = 0;
    map.line_alp = 0;
    map.flr = map_wrk.floor;
    map.here_bak = 0xff;

    yw2d.map_flg = 0;

    MapExistCHK();

    yw2d.pad_lock = 1;

    ig_menu_wrk.csr[1] = 0;
}

void IngameMenuMap()
{
    IngameMenuMapDisp(spd_mnu.smap);

    if (yw2d.pad_lock == 0)
    {
        MikuPan_MapMouseInput();

        if (TRIANGLE_PRESSED() == 1)
        {
            SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 1);

            if (spd_mnu.smap == 0)
            {
                yw2d.out_mode_cnt = 0x15;
            }
            else
            {
                yw2d.menu_io_flg = 2;
                yw2d.menu_io_cnt = 20;
            }
        }
        else if (*key_now[0xd] == 1)
        {
            if (spd_mnu.smap != 0)
            {
                SeStartFix(SE_CANCEL, 0, 0x1000, 0x1000, 1);

                yw2d.menu_io_flg = 2;
                yw2d.menu_io_cnt = 20;
            }
        }
        else if (CROSS_PRESSED() == 1)
        {
            map.scl_mod = 1 - map.scl_mod;

            SeStartFix(SE_CLIC, 0, 0x1000, 0x1000, 1);
        }
        else if (R1_PRESSED() == 1)
        {
            if (map.visit_flr > 1)
            {
                SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 1);

                if (map.flr < 3)
                {
                    map.flr++;
                }
                else
                {
                    map.flr = 0;
                }

                while (MapMovableCHK() != 0)
                {
                    if (map.flr < 3)
                    {
                        map.flr++;
                    }
                    else
                    {
                        map.flr = 0;
                    }
                }
            }
        }
        else if (L1_PRESSED() == 1)
        {
            if (map.visit_flr > 1)
            {
                SeStartFix(SE_CSR0, 0, 0x1000, 0x1000, 1);

                if (map.flr != 0)
                {
                    map.flr--;
                }
                else
                {
                    map.flr = 3;
                }

                while (MapMovableCHK() != 0)
                {
                    if (map.flr != 0)
                    {
                        map.flr--;
                    }
                    else
                    {
                        map.flr = 3;
                    }
                }
            }
        }
    }
}

void IngameMenuMapDisp(u_char mod)
{
    MapCntInit();
    DrawMapExtendedShroud(128);

    if (mod == 0)
    {
        MapModeInOut();
    }

    if (yw2d.map_flg != 0)
    {
        DspPlyrInMap(yw2d.io_a[5]);
    }

    DspMenuTitle(yw2d.io_x[1], yw2d.io_y[1], yw2d.io_a[1], 0, 1);
    DspLayOut(0, 0, yw2d.io_a[4]);

    if (mod == 0)
    {
        MapModeInOut2();
    }

    MapCntRenew();
}

void IngameMenuMapEnsureSpriteFiles()
{
    SetSprFile(MikuPan_GetHostAddress(MAP_COMMON_SPRITE_ADDRESS));
    SetSprFile(MikuPan_GetHostAddress(MAP_MENU_TOP_SPRITE_ADDRESS));
    SetSprFile(MikuPan_GetHostAddress(MAP_PLAY_DATA_SPRITE_ADDRESS));
    SetSprFile(MikuPan_GetHostAddress(MAP_SPRITE_ADDRESS));
    EnsureMapSpriteTextures();
}

void IngameMiniMapDisp()
{
    MAP_CTRL map_bak;
    FLSH_CORE flsh_bak;

    if (mikupan_configuration.minimap_enabled == 0)
    {
        return;
    }

    if (ingame_wrk.mode != INGAME_MODE_NOMAL)
    {
        return;
    }

    if (ingame_wrk.game == 1 || (ingame_wrk.stts & 0x20) != 0 || ev_wrk.movie_on != 0)
    {
        return;
    }

    if (plyr_wrk.mode == PMODE_FINDER ||
        plyr_wrk.mode == PMODE_FINDER_IN ||
        plyr_wrk.mode == PMODE_FINDER_END ||
        MesStatusCheck() != 0)
    {
        return;
    }

    if (EnsureMapSpriteTextures() == 0)
    {
        return;
    }

    map_bak = map;
    flsh_bak = flsh[0];

    map.flr = map_wrk.floor;
    map.mvx = 0;
    map.mvy = 0;
    map.scl_now = MINIMAP_SCL_NOW;
    map.scl_mod = 0;
    map.line_alp = 0;

    MiniMapUpdateLayout();
    MapInfo1(MINIMAP_ALPHA);
    map.here_bak = map.here_id;
    MapPrint(0, 0, MINIMAP_ALPHA, 1);

    flsh[0] = flsh_bak;
    map = map_bak;
}

static void EnsureCommonMapSpriteFileUploaded()
{
    if (map_common_sprite_file_uploaded != 0)
    {
        return;
    }

    SetSprFile(MikuPan_GetHostAddress(MAP_COMMON_SPRITE_ADDRESS));
    map_common_sprite_file_uploaded = 1;
}

static u_char EnsureMapSpriteTextures()
{
    int label;
    u_char missing_texture;

    if (map_sprite_textures_ready != 0)
    {
        return 1;
    }

    SetSprFile(MikuPan_GetHostAddress(MAP_SPRITE_ADDRESS));

    missing_texture = 0;

    for (label = MAP_BACK_MASK1; label <= MAP_END; label++)
    {
        if (spr_dat[label].tex0 != 0 &&
            EnsureMapTextureForLabel((u_short)label) == NULL)
        {
            missing_texture = 1;
        }
    }

    if (missing_texture != 0 || map_sprite_textures[MAP_ID_00] == NULL)
    {
        ClearMapSpriteTextures();
        return 0;
    }

    map_sprite_textures_ready = 1;
    return 1;
}

static void ClearMapSpriteTextures()
{
    int label;
    int other_label;
    MikuPan_TextureInfo *texture_info;

    for (label = MAP_BACK_MASK1; label <= MAP_END; label++)
    {
        texture_info = map_sprite_textures[label];
        if (texture_info == NULL)
        {
            continue;
        }

        for (other_label = label + 1; other_label <= MAP_END; other_label++)
        {
            if (map_sprite_textures[other_label] == texture_info)
            {
                map_sprite_textures[other_label] = NULL;
            }
        }

        map_sprite_textures[label] = NULL;
        MikuPan_DeleteTexture(texture_info);
    }

    map_sprite_textures_ready = 0;
}

static MikuPan_TextureInfo *EnsureMapTextureForLabel(u_short label)
{
    uint64_t tex0_value;
    sceGsTex0 tex0;
    MikuPan_TextureInfo *texture_info;

    if (label > MAP_END || spr_dat[label].tex0 == 0)
    {
        return NULL;
    }

    if (map_sprite_textures[label] != NULL)
    {
        return map_sprite_textures[label];
    }

    tex0_value = spr_dat[label].tex0;
    texture_info = FindCachedMapTextureByTex0(tex0_value);

    if (texture_info == NULL)
    {
        tex0 = *(sceGsTex0 *)&spr_dat[label].tex0;
        texture_info = MikuPan_CreateStandaloneGLTexture(&tex0);
    }

    map_sprite_textures[label] = texture_info;
    return texture_info;
}

static MikuPan_TextureInfo *FindCachedMapTextureByTex0(uint64_t tex0_value)
{
    int label;

    for (label = MAP_BACK_MASK1; label <= MAP_END; label++)
    {
        if (map_sprite_textures[label] != NULL &&
            spr_dat[label].tex0 == tex0_value)
        {
            return map_sprite_textures[label];
        }
    }

    return NULL;
}

static MikuPan_TextureInfo *LookupMapTextureForLabel(u_short label)
{
    if (label > MAP_END)
    {
        return NULL;
    }

    return map_sprite_textures[label];
}

static void MapCntInit()
{
    return;
}

static void MapCntRenew()
{
    if (yw2d.inn_mode_cnt < 65535)
    {
        yw2d.inn_mode_cnt++;
    }

    if (yw2d.out_mode_cnt != 0)
    {
        yw2d.out_mode_cnt--;
    }
}

static void MapModeInOut()
{
    int i;
    float fade_in;
    float fade_out;

    if (yw2d.inn_mode_cnt < 11)
    {
        fade_in = (yw2d.inn_mode_cnt / 10.0f) * 128.0f;
        fade_out = (1.0f - yw2d.inn_mode_cnt / 10.0f) * 128.0f;

        yw2d.io_a[0] = fade_out;
        yw2d.io_a[1] = fade_in;
        yw2d.io_a[2] = fade_out;
        yw2d.io_a[3] = fade_out;
        yw2d.io_a[4] = fade_in;
        yw2d.io_a[5] = 0.0f;
        yw2d.io_a[6] = 128.0f;

        PlayerStatusYW(yw2d.io_a[0]);

        DspTopMenu(yw2d.io_x[3], yw2d.io_y[3], yw2d.io_a[3], 0);
        DspPlayData(yw2d.io_x[2], yw2d.io_y[2], yw2d.io_a[2], 1);

        if (yw2d.inn_mode_cnt == 10)
        {
            yw2d.map_flg = 1;
        }
    }
    else if (yw2d.inn_mode_cnt < 21)
    {
        fade_in = ((yw2d.inn_mode_cnt - 10) * 128) / 10.0f;

        yw2d.io_a[0] = 0.0f;
        yw2d.io_a[1] = 128.0f;
        yw2d.io_a[2] = 0.0f;
        yw2d.io_a[3] = 0.0f;
        yw2d.io_a[4] = 128.0f;
        yw2d.io_a[5] = fade_in;
        yw2d.io_a[6] = fade_in;

        if (yw2d.inn_mode_cnt == 20)
        {
            yw2d.pad_lock = 0;
        }
    }
    else if (yw2d.out_mode_cnt >= 11)
    {
        fade_out = ((yw2d.out_mode_cnt - 11) * 128) / 10.0f;
        yw2d.pad_lock = 1;
        yw2d.io_a[0] = 0.0f;
        yw2d.io_a[1] = 128.0f;
        yw2d.io_a[2] = 0.0f;
        yw2d.io_a[3] = 0.0f;
        yw2d.io_a[4] = 128.0f;
        yw2d.io_a[5] = fade_out;
        yw2d.io_a[6] = fade_out;

        if (yw2d.out_mode_cnt == 11)
        {
            yw2d.map_flg = 0;
        }
    }
    else if (yw2d.out_mode_cnt != 0)
    {
        fade_in = (1.0f - (yw2d.out_mode_cnt - 1) / 10.0f) * 128.0f;
        fade_out = ((yw2d.out_mode_cnt - 1) * 0x80) / 10.0f;

        yw2d.io_a[0] = fade_in;
        yw2d.io_a[1] = fade_out;
        yw2d.io_a[2] = fade_in;
        yw2d.io_a[3] = fade_in;
        yw2d.io_a[4] = fade_out;
        yw2d.io_a[5] = 0.0f;
        yw2d.io_a[6] = 128.0f;

        PlayerStatusYW(yw2d.io_a[0]);

        DspTopMenu(yw2d.io_x[3], yw2d.io_y[3], yw2d.io_a[3], 0);
        DspPlayData(yw2d.io_x[2], yw2d.io_y[2], yw2d.io_a[2], 1);

        if (yw2d.out_mode_cnt == 1)
        {
            ig_menu_wrk.mode = 7;

            IngameMenuModeSlctDispInit();

            yw2d.menu_io_flg = 0;
            yw2d.pad_lock = 0;
        }
    }
    else
    {
        for (i = 0; i < 7; i++)
        {
            XYAdefaultYW(i);
        }
    }
}

static void MapModeInOut2()
{
    if (yw2d.inn_mode_cnt < 11)
    {
        DspPlayData(yw2d.io_x[2], yw2d.io_y[2], yw2d.io_a[2], 0x2);
    }
    else if (yw2d.out_mode_cnt > 0 && yw2d.out_mode_cnt < 11)
    {
        DspPlayData(yw2d.io_x[2], yw2d.io_y[2], yw2d.io_a[2], 0x2);
    }
}

static void DspPlyrInMap(u_char alp)
{
    MapScoop();
    MapInfo1(alp);
    MapMove(alp);
    MapPrint((map.mvx * map.scl_now) / 10.0f, (map.mvy * map.scl_now) / 10.0f, alp, 0);
    MapInfo2(alp);
}

static void MapScoop()
{
    short int scl_cmp;
    short int scl_obj;

    scl_obj = (map.scl_mod + 1) * 15;
    scl_cmp = map.scl_now - scl_obj;

    if (map.scl_mod == 0)
    {
        if (scl_cmp - 1 > 0)
        {
            map.scl_now--;
        }
        else
        {
            map.scl_now = scl_obj;
        }
    }
    else
    {
        if (scl_cmp + 1 < 0)
        {
            map.scl_now++;
        }
        else
        {
            map.scl_now = scl_obj;
        }
    }
}

static void MapMove(u_char alp)
{
    short int pos_x;
    short int pos_y;
    short int mvx;
    short int mvy;
    u_char anacon;

    if (pad[0].id == 121)
    {
        anacon = pad[0].an_dir[0];
    }
    else
    {
        anacon = 0xff;
    }

    if (yw2d.pad_lock == 0)
    {
        if (DPAD_UP_PRESSED() != 0 || DPAD_DOWN_PRESSED() != 0 || DPAD_LEFT_PRESSED() != 0 || DPAD_RIGHT_PRESSED() != 0)
        {
            if (DPAD_UP_PRESSED() != 0)
            {
                map.mvy++;
            }

            if (DPAD_DOWN_PRESSED() != 0)
            {
                map.mvy--;
            }

            if (DPAD_LEFT_PRESSED() != 0)
            {
                map.mvx++;
            }

            if (DPAD_RIGHT_PRESSED() != 0)
            {
                map.mvx--;
            }

            if (map.line_alp + 4 < alp)
            {
                map.line_alp += 4;
            }
            else
            {
                map.line_alp = alp;
            }
        }
        else if (anacon != 0xff)
        {
            switch(anacon)
            {
            case 0:
                map.mvy++;
            break;
            case 2:
                map.mvx--;
            break;
            case 4:
                map.mvy--;
            break;
            case 6:
                map.mvx++;
            break;
            case 1:
                map.mvy++;
                map.mvx--;
            break;
            case 3:
                map.mvy--;
                map.mvx--;
            break;
            case 5:
                map.mvy--;
                map.mvx++;
            break;
            case 7:
                map.mvy++;
                map.mvx++;
            break;
            }

            if (map.line_alp + 4 < alp)
            {
                map.line_alp += 4;
            }
            else
            {
                map.line_alp = alp;
            }
        }
        else
        {
            if (map.line_alp - 4 > 0)
            {
                map.line_alp -= 4;
            }
            else
            {
                map.line_alp = 0;
            }
        }
    }

    if (alp < map.line_alp)
    {
        map.line_alp = alp;
    }

    pos_x = plyr_wrk.move_box.pos[0] / 100.0f;
    pos_y = plyr_wrk.move_box.pos[2] / 100.0f;

    mvx = pos_x - map.mvx;
    mvy = pos_y + map.mvy;

    if (mvy > 500)
    {
        map.mvy--;
    }

    if (mvy < 0)
    {
        map.mvy++;
    }

    if (mvx > 500)
    {
        map.mvx++;
    }

    if (mvx < 0)
    {
        map.mvx--;
    }
}

static void MapInfo1(u_char alp)
{
    float px;
    float py;
    u_char room_no;

    px = plyr_wrk.move_box.pos[0];
    py = plyr_wrk.move_box.pos[2];

    room_no = GetPointRoomNoFloor(plyr_wrk.move_box.pos[0] + 0.0f, plyr_wrk.move_box.pos[2] + 0.0f, map.flr);

    map.plyr_id = GetRoomIdFromRoomNoFloor(MAP_ROOM_DAT, room_no, map.flr);
    map.here_no = GetPointRoomNoFloor(px - map.mvx * 100, py + map.mvy * 100, map.flr);
    map.here_id = GetRoomIdFromRoomNoFloor(MAP_ROOM_DAT, map.here_no, map.flr);
}

static void MapInfo2(u_char alp)
{
    PutStringYW(26, map.flr, 325, 37, 0x808080, alp, 0x5000, 1);

    if (map.here_id < 42 && IsRoomPass(map.here_id) != 0 && MapExstFlr(map.here_id, map.flr) != 0)
    {
        PutStringYW(30, map.here_id, 320, 390, 0x808080, alp, 0x5000, 1);
    }
}

static void MapPrint(short int mov_px, short int mov_py, u_char alp, u_char mini)
{
    int i;
    int j;
    int id;
    short int center_x;
    short int center_y;
    float map_scl;
    float map_ox;
    float map_oy;
    float door_mx;
    float door_my;
    u_char door_stts;
    DOOR_STTS_MAP dsmp;
    float bg_scl;
    u_char num_i;
    u_char num_j;
    short int start_x;
    short int start_y;

    center_x = mini != 0 ? minimap_panel_x + MINIMAP_PANEL_W / 2 : 321;
    center_y = mini != 0 ? minimap_panel_y + MINIMAP_PANEL_H / 2 : 214;

    map_scl = map.scl_now / 10.0f;
    map_ox = (mov_px + center_x) - MapPos(map_scl * plyr_wrk.move_box.pos[0] / 100.0f, mini);
    map_oy = (mov_py + center_y) - MapPos(map_scl * (512.0f - (plyr_wrk.move_box.pos[2] * 0.99f) / 100.0f), mini);

    bg_scl = map.scl_now / 15.0f;

    if (mini != 0)
    {
        MiniMapPanel(alp);
        MiniMapClipBegin();
    }
    else
    {
        start_x = (short)map_ox % (short)(bg_scl * 160);
        start_y = (short)map_oy % (short)(bg_scl * 112);

        num_i = (u_char)(640 / (bg_scl * 160)) + 1;
        num_j = (u_char)(448 / (bg_scl * 112)) + 1;

        for (j = -1; j < num_j + 1; j++)
        {
            for (i = -1; i < num_i + 1; i++)
            {
                PutChrForMap(MAP_SEAT_PAPER,
                             start_x + (short)((i * 160) * bg_scl),
                             start_y + (short)((j * 112) * bg_scl),
                             0x808080, alp, bg_scl , 0x64000);
            }
        }
    }

    MapChrCtrl(map_ox, map_oy, alp);

    for (id = 0; id < 42; id++)
    {
        if (MapExstFlr(id, map.flr) == 0)
        {
            continue;
        }

        if (IsRoomPass(id) == 0)
        {
            continue;
        }

        for (i = 0; i < 7; i++)
        {
            if (map_svp_pos[i].room == id && map_svp_pos[i].flr == map.flr)
            {
                door_mx = map_ox + MapPos(map_scl * (map_svp_pos[i].px / 100.0f), mini);
                door_my = map_oy + MapPos(map_scl * (512 - map_svp_pos[i].py / 100.0f), mini);

                PutIcnForMap2(LIFEBAR_WAKU_3, door_mx, door_my, 0, alp, map.scl_now / 10.0f, 0);
            }
        }
    }

    for (i = 0; i < 77; i++)
    {
        if (GetDoorSttsForMap(&dsmp, map_door_pos[i].id, map_door_pos[i].flr) == 0)
        {
            continue;
        }

        switch(dsmp.stts)
        {
        case 0:
            door_stts = 0xff;
        break;
        case 1:
            door_stts = 0;
        break;
        case 2:
            door_stts = 1;
        break;
        case 3:
            door_stts = 2;
        break;
        case 4:
            door_stts = 3;
        break;
        default:
            door_stts = 0xff;
        break;
        }

        door_mx = map_ox + MapPos(map_scl * map_door_pos[i].px, mini);
        door_my = map_oy + MapPos(map_scl * (512 - map_door_pos[i].py), mini);

        if (door_stts != 0xff && map_door_pos[i].flr == map.flr)
        {
            if (i >= 5 && i <= 10)
            {
                PutIcnForMap2(door_stts, door_mx, door_my, -map_door_pos[i].rt, alp, (map.scl_now / 10.0f), 1);
            }
            else
            {
                PutIcnForMap2(door_stts, door_mx, door_my, -map_door_pos[i].rt, alp, (map.scl_now / 10.0f), 0);
            }
        }
    }

    if (map.flr == map_wrk.floor)
    {
        MapPlayer((mov_px + center_x) - 321, (mov_py + center_y) - 214, alp, mini);
    }

    if (mini != 0)
    {
        MiniMapClipEnd();
        MiniMapFrame(alp);
        return;
    }

    {
        float eff_hw, eff_hh;
        MikuPan_GetFullScreenHalfExtent(&eff_hw, &eff_hh);
        PolySquareYW(320.0f - eff_hw, 224.0f - eff_hh, (u_short)(eff_hw * 2.0f), (u_short)(eff_hh * 2.0f), 0, 128.0f - yw2d.io_a[6], 1.0f, 1.0f, 0x4b000, 0, 0, 0);
    }
    PutSpriteYW(MAP_BACK_MASK1, MAP_BACK_MASK4, 0.0f, 0.0f, 0.0f, 0x808080, 128.0f, 2.6890757f, 2.698795f, 1, 0xff, 1, 0, 0);
}

/// Anchors the minimap to the top-right corner of the visible screen, which on
/// widescreen lies outside the original 4:3 area.
static void MiniMapUpdateLayout()
{
    float half_w;
    float half_h;

    MikuPan_GetFullScreenHalfExtent(&half_w, &half_h);

    minimap_panel_x = (short int)(PS2_CENTER_X + half_w) - MINIMAP_SCREEN_MARGIN - MINIMAP_PANEL_W;
    minimap_panel_y = (short int)(PS2_CENTER_Y - half_h) + MINIMAP_SCREEN_MARGIN;
}

/// The menu map sits on whole PS2 pixels. The minimap scrolls with the player
/// all the time, so it keeps the fraction or it would visibly step.
static float MapPos(float pos, u_char mini)
{
    return mini != 0 ? pos : (float)(short int)pos;
}

static void MiniMapPanel(u_char alp)
{
    const float panel_alp = alp * 0.55f;

    PolySquareYW(minimap_panel_x, minimap_panel_y, MINIMAP_PANEL_W, MINIMAP_PANEL_H,
                 0x000000, panel_alp, 1.0f, 1.0f, 0x65000, 0, 0, 0);
}

static void MiniMapFrame(u_char alp)
{
    PolySquareYW(minimap_panel_x, minimap_panel_y, MINIMAP_PANEL_W, MINIMAP_FRAME_THICKNESS,
                 0x808080, alp, 1.0f, 1.0f, 0x54000, 0, 0, 0);
    PolySquareYW(minimap_panel_x, minimap_panel_y + MINIMAP_PANEL_H - MINIMAP_FRAME_THICKNESS,
                 MINIMAP_PANEL_W, MINIMAP_FRAME_THICKNESS,
                 0x808080, alp, 1.0f, 1.0f, 0x54000, 0, 0, 0);
    PolySquareYW(minimap_panel_x, minimap_panel_y, MINIMAP_FRAME_THICKNESS, MINIMAP_PANEL_H,
                 0x808080, alp, 1.0f, 1.0f, 0x54000, 0, 0, 0);
    PolySquareYW(minimap_panel_x + MINIMAP_PANEL_W - MINIMAP_FRAME_THICKNESS, minimap_panel_y,
                 MINIMAP_FRAME_THICKNESS, MINIMAP_PANEL_H,
                 0x808080, alp, 1.0f, 1.0f, 0x54000, 0, 0, 0);
}

static void MiniMapClipBegin()
{
    int render_w;
    int render_h;
    float viewport_x;
    float viewport_y;
    float viewport_w;
    float viewport_h;
    float viewport_scale;
    int x0;
    int y0;
    int x1;
    int y1;
    const short int clip_x = minimap_panel_x + MINIMAP_FRAME_THICKNESS;
    const short int clip_y = minimap_panel_y + MINIMAP_FRAME_THICKNESS;

    render_w = MikuPan_GetRenderResolutionWidth();
    render_h = MikuPan_GetRenderResolutionHeight();

    if (render_w <= 0 || render_h <= 0)
    {
        return;
    }

    MikuPan_GetPS2Viewport(render_w, render_h, &viewport_x, &viewport_y,
                           &viewport_w, &viewport_h, &viewport_scale);
    (void)viewport_w;
    (void)viewport_h;

    x0 = (int)(viewport_x + clip_x * viewport_scale);
    y0 = (int)(viewport_y + clip_y * viewport_scale);
    x1 = (int)(viewport_x + (clip_x + MINIMAP_CLIP_W) * viewport_scale + 0.999f);
    y1 = (int)(viewport_y + (clip_y + MINIMAP_CLIP_H) * viewport_scale + 0.999f);

    x0 = MikuPan_ClampInt(x0, 0, render_w);
    y0 = MikuPan_ClampInt(y0, 0, render_h);
    x1 = MikuPan_ClampInt(x1, 0, render_w);
    y1 = MikuPan_ClampInt(y1, 0, render_h);

    if (x1 <= x0 || y1 <= y0)
    {
        return;
    }

    MikuPan_FlushTexturedSpriteBatch();
    MikuPan_GPUSetScissor(x0, y0, x1 - x0, y1 - y0);
    SetScissor(MINIMAP_CLIP_PACKET_PRI, clip_x, clip_y / 2,
               MINIMAP_CLIP_W, (MINIMAP_CLIP_H + 1) / 2);
}

static void MiniMapClipEnd()
{
    MikuPan_FlushTexturedSpriteBatch();
    MikuPan_GPUDisableScissor();
    ResetScissor(MINIMAP_CLIP_PACKET_PRI);
}

static void DrawMapExtendedShroud(u_char alp)
{
    float eff_hw;
    float eff_hh;

    MikuPan_GetFullScreenHalfExtent(&eff_hw, &eff_hh);

    const float full_x = 320.0f - eff_hw;
    const float full_y = 224.0f - eff_hh;
    const u_short full_w = MapExtendedShroudSize(eff_hw * 2.0f);
    const u_short full_h = MapExtendedShroudSize(eff_hh * 2.0f);

    if (eff_hw > 320.0f)
    {
        const u_short rect_w = MapExtendedShroudSize(eff_hw - 320.0f);
        PolySquareYW(full_x, full_y, rect_w, full_h,
                     0, alp, 1.0f, 1.0f, 0x4b100, 0, 0, 0);
        PolySquareYW(636.0f, full_y, rect_w, full_h,
                     0, alp, 1.0f, 1.0f, 0x4b100, 0, 0, 0);
    }

    if (eff_hh > 224.0f)
    {
        const u_short rect_h = MapExtendedShroudSize(eff_hh - 224.0f);
        PolySquareYW(full_x, full_y, full_w, rect_h,
                     0, alp, 1.0f, 1.0f, 0x4b100, 0, 0, 0);
        PolySquareYW(full_x, 444.0f, full_w, rect_h,
                     0, alp, 1.0f, 1.0f, 0x4b100, 0, 0, 0);
    }
}

static u_short MapExtendedShroudSize(float value)
{
    if (value <= 0.0f)
    {
        return 0;
    }

    return (u_short) (value + 4.999f);
}

static void MapPlayer(short int mov_px, short int mov_py, u_char alp, u_char mini)
{
    int i;
    float now_rd;
    float scl;
    float x[3];
    float y[3];

    scl = mini != 0 ? MINIMAP_PLAYER_SCL : map.scl_now / 10.0f;

    for (i = 0; i < 3; i++)
    {
        now_rd = plyr_wrk.move_box.rot[1] - i * (2 * PI / 3);

        if (PI < now_rd)
        {
            now_rd -= PI * 2;
        }
        if (now_rd < -PI)
        {
            now_rd += PI * 2;
        }
        if (i == 0)
        {
            x[0] = MapPos(+scl * 7.0f * SgSinf(now_rd) + mov_px + 1.0f, mini);
            y[0] = MapPos(-scl * 7.0f * SgCosf(now_rd) + mov_py + -10.0f, mini);
        }
        else
        {
            x[i] = MapPos(+scl * 4.0f * SgSinf(now_rd) + mov_px + 1.0f, mini);
            y[i] = MapPos(-scl * 4.0f * SgCosf(now_rd) + mov_py + -10.0f, mini);
        }
    }

    SetTriangle(0x55000, x[0], y[0], x[1], y[1], x[2], y[2], 0xff, 0x0b, 0x00, alp);
}

static void MapChrCtrl(float pos_x, float pos_y, u_char alp)
{
    int id;
    int rgb;
    int red;

    for (id = 0; id < 42; id++)
    {
        if (MapExstFlr(id, map.flr) == 0)
        {
            continue;
        }

        if (IsRoomPass(id) == 0)
        {
            continue;
        }

        if (map.here_id != id)
        {
            MapChrSet(id, pos_x, pos_y, 0x808080, alp, map.scl_now / 10.0f, 0x5f000);
        }
        else
        {
            MapChrSet(id, pos_x, pos_y, 0x808080, alp, map.scl_now / 10.0f, 0x5f000);

            if (map.here_id != map.here_bak)
            {
                FlashStarYW(flsh, 0, 128, 90, 0xff);
                CLRtoRGB(&rgb, flsh[0].alpha, flsh[0].alpha, flsh[0].alpha);

                map.here_bak = map.here_id;
            }
            else
            {
                FlashStarYW(flsh, 0, 128, 90, 0x0);
                CLRtoRGB(&rgb, flsh[0].alpha, flsh[0].alpha, flsh[0].alpha);
            }

            red = ((224 - (rgb & 0xff)) << 16) + (rgb & 0xffff);

            if (map.here_id != 0xff)
            {
                MapChrSet(map.here_id, pos_x, pos_y, red, alp, map.scl_now / 10.0f, 0x5a000);
            }
        }
    }
}

static void MapChrSet(u_char id, float pos_x, float pos_y, int rgb, u_char alp, float scl, int pri)
{
    switch(id)
    {
    case 3:
        if (map.flr == 1)
        {
            PutChrForMap(MAP_ID_03, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 2)
        {
            PutChrForMap(MAP_AD_03, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    case 8:
        if (map.flr == 1)
        {
            PutChrForMap(MAP_ID_08, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 2)
        {
            PutChrForMap(MAP_AD_08, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    case 9:
        if (map.flr == 1)
        {
            PutChrForMap(MAP_ID_09, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 2)
        {
            PutChrForMap(MAP_AD_09, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    case 14:
        if (map.flr == 1)
        {
            PutChrForMap(MAP_ID_14, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 2)
        {
            PutChrForMap(MAP_AD_14, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    case 17:
        if (map.flr == 1)
        {
            PutChrForMap(MAP_ID_17, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 2)
        {
            PutChrForMap(MAP_AD_17, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    case 20:
        if (map.flr == 2)
        {
            PutChrForMap(MAP_AD_20, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 3)
        {
            PutChrForMap(MAP_ID_20, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    case 29:
        if (map.flr == 0)
        {
            PutChrForMap(MAP_AD_29, pos_x, pos_y, rgb, alp, scl, pri);
        }
        else if (map.flr == 1)
        {
            PutChrForMap(MAP_ID_29, pos_x, pos_y, rgb, alp, scl, pri);
        }
    break;
    default:
        PutChrForMap(MAP_ID_00 + id, pos_x, pos_y, rgb, alp, scl, pri);
    break;
    }
}

static void PutChrForMap(u_short chr_lbl, float pos_x, float pos_y, int rgb, u_char alp, float scl, int pri)
{
    DISP_SPRT ds;
    MikuPan_TextureInfo *texture_info;

    CopySprDToSpr(&ds, &spr_dat[chr_lbl]);

    ds.x += pos_x;
    ds.y += pos_y;

    ds.scw = scl;
    ds.sch = scl;

    ds.csx = pos_x;
    ds.csy = pos_y;

    ds.r = (u_int)rgb >> 16;
    ds.g = (u_int)rgb >>  8;
    ds.b = (u_int)rgb >>  0;

    ds.alpha = alp;

    ds.pri = pri; ds.z = 0xfffffff - pri;

    ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

    texture_info = LookupMapTextureForLabel(chr_lbl);
    if (texture_info != NULL)
    {
        DispSprDTextureInfo(&ds, texture_info);
    }
    else
    {
        DispSprD(&ds);
    }
}

static void PutIcnForMap(u_short chr_lbl, short int pos_x, short int pos_y, short int rot, u_char alp, float scl)
{
    DISP_SPRT ds;
    MikuPan_TextureInfo *texture_info;

    CopySprDToSpr(&ds, &spr_dat[chr_lbl]);

    ds.x = pos_x - (ds.w >> 1);
    ds.y = pos_y - (ds.h >> 1);

    ds.crx = pos_x;
    ds.cry = pos_y;

    ds.rot = rot;

    ds.scw = scl / 3.0f;
    ds.sch = scl / 3.0f;

    ds.csx = pos_x;
    ds.csy = pos_y;

    ds.pri = 0x55000;
    ds.z = 0xfffffff - ds.pri;

    ds.alpha = alp;

    ds.tex1 = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);

    texture_info = LookupMapTextureForLabel(chr_lbl);
    if (texture_info != NULL)
    {
        DispSprDTextureInfo(&ds, texture_info);
    }
    else
    {
        DispSprD(&ds);
    }
}

static void PutIcnForMap2(u_char type, float pos_x, float pos_y, short int rot, u_char alp, float scl, u_char sz_ptn)
{
    SQAR_DAT base;
    DISP_SQAR ds;

    if (type == 0xff)
    {
        return;
    }

    if (type != 99)
    {
        if (sz_ptn == 0x0)
        {
            base.w = (scl / 3.0f) * 22.0f;
            base.h = (scl / 3.0f) * 8.0f;
        }
        else
        {
            base.w = (scl / 3.0f) * 33.0f;
            base.h = (scl / 3.0f) * 8.0f;
        }

        switch (type)
        {
        case 0:
            base.r = 0xff;
            base.g = 0x60;
            base.b = 0x60;
        break;
        case 1:
            base.r = 0xff;
            base.g = 0xff;
            base.b = 0x60;
        break;
        case 2:
            base.r = 0x91;
            base.g = 0xff;
            base.b = 0x84;
        break;
        case 3:
            base.r = 0x80;
            base.g = 0x80;
            base.b = 0x80;
        break;
        }

        base.x = pos_x - (base.w >> 1);
        base.y = pos_y - (base.h >> 1);

        base.pri = 0x55000;

        base.alpha = alp;

        CopySqrDToSqr(&ds, &base);

        /* DISP_SQAR corners are integers: hold them in 1/16 pixel and scale
         * back, so the minimap's icons follow its sub-pixel scrolling. */
        for (int i = 0; i < 4; i++)
        {
            ds.x[i] = (int)((pos_x - (base.w >> 1) + ((i & 1) != 0 ? base.w : 0)) * 16.0f);
            ds.y[i] = (int)((pos_y - (base.h >> 1) + ((i & 2) != 0 ? base.h : 0)) * 16.0f);
        }

        ds.scw = 1.0f / 16.0f;
        ds.sch = 1.0f / 16.0f;

        ds.rot = rot;

        ds.crx = pos_x;
        ds.cry = pos_y;

        DispSqrD(&ds);
    }
    else
    {
        base.w = (scl / 3.0f) * 7.0f;
        base.h = (scl / 3.0f) * 7.0f;

        base.x = pos_x - (base.w >> 1);
        base.y = pos_y - (base.w >> 1);

        SetCircle(0x55000, base.x - 320, base.y - 224, (u_char)base.w, 18, 0x2d, 0xdf, 0xdf, alp);
    }
}

static void DspLayOut(short int pos_x, short int pos_y, u_char alpha)
{
    int i;
    LINE_PRT prot[20];
    SPRT_DAT ssd;
    DISP_SPRT ds;

    CmnWindow(0, pos_x, pos_y, alpha, 0x80);
    CmnWindow(2, pos_x, pos_y, alpha, 0x80);
    CmnWindow(1, pos_x, pos_y, alpha, 0x80);

    PutSpriteYW(MAP_FNT_PRESENT, MAP_FNT_PRESENT, pos_x, pos_y, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
    DrawButtonTex(0x1e000, 3, pos_x + 475, pos_y + 55, alpha);

    PutSpriteYW(MAP_DIRECTION, MAP_DIRECTION, pos_x, pos_y + 30, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
#ifdef BUILD_EU_VERSION
#else
    PutSpriteYW(MAP_FNT_DOT1, MAP_FNT_DOT2, pos_x, pos_y + 30, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
#endif
    PutSpriteYW(MAP_FNT_ZOOM, MAP_FNT_MOOV, pos_x, pos_y + 30, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);

    DrawButtonTex(0x1e000, 1, pos_x + 475, pos_y + 25, alpha);

#ifdef BUILD_EU_VERSION
#else
    ssd = spr_dat[MAP_FNT_DOT1];

    CopySprDToSpr(&ds, &ssd);

    ds.x = 514.0f;
    ds.y = 35.0f;

    ds.pri = 0xa000;
    ds.z = 0xfffffff - ds.pri;

    ds.alpha = alpha;

    DispSprD(&ds);
#endif

    ssd = spr_dat[MNU_GRB_CAP_EXIT];

    CopySprDToSpr(&ds, &ssd);

    ds.pri = 0xa000;
    ds.z = 0xfffffff - ds.pri;

#ifdef BUILD_EU_VERSION
    ds.x = 524.0f;
#else
    ds.scw = 0.9f;
    ds.sch = 1.0f;

    ds.csx = 548.0f;
    ds.csy = 22.0f;

    ds.x = 548.0f;
#endif
    ds.y = 22.0f;

    ds.alpha = alpha;

    DispSprD(&ds);

    if (map.visit_flr > 1)
    {
        PutSpriteYW(MAP_FNT_L1R1, MAP_FNT_L1R1, pos_x, pos_y + 30, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
#ifdef BUILD_EU_VERSION
#else
        PutSpriteYW(MAP_FNT_DOT3, MAP_FNT_DOT3, pos_x, pos_y + 30, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
#endif
        PutSpriteYW(MAP_FNT_CHANGE, MAP_FNT_CHANGE, pos_x, pos_y + 30, 0.0f, 0x808080, alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
    }

    for (i = 0; i < 20; i++)
    {
        prot[i].rgb = 0xc2a830;
        prot[i].x = 321.0f;
        prot[i].y = (i * 246) / 19.0f + 92.0f;
        prot[i].a = map.line_alp * SgSinf((i * PI) / 19.0f);
    }

    SetLineStrip(0x1000, 0x14, prot, alpha);

    for (i = 0; i < 20; i++)
    {
        prot[i].rgb = 0xc2a830;
        prot[i].x = (i * 306) / 19.0f + 167.0f;
        prot[i].y = 214.0f;
        prot[i].a = map.line_alp * 0.5f * SgSinf((i * PI) / 19.0f);
    }

    SetLineStrip(0x1000, 20, prot, alpha);

    MapTri(pos_x, pos_y, alpha);
}

static void MapTri(short int pos_x, short int pos_y, u_char alpha)
{
    int i;
    int rgb1[4];
    int rgb2[2];
    int flsh1;
    int flsh2;

    if (yw2d.pad_lock == 0)
    {
        FlashStarYW(flsh + 1, 64, 192, 60, 0);
        CLRtoRGB(&flsh1, flsh[1].alpha, flsh[1].alpha, flsh[1].alpha);
    }
    else
    {
        FlashStarYW(&flsh[1], 64, 192, 60, 0xff);
        CLRtoRGB(&flsh1, flsh[1].alpha, flsh[1].alpha, flsh[1].alpha);
    }

    flsh2 = 0x808080;

    for (i = 0; i < 4; i++)
    {
        rgb1[i] = flsh1;
    }

    for (i = 0; i < 2; i++)
    {
        rgb2[i] = flsh2;
    }

    PutSpriteYW(MAP_TRIANGLE1, MAP_TRIANGLE1, pos_x, pos_y, 0.0f, rgb1[0], alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
    PutSpriteYW(MAP_TRIANGLE2, MAP_TRIANGLE2, pos_x, pos_y, 0.0f, rgb1[1], alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
    PutSpriteYW(MAP_TRIANGLE3, MAP_TRIANGLE3, pos_x, pos_y, -90.0f, rgb1[2], alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
    PutSpriteYW(MAP_TRIANGLE4, MAP_TRIANGLE4, pos_x, pos_y, +90.0f, rgb1[3], alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);

    if (map.visit_flr > 1)
    {
        PutSpriteYW(MAP_CAPT_L1, MAP_CAPT_L1, pos_x, pos_y, 0.0f, rgb2[0], alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
        PutSpriteYW(MAP_CAPT_R1, MAP_CAPT_R1, pos_x, pos_y, 0.0f, rgb2[1], alpha, 1.0f, 1.0f, 0, 0xff, 1, 0, 0);
    }
}

static u_char MapExstFlr(u_char id, u_char flr)
{
    u_char rtrn;
    int i;

    rtrn = 0;
    i = 0;

    switch (flr)
    {
    case 0:
        while (rm_in_flr0[i] != 0xff)
        {
            if (rm_in_flr0[i] == id)
            {
                rtrn = 1;

                break;
            }

            i++;
        }
    break;
    case 1:
        while (rm_in_flr1[i] != 0xff)
        {
            if (rm_in_flr1[i] == id)
            {
                rtrn = 1;

                break;
            }

            i++;
        }
    break;
    case 2:
        while (rm_in_flr2[i] != 0xff)
        {
            if (rm_in_flr2[i] == id)
            {
                rtrn = 1;

                break;
            }

            i++;
        }
    break;
    case 3:
        while (rm_in_flr3[i] != 0xff)
        {
            if (rm_in_flr3[i] == id)
            {
                rtrn = 1;

                break;
            }

            i++;
        }
    break;
    }

    return rtrn;
}

static void MapExistCHK()
{
    int i;
    int id;
    u_char room_exist;

    map.movable = 0;
    map.visit_flr = 0;

    for (i = 0; i < 4; i++)
    {
        if (floor_exist[ingame_wrk.msn_no][i] == 0)
        {
            continue;
        }

        room_exist = 0;

        for (id = 0; id < 42; id++)
        {
            if (MapExstFlr(id, i) != 0)
            {
                room_exist += IsRoomPass(id);
            }
        }

        if (room_exist != 0)
        {
            map.movable |= 1 << i;
            map.visit_flr++;
        }
    }
}

static u_char MapMovableCHK()
{
    if (floor_exist[ingame_wrk.msn_no][map.flr] != 0)
    {
        return ((map.movable >> (map.flr)) & 0x1) ^ 1;
    }

    return 1;
}

static void SetLineStrip(int pri, u_char num, LINE_PRT *prot, u_short alp)
{
    int i;
    float div;
    int z;
    LINE_PRT tmp;
    u_int r; // not in STAB
    u_int g; // not in STAB
    u_int b; // not in STAB

    div = g_bInterlace ? 2.0f : 1.0f;

    Reserve2DPacket(pri);

    z = 0xfffffff - pri;

    pbuf[ndpkt].ul128 = u_long128_from_u64(0);
    pbuf[ndpkt++].ui32[0] = (DMAend | 4) + num * 2;

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(2, SCE_GS_FALSE, SCE_GS_FALSE, 0, SCE_GIF_PACKED, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GIF_PACKED_AD;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_CD, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0x80);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ALPHA_1;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ZBUF_1;

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(num, SCE_GS_TRUE, SCE_GS_TRUE, 66, SCE_GIF_PACKED, 2);
    pbuf[ndpkt++].ul64[1] = 0 \
        | SCE_GS_RGBAQ << (4 * 0) \
        | SCE_GS_XYZF2 << (4 * 1);

    for (i = 0; i < num; i++)
    {
        tmp.x = ((prot[i].x - 320) + 2048) * 16;
        tmp.y = ((prot[i].y - 224) / div + 2048) * 16;
        tmp.a = prot[i].a;

        r = (u_int)(prot[i].rgb & 0xff0000) >> 16;
        g = (u_int)(prot[i].rgb & 0x00ff00) >>  8;
        b = (u_int)(prot[i].rgb & 0x0000ff) >>  0;

        pbuf[ndpkt].ui32[0] = r;
        pbuf[ndpkt].ui32[1] = g;
        pbuf[ndpkt].ui32[2] = b;
        pbuf[ndpkt++].ui32[3] = tmp.a;

        pbuf[ndpkt].ui32[0] = tmp.x;
        pbuf[ndpkt].ui32[1] = tmp.y;
        pbuf[ndpkt].ui32[2] = z;
        pbuf[ndpkt++].ui32[3] = 0;
    }
}

static void SetCircle(int pri, short int xo, short int yo, short int r, u_char dtl, u_char cr, u_char cg, u_char cb, u_char a)
{
    float rad;
    float div;
    int i;
    int x[20];
    int y[20];
    int z;
    int mpri;

    div = g_bInterlace ? 2.0f : 1.0f;
    mpri = pri < 1 ? 0x1000 : pri;

    Reserve2DPacket(mpri);

    x[0] = (xo + 2048.0f) * 16;
    y[0] = (yo / div + 2048.0f) * 16;

    for (i = 1; i < dtl + 2; i++)
    {
        rad = (((i - 1) * 2) * PI) / dtl;
        x[i] = ((r * SgSinf(rad) + xo + 2048.0f) * 16);
        y[i] = ((r * SgCosf(rad) + yo) / div + 2048.0f) * 16;
    }

    z = 0xfffffff - mpri;

    pbuf[ndpkt].ul128 = u_long128_from_u64(0);
    pbuf[ndpkt++].ui32[0] = (DMAend | 4) + (dtl + 2) * 2;

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(2, SCE_GS_FALSE, SCE_GS_FALSE, 0, SCE_GIF_PACKED, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GIF_PACKED_AD;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_CD, SCE_GS_ALPHA_FIX, SCE_GS_ALPHA_CD, a);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ALPHA_1;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ZBUF_1;

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(dtl + 2, SCE_GS_TRUE, SCE_GS_TRUE, 69, SCE_GIF_PACKED, 2);
    pbuf[ndpkt++].ul64[1] = 0 \
        | SCE_GS_RGBAQ << (4 * 0) \
        | SCE_GS_XYZF2 << (4 * 1);

    for (i = 0; i < (dtl + 2); i++)
    {
        pbuf[ndpkt].ui32[0] = cr;
        pbuf[ndpkt].ui32[1] = cg;
        pbuf[ndpkt].ui32[2] = cb;
        pbuf[ndpkt++].ui32[3] = 0x80;

        pbuf[ndpkt].ui32[0] = x[i];
        pbuf[ndpkt].ui32[1] = y[i];
        pbuf[ndpkt].ui32[2] = z;
        pbuf[ndpkt++].ui32[3] = 0;
    }
}

void AngleForWin(int pri, short int xo, short int yo, short int r, u_char ptn)
{
    float px;
    float py;
    float rad;
    float div;
    int i;
    int x[20];
    int y[20];
    int z;
    int mpri;
    u_int val;

    div = g_bInterlace ? 2.0f : 1.0f;
    mpri = pri < 1 ? 0x1000 : pri;

    Reserve2DPacket(mpri);

    x[0] = (xo + 2048.0f) * 16;
    y[0] = (yo / div + 2048.0f) * 16;

    val = 18;

    for (i = 0; i < 10; i++)
    {
        rad = (i * PI) / val;
        switch (ptn) {
        case 0:
            px = (xo + r + -1) - r * SgSinf(rad);
            py = (yo + r + -1) - r * SgCosf(rad);
        break;
        case 1:
            px = ((xo - r) + 1) + r * SgCosf(rad);
            py = (yo + r + -1) - r * SgSinf(rad);
        break;
        case 2:
            px = (xo + r + -1) - r * SgCosf(rad);
            py = ((yo - r) + 1) + r * SgSinf(rad);
        break;
        case 3:
            px = ((xo - r) + 1) + r * SgSinf(rad);
            py = ((yo - r) + 1) + r * SgCosf(rad);
        break;
        }

        x[i+1] = ((px + 2048.0f) * 16);
        y[i+1] = ((py / div + 2048.0f) * 16);
    }

    if (i < 10) // ???
    {
        return;
    }

    z = 0xfffffff - mpri;

    pbuf[ndpkt].ul128 = u_long128_from_u64(0);
    pbuf[ndpkt++].ui32[0] = (DMAend | 26);

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(2, SCE_GS_FALSE, SCE_GS_FALSE, 0, SCE_GIF_PACKED, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GIF_PACKED_AD;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_CD, SCE_GS_ALPHA_FIX, SCE_GS_ALPHA_CD, 0x1);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ALPHA_1;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 0);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ZBUF_1;

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(11, SCE_GS_TRUE, SCE_GS_TRUE, 69, SCE_GIF_PACKED, 2);
    pbuf[ndpkt++].ul64[1] = 0 \
        | SCE_GS_RGBAQ << (4 * 0) \
        | SCE_GS_XYZF2 << (4 * 1);

    for (i = 0; i < 11; i++)
    {
        pbuf[ndpkt].ui32[0] = 0;
        pbuf[ndpkt].ui32[1] = 0;
        pbuf[ndpkt].ui32[2] = 0;
        pbuf[ndpkt++].ui32[3] = 1;

        pbuf[ndpkt].ui32[0] = x[i];
        pbuf[ndpkt].ui32[1] = y[i];
        pbuf[ndpkt].ui32[2] = z;
        pbuf[ndpkt++].ui32[3] = 0;
    }
}


MIKUPAN_NAMESPACE_END
