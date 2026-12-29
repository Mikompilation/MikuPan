#include "mikupan/mikupan_region.h"
#include "common.h"
#include "graphics/graph3d/sglib.h"
#include "mikupan/io/mikupan_file_c.h"
#include "mikupan/debug/mikupan_logging_c.h"

#include <common/ul_math.h>
#include <graphics/graph2d/effect.h>
#include <graphics/graph2d/effect_scr.h>
#include <graphics/graph2d/message.h>
#include <graphics/motion/mdlact.h>
#include <ingame/event/wan_soul.h>
#include <ingame/map/map_ctrl.h>
#include <ingame/menu/sp_menu.h>
#include <ingame/plyr/unit_ctl.h>
#include <math.h>
#include <sce/libvu0.h>
#include <sce/sifdev.h>

#ifdef MATCHING_DECOMP
#define INCLUDING_FROM_CAMERA_C
#include "mdlwork.h"
#undef INCLUDING_FROM_CAMERA_C
#else
#include "camera.h"
#include "enums.h"
#include "main/glob.h"
#include "mikupan/io/mikupan_controller.h"
#include "mikupan/io/mikupan_finder_gyro.h"
#include "mikupan/gameplay/mikupan_first_person.h"
#include "os/key_cnf.h"

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include "cimgui.h"

#define PI 3.1415928f


MIKUPAN_NAMESPACE_BEGIN

static u_short cam_no_save = 0;
static u_short compling = 0xFFFF;
static u_char cam_mode_old = 0;
static u_char req_rc_fade = 0;
static u_char drm_cam_req = 0;
static u_short drm_cam_tm = 0;
u_char DBG_cam_id_move_chk = 0;
u_char cd_edit_end = 0;
int msn_no = 0;
int renewal_data_chk = 0;
int renewal_data_chk_cnt = 0;
u_short cdcopy[2] = {0};
u_char cam_info_disp = 1;

#define DEG2RAD(x) ((float) (x) * PI / 180.0f)

MIKUPAN_NAMESPACE_END
#include "camera.h"
MIKUPAN_NAMESPACE_BEGIN

sceVu0FVECTOR adj_cam_pos = {100.0f, -1400.0f, -1200.0f, 0.0f};
int camera_third_person_enabled = 0;
float camera_third_person_distance = 900.0f;
float camera_third_person_height = 520.0f;
float camera_third_person_side = 120.0f;
float camera_third_person_look_ahead = 1100.0f;
float camera_third_person_interest_height = 360.0f;
float camera_third_person_fov_deg = 51.0f;
int camera_photo_mode_enabled = 0;
static CAMERA_DEBUG_PATH camera_debug_path = {0};

static int CameraThirdPersonCanOverride(void)
{
    switch (plyr_wrk.mode)
    {
        case PMODE_FINDER_IN:
        case PMODE_FINDER:
        case PMODE_FINDER_END:
        case PMODE_FIN_CAM:
            return 0;
        default:
            return 1;
    }
}

static void CameraThirdPersonFollowCtrl(void)
{
    MOVE_BOX *mb = &plyr_wrk.move_box;
    sceVu0FVECTOR cam_offset = {
        camera_third_person_side,
        -camera_third_person_height,
        -camera_third_person_distance,
        0.0f
    };
    sceVu0FVECTOR interest_offset = {
        camera_third_person_side * 0.35f,
        -camera_third_person_interest_height,
        camera_third_person_look_ahead,
        0.0f
    };
    sceVu0FVECTOR yaw_rot = {
        0.0f,
        mb->rot[1],
        0.0f,
        0.0f
    };

    RotFvector(yaw_rot, cam_offset);
    RotFvector(yaw_rot, interest_offset);

    sceVu0AddVector(camera.p, mb->pos, cam_offset);
    sceVu0AddVector(camera.i, mb->pos, interest_offset);

    camera.p[3] = 1.0f;
    camera.i[3] = 1.0f;
    camera.roll = PI;
    camera.fov = DEG2RAD(camera_third_person_fov_deg);
}

static void CameraDebugClear(void)
{
    camera_debug_path.active = 0;
    camera_debug_path.camera_path_points = 0;
    camera_debug_path.interest_path_points = 0;
}

static void CameraDebugCopyVector(sceVu0FVECTOR dst, const sceVu0FVECTOR src)
{
    dst[0] = src[0];
    dst[1] = src[1];
    dst[2] = src[2];
    dst[3] = src[3];
}

static void CameraDebugSetMapPoint(sceVu0FVECTOR dst, const u_short point[3])
{
    dst[0] = (float)(u_short)point[0];
    dst[1] = (float)(short)point[1];
    dst[2] = (float)(u_short)point[2];
    dst[3] = 0.0f;
}

static void CameraDebugSetFromMapInfo(const MAP_CAM_INFO *mci, const SgCAMERA *target)
{
    camera_debug_path.active = 1;
    camera_debug_path.kind = mci->kind;
    camera_debug_path.type = mci->type;
    camera_debug_path.change = mci->change;
    camera_debug_path.no = mci->no;
    camera_debug_path.no_old = mci->no_old;
    camera_debug_path.camera_path_points = 0;
    camera_debug_path.interest_path_points = 0;
    CameraDebugCopyVector(camera_debug_path.target_p, target->p);
    CameraDebugCopyVector(camera_debug_path.target_i, target->i);

    switch (mci->type)
    {
        case 0:
            camera_debug_path.camera_path_points = 1;
            camera_debug_path.interest_path_points = 1;
            CameraDebugSetMapPoint(camera_debug_path.camera_path[0], mci->mcd->p1);
            CameraDebugSetMapPoint(camera_debug_path.interest_path[0], mci->mcd->p0);
            break;
        case PMODE_FINDER:
            camera_debug_path.camera_path_points = 1;
            CameraDebugSetMapPoint(camera_debug_path.camera_path[0], mci->mcd->p0);
            break;
        case PMODE_DMG:
            camera_debug_path.camera_path_points = 2;
            camera_debug_path.interest_path_points = 1;
            CameraDebugSetMapPoint(camera_debug_path.camera_path[0], mci->mcd->p1);
            CameraDebugSetMapPoint(camera_debug_path.camera_path[1], mci->mcd->p2);
            CameraDebugSetMapPoint(camera_debug_path.interest_path[0], mci->mcd->p0);
            break;
        case 3:
            camera_debug_path.camera_path_points = 2;
            CameraDebugSetMapPoint(camera_debug_path.camera_path[0], mci->mcd->p0);
            CameraDebugSetMapPoint(camera_debug_path.camera_path[1], mci->mcd->p1);
            break;
        case 4:
            camera_debug_path.camera_path_points = 2;
            camera_debug_path.interest_path_points = 2;
            CameraDebugSetMapPoint(camera_debug_path.interest_path[0], mci->mcd->p0);
            CameraDebugSetMapPoint(camera_debug_path.interest_path[1], mci->mcd->p1);
            CameraDebugSetMapPoint(camera_debug_path.camera_path[0], mci->mcd->p2);
            CameraDebugSetMapPoint(camera_debug_path.camera_path[1], mci->mcd->p3);
            break;
        default:
            break;
    }
}

const CAMERA_DEBUG_PATH *CameraGetDebugPath(void)
{
    return &camera_debug_path;
}

u_short drm_cam_no[12] = {
    0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
    0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
};

// Below are serialized camera properties
// They represent properties and property data used on camera compile when new data is set.

u_int ncam_000[] = {4294967295};
u_int ncam_001[] = {1342188308, 4294967295};
u_int ncam_002[] = {34108, 4294967295};
u_int ncam_003[] = {34108, 4294967295};
u_int ncam_006[] = {1073749368, 4294967295};
u_int ncam_007[] = {1073743480, 4294967295};
u_int ncam_008[] = {1073742200, 4294967295};
u_int ncam_009[] = {1073752440, 4294967295};
u_int ncam_010[] = {1073751672, 4294967295};
u_int ncam_011[] = {1073749850, 1073750874, 4294967295};
u_int ncam_012[] = {1073750618, 4294967295};
u_int ncam_013[] = {1073751160, 4294967295};
u_int ncam_014[] = {1073752154, 4294967295};
u_int ncam_015[] = {1073753720, 4294967295};
u_int ncam_016[] = {1073838426, 4294967295};
u_int ncam_021[] = {1073778522, 4294967295};
u_int ncam_022[] = {1073778266, 4294967295};
u_int ncam_023[] = {42300, 4294967295};
u_int ncam_024[] = {37692, 4294967295};
u_int ncam_025[] = {41788, 42812, 4294967295};
u_int ncam_026[] = {42044, 42300, 4294967295};

u_int *ncam_comple_dat1[] = {
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_012, ncam_000, ncam_000, ncam_011,
    ncam_000, ncam_014, ncam_000, ncam_009, ncam_000, ncam_013, ncam_010,
    ncam_001, ncam_000, ncam_015, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_002, ncam_000, ncam_000, ncam_003, ncam_000,
    ncam_000, ncam_000, ncam_021, ncam_022, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_023, ncam_024, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_016, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000,
};

u_int *ncam_comple_dat2[] = {
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000,
};

u_int *ncam_comple_dat3[] = {
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000,
};

u_int *ncam_comple_dat4[] = {
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000, ncam_000,
    ncam_000, ncam_000, ncam_000,
};

u_int bcam_000[] = {4294967295};

u_int *bcam_comple_dat1[] = {
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000,
};

u_int *bcam_comple_dat2[] = {
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000,
};

u_int *bcam_comple_dat3[] = {
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000,
};

u_int *bcam_comple_dat4[] = {
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000, bcam_000,
    bcam_000, bcam_000, bcam_000,
};

u_short dc0000[] = {1, 65535};
u_short dc0010[] = {2, 9, 31, 32, 65535};
u_short dc0020[] = {3, 34, 35, 65535};
u_short dc0030[] = {11, 65535};
u_short dc0040[] = {5, 65535};
u_short dc0050[] = {4, 65535};
u_short dc0060[] = {6, 7, 8, 65535};
u_short dc0070[] = {13, 65535};
u_short dc0080[] = {14, 65535};
u_short dc0090[] = {12, 65535};
u_short dc0100[] = {15, 65535};
u_short dc0110[] = {16, 65535};
u_short dc0120[] = {18, 30, 65535};
u_short dc0130[] = {19, 65535};
u_short dc0140[] = {20, 65535};
u_short dc0150[] = {24, 65535};
u_short dc0160[] = {25, 65535};
u_short dc0170[] = {26, 65535};
u_short dc0180[] = {27, 65535};
u_short dc0190[] = {28, 65535};
u_short dc0200[] = {29, 65535};
u_short dc0210[] = {21, 65535};
u_short dc0220[] = {17, 65535};
u_short dc0230[] = {22, 65535};
u_short dc0240[] = {23, 65535};
u_short dc0250[] = {10, 65535};
u_short dc0260[] = {37, 65535};
u_short dc0270[] = {38, 65535};
u_short dc0280[] = {39, 65535};
u_short dc0290[] = {40, 65535};
u_short dc0300[] = {41, 65535};
u_short dc0310[] = {42, 65535};
u_short dc0320[] = {43, 65535};
u_short dc0330[] = {44, 65535};
u_short dc0340[] = {45, 65535};
u_short dc0350[] = {46, 65535};
u_short dc0360[] = {47, 65535};
u_short dc0370[] = {48, 65535};
u_short dc0380[] = {49, 65535};
u_short dc0390[] = {50, 65535};
u_short dc0400[] = {51, 65535};
u_short dc0410[] = {52, 65535};
u_short dc0420[] = {53, 65535};
u_short dc0430[] = {54, 65535};
u_short dc0440[] = {55, 65535};
u_short dc0450[] = {56, 65535};
u_short dc0460[] = {57, 65535};
u_short dc0470[] = {58, 65535};
u_short dc0480[] = {59, 65535};
u_short dc0490[] = {60, 65535};
u_short dc0500[] = {131, 65535};
u_short dc0510[] = {68, 65535};
u_short dc1000[] = {61, 65535};
u_short dc1010[] = {62, 65535};
u_short dc1020[] = {63, 65535};
u_short dc1030[] = {64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 65535};
u_short dc1040[] = {75, 65535};
u_short dc1050[] = {76, 65535};
u_short dc1060[] = {77, 65535};
u_short dc1070[] = {78, 65535};
u_short dc1080[] = {79, 65535};
u_short dc1090[] = {80, 65535};
u_short dc1100[] = {81, 65535};
u_short dc1110[] = {82, 65535};
u_short dc1120[] = {83, 65535};
u_short dc1130[] = {84, 65535};
u_short dc1140[] = {85, 65535};
u_short dc1150[] = {86, 65535};
u_short dc1160[] = {87, 65535};
u_short dc1170[] = {88, 65535};
u_short dc1180[] = {89, 65535};
u_short dc1190[] = {90, 65535};
u_short dc1200[] = {91, 65535};
u_short dc1210[] = {92, 65535};
u_short dc1220[] = {93, 65535};
u_short dc1230[] = {94, 65535};
u_short dc1240[] = {95, 65535};
u_short dc1250[] = {96, 65535};
u_short dc1260[] = {97, 65535};
u_short dc1270[] = {98, 65535};
u_short dc1280[] = {65535};
u_short dc1290[] = {65535};
u_short dc2000[] = {101, 65535};
u_short dc2010[] = {102, 65535};
u_short dc2020[] = {103, 65535};
u_short dc2030[] = {104, 65535};
u_short dc2040[] = {105, 65535};
u_short dc2050[] = {106, 65535};
u_short dc2060[] = {108, 65535};
u_short dc2070[] = {151, 65535};
u_short dc2080[] = {152, 65535};
u_short dc2090[] = {65535};
u_short dc2100[] = {65535};
u_short dc2110[] = {65535};
u_short dc2120[] = {65535};
u_short dc2130[] = {65535};
u_short dc2140[] = {65535};
u_short dc2150[] = {65535};
u_short dc2160[] = {65535};
u_short dc2170[] = {65535};
u_short dc2180[] = {65535};
u_short dc2190[] = {65535};
u_short dc2200[] = {65535};
u_short dc2210[] = {65535};
u_short dc2220[] = {65535};
u_short dc2230[] = {65535};
u_short dc2240[] = {65535};
u_short dc2250[] = {65535};
u_short dc2260[] = {65535};
u_short dc2270[] = {65535};
u_short dc2280[] = {65535};
u_short dc2290[] = {65535};
u_short dc3000[] = {151, 65535};
u_short dc3010[] = {152, 65535};
u_short dc3020[] = {153, 65535};
u_short dc3030[] = {65535};
u_short dc3040[] = {65535};
u_short dc3050[] = {65535};
u_short dc3060[] = {65535};
u_short dc3070[] = {65535};
u_short dc3080[] = {65535};
u_short dc3090[] = {65535};
u_short dc3100[] = {65535};
u_short dc3110[] = {65535};
u_short dc3120[] = {65535};
u_short dc3130[] = {65535};
u_short dc3140[] = {65535};
u_short dc3150[] = {65535};
u_short dc3160[] = {65535};
u_short dc3170[] = {65535};
u_short dc3180[] = {65535};
u_short dc3190[] = {65535};
u_short dc3200[] = {65535};
u_short dc3210[] = {65535};
u_short dc3220[] = {65535};
u_short dc3230[] = {65535};
u_short dc3240[] = {65535};
u_short dc3250[] = {65535};
u_short dc3260[] = {65535};
u_short dc3270[] = {65535};
u_short dc3280[] = {65535};
u_short dc3290[] = {65535};

u_short *dc_no_tbl0[] = {
    dc0000, dc0010, dc0020, dc0030, dc0040, dc0050, dc0060, dc0070, dc0080,
    dc0090, dc0100, dc0110, dc0120, dc0130, dc0140, dc0150, dc0160, dc0170,
    dc0180, dc0190, dc0200, dc0210, dc0220, dc0230, dc0240, dc0250, dc0260,
    dc0270, dc0280, dc0290, dc0300, dc0310, dc0320, dc0330, dc0340, dc0350,
    dc0360, dc0370, dc0380, dc0390, dc0400, dc0410, dc0420, dc0430, dc0440,
    dc0450, dc0460, dc0470, dc0480, dc0490, dc0500, dc0510,
};

u_short *dc_no_tbl1[] = {
    dc1000, dc1010, dc1020, dc1030, dc1040, dc1050, dc1060, dc1070,
    dc1080, dc1090, dc1100, dc1110, dc1120, dc1130, dc1140, dc1150,
    dc1160, dc1170, dc1180, dc1190, dc1200, dc1210, dc1220, dc1230,
    dc1240, dc1250, dc1260, dc1270, dc1280, dc1290,
};

u_short *dc_no_tbl2[] = {
    dc2000, dc2010, dc2020, dc2030, dc2040, dc2050, dc2060, dc2070,
    dc2080, dc2090, dc2100, dc2110, dc2120, dc2130, dc2140, dc2150,
    dc2160, dc2170, dc2180, dc2190, dc2200, dc2210, dc2220, dc2230,
    dc2240, dc2250, dc2260, dc2270, dc2280, dc2290,
};

u_short *dc_no_tbl3[] = {
    dc3000, dc3010, dc3020, dc3030, dc3040, dc3050, dc3060, dc3070,
    dc3080, dc3090, dc3100, dc3110, dc3120, dc3130, dc3140, dc3150,
    dc3160, dc3170, dc3180, dc3190, dc3200, dc3210, dc3220, dc3230,
    dc3240, dc3250, dc3260, dc3270, dc3280, dc3290,
};

u_int dcam_000[] = {4294967295};

u_int *dcam_comple_dat1[] = {
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
};

u_int *dcam_comple_dat2[] = {
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
};

u_int *dcam_comple_dat3[] = {
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
};

u_int *dcam_comple_dat4[] = {
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
    dcam_000, dcam_000, dcam_000, dcam_000, dcam_000, dcam_000,
};

void CameraMain()
{
    float fov = DEG2RAD(51.0f);

    CameraDebugClear();

    MikuPan_FirstPersonBeginFrame();

    if (dbg_wrk.cam_mode == 1 && DBG_cam_id_move_chk == 0)
    {
        cam_id_move.i[0] = camera.i[0];
        cam_id_move.i[1] = camera.i[1];
        cam_id_move.i[2] = camera.i[2];
        cam_id_move.i[3] = camera.i[3];

        cam_id_move.p[0] = camera.p[0];
        cam_id_move.p[1] = camera.p[1];
        cam_id_move.p[2] = camera.p[2];
        cam_id_move.p[3] = camera.p[3];

        cam_id_move.rot_x[0] = 0.0f;
        cam_id_move.rot_x[1] = 0.0f;
        cam_id_move.rot_x[2] = 0.0f;
        cam_id_move.rot_x[3] = 0.0f;

        cam_id_move.rot_y[0] = 0.0f;
        cam_id_move.rot_y[1] = 0.0f;
        cam_id_move.rot_y[2] = 0.0f;
        cam_id_move.rot_y[3] = 0.0f;

        GetTrgtRot(camera.p, camera.i, cam_id_move.rot_x, 1);
        GetTrgtRot(camera.p, camera.i, cam_id_move.rot_y, 2);

        plyr_adj[0] = plyr_adj[1] = plyr_adj[2] = plyr_adj[3] = 0;

        cam_type = 0;
        cd_step = 0;
        cam_id = 0;
        cd_edit_end = 0;
    }

    if (dbg_wrk.cam_mode == 1)
    {
        DBG_cam_id_move_chk = 1;
    }
    else
    {
        DBG_cam_id_move_chk = 0;
    }

    if (DBG_cam_id_move_chk)
    {
        CameraIdMoveCtrl();
        return;
    }

    MikuPan_FirstPersonUpdateToggle();

    plyr_wrk.pr_info.cam_type = 0xff;

    if (plyr_wrk.ap_timer != 0 || SaveCamChk() != 0
        || SoulTellingCameraInCtrl() != 0)
    {
        return;
    }

    switch (plyr_wrk.mode)
    {
        case PMODE_FINDER_IN:
            FinderInCameraCtrl();
            cam_mode_old = 6;
            break;
        case PMODE_FIN_CAM:
            if (ene_wrk[plyr_wrk.rock_trgt].sta & 1
                && ene_wrk[plyr_wrk.rock_trgt].tr_rate != 0)
            {
                camera.i[0] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[0];
                camera.i[1] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[1];
                camera.i[2] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[2];
                camera.i[3] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[3];
            }
            break;
        case PMODE_FINDER:
            if (cam_mode_old != 1)
            {
                camera.fov = fov;
            }
            FinderModeCameraCtrl();
            cam_mode_old = 1;
            break;
        case PMODE_DMG:
        case PMODE_PRE_DMG:
            PlyrDmgCameraCtrl();
            cam_mode_old = 2;
            break;
        default:
            if (plyr_wrk.cond == 2)
            {
                KonwakuCamCtrl();
                cam_mode_old = 0;
            }
            else
            {
                NormalCameraCtrl();
                cam_mode_old = 0;
            }
            break;
    }

    plyr_wrk.pr_info.camera_no_old = plyr_wrk.pr_info.camera_no;
    plyr_wrk.pr_info.camera_btl_old = plyr_wrk.pr_info.camera_btl;
    plyr_wrk.pr_info.camera_drm_old = plyr_wrk.pr_info.camera_drm;

    if (MikuPan_FirstPersonCameraCtrl())
    {
    }
    else if (camera_third_person_enabled && CameraThirdPersonCanOverride())
    {
        CameraThirdPersonFollowCtrl();
    }

    FinderInOverRapCtrl();
    QuakeCamera();
}

void KonwakuCamCtrl()
{
    sceVu0FVECTOR rv;
    sceVu0FVECTOR tv;

    tv[0] = 0.0f;
    tv[1] = -500.0f;
    tv[2] = 800.0f;
    tv[3] = 0.0f;

    RotFvector(plyr_wrk.move_box.rot, tv);
    sceVu0AddVector(camera.i, plyr_wrk.move_box.pos, tv);

    tv[0] = 0.0f;
    tv[1] = -950.0f;
    tv[2] = -400.0f;
    tv[3] = 0.0f;

    RotFvector(plyr_wrk.move_box.rot, tv);
    sceVu0AddVector(camera.p, plyr_wrk.move_box.pos, tv);

    camera.roll = PI;
    camera.fov = DEG2RAD(44.0f);
}

void FinderInCameraCtrl()
{
    sceVu0FVECTOR tv;
    sceVu0FVECTOR rv;
    static sceVu0FVECTOR pv;
    static sceVu0FVECTOR iv;
    static u_char time = 0;

    if ((plyr_wrk.sta & 4) != 0)
    {
        plyr_wrk.sta &= ~0x4;

        time = 25;

        if (plyr_wrk.move_box.rspd[1] != 0)
        {
            plyr_wrk.move_box.rspd[1] /= 25;
        }
    }
    if (time == 0)
    {
        plyr_wrk.mode = PMODE_FINDER;

        plyr_wrk.move_box.rspd[0] = 0;
        plyr_wrk.move_box.rspd[1] = 0;
        plyr_wrk.move_box.rspd[2] = 0;
        plyr_wrk.move_box.rspd[3] = 0;

        SetDebugMenuSwitch(0);
    }
    else
    {
        time -= 1;

        if (plyr_wrk.move_box.rspd[1] != 0)
        {
            plyr_wrk.move_box.rot[1] += plyr_wrk.move_box.rspd[1];

            RotLimitChk(&plyr_wrk.move_box.rot[1]);
        }

        if (time == 1)
        {
            ReqFinderInOverRap(30);
        }
    }
}

void NormalCameraCtrl()
{
    MAP_CAM_INFO mci;
    SgCAMERA tc = {0};
    SgCAMERA tc2 = {0};
    static SgCAMERA oc;

    if (dbg_wrk.cam_mode == 2)
    {
        tc.i[0] = plyr_wrk.move_box.pos[0];
        tc.i[1] = plyr_wrk.move_box.pos[1];
        tc.i[2] = plyr_wrk.move_box.pos[2];
        tc.i[3] = plyr_wrk.move_box.pos[3];

        tc.p[0] = plyr_wrk.move_box.pos[0];
        tc.p[1] = plyr_wrk.move_box.pos[1];
        tc.p[2] = plyr_wrk.move_box.pos[2];
        tc.p[3] = plyr_wrk.move_box.pos[3];

        sceVu0AddVector(tc.p, tc.p, adj_cam_pos);
        tc.roll = PI;
        tc.fov = DEG2RAD(44.0f);
    }
    else
    {
        DramaCameraReqCtrl();

        if (GetCameraInfo(&mci) != 0)
        {
            return;
        }

        if (mci.change != 0)
        {
            plyr_wrk.cp_old[0] = camera.p[0];
            plyr_wrk.cp_old[1] = camera.p[1];
            plyr_wrk.cp_old[2] = camera.p[2];
            plyr_wrk.cp_old[3] = camera.p[3];
        }

        switch (mci.type)
        {
            case 0:
                SetCamPos0(&tc, &mci);
                break;
            case PMODE_FINDER:
                SetCamPos1(&tc, &mci);
                break;
            case PMODE_DMG:
                SetCamPos2(&tc, &mci);
                break;
            case 3:
                SetCamPos3(&tc, &mci);
                break;
            case 4:
                SetCamPos4(&tc, &mci);
                break;
            case 5:
                SetCamPos5(&tc, &mci);
                break;
        }

        tc2 = tc;
        CameraDebugSetFromMapInfo(&mci, &tc2);

        CompleCameraPos(&tc, &oc, &mci);

        oc = tc2;
    }

    camera.i[0] = tc.i[0];
    camera.i[1] = tc.i[1];
    camera.i[2] = tc.i[2];
    camera.i[3] = tc.i[3];

    camera.p[0] = tc.p[0];
    camera.p[1] = tc.p[1];
    camera.p[2] = tc.p[2];
    camera.p[3] = tc.p[3];

    camera.roll = tc.roll;
    camera.fov = tc.fov;

    plyr_wrk.prot = GetTrgtRotY(camera.p, plyr_wrk.move_box.pos);
}

/// Updates MapCamInfo with new data
int GetCameraInfo(MAP_CAM_INFO *mci)
{
    static u_char kind_old = 0;

    mci->change = 0;

    GetCameraData(kind_old, mci);
    if ((kind_old != 2 && drm_cam_req != 0)
        || ((kind_old == 2 && drm_cam_req == 0)
            || plyr_wrk.pr_info.camera_door != 0xffff
            || mci->no != mci->no_old))
    {
        mci->change = 1;

        if (drm_cam_req != 0)
        {
            if (kind_old == 2)
            {
                mci->change = 0;
            }

            mci->kind = 2;
        }
        else if (plyr_wrk.pr_info.camera_door != 0xffff)
        {
            mci->change = 0;
            mci->kind = 3;
        }
        else
        {
            if (plyr_wrk.sta & 1)
            {
                mci->kind = 1;
            }
            else
            {
                mci->kind = 0;
            }
        }

        if (dbg_wrk.cam_mode == 0)
        {
            switch (dbg_wrk.cam_hold_mode)
            {
                case PMODE_FINDER:
                    mci->kind = 1;
                    break;
                case PMODE_DMG:
                    mci->kind = 2;
                    break;
            }
        }

        if (mci->kind != kind_old)
        {
            compling = 0xffff;
            GetCameraData(mci->kind, mci);
        }

        kind_old = mci->kind;
    }
    else
    {
        mci->kind = kind_old;
    }

    plyr_wrk.pr_info.cam_type = mci->kind;

    return 0;
}

/// Updates MapCamInfo with new data
void GetCameraData(u_char kind, MAP_CAM_INFO *mci)
{
    switch (kind)
    {
        case 0:
            mci->no = plyr_wrk.pr_info.camera_no;
            mci->no_old = plyr_wrk.pr_info.camera_no_old;
            mci->mcd = &map_cam_dat[mci->no];
            mci->type = map_cam_dat[mci->no].type;
            break;
        case PMODE_FINDER:
            mci->no = plyr_wrk.pr_info.camera_btl;
            mci->no_old = plyr_wrk.pr_info.camera_btl_old;
            mci->mcd = &map_cam_dat2[mci->no];
            mci->type = map_cam_dat2[mci->no].type;
            break;
        case PMODE_DMG:
            mci->no = plyr_wrk.pr_info.camera_drm;
            mci->no_old = plyr_wrk.pr_info.camera_drm_old;
            mci->mcd = &map_cam_dat3[mci->no];
            mci->type = map_cam_dat3[mci->no].type;
            break;
        case 3:
            mci->no = plyr_wrk.pr_info.camera_door;
            mci->no_old = plyr_wrk.pr_info.camera_door_old;
            mci->mcd = &map_cam_dat4[mci->no];
            mci->type = map_cam_dat4[mci->no].type;
            break;
    }
}

// SetCamPos functions Represent the type of motions
// The camera can do to follow the set interest
void SetCamPos0(SgCAMERA *tc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tv;

    GetMCLocalPosPer(0, 0, 0xff);

    tc->i[1] = (short) mci->mcd->p0[1];
    tc->i[0] = mci->mcd->p0[0];
    tc->i[2] = mci->mcd->p0[2];

    tv[3] = 0.0f;

    tc->i[3] = tv[3] = 0.0f;

    tv[0] = mci->mcd->p1[0];
    tv[1] = (short) mci->mcd->p1[1];
    tv[2] = mci->mcd->p1[2];
    tv[3] = tc->i[3];

    tc->p[0] = tv[0];
    tc->p[1] = tv[1];
    tc->p[2] = tv[2];
    tc->p[3] = tv[3];

    tc->roll = mci->mcd->roll[0];
    tc->fov = mci->mcd->fov[0];
}

void SetCamPos1(SgCAMERA *tc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tv2;
    static sceVu0FVECTOR tv = {0.0f, 0.0f, 0.0f, 0.0f};

    GetMCLocalPosPer(0, 0, 0xff);

    if (mci->change != 0)
    {
        tv[0] = (short) mci->mcd->p1[0];
        tv[1] = (short) mci->mcd->p1[1];
        tv[2] = (short) mci->mcd->p1[2];
        tv[3] = 0.0f;

        RotFvector(plyr_wrk.move_box.rot, tv);
    }

    sceVu0AddVector(tv2, plyr_wrk.move_box.pos, tv);

    tc->i[0] = tv2[0];
    tc->i[1] = tv2[1] + -400.0f;
    tc->i[2] = tv2[2];
    tc->i[3] = tv2[3];

    tv2[0] = mci->mcd->p0[0];
    tv2[1] = (short) mci->mcd->p0[1];
    tv2[2] = mci->mcd->p0[2];
    tv2[3] = 0.0f;

    tc->p[0] = tv2[0];
    tc->p[1] = tv2[1];
    tc->p[2] = tv2[2];
    tc->p[3] = tv2[3];

    tc->roll = mci->mcd->roll[0];
    tc->fov = mci->mcd->fov[0];
}

void SetCamPos2(SgCAMERA *tc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tv;
    sceVu0FVECTOR bv;
    float per;

    tv[0] = (u_short) mci->mcd->p0[0];
    tv[1] = (short) mci->mcd->p0[1];
    tv[2] = (u_short) mci->mcd->p0[2];
    tv[3] = 0.0f;

    tc->i[0] = tv[0];
    tc->i[1] = tv[1];
    tc->i[2] = tv[2];
    tc->i[3] = tv[3];

    per = GetMCLocalPosPer(mci->no, mci->kind, mci->mcd->id);

    tv[0] = ((u_short) mci->mcd->p2[0] - (u_short) mci->mcd->p1[0]) * per;
    tv[1] = ((short) mci->mcd->p2[1] - (short) mci->mcd->p1[1]) * per;
    tv[2] = ((u_short) mci->mcd->p2[2] - (u_short) mci->mcd->p1[2]) * per;
    tv[3] = 0.0f;

    bv[0] = (u_short) mci->mcd->p1[0];
    bv[1] = (short) mci->mcd->p1[1];
    bv[2] = (u_short) mci->mcd->p1[2];
    bv[3] = 0.0f;

    sceVu0AddVector(tc->p, bv, tv);

    if (mci->mcd->roll[1] != 0.0f)
    {
        bv[0] = mci->mcd->roll[1] - mci->mcd->roll[0];

        RotLimitChk(bv);

        bv[0] *= per;
        tc->roll = mci->mcd->roll[0] + bv[0];

        RotLimitChk(&tc->roll);
    }
    else
    {
        tc->roll = mci->mcd->roll[0];
    }

    if (mci->mcd->fov[1] != 0.0f)
    {
        tv[0] = (mci->mcd->fov[1] - mci->mcd->fov[0]) * per;
        tc->fov = mci->mcd->fov[0] + tv[0];
    }
    else
    {
        tc->fov = mci->mcd->fov[0];
    }
}

void SetCamPos3(SgCAMERA *tc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tv2 = {0};
    sceVu0FVECTOR bv = {0};
    float per;
    static sceVu0FVECTOR tv = {0.0f, 0.0f, 0.0f, 0.0f};

    if (mci->change != 0)
    {
        tv[0] = (short) mci->mcd->p2[0];
        tv[1] = (short) mci->mcd->p2[1];
        tv[2] = (short) mci->mcd->p2[2];
        tv[3] = 0.0f;

        RotFvector(plyr_wrk.move_box.rot, tv);
    }

    sceVu0AddVector(tv2, plyr_wrk.move_box.pos, tv);

    tv2[1] = tv2[1] + -400.0f;

    tc->i[0] = tv2[0];
    tc->i[1] = tv2[1];
    tc->i[2] = tv2[2];
    tc->i[3] = tv2[3];

    per = GetMCLocalPosPer(mci->no, mci->kind, mci->mcd->id);

    tv2[0] = ((u_short) mci->mcd->p1[0] - (u_short) mci->mcd->p0[0]) * per;
    tv2[1] = ((short) mci->mcd->p1[1] - (short) mci->mcd->p0[1]) * per;
    tv2[2] = ((u_short) mci->mcd->p1[2] - (u_short) mci->mcd->p0[2]) * per;
    tv2[3] = 0.0f;

    bv[0] = (u_short) mci->mcd->p0[0];
    bv[1] = (short) mci->mcd->p0[1];
    bv[2] = (u_short) mci->mcd->p0[2];
    bv[3] = 0.0f;

    sceVu0AddVector(tc->p, bv, tv2);

    if (mci->mcd->roll[1] != 0.0f)
    {
        bv[0] = mci->mcd->roll[1] - mci->mcd->roll[0];

        RotLimitChk(bv);

        bv[0] *= per;

        tc->roll = mci->mcd->roll[0] + bv[0];

        RotLimitChk(&tc->roll);
    }
    else
    {
        tc->roll = mci->mcd->roll[0];
    }

    if (mci->mcd->fov[1] != 0.0f)
    {
        tv[0] = (mci->mcd->fov[1] - mci->mcd->fov[0]) * per;

        tc->fov = mci->mcd->fov[0] + tv[0];
    }
    else
    {
        tc->fov = mci->mcd->fov[0];
    }
}

void SetCamPos4(SgCAMERA *tc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tv;
    sceVu0FVECTOR bv;
    float per;

    per = GetMCLocalPosPer(mci->no, mci->kind, mci->mcd->id);

    tv[0] = ((u_short) mci->mcd->p1[0] - (u_short) mci->mcd->p0[0]) * per;
    tv[1] = ((short) mci->mcd->p1[1] - (short) mci->mcd->p0[1]) * per;
    tv[2] = ((u_short) mci->mcd->p1[2] - (u_short) mci->mcd->p0[2]) * per;
    tv[3] = 0.0f;

    bv[0] = (u_short) mci->mcd->p0[0];
    bv[1] = (short) mci->mcd->p0[1];
    bv[2] = (u_short) mci->mcd->p0[2];
    bv[3] = 0.0f;

    sceVu0AddVector(tc->i, bv, tv);

    tv[0] = ((u_short) mci->mcd->p3[0] - (u_short) mci->mcd->p2[0]) * per;
    tv[1] = ((short) mci->mcd->p3[1] - (short) mci->mcd->p2[1]) * per;
    tv[2] = ((u_short) mci->mcd->p3[2] - (u_short) mci->mcd->p2[2]) * per;
    tv[3] = 0.0f;

    bv[0] = (u_short) mci->mcd->p2[0];
    bv[1] = (short) mci->mcd->p2[1];
    bv[2] = (u_short) mci->mcd->p2[2];
    bv[3] = 0.0f;

    sceVu0AddVector(tc->p, bv, tv);

    if (mci->mcd->roll[1] != 0.0f)
    {
        bv[0] = mci->mcd->roll[1] - mci->mcd->roll[0];

        RotLimitChk(bv);

        bv[0] = bv[0] * per;

        tc->roll = mci->mcd->roll[0] + bv[0];

        RotLimitChk(&tc->roll);
    }
    else
    {
        tc->roll = mci->mcd->roll[0];
    }

    if (mci->mcd->fov[1] != 0.0f)
    {
        tv[0] = (mci->mcd->fov[1] - mci->mcd->fov[0]) * per;

        tc->fov = mci->mcd->fov[0] + tv[0];
    }
    else
    {
        tc->fov = mci->mcd->fov[0];
    }
}

void SetCamPos5(SgCAMERA *tc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tv2;
    static sceVu0FVECTOR tv = {0.0f, 0.0f, 0.0f, 0.0f};

    GetMCLocalPosPer(0, 0x0, 0xff);

    if (mci->change != 0x0)
    {
        tv[0] = (short) mci->mcd->p1[0];
        tv[1] = (short) mci->mcd->p1[1];
        tv[2] = (short) mci->mcd->p1[2];
        tv[3] = 0.0f;

        RotFvector(plyr_wrk.move_box.rot, tv);
    }

    sceVu0AddVector(tv2, plyr_wrk.move_box.pos, tv);

    tc->i[0] = tv2[0];
    tc->i[1] = tv2[1] + -400.0f;
    tc->i[2] = tv2[2];
    tc->i[3] = tv2[3];

    tv2[0] = (short) mci->mcd->p0[0];
    tv2[1] = (short) mci->mcd->p0[1];
    tv2[2] = (short) mci->mcd->p0[2];
    tv2[3] = 0.0f;

    sceVu0AddVector(tc->p, plyr_wrk.move_box.pos, tv2);

    tc->roll = mci->mcd->roll[0];
    tc->fov = mci->mcd->fov[0];
}

/// Used for point motion bounds checks
float GetMCLocalPosPer(u_short cn, u_char kind, u_char id)
{
    u_short xmin;
    u_short xmax;
    u_short zmin;
    u_short zmax;
    u_char kind_tbl[4] = {MAP_CAMERA, MAP_CAMERA_B, MAP_CAMERA_D, MAP_CAMERA_T};
    static float min;
    static float max;
    static u_short req_cam_no_save = 0xFFFF;
    static u_char req_cam_kind_save = 0xFF;

    if (id == 0xff)
    {
        req_cam_no_save = -1;
        req_cam_kind_save = 0xff;

        return 0.0f;
    }

    if (cn != req_cam_no_save || kind != req_cam_kind_save)
    {
        req_cam_no_save = cn;
        req_cam_kind_save = kind;

        MapCameraCdivideAB(cn, &xmin, &xmax, &zmin, &zmax, kind_tbl[kind]);

        if (id == 0)
        {
            min = xmin;
            max = xmax;
        }
        else
        {
            min = zmin;
            max = zmax;
        }
    }

    if (id == 0)
    {
        return __builtin_fabsf((plyr_wrk.bwp[0] - min) / (max - min));
    }

    return __builtin_fabsf((plyr_wrk.bwp[2] - min) / (max - min));
}

/// Compiles the current map cam data stored in MapCamInfo into an SgCamera *tc
/// This includes applying the serialized properties above as tbl and bitmasks
void CompleCameraPos(SgCAMERA *tc, SgCAMERA *oc, MAP_CAM_INFO *mci)
{
    sceVu0FVECTOR tc0;
    sceVu0FVECTOR tc1;
    float comple_div;
    float tca0;
    float tca1;
    u_char i;
    u_char chk;
    u_int *tbl;
    int cam_kind;
    static u_char rmax;
    static u_char pmax;
    static u_char comple_cnt;
    static u_char comple_spd_dwn;
    static u_char comple_dwn_tm;
    static sceVu0FVECTOR comple_adjr = {0.0f, 0.0f, 0.0f, 0.0f};
    static sceVu0FVECTOR comple_adjp = {0.0f, 0.0f, 0.0f, 0.0f};
    static float comple_adjfov = 0.0f;
    static float comple_adjroll = 0.0f;

    if (CompleReqChk(mci) != 0)
    {
        switch (mci->kind)
        {
            case 0:
                switch (ingame_wrk.msn_no)
                {
                    case 0:
                        tbl = ncam_comple_dat1[mci->no_old];
                        break;
                    case PMODE_FINDER:
                        tbl = ncam_comple_dat1[mci->no_old];
                        break;
                    case PMODE_DMG:
                        tbl = ncam_comple_dat2[mci->no_old];
                        break;
                    case 3:
                        tbl = ncam_comple_dat3[mci->no_old];
                        break;
                    case 4:
                        tbl = ncam_comple_dat4[mci->no_old];
                        break;
                }
                break;
            case PMODE_FINDER:
                switch (ingame_wrk.msn_no)
                {
                    case 0:
                        tbl = bcam_comple_dat1[mci->no_old];
                        break;
                    case PMODE_FINDER:
                        tbl = bcam_comple_dat1[mci->no_old];
                        break;
                    case PMODE_DMG:
                        tbl = bcam_comple_dat2[mci->no_old];
                        break;
                    case 3:
                        tbl = bcam_comple_dat3[mci->no_old];
                        break;
                    case 4:
                        tbl = bcam_comple_dat4[mci->no_old];
                        break;
                }
                break;
            case PMODE_DMG:
                switch (ingame_wrk.msn_no)
                {
                    case 0:
                        tbl = dcam_comple_dat1[mci->no_old];
                        break;
                    case PMODE_FINDER:
                        tbl = dcam_comple_dat1[mci->no_old];
                        break;
                    case PMODE_DMG:
                        tbl = dcam_comple_dat2[mci->no_old];
                        break;
                    case 3:
                        tbl = dcam_comple_dat3[mci->no_old];
                        break;
                    case 4:
                        tbl = dcam_comple_dat4[mci->no_old];
                        break;
                }
                break;
        }

        for (i = 0; tbl[i] != CAMERA_END; i++)
        {
            if (CAMERA_NO(tbl[i]) == mci->no)
            {
                if (CAMERA_FOCUS_ENABLED(tbl[i]))
                {
                    switch (CAMERA_FOCUS_DATA(tbl[i]))
                    {
                        case PMODE_FINDER:
                            CallFocus(0, 1, 50);
                            break;
                        case PMODE_DMG:
                            CallFocus(0, 2, 70);
                            break;
                        case 3:
                            CallFocus(0, 3, 100);
                            break;
                    }
                }

                if (CAMERA_BLEND_FRAMES(tbl[i]))
                {
                    compling = mci->no;

                    comple_div = CAMERA_BLEND_FRAMES(tbl[i]);
                    comple_cnt = comple_div;
                    comple_spd_dwn = CAMERA_EASING_MODE(tbl[i]);

                    if (comple_spd_dwn != 0)
                    {
                        comple_dwn_tm = comple_cnt / 2;
                    }

                    sceVu0SubVector(comple_adjr, tc->i, camera.i);
                    sceVu0DivVector(comple_adjr, comple_adjr, comple_div);

                    rmax = (__builtin_fabsf(comple_adjr[0])
                            > __builtin_fabsf(comple_adjr[1]))
                               ? 0
                               : 1;
                    rmax = (__builtin_fabsf(comple_adjr[rmax])
                            > __builtin_fabsf(comple_adjr[2]))
                               ? rmax
                               : 2;

                    sceVu0SubVector(comple_adjp, tc->p, camera.p);
                    sceVu0DivVector(comple_adjp, comple_adjp, comple_div);

                    pmax = (__builtin_fabsf(comple_adjr[0])
                            > __builtin_fabsf(comple_adjr[1]))
                               ? 0
                               : 1;
                    pmax = (__builtin_fabsf(comple_adjr[pmax])
                            > __builtin_fabsf(comple_adjr[2]))
                               ? pmax
                               : 2;

                    comple_adjfov = (tc->fov - camera.fov);
                    comple_adjfov /= comple_div;

                    comple_adjroll = tc->roll - camera.roll;

                    RotLimitChk(&comple_adjroll);

                    comple_adjroll = comple_adjroll / comple_div;
                }
                break;
            }
        }
    }
    else
    {
        if (mci->type == 2 || mci->type == 3 || mci->type == 4)
        {
            if (comple_spd_dwn == 3)
            {
                sceVu0SubVector(comple_adjp, tc->p, oc->p);
            }
            else
            {
                tc0[0] = 0.0f;
                tc0[1] = 0.0f;
                tc0[2] = 0.0f;
                tc0[3] = 0.0f;

                tc1[0] = comple_adjp[0];
                tc1[1] = comple_adjp[1];
                tc1[2] = comple_adjp[2];
                tc1[3] = comple_adjp[3];

                tca0 = GetDistV(tc0, tc1);
                sceVu0SubVector(tc1, tc->p, camera.p);

                tc0[0] = 0.0f;
                tc0[1] = 0.0f;
                tc0[2] = 0.0f;
                tc0[3] = 0.0f;

                tca1 = GetDistV(tc0, tc1);
                sceVu0DivVector(comple_adjp, tc1, tca1 / tca0);
            }
            if (mci->type == 0x4)
            {

                if (comple_spd_dwn == 3)
                {
                    sceVu0SubVector(comple_adjr, tc->i, oc->i);
                }
                else
                {
                    tc0[0] = 0.0f;
                    tc0[1] = 0.0f;
                    tc0[2] = 0.0f;
                    tc0[3] = 0.0f;

                    tc1[0] = comple_adjr[0];
                    tc1[1] = comple_adjr[1];
                    tc1[2] = comple_adjr[2];
                    tc1[3] = comple_adjr[3];

                    tca0 = GetDistV(tc0, tc1);
                    sceVu0SubVector(tc1, tc->i, camera.i);

                    tc0[0] = 0.0f;
                    tc0[1] = 0.0f;
                    tc0[2] = 0.0f;
                    tc0[3] = 0.0f;

                    tca1 = GetDistV(tc0, tc1);
                    sceVu0DivVector(comple_adjr, tc1, tca1 / tca0);
                }
            }
        }
    }

    if (compling == 0xffff)
    {
        return;
    }

    if (((comple_spd_dwn & 0x1) && (plyr_wrk.mvsta & 0xf) == 0)
        || comple_spd_dwn == 2)
    {
        if (comple_cnt <= comple_dwn_tm)
        {
            if (__builtin_fabsf(comple_adjr[rmax]) > 0.1f)
            {
                sceVu0ScaleVector(comple_adjr, comple_adjr, 0.98f);
            }

            if (__builtin_fabsf(comple_adjp[pmax]) > 0.1f)
            {
                sceVu0ScaleVector(comple_adjp, comple_adjp, 0.98f);
            }
        }
    }

    chk = 0;

    tc0[0] = tc->i[0];
    tc0[1] = tc->i[1];
    tc0[2] = tc->i[2];
    tc0[3] = tc->i[3];

    for (i = 0; i < 3; i++)
    {
        if (comple_adjr[i] > 0.0f && tc->i[i] > camera.i[i])
        {
            tc->i[i] = camera.i[i] + comple_adjr[i];

            if (tc0[i] <= tc->i[i])
            {
                tc->i[0] = tc0[0];
                tc->i[1] = tc0[1];
                tc->i[2] = tc0[2];
                tc->i[3] = tc0[3];

                comple_adjr[0] = 0.0f;
                comple_adjr[1] = 0.0f;
                comple_adjr[2] = 0.0f;
                comple_adjr[3] = 0.0f;
                break;
            }

            chk = 1;
        }
        else
        {
            if (comple_adjr[i] < 0.0f && tc->i[i] < camera.i[i])
            {
                tc->i[i] = camera.i[i] + comple_adjr[i];

                if (tc->i[i] <= tc0[i])
                {
                    tc->i[0] = tc0[0];
                    tc->i[1] = tc0[1];
                    tc->i[2] = tc0[2];
                    tc->i[3] = tc0[3];

                    comple_adjr[0] = 0.0f;
                    comple_adjr[1] = 0.0f;
                    comple_adjr[2] = 0.0f;
                    comple_adjr[3] = 0.0f;
                    break;
                }

                chk = 1;
            }
        }
    }

    tc0[0] = tc->p[0];
    tc0[1] = tc->p[1];
    tc0[2] = tc->p[2];
    tc0[3] = tc->p[3];

    for (i = 0; i < 3; i++)
    {
        if (comple_adjp[i] > 0.0f && tc->p[i] > camera.p[i])
        {
            tc->p[i] = camera.p[i] + comple_adjp[i];

            if (tc0[i] <= tc->p[i])
            {
                tc->p[0] = tc0[0];
                tc->p[1] = tc0[1];
                tc->p[2] = tc0[2];
                tc->p[3] = tc0[3];

                comple_adjp[0] = 0.0f;
                comple_adjp[1] = 0.0f;
                comple_adjp[2] = 0.0f;
                comple_adjp[3] = 0.0f;
                break;
            }

            chk = 1;
        }
        else
        {
            if (comple_adjp[i] < 0.0f && tc->p[i] < camera.p[i])
            {
                tc->p[i] = camera.p[i] + comple_adjp[i];

                if (tc->p[i] <= tc0[i])
                {
                    tc->p[0] = tc0[0];
                    tc->p[1] = tc0[1];
                    tc->p[2] = tc0[2];
                    tc->p[3] = tc0[3];

                    comple_adjp[0] = 0.0f;
                    comple_adjp[1] = 0.0f;
                    comple_adjp[2] = 0.0f;
                    comple_adjp[3] = 0.0f;
                    break;
                }
                chk = 1;
            }
        }
    }

    if ((comple_adjfov > 0.0f && tc->fov > camera.fov)
        || (comple_adjfov < 0.0f && tc->fov < camera.fov))
    {
        tc->fov = camera.fov + comple_adjfov;
        chk = 1;
    }
    else
    {
        comple_adjfov = 0.0f;
    }

    if ((comple_adjroll > 0.0f && tc->roll > camera.roll)
        || (comple_adjroll < 0.0f && tc->roll < camera.roll))
    {
        tc->roll = camera.roll + comple_adjroll;
        chk = 1;
    }
    else
    {
        comple_adjroll = 0.0f;
    }

    if (chk)
    {
        if (comple_cnt != 0)
        {
            comple_cnt--;
        }
    }
    else
    {
        compling = 0xffff;
    }
}

u_char CompleReqChk(MAP_CAM_INFO *mci)
{
    u_char req;

    req = 0;

    if (mci->kind == 3)
    {
        return 0;
    }

    if (compling != 0xFFFF)
    {
        if (compling != mci->no)
        {
            compling = 0xFFFF;
        }
    }

    if (compling == 0xFFFF)
    {
        if (mci->change != 0)
        {
            if (mci->no_old != 0xFFFF)
            {
                req = 1;
            }
        }
    }

    return req;
}

void FinderModeCameraCtrl()
{
    MOVE_BOX *mb;
    sceVu0FVECTOR tv;
    sceVu0FVECTOR rv;

    mb = &plyr_wrk.move_box;

    /* The finder is up. Asked here and not in SetFinderRot(), so that a scripted
     * swing or the paralysis, which take the aim away for a few frames, are not
     * mistaken for a time when the pad's drift may be learned. */
    MikuPan_FinderGyroRequest();

    if (plyr_wrk.move_mot == 11)
    {
        tv[0] = 0.0f;
        tv[1] = -575.0f;
        tv[2] = 0.0f;
        tv[3] = 0.0f;
    }
    else
    {
        tv[0] = 0.0f;
        tv[1] = -687.0f;
        tv[2] = 0.0f;
        tv[3] = 0.0f;
    }

    RotFvector(mb->rot, tv);
    sceVu0AddVector(camera.p, mb->pos, tv);

    if (plyr_wrk.sta & 0x1000)
    {
        if ((ene_wrk[plyr_wrk.rock_trgt].sta & 0x1) != 0
            && ene_wrk[plyr_wrk.rock_trgt].tr_rate != 0)
        {
            camera.i[0] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[0];
            camera.i[1] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[1];
            camera.i[2] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[2];
            camera.i[3] = ene_wrk[plyr_wrk.rock_trgt].mpos.p0[3];
        }

        camera.roll = PI;
        compling = -1;
        return;
    }
    else if (plyr_wrk.sta & 0x400)
    {
        plyr_wrk.frot_x += plyr_wrk.move_box.rspd[0];

        RotLimitChk(&plyr_wrk.frot_x);

        plyr_wrk.move_box.rot[1] += plyr_wrk.move_box.rspd[1];

        RotLimitChk(&plyr_wrk.move_box.rot[1]);

        plyr_wrk.move_box.rspd[0] *= 1.1f;
        plyr_wrk.move_box.rspd[1] *= 1.1f;

        plyr_wrk.move_box.loop -= 1;

        if (plyr_wrk.move_box.loop == 0)
        {
            plyr_wrk.sta &= ~0x400;

            plyr_wrk.move_box.rspd[0] = 0.0f;
            plyr_wrk.move_box.rspd[1] = 0.0f;
            plyr_wrk.move_box.rspd[2] = 0.0f;
            plyr_wrk.move_box.rspd[3] = 0.0f;
        }
    }
    else if (plyr_wrk.sta & 0x8000000)
    {
        if (plyr_wrk.move_box.loop == 0)
        {
            plyr_wrk.sta &= ~0x8000000;

            plyr_wrk.move_box.rspd[0] = 0.0f;
            plyr_wrk.move_box.rspd[1] = 0.0f;
            plyr_wrk.move_box.rspd[2] = 0.0f;
            plyr_wrk.move_box.rspd[3] = 0.0f;
        }
        else
        {
            plyr_wrk.move_box.loop -= 1;

            sceVu0AddVector(mb->rot, mb->rot, mb->rspd);
            RotLimitChk(&mb->rot[1]);
        }
    }
    else
    {
        PlyrCamCondChk();
        SetFinderRot();
    }

    tv[0] = 0.0f;
    tv[1] = 0.0f;
    tv[2] = 1000.0f;
    tv[3] = 0.0f;

    rv[0] = plyr_wrk.frot_x;
    rv[1] = mb->rot[1];
    rv[2] = 0.0f;
    rv[3] = 0.0f;

    RotFvector(rv, tv);
    sceVu0AddVector(camera.i, camera.p, tv);

    camera.roll = PI;

    compling = -1;
}

void PlyrCamCondChk()
{
    switch (plyr_wrk.cond)
    {
        case PMODE_FINDER:
            PconMahiCameraCtrl();
            break;
        case 3:
        case 5:
            PconTebureCameraCtrl();
            break;
    }
}

void PconMahiCameraCtrl()
{
    MOVE_BOX *mb;
    static u_char time = 0;
    static u_char flag = 0;

    mb = &plyr_wrk.move_box;

    if (time == 0)
    {
        time = 3;
        flag ^= 1;
    }
    else
    {
        time--;
    }

    if (flag == 0)
    {
        mb->rot[1] += DEG2RAD(0.1f);
    }
    else
    {
        mb->rot[1] -= DEG2RAD(0.1f);
    }

    RotLimitChk(&mb->rot[1]);
}

void PconTebureCameraCtrl()
{
    MOVE_BOX *mb;
    float ax;
    float ay;
    int pad_x;
    int pad_y;
    u_char jpad_on;
    static float rot;
    static float rot_adj = 0.0f;
    static float spd;
    static u_char flag = 0;

    mb = &plyr_wrk.move_box;

    if (FinderModePadChk(&pad_x, &pad_y, &ax, &ay, &jpad_on) != 0)
    {
        spd = GetDist(ax, ay) * 0.0003f;
        rot = SgAtan2f(ax, -ay);

        flag = 1;
    }
    else
    {
        if (flag == 0)
        {
            if (rot >= 0.0f)
            {
                rot_adj = rot_adj + DEG2RAD(0.1f);
            }
            else
            {
                rot_adj = rot_adj - DEG2RAD(0.1f);
            }

            rot += rot_adj;
            spd = rot_adj * 0.05f;

            RotLimitChk(&rot);
        }
    }

    ax = spd * SgSinf(rot);
    ay = spd * SgCosf(rot);

    mb->rot[1] += ax;

    RotLimitChk(&mb->rot[1]);

    plyr_wrk.frot_x += ay;

    RotLimitChk(&plyr_wrk.frot_x);

    if (plyr_wrk.frot_x > DEG2RAD(60.0f))
    {
        plyr_wrk.frot_x = DEG2RAD(60.0f);
    }
    else if (plyr_wrk.frot_x < DEG2RAD(-60.0f))
    {
        plyr_wrk.frot_x = DEG2RAD(-60.0f);
    }

    if (flag != 0)
    {
        spd *= 0.95f;

        if (spd <= DEG2RAD(0.01f))
        {
            rot_adj = 0.0f;
            flag = 0;
        }
    }
}

u_short fior_tm = 0;

int FinderModePadChk(int *pad_x, int *pad_y, float *ax, float *ay,
                     u_char *jpad_on)
{
    *pad_y = 0;
    *pad_x = 0;
    *jpad_on = 0;

    *ax = *ay = 0.0f;

    const int dpad_film_swap = MikuPan_FinderDpadFilmSwapEnabled();

    if (dpad_film_swap == 0
        && (DPAD_UP_PRESSED() != 0 || DPAD_DOWN_PRESSED() != 0
            || DPAD_RIGHT_PRESSED() != 0 || DPAD_LEFT_PRESSED() != 0))
    {
        *jpad_on = 1;
    }

    if (pad[0].id == 0x79 || *jpad_on != 0)
    {
        if (dpad_film_swap == 0 && DPAD_UP_PRESSED() != 0)
        {
            *ay = -40.0f;
        }
        else if (dpad_film_swap == 0 && DPAD_DOWN_PRESSED() != 0)
        {
            *ay = 40.0f;
        }

        if (dpad_film_swap == 0 && DPAD_RIGHT_PRESSED() != 0)
        {
            *ax = 40.0f;
        }
        else if (dpad_film_swap == 0 && DPAD_LEFT_PRESSED() != 0)
        {
            *ax = -40.0f;
        }

        if (*ax == 0.0f && *ay == 0.0f)
        {
            if (MikuPan_KeyProfileSwapsFinderSticks())
            {
                *ax = pad[0].analog[0] - 128.0f;
                *ay = pad[0].analog[1] - 128.0f;
            }
            else
            {
                *ax = pad[0].analog[2] - 128.0f;
                *ay = pad[0].analog[3] - 128.0f;
            }
        }

        if (*ax >= 40.0f)
        {
            *pad_x = 1;
        }
        else if (*ax <= -40.0f)
        {
            *pad_x = -1;
        }

        if (*ay >= 40.0f)
        {
            *pad_y = 1;
        }
        else if (*ay <= -40.0f)
        {
            *pad_y = -1;
        }

        if (*pad_y != 0 && MikuPan_KeyProfileUsesFinderReverseY())
        {
            *pad_y = -*pad_y;
        }
    }

    return *pad_x != 0 || *pad_y != 0;
}

/* Radians of finder rotation per pixel of mouse motion at 1.0x sensitivity. */
#define FINDER_MOUSE_RAD_PER_PIXEL 0.004f

void SetFinderRot()
{
    MOVE_BOX *mb;
    float delta;
    float dist = 0.0f;
    float spd;
    float ax;
    float ay;
    float rot;
    int pad_x;
    int pad_y;
    u_char jpad_on;

    mb = &plyr_wrk.move_box;

    rot = 10.0f;

    if (plyr_wrk.cond == 1)
    {
        return;
    }

    if (FinderModePadChk(&pad_x, &pad_y, &ax, &ay, &jpad_on))
    {
        rot = SgAtan2f(ax, ay);
        dist = GetDist(ax, ay);
        spd = 2.0f;
    }
    else
    {
        if (plyr_wrk.fp[0] != 0x140 || plyr_wrk.fp[1] != 0xd1)
        {
            rot = SgAtan2f(0x140 - plyr_wrk.fp[0], 0xd1 - plyr_wrk.fp[1]);
            spd = 1.9f;
        }
    }

    if (rot != 10.0f)
    {
        ax = spd * SgSinf(rot);
        ay = spd * SgCosf(rot);

        plyr_wrk.fp[0] += (short) ax;

        if (spd == 2.0f)
        {
            if (plyr_wrk.fp[0] < 300)
            {
                plyr_wrk.fp[0] = 300;
            }
            else if (0x154 < plyr_wrk.fp[0])
            {
                plyr_wrk.fp[0] = 0x154;
            }
        }
        else
        {
            if (ax > 0.0f && plyr_wrk.fp[0] >= 0x141)
            {
                plyr_wrk.fp[0] = 0x140;
            }
            else if (ax < 0.0f && plyr_wrk.fp[0] < 0x140)
            {
                plyr_wrk.fp[0] = 0x140;
            }
        }

        plyr_wrk.fp[1] += (short) ay;

        if (spd == 2.0f)
        {
            if (plyr_wrk.fp[1] < 0xc2)
            {
                plyr_wrk.fp[1] = 0xc2;
            }
            else if (0xe0 < plyr_wrk.fp[1])
            {
                plyr_wrk.fp[1] = 0xe0;
            }
        }
        else
        {
            if (ay > 0.0f && plyr_wrk.fp[1] >= 0xd2)
            {
                plyr_wrk.fp[1] = 0xd1;
            }
            else if (ay < 0.0f && plyr_wrk.fp[1] < 0xd1)
            {
                plyr_wrk.fp[1] = 0xd1;
            }
        }
    }

    if (cam_custom_wrk.set_spe == 2)
    {
        if (L2_PRESSED() != 0)
        {
            camera.fov -= 0.01f;

            if (camera.fov < 0.45f)
            {
                camera.fov = 0.45f;
            }
        }
        else if (R2_PRESSED() != 0)
        {
            camera.fov += 0.01f;

            if ((PI / 2) < camera.fov)
            {
                camera.fov = (PI / 2);
            }
        }
    }

    if (SQUARE_PRESSED() != 0)
    {
        delta = DEG2RAD(1.8f);
    }
    else
    {
        if (dist > 125.0f || jpad_on != 0)
        {
            delta = DEG2RAD(0.9f);
        }
        else
        {
            delta = DEG2RAD(0.2f);
        }
    }

#ifdef BUILD_EU_VERSION
    delta *= sys_wrk.move_conv;
#endif

    if (pad_x < 0)
    {
        mb->rot[1] -= delta;
    }
    else if (pad_x > 0)
    {
        mb->rot[1] += delta;
    }

    RotLimitChk(&mb->rot[1]);

    if (pad_y < 0)
    {
        plyr_wrk.frot_x += delta;

        if (DEG2RAD(60.0f) < plyr_wrk.frot_x)
        {
            plyr_wrk.frot_x = DEG2RAD(60.0f);
        }
    }
    else if (pad_y > 0)
    {
        plyr_wrk.frot_x -= delta;

        if (plyr_wrk.frot_x < DEG2RAD(-60.0f))
        {
            plyr_wrk.frot_x = DEG2RAD(-60.0f);
        }
    }

    RotLimitChk(&plyr_wrk.frot_x);

    /* Finder mouse-look and gyro: drive yaw/pitch straight from relative mouse
     * motion and the controller's own turn. Neither goes through the stick,
     * which FinderModePadChk() reduces to on/off at one of three fixed rates.
     * Requesting each aiming frame keeps the cursor captured (see
     * MikuPan_FinderMouseUpdate); the reticle stays centred because no stick
     * input is reported, giving a clean first-person feel. */
    MikuPan_FinderMouseRequest();
    {
        float mdx = 0.0f;
        float mdy = 0.0f;
        float sens;
        float fov_scale;
        float look_yaw = 0.0f;
        float look_pitch = 0.0f;
        float gyro_yaw = 0.0f;
        float gyro_pitch = 0.0f;

        if (MikuPan_FinderMouseConsume(&mdx, &mdy))
        {
            sens = MikuPan_FinderMouseSensitivity() * FINDER_MOUSE_RAD_PER_PIXEL;

            look_yaw = mdx * sens;

            /* Screen-up is negative dy; by default moving the mouse up looks
             * up, matching the stick (which adds delta on pad_y < 0). */
            look_pitch = -mdy * sens;
            if (MikuPan_KeyProfileUsesFinderReverseY())
            {
                look_pitch = -look_pitch;
            }
        }

        /* The gyro has inverts of its own: reversing the stick's vertical axis
         * says nothing about which way a tilted controller should look. */
        if (MikuPan_FinderGyroLook(&gyro_yaw, &gyro_pitch))
        {
            look_yaw += gyro_yaw;
            look_pitch += gyro_pitch;
        }

        if (look_yaw != 0.0f || look_pitch != 0.0f)
        {
            /* Aim more slowly as the finder zooms in (narrower fov). */
            fov_scale = camera.fov / DEG2RAD(51.0f);
            if (fov_scale > 1.0f)
            {
                fov_scale = 1.0f;
            }
            else if (fov_scale < 0.25f)
            {
                fov_scale = 0.25f;
            }

            mb->rot[1] += look_yaw * fov_scale;
            RotLimitChk(&mb->rot[1]);

            plyr_wrk.frot_x += look_pitch * fov_scale;
            if (plyr_wrk.frot_x > DEG2RAD(60.0f))
            {
                plyr_wrk.frot_x = DEG2RAD(60.0f);
            }
            else if (plyr_wrk.frot_x < DEG2RAD(-60.0f))
            {
                plyr_wrk.frot_x = DEG2RAD(-60.0f);
            }
            RotLimitChk(&plyr_wrk.frot_x);
        }
    }
}

/// EDITOR CODE
void CameraIdMoveCtrl()
{
    MAP_CAM_DAT *mcd;
    sceVu0FVECTOR tv = {0.0f, 0.0f, 0.0f, 0.0f};
    sceVu0FVECTOR rav = {0.0f, 0.0f, 1000.0f, 0.0f};
    float delta = DEG2RAD(1.0f);
    u_short cn;
    char *str = (char *)"NORMAL       ";
    char *str5 = (char *)"BATTLE       ";
    char *str6 = (char *)"DRAMA        ";
    char *str7 = (char *)"DOOR         ";
    char *str0 = (char *)"CAMERA TYPE  ";
    char *str1 = (char *)"STEP         ";
    char *str2 = (char *)"MOVE ID      ";
    char *str3 = (char *)"NEW DATA SET!!";
    char *str4 = (char *)"MISSION NO   ";
    char *str_save = (char *)"FILE SAVE MODE";
    char *str_renewal = (char *)"RENEWAL DATA!!";
    char *str_norenewal = (char *)"NO RENEWAL DATA";
    int show_editor_ui = camera_photo_mode_enabled == 0;

    if (show_editor_ui)
    {
    igBegin("Camera Id Move Ctrl", NULL, ImGuiWindowFlags_NoTitleBar);

    if (R3_PRESSED() == 1)
    {
        cam_info_disp ^= 1;
    }

    igTextColored(ImVec4{1.0f, 0.6f, 0.3f, 1.0f}, "Camera Kind %d",
                  cam_kind);

    switch (cam_kind)
    {
        case NORMAL:
            cn = plyr_wrk.pr_info.camera_no;
            mcd = &map_cam_dat[cn];

            if (cam_info_disp != 0)
            {
                SetASCIIString2(0, 430.0f, 10.0f, 1, 0xdc, 0xdc, 0x32, str);
                SetInteger2(0, 540.0f, 10.0f, 1, 0xff, 0xff, 0x32, cn);
                // Mirror in ImGui: yellow for the NORMAL camera-kind row.
                // Colour ≈ 0xff,0xff,0x32 normalised (matches the integer's tint).
                igTextColored(ImVec4{1.00f, 1.00f, 0.20f, 1.0f}, "%s%d", str,
                              cn);
            }
            break;
        case BATTLE:
            cn = plyr_wrk.pr_info.camera_btl;
            mcd = &map_cam_dat2[cn];

            if (cam_info_disp != 0)
            {
                SetASCIIString2(0, 430.0f, 10.0f, 1, 0xdc, 0x64, 0x64, str5);
                SetInteger2(0, 540.0f, 10.0f, 1, 0xff, 0x64, 0x64, cn);
                // Mirror in ImGui: red for BATTLE.
                igTextColored(ImVec4{1.00f, 0.39f, 0.39f, 1.0f}, "%s%d",
                              str5, cn);
            }
            break;
        case DRAMA:
            cn = plyr_wrk.pr_info.camera_drm;
            mcd = &map_cam_dat3[cn];

            if (cam_info_disp != 0)
            {
                SetASCIIString2(0, 430.0f, 10.0f, 1, 0x32, 0xdc, 0x32, str6);
                SetInteger2(0, 540.0f, 10.0f, 1, 0x32, 0xff, 0x32, cn);
                // Mirror in ImGui: green for DRAMA.
                igTextColored(ImVec4{0.20f, 1.00f, 0.20f, 1.0f}, "%s%d",
                              str6, cn);
            }
            break;
        case DOOR:
            cn = plyr_wrk.pr_info.camera_door;
            mcd = &map_cam_dat4[cn];

            if (cam_info_disp != 0)
            {
                SetASCIIString2(0, 430.0f, 10.0f, 1, 0x32, 0xdc, 0x32, str7);
                SetInteger2(0, 540.0f, 10.0f, 1, 0x32, 0xff, 0x32, cn);
                // Mirror in ImGui: green for DOOR (same palette as DRAMA).
                igTextColored(ImVec4{0.20f, 1.00f, 0.20f, 1.0f}, "%s%d",
                              str7, cn);
            }
            break;
    }

    if (cam_info_disp != 0)
    {
        if (cam_type < 6)
        {
            SetASCIIString2(0, 430.0f, 30.0f, 1, 0x64, 0x64, 0xfa, str0);
            SetInteger2(0, 540.0f, 30.0f, 1, 0xff, 0xff, 0xff, cam_type);

            SetASCIIString2(0, 430.0f, 50.0f, 1, 0x64, 0x64, 0xfa, str1);
            SetInteger2(0, 540.0f, 50.0f, 1, 0xff, 0xff, 0xff, cd_step);

            SetASCIIString2(0, 430.0f, 70.0f, 1, 0x64, 0x64, 0xfa, str2);
            SetInteger2(0, 540.0f, 70.0f, 1, 0xff, 0xff, 0xff, cam_id);

            // Mirror in ImGui. Original draws label + value side by side at
            // x=430/540 with the label tinted blue and the integer in white;
            // we collapse each pair to a single line and pick a neutral
            // light-blue tint that reads on dark backgrounds either way.
            igTextColored(ImVec4{0.39f, 0.39f, 0.98f, 1.0f}, "%s%d", str0,
                          cam_type);
            igTextColored(ImVec4{0.39f, 0.39f, 0.98f, 1.0f}, "%s%d", str1,
                          cd_step);
            igTextColored(ImVec4{0.39f, 0.39f, 0.98f, 1.0f}, "%s%d", str2,
                          cam_id);
        }
        else
        {
            SetASCIIString2(0, 430.0f, 70.0f, 1, 0x64, 0x64, 0xfa, str4);
            SetInteger2(0, 540.0f, 70.0f, 1, 0xff, 0xff, 0xff, msn_no);

            SetASCIIString2(0, 430.0f, 50.0f, 1, 0xf5, 0x67, 0xcb, str_save);

            // Mirror in ImGui — pink for the file-save indicator (matches
            // original 0xf5,0x67,0xcb), light-blue for the mission-number row.
            igTextColored(ImVec4{0.96f, 0.40f, 0.80f, 1.0f}, "%s", str_save);
            igTextColored(ImVec4{0.39f, 0.39f, 0.98f, 1.0f}, "%s%d", str4,
                          msn_no);
        }
    }

    if (L1_PRESSED() != 0 && R1_PRESSED() != 0 && R2_PRESSED() == 1)
    {
        switch (cdcopy[0])
        {
            case 0:
                map_cam_dat[cdcopy[1]] = *mcd;
                break;
            case PMODE_FINDER:
                map_cam_dat2[cdcopy[1]] = *mcd;
                break;
            case PMODE_DMG:
                map_cam_dat3[cdcopy[1]] = *mcd;
                break;
            case 3:
                map_cam_dat4[cdcopy[1]] = *mcd;
                break;
        }

        renewal_data_chk = 1;
    }

    if (L2_PRESSED() == 1 && L1_PRESSED() != 0)
    {
        cam_kind++;

        if (cam_kind > 3)
        {
            cam_kind = 0;
        }

        cd_step = 0;
        cam_id = 0;
    }
    else
    {
        if (cd_step == 0)
        {
            if (L2_PRESSED() == 1 && L1_PRESSED() == 0)
            {
                if (cam_type > 5)
                {
                    msn_no++;
                }

                cam_type++;

                if (cam_type > 8)
                {
                    cam_type = 0;
                    msn_no = 0;
                }

                cd_edit_end = 0;
            }
        }
        else
        {
            if (L2_PRESSED() == 1 && L1_PRESSED() == 0)
            {
                cam_id ^= 1;
            }
        }
    }

    if (L1_PRESSED() != 0 && L3_PRESSED() == 1)
    {
        cd_step = 0;
    }

    // Used to set points for camera to follow
    // CamDat, CamType, CamSet, All represent type of angle and follow motion
    if (SELECT_PRESSED() == 1)
    {
        switch (cam_type)
        {
            case 0:
                cd_edit_end = SetMapCamDat0(mcd);
                break;
            case PMODE_FINDER:
                cd_edit_end = SetMapCamDat1(mcd);
                break;
            case PMODE_DMG:
                cd_edit_end = SetMapCamDat2(mcd, cam_id);
                break;
            case 3:
                cd_edit_end = SetMapCamDat3(mcd, cam_id);
                break;
            case 4:
                cd_edit_end = SetMapCamDat4(mcd, cam_id);
                break;
            case 5:
                cd_edit_end = SetMapCamDat5(mcd);
                break;
            default:
                if (renewal_data_chk != 0)
                {
                    SaveCamDat(cam_kind, msn_no);
                }

                cd_edit_end = 1;
                break;
        }
    }

    if (cd_edit_end != 0)
    {
        if (cam_type < 6)
        {
            SetASCIIString2(0, 430.0f, 90.0f, 1, 0xff, 0x32, 0x32, str3);
            // Mirror in ImGui — bright red "NEW DATA SET!!" banner.
            igTextColored(ImVec4{1.00f, 0.20f, 0.20f, 1.0f}, "%s", str3);
            renewal_data_chk = 1;
            renewal_data_chk_cnt = 0;
            GetMCLocalPosPer(0, 0x0, 0xff);
        }
        else
        {
            if (renewal_data_chk != 0)
            {
                SetASCIIString2(0, 430.0f, 90.0f, 1, 0xf0, 0x32, 0x32,
                                str_renewal);
                // Mirror in ImGui — slightly darker red for "RENEWAL DATA!!".
                igTextColored(ImVec4{0.94f, 0.20f, 0.20f, 1.0f}, "%s",
                              str_renewal);

                if (renewal_data_chk_cnt > 40)
                {
                    renewal_data_chk = 0;
                    cd_edit_end = 0;
                }

                renewal_data_chk_cnt++;
            }
            else
            {
                SetASCIIString2(0, 430.0f, 90.0f, 1, 0xdc, 0xdc, 0x32,
                                str_norenewal);
                // Mirror in ImGui — yellow for the "NO RENEWAL DATA" path.
                igTextColored(ImVec4{0.86f, 0.86f, 0.20f, 1.0f}, "%s",
                              str_norenewal);
            }
        }

        cd_step = 0;
        cam_id = 0;
    }
    }
    else
    {
        cam_info_disp = 0;
        cd_edit_end = 0;
    }

    if (dbg_wrk.mode_on == 0)
    {
        // Zoom in
        if (R1_PRESSED() != 0)
        {
            tv[2] = 20.0f;
        }
        else
        {
            // Zoom out
            if (R2_PRESSED() != 0)
            {
                tv[2] = -20.0f;
            }
        }

        // Panning
        if (L1_PRESSED() != 0)
        {
            if (DPAD_RIGHT_PRESSED() != 0)
            {
                tv[0] = 20.0f;
            }
            else if (DPAD_LEFT_PRESSED() != 0)
            {
                tv[0] = -20.0f;
            }

            if (DPAD_UP_PRESSED() != 0)
            {
                tv[1] = -20.0f;
            }
            else if (DPAD_DOWN_PRESSED() != 0)
            {
                tv[1] = 20.0f;
            }
        }
        // Rotation
        else if (CROSS_PRESSED() != 0)
        {
            if (DPAD_RIGHT_PRESSED() != 0)
            {
                camera.roll -= delta;

                if (camera.roll < -PI)
                {
                    camera.roll += PI * 2;
                }
            }
            else if (DPAD_LEFT_PRESSED() != 0)
            {
                camera.roll += delta;

                if (PI < camera.roll)
                {
                    camera.roll -= PI * 2;
                }
            }
            else if (TRIANGLE_PRESSED() != 0)
            {
                camera.roll = PI;
            }
        }
        // FOV Pull
        else if (SQUARE_PRESSED() != 0)
        {
            if (DPAD_UP_PRESSED() != 0)
            {
                camera.fov -= 0.01f;

                if (camera.fov < 0.1f)
                {
                    camera.fov = 0.1f;
                }
            }
            else if (DPAD_DOWN_PRESSED() != 0)
            {
                camera.fov += 0.01f;

                if (camera.fov > PI)
                {
                    camera.fov = PI;
                }
            }
            // Reset FOV
            else if (TRIANGLE_PRESSED() != 0)
            {
                camera.fov = DEG2RAD(60.0f);
            }
        }
        // Rotation
        else
        {
            if (DPAD_RIGHT_PRESSED() != 0)
            {
                cam_id_move.rot_y[1] += delta;

                if (PI < cam_id_move.rot_y[1])
                {
                    cam_id_move.rot_y[1] -= PI * 2;
                }

                cd_edit_end = 0x0;
            }
            else if (DPAD_LEFT_PRESSED() != 0)
            {
                cam_id_move.rot_y[1] -= delta;

                if (cam_id_move.rot_y[1] < -PI)
                {
                    cam_id_move.rot_y[1] += PI * 2;
                }

                cd_edit_end = 0x0;
            }

            if (DPAD_UP_PRESSED() != 0)
            {
                cam_id_move.rot_x[0] += delta;

                if (cam_id_move.rot_x[0] > DEG2RAD(72.0f))
                {
                    cam_id_move.rot_x[0] = DEG2RAD(72.0f);
                }

                cd_edit_end = 0;
            }
            else if (DPAD_DOWN_PRESSED() != 0)
            {
                cam_id_move.rot_x[0] -= delta;

                if (cam_id_move.rot_x[0] < -DEG2RAD(72.0f))
                {
                    cam_id_move.rot_x[0] = -DEG2RAD(72.0f);
                }

                cd_edit_end = 0;
            }
        }

        if (tv[0] != 0.0f || tv[1] != 0.0f || tv[2] != 0.0f)
        {
            cd_edit_end = 0;
        }
    }

    RotFvector(cam_id_move.rot_x, tv);
    RotFvector(cam_id_move.rot_y, tv);
    RotFvector(cam_id_move.rot_x, rav);
    RotFvector(cam_id_move.rot_y, rav);

    sceVu0AddVector(cam_id_move.p, cam_id_move.p, tv);
    sceVu0AddVector(cam_id_move.i, cam_id_move.p, rav);

    camera.i[0] = cam_id_move.i[0];
    camera.i[1] = cam_id_move.i[1];
    camera.i[2] = cam_id_move.i[2];
    camera.i[3] = cam_id_move.i[3];

    camera.p[0] = cam_id_move.p[0];
    camera.p[1] = cam_id_move.p[1];
    camera.p[2] = cam_id_move.p[2];
    camera.p[3] = cam_id_move.p[3];

    if (show_editor_ui)
    {
        igEnd();
    }
}

// Editor Sets
u_char SetMapCamDat0(MAP_CAM_DAT *mcd)
{
    u_char i;

    mcd->type = 0;
    mcd->id = 0;

    for (i = 0; i < 3; i++)
    {
        mcd->p0[i] = camera.i[i];
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p1[i] = camera.p[i];
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p2[i] = 0;
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p3[i] = 0;
    }

    mcd->roll[0] = camera.roll;
    mcd->roll[1] = 0.0f;

    mcd->fov[0] = camera.fov;
    mcd->fov[1] = 0.0f;

    return 1;
}

u_char SetMapCamDat1(MAP_CAM_DAT *mcd)
{
    u_char i;

    mcd->type = 1;
    mcd->id = 0;

    for (i = 0; i < 3; i++)
    {
        mcd->p0[i] = camera.p[i];
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p1[i] = plyr_adj[i];
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p2[i] = 0;
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p3[i] = 0;
    }

    mcd->roll[0] = camera.roll;
    mcd->roll[1] = 0.0f;

    mcd->fov[0] = camera.fov;
    mcd->fov[1] = 0.0f;

    return 0x1;
}

/// Assign multiple points, press select to set point
u_char SetMapCamDat2(MAP_CAM_DAT *mcd, u_char id)
{
    u_char i;
    u_char end;
    static MAP_CAM_DAT tmpd;

    end = 0;

    switch (cd_step)
    {
        case 0:
            tmpd = {};

            mcd->type = 2;

            if (L1_PRESSED() == 0)
            {
                for (i = 0; i < 3; i++)
                {
                    tmpd.p0[i] = (u_short) (int) camera.i[i];
                }

                for (i = 0; i < 3; i++)
                {
                    tmpd.p1[i] = camera.p[i];
                }

                mcd->roll[0] = camera.roll;
                mcd->fov[0] = camera.fov;
            }

            cd_step++;
            break;
        case PMODE_FINDER:
            if (L1_PRESSED() == 0)
            {
                for (i = 0; i < 3; i++)
                {
                    tmpd.p2[i] = camera.p[i];
                }

                if (mcd->roll[0] != camera.roll)
                {
                    mcd->roll[1] = camera.roll;
                }
                else
                {
                    mcd->roll[1] = 0.0f;
                }

                if (mcd->fov[0] != camera.fov)
                {
                    mcd->fov[1] = camera.fov;
                }
                else
                {
                    mcd->fov[1] = 0.0f;
                }
            }

            cd_step++;
            break;
        case PMODE_DMG:
            mcd->id = id;

            if (tmpd.p0[0] != 0 || tmpd.p0[1] != 0 || tmpd.p0[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p0[i] = tmpd.p0[i];
                }
            }

            if (tmpd.p1[0] != 0 || tmpd.p1[1] != 0 || tmpd.p1[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p1[i] = tmpd.p1[i];
                }
            }

            if (tmpd.p2[0] != 0 || tmpd.p2[1] != 0 || tmpd.p2[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p2[i] = tmpd.p2[i];
                }
            }

            for (i = 0; i < 3; i++)
            {
                mcd->p3[i] = 0;
            }

            end = 1;
            break;
        default:
            end = 1;
            break;
    }

    return end;
}

u_char SetMapCamDat3(MAP_CAM_DAT *mcd, u_char id)
{
    u_char i;
    u_char end;
    static MAP_CAM_DAT tmpd;

    end = 0;

    switch (cd_step)
    {
        case 0:
            tmpd = {};

            mcd->type = 3;

            if (L1_PRESSED() == 0)
            {
                for (i = 0; i < 3; i++)
                {
                    tmpd.p0[i] = camera.p[i];
                }

                mcd->roll[0] = camera.roll;
                mcd->fov[0] = camera.fov;
            }

            cd_step++;
            break;
        case PMODE_FINDER:
            if (L1_PRESSED() == 0)
            {
                for (i = 0; i < 3; i++)
                {
                    tmpd.p1[i] = camera.p[i];
                }

                if (mcd->roll[0] != camera.roll)
                {
                    mcd->roll[1] = camera.roll;
                }
                else
                {
                    mcd->roll[1] = 0.0f;
                }

                if (mcd->fov[0] != camera.fov)
                {
                    mcd->fov[1] = camera.fov;
                }
                else
                {
                    mcd->fov[1] = 0.0f;
                }
            }

            cd_step++;
            break;
        case PMODE_DMG:
            mcd->id = id;

            if (tmpd.p0[0] != 0 || tmpd.p0[1] != 0 || tmpd.p0[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p0[i] = tmpd.p0[i];
                }
            }

            if (tmpd.p1[0] != 0 || tmpd.p1[1] != 0 || tmpd.p1[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p1[i] = tmpd.p1[i];
                }
            }

            for (i = 0; i < 3; i++)
            {
                mcd->p2[i] = plyr_adj[i];
            }

            for (i = 0; i < 3; i++)
            {
                mcd->p3[i] = 0;
            }

            end = 1;
            break;
        default:
            end = 1;
            break;
    }

    return end;
}

u_char SetMapCamDat4(MAP_CAM_DAT *mcd, u_char id)
{
    u_char i;
    u_char end;
    static MAP_CAM_DAT tmpd;

    end = 0;

    switch (cd_step)
    {
        case 0:
            tmpd = {};

            mcd->type = 4;

            if (L1_PRESSED() == 0)
            {
                for (i = 0; i < 3; i++)
                {
                    tmpd.p0[i] = camera.i[i];
                }

                for (i = 0; i < 3; i++)
                {
                    tmpd.p2[i] = camera.p[i];
                }

                mcd->roll[0] = camera.roll;
                mcd->fov[0] = camera.fov;
            }

            cd_step++;
            break;
        case PMODE_FINDER:
            if (L1_PRESSED() == 0)
            {
                for (i = 0; i < 3; i++)
                {
                    tmpd.p1[i] = (u_short) (int) camera.i[i];
                }

                for (i = 0; i < 3; i++)
                {
                    tmpd.p3[i] = (u_short) (int) camera.p[i];
                }

                if (mcd->roll[0] != camera.roll)
                {
                    mcd->roll[1] = camera.roll;
                }
                else
                {
                    mcd->roll[1] = 0.0f;
                }

                if (mcd->fov[0] != camera.fov)
                {
                    mcd->fov[1] = camera.fov;
                }
                else
                {
                    mcd->fov[1] = 0.0f;
                }
            }

            cd_step++;
            break;
        case PMODE_DMG:
            mcd->id = id;

            if (tmpd.p0[0] != 0 || tmpd.p0[1] != 0 || tmpd.p0[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p0[i] = tmpd.p0[i];
                }
            }

            if (tmpd.p1[0] != 0 || tmpd.p1[1] != 0 || tmpd.p1[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p1[i] = tmpd.p1[i];
                }
            }

            if (tmpd.p2[0] != 0 || tmpd.p2[1] != 0 || tmpd.p2[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p2[i] = tmpd.p2[i];
                }
            }

            if (tmpd.p3[0] != 0 || tmpd.p3[1] != 0 || tmpd.p3[2] != 0)
            {
                for (i = 0; i < 3; i++)
                {
                    mcd->p3[i] = tmpd.p3[i];
                }
            }

            end = 1;
            break;
        default:
            end = 1;
            break;
    }

    return end;
}

u_char SetMapCamDat5(MAP_CAM_DAT *mcd)
{
    u_char i;

    mcd->type = 5;
    mcd->id = 0;

    for (i = 0; i < 3; i++)
    {
        mcd->p0[i] = camera.p[i] - plyr_wrk.move_box.pos[i];
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p1[i] = plyr_adj[i];
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p2[i] = 0;
    }

    for (i = 0; i < 3; i++)
    {
        mcd->p3[i] = 0;
    }

    mcd->roll[0] = camera.roll;
    mcd->roll[1] = 0.0f;

    mcd->fov[0] = camera.fov;
    mcd->fov[1] = 0.0f;

    return 1;
}

// Editor save file
void SaveCamDat(u_char kind, u_char mn)
{
    char fname[38] = "/data/camera/map_cam1.obj";
    char fname2[39] = "/data/camera/bmap_cam1.obj";
    char fname3[39] = "/data/camera/dmap_cam1.obj";
    char fname4[39] = "/data/camera/tmap_cam1.obj";

    if (!MikuPan_FolderExists("data"))
    {
        MikuPan_CreateFolder("data/camera");
    }

    switch (kind)
    {
        case 0:
            fname[32] = '1' + mn;// replace the '1' map_cam1 with 'mn + 1'
            MikuPan_WriteFile(fname, map_cam_dat, 22000);
            break;
        case PMODE_FINDER:
            fname2[33] = '1' + mn;// replace the '1' bmap_cam1 with 'mn + 1'
            MikuPan_WriteFile(fname2, map_cam_dat2, 22000);
            break;
        case PMODE_DMG:
            fname3[33] = '1' + mn;// replace the '1' dmap_cam1 with 'mn + 1'
            MikuPan_WriteFile(fname3, map_cam_dat3, 0x3390);
            break;
        case 3:
            fname4[33] = '1' + mn;// replace the '1' tmap_cam1 with 'mn + 1'
            MikuPan_WriteFile(fname4, map_cam_dat4, 0x3390);
            break;
    }
}

void ReqFinderInOverRap(u_short time)
{
    fior_tm = time;
}

void FinderInOverRapCtrl()
{
    if (fior_tm != 0)
    {
        fior_tm--;

        SetOverlapEffect(1, 30);
    }
}

void PlyrDmgCameraCtrl()
{
    sceVu0FVECTOR tr;
    sceVu0FVECTOR tv;
    static int cnt = 0;
    static sceVu0FVECTOR cv = {0.0f, 0.0f, 0.0f, 0.0f};
    float dist;

    switch (plyr_wrk.dmg_cam_flag)
    {
        case 0:
            NormalCameraCtrl();

            camera.i[0] = plyr_wrk.move_box.pos[0];
            camera.i[1] = plyr_wrk.move_box.pos[1];
            camera.i[2] = plyr_wrk.move_box.pos[2];
            camera.i[3] = plyr_wrk.move_box.pos[3];

            camera.i[1] -= 500.0f;

            GetTrgtRotFromPlyr(camera.p, tr, 3);

            tv[0] = 0.0f;
            tv[1] = 0.0f;
            tv[2] = 700.0f;
            tv[3] = 0.0f;

            RotFvector(tr, tv);
            sceVu0AddVector(tv, camera.i, tv);

            dist = GetDistV2(tv, camera.p);
            cnt = dist / 60.0f;

            sceVu0SubVector(cv, tv, camera.p);
            sceVu0DivVector(cv, cv, cnt);

            plyr_wrk.dmg_cam_flag = 1;
            break;
        case PMODE_FINDER:
            if (cnt == 0)
            {
                plyr_wrk.dmg_cam_flag = 2;
            }
            else
            {
                cnt--;

                sceVu0AddVector(camera.p, camera.p, cv);
            }
            break;
        case PMODE_DMG:
            // do nothing ...
            break;
    }
}

CAM_ID_MOVE cam_id_move = {0};

int cam_kind = 0;
int cam_type = 0;
int cd_step = 0;
int cam_id = 0;
short int plyr_adj[4] = {0};

void ReqDramaCamera(u_char req, u_short no, u_short time)
{
    u_short *tbl;
    u_char i;

    if (req != 0)
    {
        drm_cam_req = 1;
        drm_cam_tm = time;

        switch (ingame_wrk.msn_no)
        {
            case 0:
                tbl = dc_no_tbl0[no];
                break;
            case PMODE_FINDER:
                tbl = dc_no_tbl0[no];
                break;
            case PMODE_DMG:
                tbl = dc_no_tbl1[no];
                break;
            case 3:
                tbl = dc_no_tbl2[no];
                break;
            case 4:
                tbl = dc_no_tbl3[no];
                break;
        }

        for (i = 0; i < 12; i++)
        {
            if (tbl[i] == 0xffff)
            {
                break;
            }

            drm_cam_no[i] = tbl[i];
        }
    }
    else
    {
        ClearDramaCamReq();
    }
}

void DramaCameraReqCtrl()
{
    u_char i;
    u_char chk;

    if (drm_cam_req != 0)
    {
        if (drm_cam_tm != 0)
        {
            drm_cam_tm--;

            if (drm_cam_tm == 0)
            {
                ClearDramaCamReq();
            }
        }

        if (drm_cam_req != 0)
        {
            for (i = 0, chk = 0; i < 12; i++)
            {
                if (drm_cam_no[i] == 0xffff)
                {
                    break;
                }

                if (plyr_wrk.pr_info.camera_drm == drm_cam_no[i])
                {
                    chk = 1;
                    break;
                }
            }

            if (!chk)
            {
                ClearDramaCamReq();
            }
        }
    }
}

void ClearDramaCamReq()
{
    u_char i;

    drm_cam_req = 0;
    drm_cam_tm = 0;

    for (i = 0; i < 12; i++)
    {
        drm_cam_no[i] = -1;
    }
}

int IsDramaCameraActive()
{
    return drm_cam_req != 0;
}


MIKUPAN_NAMESPACE_END
#endif
