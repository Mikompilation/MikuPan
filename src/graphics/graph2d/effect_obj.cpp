#include "mikupan/mikupan_region.h"
#include "common.h"
#include "typedefs.h"
#include "effect_obj.h"

#include "ee/eestruct.h"
#include "ee/kernel.h"
#include "enums.h"
#include "sce/libgraph.h"
#include "sce/libvu0.h"

#include "graphics/graph2d/effect.h"
#include "graphics/graph2d/effect_oth.h"
#include "graphics/graph2d/effect_sub.h"
#include "graphics/graph2d/tim2.h"
#include "graphics/graph2d/tim2_new.h"
#include "graphics/graph3d/libsg.h"
#include "graphics/graph3d/sgcam.h"
#include "graphics/graph3d/sgdma.h"
#include "graphics/graph3d/sglib.h"
#include "main/glob.h"
#include "mikupan/debug/mikupan_logging_c.h"
#include "mikupan/gameplay/mikupan_point_depth.h"
#include "mikupan/mikupan_utils.h"
#include "mikupan/rendering/mikupan_renderer.h"
#include "mikupan/rendering/mikupan_shader.h"
#include "mikupan/ui/mikupan_ui_debug.h"

#include <math.h>
#include <cmath>

/*
 * VU0 register emulation for SubPartsDeform1 / MakePartsDeformPacket.
 *
 * On PS2:
 *   dummy1(slm)      loaded slm into VF registers vf4-vf7
 *   dummy2(stqparam) loaded stqparam[3] into VF registers vf8-vf10
 *   Vu0Func0000()    used those registers inline
 *
 * On PC we store the data in static globals that the C implementation uses.
 */

MIKUPAN_NAMESPACE_BEGIN

static sceVu0FMATRIX   g_vu0_stq_matrix;   /* vf4-vf7  = slm = SgWSMtx * wlm */
static sceVu0FVECTOR   g_vu0_stq_params[3]; /* vf8-vf10 = stqparam             */

static inline void Vu0Func0000(sceVu0FVECTOR v0, sceVu0FVECTOR v1)
{
    /*
     * VU0 decoded:
     *   1. Scale v1.xy by stqparam[0][2] (trate, stored in vf8.z)
     *   2. Multiply by slm (SgWSMtx*wlm, vf4-vf7) → GS coordinate space
     *   3. Perspective divide (Q = 1/w)
     *   4. Subtract (stqparam[0][0], stqparam[0][1]) = GS screen origin
     *      → pixel coords in [0,639] x [0,223]
     *   5. Clamp with stqparam[1] = {minX, maxX, minY, maxY}
     *   6. Compute STQ packed as:
     *        S = screen_x * (1/1024) * Q * (1/16)
     *        T = screen_y * (1/256)  * Q * (1/16)
     *        Q = 1 * Q * (1/16)
     *      where stqparam[2] = {1/1024, 1/256, 1.0, 1/16}
     *      Actual UV = S/Q, T/Q = screen_x/1024, screen_y/256
     */
    float trate = g_vu0_stq_params[0][2];

    /* Step 1: scale xy by trate */
    sceVu0FVECTOR vt_scaled;
    vt_scaled[0] = v1[0] * trate;
    vt_scaled[1] = v1[1] * trate;
    vt_scaled[2] = v1[2];
    vt_scaled[3] = v1[3];

    /* Step 2: project through slm = SgWSMtx * wlm */
    sceVu0FVECTOR projected;
    sceVu0ApplyMatrix(projected, g_vu0_stq_matrix, vt_scaled);

    if (projected[3] == 0.0f)
    {
        v0[0] = v0[1] = v0[2] = v0[3] = 0.0f;
        return;
    }

    /* Step 3: perspective divide → GS pixel coordinates */
    float inv_w = 1.0f / projected[3];
    float gs_x  = projected[0] * inv_w;
    float gs_y  = projected[1] * inv_w;

    /* Step 4: subtract GS screen origin → screen pixel coords [0..640] x [0..224] */
    float screen_x = gs_x - g_vu0_stq_params[0][0]; /* gs_x - 1726.5              */
    float screen_y = gs_y - g_vu0_stq_params[0][1]; /* gs_y - (1936 - GetYOff)    */

    /* Step 5: clamp */
    float min_x = g_vu0_stq_params[1][0];
    float max_x = g_vu0_stq_params[1][1];
    float min_y = g_vu0_stq_params[1][2];
    float max_y = g_vu0_stq_params[1][3];
    screen_x = screen_x < min_x ? min_x : (screen_x > max_x ? max_x : screen_x);
    screen_y = screen_y < min_y ? min_y : (screen_y > max_y ? max_y : screen_y);

    /* Step 6: pack as STQ so that U = S/Q = screen_x/1024, V = T/Q = screen_y/256 */
    float inv_tex_x  = g_vu0_stq_params[2][0]; /* 1/1024 */
    float inv_tex_y  = g_vu0_stq_params[2][1]; /* 1/256  */
    float q_base     = g_vu0_stq_params[2][2]; /* 1.0    */
    float pack_scale = g_vu0_stq_params[2][3]; /* 1/16   */

    v0[0] = screen_x * inv_tex_x * inv_w * pack_scale;
    v0[1] = screen_y * inv_tex_y * inv_w * pack_scale;
    v0[2] = q_base   *             inv_w * pack_scale;
    v0[3] = 1.0f;
}

static inline void dummy1(sceVu0FMATRIX m0)
{
    /* PS2: loaded m0 into VF registers vf4-vf7 (used by Vu0Func0000 as the
     * projection matrix).  On PC we save it in the global so Vu0Func0000
     * can read it. */
    sceVu0CopyMatrix(g_vu0_stq_matrix, m0);
}

static inline void dummy2(sceVu0FVECTOR *v0)
{
    /* PS2: loaded v0[0..2] into VF registers vf8-vf10 (STQ params).
     * On PC we save them in the global so Vu0Func0000 can read them. */
    Vu0CopyVector(g_vu0_stq_params[0], v0[0]);
    Vu0CopyVector(g_vu0_stq_params[1], v0[1]);
    Vu0CopyVector(g_vu0_stq_params[2], v0[2]);
}

static int PartsDeformClipHasUsableW(const sceVu0FVECTOR clip)
{
    const float min_w = 0.00001f;

    return MikuPan_IsFiniteFloat(clip[0]) &&
           MikuPan_IsFiniteFloat(clip[1]) &&
           MikuPan_IsFiniteFloat(clip[2]) &&
           MikuPan_IsFiniteFloat(clip[3]) &&
           clip[3] > min_w;
}

static int PartsDeformClipToNDC(float *ndc, const sceVu0FVECTOR clip)
{
    float inv_w;

    if (!PartsDeformClipHasUsableW(clip))
    {
        return 0;
    }

    if (clip[0] < -clip[3] || clip[0] > clip[3] ||
        clip[1] < -clip[3] || clip[1] > clip[3] ||
        clip[2] < -clip[3] || clip[2] > clip[3])
    {
        return 0;
    }

    inv_w = 1.0f / clip[3];
    ndc[0] = clip[0] * inv_w;
    ndc[1] = clip[1] * inv_w;
    ndc[2] = clip[2] * inv_w;

    return MikuPan_IsFiniteFloat(ndc[0]) &&
           MikuPan_IsFiniteFloat(ndc[1]) &&
           MikuPan_IsFiniteFloat(ndc[2]);
}

static void CalcPartsDeformSourceUV(float (*src_uv)[2], int total, sceVu0FVECTOR *vt, sceVu0FMATRIX wlm, float trate)
{
    int i;
    sceVu0FMATRIX fslm;

    sceVu0MulMatrix(fslm, *(sceVu0FMATRIX*)MikuPan_GetWorldClipView(), wlm);

    for (i = 0; i < total; i++)
    {
        sceVu0FVECTOR src;
        sceVu0FVECTOR clip;

        Vu0CopyVector(src, vt[i]);
        src[0] *= trate;
        src[1] *= trate;

        sceVu0ApplyMatrix(clip, fslm, src);

        if (PartsDeformClipHasUsableW(clip))
        {
            float inv_w = 1.0f / clip[3];
            src_uv[i][0] = clip[0] * inv_w * 0.5f + 0.5f;
            src_uv[i][1] = 0.5f - clip[1] * inv_w * 0.5f;

            if (!MikuPan_IsFiniteFloat(src_uv[i][0]) ||
                !MikuPan_IsFiniteFloat(src_uv[i][1]))
            {
                src_uv[i][0] = 0.0f;
                src_uv[i][1] = 0.0f;
            }
        }
        else
        {
            src_uv[i][0] = 0.0f;
            src_uv[i][1] = 0.0f;
        }
    }
}

typedef struct {
    u_int type;
    u_char rgba[4];
    float lscl;
    float tscl;
} EFRENZ;

typedef struct {
    int on[4];
    int flg[4];
    u_int flow;
    u_int cnt;
    u_int in;
    u_int keep;
    u_int out;
    u_int max;
    float *vol;
} EFF_PARTSBLUR;

#define PI 3.1415927f
#define PI2 6.2831855f

#define DISP_WIDTH 640
#define DISP_HEIGHT 448

static int p_dbg_flg = 0;
static float pdyoff0 = 1.0f;
static float pdyoff1 = 0.0f;
static float pdxoff = 0.0f;

static int init_pdef2;

static EFF_PARTSBLUR eff_partsblur;

void SetVURand(float x)
{
    g_vu0_r = 0x3f800000 | (*(u32*)&x & 0x7fffff);
}

void InitEffectObj()
{
    int i;

    for (i = 0; i < 8; i++)
    {
        efi[i].use = 0;
        efi[i].pass = 0;
    }

    for (i = 0; i < 4; i++)
    {
        eff_partsblur.on[i] = 0;
        eff_partsblur.flg[i] = 0;
    }

    eff_partsblur.flow = 3;
    eff_partsblur.cnt = 0;
    eff_partsblur.in = 0;
    eff_partsblur.keep = 0;
    eff_partsblur.out = 0;
    eff_partsblur.max = 0;
    eff_partsblur.vol = NULL;

    init_pdef2 = 1;
}

void InitEffectObjEF()
{
    int i;

    for (i = 0; i < 8; i++)
    {
        if (efi[i].use == 1 && efi[i].pass == 0)
        {
            efi[i].use = 0;
        }

        efi[i].pass = 0;
    }
}

void SetPartsBlurSW(int sw)
{
    return;
}

void SetPartsBlur1Sub(u_char alp)
{
    return;
}

void SetPartsBlur1(u_char alp)
{
    return;
}

void SetPartsBlur2()
{
    return;
}

void RunPartsBlur()
{
    return;
}

void CallPartsBlur2(int no, int in, int keep, int out, u_char alp)
{
    return;
}

void CallPartsBlur4(int no, float *vol)
{
    return;
}

void ResetPartsBlur()
{
    return;
}

void* CallPartsDeform2(int type, float scale, void *pos, u_int in, u_int keep, u_int out)
{
    return SetPartsDeformEffect(4, type, 100, scale, scale, pos, in, keep, out, nullptr, nullptr, nullptr, nullptr);
}

void* CallPartsDeform3(int type, float scale, void *pos, u_int in, u_int keep, u_int out, int alp)
{
    return SetPartsDeformEffect(4, type, alp, scale, scale, pos, in, keep, out, nullptr, nullptr, nullptr, nullptr);
}

void* CallPartsDeform3_2(int type, float sclx, float scly, void *pos, u_int in, u_int keep, u_int out, int alp)
{
    return SetPartsDeformEffect(4, type, alp, sclx, scly, pos, in, keep, out, nullptr, nullptr, nullptr, nullptr);
}

void* CallPartsDeform4(int type, float scale, void *pos, float *vol)
{
    return SetPartsDeformEffect(2, type, 0x80, scale, scale, pos, 0, 0, 0, vol, nullptr, nullptr, nullptr);
}

void* CallPartsDeform5(int type, float sclx, float scly, void *pos, float *vol)
{
    return SetPartsDeformEffect(2, type, 0x80, sclx, scly, pos, 0, 0, 0, vol, nullptr, nullptr, nullptr);
}

void SetPartsDeform(EFFECT_CONT *ec)
{
    if (MikuPan_DisablePartsDeformEnabled())
    {
        ResetEffects(ec);
        return;
    }

    if (MikuPan_ScreenCopyConsoleLogEnabled())
    {
        info_log("[PARTS DEFORM] frame=%u type=%u fl=%u max=%u scale=(%.3f %.3f) flow=%u cnt=%u",
                 sys_wrk.count, ec->dat.uc8[2], ec->dat.uc8[1], ec->max,
                 (double)ec->dat.fl32[2], (double)ec->dat.fl32[3],
                 ec->flow, ec->cnt);
    }

    int ef;
    int n0;
    int sbj;
    int page;
    float sp;
    float rt;
    float vol;
    float tr;

    n0 = (u_int)ec->dat.uc8[2];

    sbj = n0 % 10;
    page = n0 / 10;

    ef = 0;

    if (n0 == 24)
    {
        // ??
    }
    else if (n0 == 25)
    {
        // ??
    }
    else
    {
        if (ec->dat.uc8[1] & 4)
        {
            switch (ec->flow)
            {
            case 0:
                if (stop_effects == 0)
                {
                    ec->cnt = ec->cnt + 1;
                }

                if (ec->in)
                {
                    ef = (int)((ec->cnt * ec->max) / (float)ec->in);
                }

                if (ec->in <= ec->cnt)
                {
                    ec->flow = ec->keep == 0 ? (ec->out != 0 ? 2 : 3) : 1;
                    ec->cnt = 0;
                }
            break;
            case 1:
                if (stop_effects == 0)
                {
                    ec->cnt++;
                }
                ef = ec->max;

                if (ec->cnt >= ec->keep)
                {
                    ec->cnt = 0;
                    ec->flow = ec->out != 0 ? 2 : 3;
                }
            break;
            case 2:
                if (stop_effects == 0)
                {
                    ec->cnt++;
                }

                if (ec->out != 0)
                {
                    ef = ec->max - (int)((ec->cnt * ec->max) / (float)ec->out);
                }
                if (ec->out <= ec->cnt)
                {
                    ec->cnt = 0;
                    ec->flow = 3;
                }
            break;
            case 3:
                ec->flow = 4;
                ResetEffects(ec);
            return;
            }
        }
        else
        {
            if (ec->pnt[1] != NULL)
            {
                ef = *(float *)ec->pnt[1];
            }
            else
            {
                ef = ec->max;
            }
        }
    }

    sp = 1.0f;

    if (ec->pnt[2] != NULL)
    {
        sp = *(float *)ec->pnt[2];
    }

    rt = 1.0f;

    if (ec->pnt[4] != NULL)
    {
        rt = *(float *)ec->pnt[4];
    }

    if (ec->pnt[5] != NULL)
    {
        tr = 2.0f - *(float *)ec->pnt[5];
    }
    else
    {
        tr = 1.0f;
    }

    vol = (float)ef / 100.0f;

    if (page == 2)
    {
        if (sbj == 5)
        {
            ResetEffects(ec);
        }
        else if (sbj == 4)
        {
            ResetEffects(ec);
        }
        else
        {
            ec->dat.uc8[4] = SubPartsDeform2(ec, ec->dat.uc8[4], page, sbj, ec->dat.fl32[2], ec->dat.fl32[3], vol, 1, sp, rt, tr);
        }
    }
    else
    {
        ec->dat.uc8[4] = SubPartsDeform1(ec, ec->dat.uc8[4], page, sbj, ec->dat.fl32[2], ec->dat.fl32[3], vol, 1, sp, rt, tr);
    }

    if (ec->dat.uc8[1] & 1)
    {
        ResetEffects(ec);
    }
}

int CalcPartsDeformXYZ(sceVu0IVECTOR vi, sceVu0FVECTOR vf)
{
    int ret = 0;

    //asm __volatile__(
    //    "lqc2       $vf12, 0x0(%0)\n"
    //    "vmulax.xyzw ACC, $vf4, $vf12x\n"
    //    "vmadday.xyzw ACC, $vf5, $vf12y\n"
    //    "vmaddaz.xyzw ACC, $vf6, $vf12z\n"
    //    "vmaddw.xyzw $vf13, $vf7, $vf0w\n"
    //    "vmulax.xyzw ACC, $vf8, $vf12x\n"
    //    "vmadday.xyzw ACC, $vf9, $vf12y\n"
    //    "vmaddaz.xyzw ACC, $vf10, $vf12z\n"
    //    "vmaddw.xyzw $vf14, $vf11, $vf0w\n"
    //    "vdiv       Q, $vf0w, $vf13w\n"
    //    "vnop\n"
    //    "vnop\n"
    //    "vclipw.xyz $vf14, $vf14w\n"
    //    "vnop\n"
    //    "vnop\n"
    //    "vnop\n"
    //    "vwaitq\n"
    //    "vmulq.xyz  $vf13, $vf13, Q\n"
    //    "vnop\n"
    //    "vftoi4.xy  $vf13, $vf13\n"
    //    "vnop\n"
    //    "vftoi0.z   $vf13, $vf13\n"
    //    "vnop\n"
    //    "sqc2       $vf13, 0x0(%1)\n"
    //    "cfc2       $2, $vi18\n"
    //    : :"r"(vf),"r"(vi):"memory"
    //);

    return ret;
}

static void PrepareGhostGrid(int stride, int count, float (*uv)[2], float (*ndc)[3])
{
    // The enemy scripts use unit texture scale. Keep the projected sheet
    // intact and invert its displacement, bounded by half a grid cell.
    const int center = count / 2;
    const float du = fabsf(uv[center + 1][0] - uv[center][0]);
    const float dv = fabsf(uv[center + stride][1] - uv[center][1]);
    for (int i = 0; i < count; ++i)
    {
        const float x = 2.0f * uv[i][0] - 1.0f;
        const float y = 1.0f - 2.0f * uv[i][1];
        const float dx = x - ndc[i][0];
        const float dy = ndc[i][1] - y;
        uv[i][0] += 0.5f * dx * du / fmaxf(du + fabsf(dx), 1e-6f);
        uv[i][1] += 0.5f * dy * dv / fmaxf(dv + fabsf(dy), 1e-6f);
        ndc[i][0] = x;
        ndc[i][1] = y;
    }
}

// The gameplay emitter has equal red and green (0x404045 or 0x404048).
// Spread its two independent channels over the neighbouring grid cells.
static void FilterGhostLight(int stride, int count, const float (*light)[3], float (*soft)[2])
{
    constexpr float kernel[] = {1, 4, 6, 4, 1};
    for (int i = 0; i < count; ++i)
    {
        for (int dy = -2; dy <= 2; ++dy)
        {
            for (int dx = -2; dx <= 2; ++dx)
            {
                const int j = i + dy * stride + dx;
                if (j < 0 || j >= count || i % stride + dx < 0 || i % stride + dx >= stride)
                    continue;
                const float w = kernel[dx + 2] * kernel[dy + 2] / 256.0f;
                soft[i][0] += light[j][0] * w;
                soft[i][1] += light[j][2] * w;
            }
        }
    }
}

void MakePartsDeformPacket(int pnumw, int pnumh, sceVu0FVECTOR *vt, sceVu0FMATRIX wlm, sceVu0FVECTOR *stq, float (*src_uv)[2], u_char *use_alpha, float aprate, u_long tex0, const EFFECT_CONT *deform)
{
    int i;
    int j;
    int k;
    int l;
    int m;
    int bak;
    u_long *plong;
    u_int *pint;
    Q_WORDDATA *ppbuf;
    int clip[289];
    sceVu0IVECTOR vtiw[289];
    sceVu0IVECTOR colvec;
    sceVu0FMATRIX slm;

    _SetMulMatrixBB(SgWSMtx, SgCMtx, wlm);

    for (i = 0; i <  (pnumw + 1) * (pnumh + 1); i++)
    {
        clip[i] = CalcPartsDeformXYZ(vtiw[i], vt[i]) & 0x3f;
    }

    bak = ndpkt;

    m = pnumh * (pnumw + 1);

    ppbuf = Get2DPacketBufferAddress();

    ppbuf[0].ul128 = u_long128_from_u64(0);

    ppbuf[1].ul64[0] = SCE_GIF_SET_TAG(7, SCE_GS_TRUE, SCE_GS_FALSE, 0, SCE_GIF_PACKED, 1);
    ppbuf[1].ul64[1] = SCE_GIF_PACKED_AD;

    ppbuf[2].ul64[0] = 0;
    ppbuf[2].ul64[1] = SCE_GS_TEXFLUSH;

    ppbuf[3].ul64[0] = tex0;
    ppbuf[3].ul64[1] = SCE_GS_TEX0_1;

    ppbuf[4].ul64[0] = SCE_GS_SET_TEX1_1(1, 0, SCE_GS_LINEAR, SCE_GS_LINEAR_MIPMAP_LINEAR, 0, 0, 0);
    ppbuf[4].ul64[1] = SCE_GS_TEX1_1;

    ppbuf[5].ul64[0] = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1);
    ppbuf[5].ul64[1] = SCE_GS_ZBUF_1;

    ppbuf[6].ul64[0] = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_CD, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_CD, 0);
    ppbuf[6].ul64[1] = SCE_GS_ALPHA_1;

    ppbuf[7].ul64[0] = SCE_GS_SET_TEST_1(1, SCE_GS_ALPHA_GREATER, 0, SCE_GS_AFAIL_KEEP, 0, 0, 1, SCE_GS_DEPTH_GEQUAL);
    ppbuf[7].ul64[1] = SCE_GS_TEST_1;

    ppbuf[8].ul64[0] = SCE_GS_SET_CLAMP_1(SCE_GS_CLAMP, SCE_GS_CLAMP, 0, 0, 0, 0);
    ppbuf[8].ul64[1] = SCE_GS_CLAMP_1;

    ppbuf[9].ul64[0] = SCE_GIF_SET_TAG(1, SCE_GS_TRUE, SCE_GS_TRUE, 0, SCE_GIF_REGLIST, 2);
    ppbuf[9].ul64[1] = 0 \
        | SCE_GS_PRIM << (4 * 0)
        | 0x0F        << (4 * 1);

    ppbuf[10].ul64[0] = SCE_GS_SET_PRIM(SCE_GS_PRIM_TRISTRIP, 1, 1, 0, 1, 0, 0, 0, 0);
    ppbuf[10].ul64[1] = 0;

    ppbuf += 11;

    for (i = 0; i < m; i++)
    {
        j = i + pnumw + 1;

        if (i % (pnumw + 1) == 0)
        {
            ppbuf[0].ul64[1] = 0 \
                | SCE_GS_ST    << (4 * 0)
                | SCE_GS_RGBAQ << (4 * 1)
                | SCE_GS_XYZF3 << (4 * 2)
                | SCE_GS_ST    << (4 * 3)
                | SCE_GS_RGBAQ << (4 * 4)
                | SCE_GS_XYZF3 << (4 * 5);
        }
        else
        {
            k = clip[i - 1] + clip[i + pnumw] + clip[i];
            l = clip[i + pnumw] + clip[i] + clip[j];

            if (k + l == 0) // k == 0 && l == 0
            {
                ppbuf[0].ul64[1] = 0 \
                    | SCE_GS_ST    << (4 * 0)
                    | SCE_GS_RGBAQ << (4 * 1)
                    | SCE_GS_XYZF2 << (4 * 2)
                    | SCE_GS_ST    << (4 * 3)
                    | SCE_GS_RGBAQ << (4 * 4)
                    | SCE_GS_XYZF2 << (4 * 5);
            }
            else if (k != 0 && l != 0)
            {
                ppbuf[0].ul64[1] = 0 \
                    | SCE_GS_ST    << (4 * 0)
                    | SCE_GS_RGBAQ << (4 * 1)
                    | SCE_GS_XYZF3 << (4 * 2)
                    | SCE_GS_ST    << (4 * 3)
                    | SCE_GS_RGBAQ << (4 * 4)
                    | SCE_GS_XYZF3 << (4 * 5);
            }
            else if (k != 0 && l == 0)
            {
                ppbuf[0].ul64[1] = 0 \
                    | SCE_GS_ST    << (4 * 0)
                    | SCE_GS_RGBAQ << (4 * 1)
                    | SCE_GS_XYZF3 << (4 * 2)
                    | SCE_GS_ST    << (4 * 3)
                    | SCE_GS_RGBAQ << (4 * 4)
                    | SCE_GS_XYZF2 << (4 * 5);
            }
            else if (k == 0 && l != 0)
            {
                ppbuf[0].ul64[1] = 0 \
                    | SCE_GS_ST    << (4 * 0)
                    | SCE_GS_RGBAQ << (4 * 1)
                    | SCE_GS_XYZF2 << (4 * 2)
                    | SCE_GS_ST    << (4 * 3)
                    | SCE_GS_RGBAQ << (4 * 4)
                    | SCE_GS_XYZF3 << (4 * 5);
            }
            else
            {
                continue;
            }
        }

        ppbuf[0].ul64[0] = SCE_GIF_SET_TAG(1, SCE_GS_TRUE, SCE_GS_TRUE, 0, SCE_GIF_REGLIST, 6);

        plong = ppbuf[1].ul64;
        pint = ppbuf[1].ui32;

        pint[0] = ((u_int *)stq[i])[0];
        pint[1] = ((u_int *)stq[i])[1];

        plong[1] = SCE_GS_SET_RGBAQ(0x80, 0x80, 0x80, (u_char)(use_alpha[i] * aprate), ((u_int *)stq[i])[2]);
        plong[2] = SCE_GS_SET_XYZF(vtiw[i][0], vtiw[i][1], vtiw[i][2], 0);

        pint[6] = ((u_int *)stq[j])[0];
        pint[7] = ((u_int *)stq[j])[1];

        plong[4] = SCE_GS_SET_RGBAQ(0x80, 0x80, 0x80, (u_char)(use_alpha[j] * aprate), ((u_int *)stq[j])[2]);
        plong[5] = SCE_GS_SET_XYZF(vtiw[j][0], vtiw[j][1], vtiw[j][2], 0);

        ppbuf += 4;
    }

    Set2DPacketBufferAddress(ppbuf);

    pbuf[bak].ui32[0] = ndpkt + DMAend - bak - 1;

    /* -------------------------------------------------------------------
     * GL rendering path
     *
     * The PS2 tristrip iterates m = pnumh*(pnumw+1) pairs.  Each pair
     * (i, j=i+17) represents a vertex from row r and row r+1 at the same
     * column c.  When i%17==0 the strip restarts (no triangle emitted).
     * Otherwise two triangles share the four corners of a grid cell:
     *
     *   TL = vt[i-1]     (row r,   col c-1)
     *   BL = vt[i+pnumw] (row r+1, col c-1)   (== vt[j-1])
     *   TR = vt[i]       (row r,   col c)
     *   BR = vt[j]       (row r+1, col c)
     *
     * Triangle k : TL, BL, TR   (upper-left half)
     * Triangle l : BL, TR, BR   (lower-right half)
     *
     * Screen-copy deformation path. The source UVs were generated from the
     * undeformed grid using the GL camera, while the XYZ position is generated
     * from the deformed grid. Keeping both in GL screen space avoids mixing
     * PS2 GS coordinates with widescreen GL projection.
     *
     * Ghosts use UV.zw for filtered fan weights and RGB for local weights.
     * ------------------------------------------------------------------- */
    {
        /* Max grid: 17×17 = 289 vertices; max triangles: 16×16×2 = 512. */
        #define PARTS_DEFORM_MAX_TRI_VERTS (16 * 16 * 2 * 3)
        static float render_buffer[PARTS_DEFORM_MAX_TRI_VERTS][12];
        int out = 0;

        sceVu0FMATRIX fslm;
        sceVu0MulMatrix(fslm, *(sceVu0FMATRIX*)MikuPan_GetWorldClipView(), wlm);

        int total = (pnumw + 1) * (pnumh + 1);
        bool ghost = false;
        static float gl_ndc[289][3];   /* NDC (x,y,z) after perspective div */
        static int gl_clip[289];

        for (i = 0; i < total; i++)
        {
            sceVu0FVECTOR clip;
            sceVu0ApplyMatrix(clip, fslm, vt[i]);

            gl_clip[i] = 0;

            if (PartsDeformClipToNDC(gl_ndc[i], clip) &&
                MikuPan_IsFiniteFloat(stq[i][2]) &&
                stq[i][2] > 0.00000001f)
            {
                continue;
            }

            gl_clip[i] = 1;
            gl_ndc[i][0] = gl_ndc[i][1] = gl_ndc[i][2] = 0.0f;
        }

        float light[289][3] = {};
        float soft[289][2] = {};
        for (const auto& enemy : ene_wrk)
        {
            const bool primary = deform->pnt[1] == &enemy.d_pd;
            if (!primary && deform->pnt[1] != &enemy.d_pd2)
                continue;

            // BJob00C typically selects type 23 (live), BJob014 type 19
            // (history). The second sheet may fall back to a live copy.
            ghost = true;
            PrepareGhostGrid(pnumw + 1, total, src_uv, gl_ndc);
            const auto *fire = static_cast<const EFFECT_CONT *>(enemy.nee);
            if (primary && fire && fire->dat.uc8[0] == EF_ENEFIRE &&
                fire->pnt[1] == &enemy.nee_col && enemy.nee_rate > 0.0f &&
                !efcnt[EF_NEGA].dat.uc8[0])
            {
                SampleEnemyFire(fire, src_uv, light, total);
                FilterGhostLight(pnumw + 1, total, light, soft);
            }
            break;
        }

        const auto write_vertex = [&](int idx) {
            float *v = render_buffer[out++];
            const float alpha = use_alpha[idx] * aprate;
            v[0] = src_uv[idx][0];
            v[1] = src_uv[idx][1];
            v[2] = soft[idx][0];
            v[3] = soft[idx][1];
            v[4] = ghost ? light[idx][0] : 1.0f;
            v[5] = ghost ? light[idx][1] : 1.0f;
            v[6] = ghost ? light[idx][2] : 1.0f;
            v[7] = (ghost ? (u_char)alpha : alpha) / 128.0f;
            v[8] = gl_ndc[idx][0];
            v[9] = gl_ndc[idx][1];
            v[10] = gl_ndc[idx][2];
            v[11] = 1.0f;
        };

        for (i = 0; i < m; i++)
        {
            j = i + pnumw + 1;

            /* Strip restart column — no triangle on the first vertex of each column */
            if (i % (pnumw + 1) == 0)
                continue;

            k = gl_clip[i - 1] + gl_clip[i + pnumw] + gl_clip[i]; /* TL + BL + TR */
            l = gl_clip[i + pnumw] + gl_clip[i] + gl_clip[j];     /* BL + TR + BR */

            if (out + 6 > PARTS_DEFORM_MAX_TRI_VERTS)
                break;

            /* Triangle k: TL (i-1), BL (i+pnumw), TR (i) */
            if (k == 0)
            {
                write_vertex(i - 1);
                write_vertex(i + pnumw);
                write_vertex(i);
            }

            /* Triangle l: BL (i+pnumw), TR (i), BR (j) */
            if (l == 0)
            {
                write_vertex(i + pnumw);
                write_vertex(i);
                write_vertex(j);
            }
        }

        if (out > 0)
        {
            MikuPan_RenderScreenCopyTriangles3DSTQ(
                (sceGsTex0 *)&tex0,
                &render_buffer[0][0],
                out,
                MIKUPAN_DEPTH_LEQUAL, ghost);
        }
        #undef PARTS_DEFORM_MAX_TRI_VERTS
    }
}

u_char SubPartsDeform1(EFFECT_CONT *ec, u_char num, int page, int sbj, float sclx, float scly, float vol, int fl, float spd, float rate, float trate)
{
    #include "data/alpha1.h" // u_char alpha1[289];
    #include "data/alpha2.h" // u_char alpha2[289];
    EFFINFO2 *pefi;
    u_char ret_num;
    int i;
    int j;
    int k;
    int n;
    int vnumw;
    int vnumh;
    int pnumw;
    int pnumh;
    int wix;
    int wiy;
    float l;
    float lw;
    float fw;
    float cntw;
    float cnth;
    float rad;
    float ss;
    float cc;
    float fx;
    float fy;
    float fz;
    float rot_x;
    float rot_y;
    float f1;
    float f2;
    float f3;
    float f4;
    float xx;
    float yy;
    u_int clpx2;
    u_int clpy2;
    u_int clpz2;
    sceVu0FVECTOR stqparam[3];
    u_long tex0;
    sceVu0FVECTOR stq[289];
    sceVu0FVECTOR vt[289];
    float src_uv[289][2];
    sceVu0IVECTOR ivec;
    sceVu0FVECTOR vpos;
    sceVu0FVECTOR pos = { 25000.0f, -800.0f, 6500.0f, 1.0f };
    sceVu0FVECTOR fzero = { 0.0f, 0.0f, 0.0f, 1.0f };
    sceVu0FMATRIX slm;
    sceVu0FMATRIX wlm;
    float add;
    float wfw;
    float wfh;
    float ml;
    float aprate;
    float r;
    static float r2 = 0.0f;
    static float renz = 1.0f;
    static int passflg[10] = {0};
    static float passcnt[10] = {0};
    float sclx2;
    float scly2;

    sclx2 = sclx * 2;
    scly2 = scly * 2;

    vnumw = 17;
    vnumh = 17;
    pnumw = 16;
    clpz2 = 0x0fffffff;
    pnumh = 16;

    clpx2 = 0xfd00;
    clpy2 = 0xfd00;

    ml = 0.0f;
    add = 6.0f;

    cntw = ((pnumw / 2) % vnumw) * sclx2;
    cnth = ((pnumh / 2) % vnumw) * scly2;

    if (num == 0xff)
    {
        num = 0;

        i = 0;
        j = 0;
        ret_num = 0xff;

        while (i < 8 && j == 0)
        {

            if (efi[i].use == 0)
            {
                efi[i].use = 1;
                pefi = &efi[i];
                ret_num = i;
                j = 1;
            }

            i++;
        }

        if (ret_num == 0xff)
        {
            return 0xff;
        }

        r2 = 0;

        switch (sbj)
        {
        case 0:
        break;
        case 4:
        case 5:
            for (i = 0; i < vnumw*vnumh; i++)
            {
                wix = i % vnumw;
                wiy = i / vnumw;

                wfw = (float)wix * sclx2 - cntw;
                wfh = (float)wiy * scly2 - cnth;

                lw = SgSqrtf(wfw * wfw + wfh * wfh);

                if (i == 0)
                {
                    ml = lw;
                }

                l = (ml - lw);

                pefi->ep[i].lng = (l * l) * 0.006f * rate;
            }
        break;
        }
    }
    else
    {
        pefi = &efi[num];
        ret_num = num;
    }

    pefi->pass = 1;

    Get2PosRot(camera.p, camera.i, &rot_x, &rot_y);

    Vu0CopyVector(vpos, ec->pnt[0]);

    fx = (vpos[0] - camera.p[0]) * (vpos[0] - camera.p[0]);
    fy = (vpos[1] - camera.p[1]) * (vpos[1] - camera.p[1]);
    fz = (vpos[2] - camera.p[2]) * (vpos[2] - camera.p[2]);

    l = SgSqrtf(fx + fy + fz);

    if (l > 200.0f)
    {
        aprate = vol;
    }
    else
    {
        if (l < 100.0f) aprate = 0.0f;
        else aprate = ((l - 100.0f) * vol) / 100.0f;
    }

    sceVu0UnitMatrix(wlm);

    wlm[0][0] = wlm[1][1] = wlm[2][2] = 25.0f;

    sceVu0RotMatrixY(wlm, wlm, rot_y);
    sceVu0TransMatrix(wlm, wlm, vpos);
    sceVu0MulMatrix(slm, SgWSMtx, wlm);
    sceVu0RotTransPers(ivec, slm, fzero, 0);

    n = 0;

    if ((ivec[0] >= 0 && ivec[0] < 0x300) || ivec[0] > clpx2)
    {
        n = 1;
    }

    if ((ivec[1] >= 0 && ivec[1] < 0x300) || ivec[1] > clpy2)
    {
        n = 1;
    }

    if (ivec[2] == 0 || ivec[2] > clpz2)
    {
        n = 1;
    }

    if (n != 0)
    {
        return (u_char)ret_num;
    }

    if (page == 0)
    {
        LocalCopyLtoLDraw((sys_wrk.count & 1) * 0x8c0, 0x1a40);
        tex0 = SCE_GS_SET_TEX0_1(0x1a40, 10, SCE_GS_PSMCT32, 10, 8, 0, SCE_GS_MODULATE, 0, SCE_GS_PSMCT32, 0, 0, 1);
    }
    else
    {
        if (eff_blur_off == 0)
        {
            tex0 = SCE_GS_SET_TEX0_1((sys_wrk.count + 1 & 1) * 0x8c0, 10, SCE_GS_PSMCT32, 10, 8, 0, SCE_GS_MODULATE, 0, SCE_GS_PSMCT32, 0, 0, 1);
        }
        else
        {
            LocalCopyLtoLDraw((sys_wrk.count & 1) * 0x8c0, 0x1a40);
            tex0 = SCE_GS_SET_TEX0_1(0x1a40, 10, SCE_GS_PSMCT32, 10, 8, 0, SCE_GS_MODULATE, 0, SCE_GS_PSMCT32, 0, 0, 1);
        }
    }

    f3 = sclx2 * 8.0f;
    f4 = scly2 * 8.0f;

    stqparam[0][0] = 1726.5f;
    stqparam[0][1] = 1936.0f - GetYOffsetf();
    stqparam[0][2] = trate;

    stqparam[1][0] = 0;
    stqparam[1][1] = 639.0f;
    stqparam[1][2] = 0;
    stqparam[1][3] = 223.0f;

    stqparam[2][0] = 1.0f / 1024.0f;
    stqparam[2][1] = 1.0f / 256.0f;
    stqparam[2][2] = 1.0;
    stqparam[2][3] = 1.0f / 16.0f;

    dummy1(slm);
    dummy2(stqparam);

    k = 0;

    yy = -f4;

    for (j = 0; j < vnumh; j++)
    {
        xx = -f3;

        for (i = 0; i < vnumw; i++)
        {
            vt[k][0] = xx;
            vt[k][1] = yy;
            vt[k][2] = 0.0f;
            vt[k][3] = 1.0f;

            xx += sclx2;
            k++;
        }
        yy += scly2;
    }

    for (i = 0; i < vnumh*vnumw; i++)
    {
        Vu0Func0000(stq[i], vt[i]);
    }

    CalcPartsDeformSourceUV(src_uv, vnumh * vnumw, vt, wlm, trate);

    if (ec->dat.uc8[1] & 1)
    {
        n = passflg[sbj] != sys_wrk.count;
        r = passcnt[sbj];
    }
    else
    {
        n = 1;
        r = ec->fw[0];
    }

    switch(sbj)
    {
    case 0:
    return ret_num;
    case 1: {
        float vtrate = rate * 0.8f;

        add = spd * 2;

        for (i = 0; i < vnumw*vnumh; i++)
        {
            vt[i][1] += SgSinfd(r + (float)((int)(i / vnumw) * 30)) * vtrate;
        }

        if (stop_effects == 0 && n != 0)
        {
            r += add;
            r = 360.0f < r ? r - 360.0f : r;
        }
    } break;
    case 2: {
        float vtrate;

        add = spd * 4.0f;
        vtrate = rate * 3.0f;

        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            wfw = (float)wix * sclx2 - cntw;
            wfh = (float)wiy * scly2 - cnth;

            lw = SgSqrtf(wfw * wfw + wfh * wfh);

            if (i == 0)
            {
                ml = lw;
            }

            l = (lw * 30.0f);

            vt[i][2] = SgSinfd(r + l) * (1.0f - lw / ml) * vtrate;
        }

        if (stop_effects == 0 && n != 0)
        {
            r = r - add;
            r = r < -360.0f ? r + 360.0f : r;
        }
    } break;
    case 3: {
        float rr = SgSinfd(r) * 60.0f;

        add = spd * 0.2f;

        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            wfw = (float)wix * sclx2 - cntw;
            wfh = (float)wiy * scly2 - cnth;

            lw = SgSqrtf(wfw * wfw + wfh * wfh);

            if (i == 0)
            {
                ml = lw;
            }

            l = (lw * 10.0f);

            ss = SgSinfd(rr * l) * (1.0f - lw / ml) * rate;

            vt[i][2] = ss;
        }

        if (stop_effects == 0 && n != 0)
        {
            r += add;
            r = 360.0f < r ? r - 360.0f : r;
        }
    } break;
    case 4: {
        float rr = SgSinfd(r) * 60.0f;

        add = spd * 2.0f;

        f1 = sclx2 * 8.0f;
        f2 = scly2 * 8.0f;

        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            f3 = (float)wix * sclx2;
            f4 = (float)wiy * scly2;

            wfw = f3 - cntw;
            wfh = f4 - cnth;

            l = pefi->ep[i].lng;

            if (wix != 0 && wix != pnumw && wiy != 0 && wiy != pnumh)
            {
                rad = ((rr * l) * PI) / 180.0f;

                ss = SgSinf(rad);
                cc = SgCosf(rad);

                vt[i][0] = (wfw * cc - wfh * ss + cntw) - f1;
                vt[i][1] = (wfw * ss + wfh * cc + cnth) - f2;
            }
            else
            {
                vt[i][0] = f3 - f1;
                vt[i][1] = f4 - f2;
            }
        }

        if (stop_effects == 0 && n != 0)
        {
            r += add;
            r = 180.0f < r ? r - 360.0f: r;
        }
    } break;
    case 5: {
        float rr = SgSinfd(r) * 60.0f;

        add = spd * 2.0f;

        f1 = sclx2 * 8.0f;
        f2 = scly2 * 8.0f;

        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            f3 = (float)wix * sclx2;
            f4 = (float)wiy * scly2;

            wfw = f3 - cntw;
            wfh = f4 - cnth;

            l = pefi->ep[i].lng;

            if (wix != 0 && wix != pnumw && wiy != 0 && wiy != pnumh)
            {
                rad = ((rr * l) * PI) / 180.0f;

                ss = SgSinf(rad);
                cc = SgCosf(rad);

                vt[i][0] = (wfw * cc - wfh * ss + cntw) - f1;
                vt[i][1] = (wfw * ss + wfh * cc + cnth) - f2;
            }
            else
            {
                vt[i][0] = f3 - f1;
                vt[i][1] = f4 - f2;
            }
        }

        if (stop_effects == 0 && n != 0)
        {
            r += add;
            r = 180.0f < r ? r - 360.0f: r;
        }
    } break;
    case 6:
        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            f1 = (float)wix * sclx2;
            f4 = (float)wiy * scly2;

            wfw = f1 - cntw;
            wfh = f4 - cnth;

            lw = SgSqrtf((wfw * wfw) + (wfh * wfh));

            if (i == 0)
            {
                ml = lw;
            }

            fw = SgCosfd(r) * renz;

            vt[i][0] = ((((1.0f - (lw / ml)) * fw) * wfw) + f1) - (sclx2 * 8.0f);
            vt[i][1] = ((((1.0f - (lw / ml)) * fw) * wfh) + f4) - (scly2 * 8.0f);
        }

        fw = SgCosf((r * PI) / 180.0f) * renz;

        if (stop_effects == 0 && n != 0)
        {
            r += add;
            r = 360.0f < r ? r - 360.0f : r;
        }



        if (SgCosfd(r) * fw < 0.0f)
        {
            if (renz <= 0.02f)
            {
                renz = 0.0f;
            }
            else
            {
                renz *= 0.8f;
            }
        }
    break;
    case 7:
        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            wfw = (wix * sclx2) - cntw;
            wfh = (wiy * scly2) - cnth;

            lw = SgSqrtf(wfw * wfw + wfh * wfh);

            if (i == 0)
            {
                ml = lw;
            }

            vt[i][0] = ((((1.0f - (lw / ml)) * wfw) * renz) + cntw) - (sclx2 * 8.0f);
            vt[i][1] = ((((1.0f - (lw / ml)) * wfh) * renz) + cnth) - (scly2 * 8.0f);
        }
    break;
    case 8:
        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            wfw = (wix * sclx2) - cntw;
            wfh = (wiy * scly2) - cnth;

            lw = SgSqrtf(wfw * wfw + wfh * wfh);

            if (i == 0)
            {
                ml = lw;
            }

            vt[i][0] = (((1.0f - ((lw / ml) * renz)) * wfw) + cntw) - (sclx2 * 8.0f);
            vt[i][1] = (((1.0f - ((lw / ml) * renz)) * wfh) + cnth) - (scly2 * 8.0f);
        }
    break;
    }

    passflg[sbj] = (u_int)sys_wrk.count;

    if (ec->dat.uc8[1] & 1)
    {
        passcnt[sbj] = r;
    }
    else
    {
        ec->fw[0] = r;
    }

    Reserve2DPacket(0x1000);

    MakePartsDeformPacket(pnumw, pnumh, vt, wlm, stq, src_uv,
                          page != 0 ? alpha2 : alpha1, aprate, tex0, ec);

    return ret_num;
}

u_char SubPartsDeform2(EFFECT_CONT *ec, u_char num, int page, int sbj, float sclx, float scly, float vol, int fl, float spd, float rate, float trate)
{
    #include "data/alpha.h" // u_char alpha[289];
    EFFPOS *pefp;
    EFFINFO2 *pefi;
    static EFFINFO2 pefi_once[3];
    u_char retnum = 0;
    int i;
    int j;
    int k;
    int n;
    int vnumw;
    int vnumh;
    int pnumw;
    int pnumh;
    int wix;
    int wiy;
    float l;
    float lw;
    float cntw;
    float cnth;
    float fx;
    float fy;
    float fz;
    float rot_x;
    float rot_y;
    float pr11;
    float pr12;
    float pr21;
    float pr22;
    float comp;
    float wfw;
    float wfh;
    float add;
    float ml;
    float aprate;
    float xx;
    float yy;
    u_int clpx2;
    u_int clpy2;
    u_int clpz2;
    sceVu0FVECTOR stqparam[3];
    sceVu0FVECTOR stq[289];
    sceVu0FVECTOR vt[289];
    float src_uv[289][2];
    sceVu0IVECTOR ivec;
    sceVu0FVECTOR vpos;
    sceVu0FVECTOR pos = { 25000.0f, -800.0f, 6500.0f, 1.0f };
    sceVu0FVECTOR fzero = { 0.0f, 0.0f, 0.0f, 1.0f };
    sceVu0FMATRIX slm;
    sceVu0FMATRIX wlm;
    float sclx2;
    float scly2;
    u_long tex0;

    tex0 = SCE_GS_SET_TEX0_1(0x1a40, 10, SCE_GS_PSMCT32, 10, 8, 0, SCE_GS_MODULATE, 0, SCE_GS_PSMCT32, 0, 0, 1);

    sclx2 = sclx * 2;
    scly2 = scly * 2;

    vnumw = 17;
    vnumh = 17;
    pnumw = 16;
    pnumh = 16;

    ml = 0;

    pr11 = 1.0f;
    pr12 = -0.3f;
    pr21 = 0.4f;
    pr22 = 0.2f;

    cntw = ((pnumw / 2) % vnumw) * sclx2;
    cnth = ((pnumh / 2) % vnumw) * scly2;

    clpx2 = 0xfd00;
    clpy2 = 0xfd00;
    clpz2 = 0x0fffffff;

    if (init_pdef2 != 0)
    {
        for (j = 0; j < 3; j++)
        {
            pefi = &pefi_once[j];

            pefi->r = 0.0f;

            switch (j)
            {
            case 0:
                for (i = 0; i < vnumw*vnumh; i++)
                {
                    pefi->ep[i].r = vu0Rand() * 360.0f;
                    pefi->ep[i].h = vu0Rand() * 0.4f;
                    pefi->ep[i].add = vu0Rand() * 1.5f;
                }
            break;
            case 1:
                for (i = 0; i < vnumw*vnumh; i++)
                {
                    wix = i % vnumw;
                    wiy = i / vnumw;

                    wfw = wix * sclx2 - cntw;
                    wfh = wiy * scly2 - cnth;

                    lw = SgSqrtf(wfw * wfw + wfh * wfh);

                    if (i == 0)
                    {
                        ml = lw;
                    }

                    pefi->ep[i].lng = lw * 150.0f;
                    pefi->ep[i].r = vu0Rand() * 360.0f;
                    pefi->ep[i].h = vu0Rand() * 4.0f;
                    pefi->ep[i].add = vu0Rand() * 3.0f;
                }
            break;
            case 2:
                for (i = 0; i < vnumw*vnumh; i++)
                {
                    wix = i % vnumw;
                    wiy = i / vnumw;

                    if (wix == 0)
                    {
                        pefi->ep[i].h = pr11 * vu0Rand() + pr12;
                    }
                    else
                    {
                        pefi->ep[i].h = (pefi->ep[i-1].h + pr21 * vu0Rand()) - pr22;
                    }

                    if (wiy == 0)
                    {
                        pefi->ep[i].r = pr11 * vu0Rand() + pr12;
                    }
                    else
                    {
                        pefi->ep[i].r = (pefi->ep[i-vnumh].r + pr21 * vu0Rand()) - pr22;
                    }
                }
            break;
            }
        }

        init_pdef2 = 0;
    }

    if (ec->dat.uc8[1] & 1)
    {
        pefi = &pefi_once[sbj-1];
    }
    else
    {
        if (num == 0xff)
        {
            i = 0;
            j = 0;

            retnum = 0xff;

            while (i < 8 && j== 0)
            {
                if (efi[i].use == 0)
                {
                    efi[i].use = 1;
                    pefi = &efi[i];
                    retnum = i;
                    j = 1;
                }

                i++;
            }

            if (retnum == 0xff)
            {
                return 0xff;
            }

            pefi->r = 0.0f;

            switch (sbj)
            {
            case 0:
            break;
            case 1:
                for (i = 0; i < vnumw*vnumh; i++)
                {
                    pefi->ep[i].r = vu0Rand() * 360.0f;
                    pefi->ep[i].h = vu0Rand() * 0.4f + 0.1f;
                    pefi->ep[i].add = vu0Rand() * 1.5f * spd + spd;
                }
            break;
            case 2:
                for (i = 0; i < vnumw*vnumh; i++)
                {
                    wix = i % vnumw;
                    wiy = i / vnumw;

                    wfw = wix * sclx2 - cntw;
                    wfh = wiy * scly2 - cnth;

                    lw = SgSqrtf(wfw * wfw + wfh * wfh);

                    if (i == 0)
                    {
                        ml = lw;
                    }

                    pefi->ep[i].lng = lw * 150.0f;
                    pefi->ep[i].r = vu0Rand() * 360.0f;
                    pefi->ep[i].h = vu0Rand() * 4.0f + 1.0f;
                    pefi->ep[i].add = (vu0Rand() * 3.0f + 2.0f) * spd;
                }
            break;
            case 3:
                for (i = 0; i < vnumw*vnumh; i++)
                {
                    wix = i % vnumw;
                    wiy = i / vnumw;

                    if (wix == 0)
                    {
                        pefi->ep[i].h = pr11 * vu0Rand() + pr12;
                    }
                    else
                    {
                        pefi->ep[i].h = (pefi->ep[i-1].h + pr21 * vu0Rand()) - pr22;
                    }

                    if (wiy == 0)
                    {
                        pefi->ep[i].r = pr11 * vu0Rand() + pr12;
                    }
                    else
                    {
                        pefi->ep[i].r = (pefi->ep[i-vnumw].r + pr21 * vu0Rand()) - pr22;
                    }
                }
            break;
            }
        }
        else
        {
            pefi = &efi[num];
            retnum = num;
        }

        pefi->pass = 1;
    }

    Get2PosRot(camera.p, camera.i, &rot_x, &rot_y);
    Vu0CopyVector(vpos, ec->pnt[0]);

    fx = (vpos[0] - camera.p[0]) * (vpos[0] - camera.p[0]);
    fy = (vpos[1] - camera.p[1]) * (vpos[1] - camera.p[1]);
    fz = (vpos[2] - camera.p[2]) * (vpos[2] - camera.p[2]);

    l = SgSqrtf(fx + fy + fz);

    if (750.0f < l)
    {
        comp = l / 1300.0f;
    }
    else
    {
        comp = 0.57692307f;
    }

    aprate = l > 200.0f ? vol : (l < 100.0f ? 0 : ((l - 100.0f) * vol) / 100.0f);

    sceVu0UnitMatrix(wlm);

    wlm[0][0] = wlm[1][1] = wlm[2][2] = 25.0f;

    sceVu0RotMatrixY(wlm, wlm, rot_y);
    sceVu0TransMatrix(wlm, wlm, vpos);
    sceVu0MulMatrix(slm, SgWSMtx, wlm);
    sceVu0RotTransPers(ivec, slm, fzero, 0);

    n = 0;

    if ((ivec[0] >= 0 && ivec[0] < 0x300) || ivec[0] > clpx2)
    {
        n = 1;
    }

    if ((ivec[1] >= 0 && ivec[1] < 0x300) || ivec[1] > clpy2)
    {
        n = 1;
    }

    if (ivec[2] == 0 || ivec[2] > clpz2)
    {
        n = 1;
    }

    if (n)
    {
        return retnum;
    }

    LocalCopyLtoLDraw((sys_wrk.count & 1) * 0x8c0, 0x1a40);

    stqparam[0][0] = 1726.5f;
    stqparam[0][1] = 1936.0f - GetYOffsetf();
    stqparam[0][2] = 1.0f;

    stqparam[1][0] = 0;
    stqparam[1][1] = 639.0f;
    stqparam[1][2] = 0;
    stqparam[1][3] = 223.0f;

    stqparam[2][0] = 1.0f / 1024.0f;
    stqparam[2][1] = 1.0f / 256.0f;
    stqparam[2][2] = 1.0f;
    stqparam[2][3] = 1.0f / 16.0f;

    dummy1(slm);
    dummy2(stqparam);

    k = 0;

    yy = scly2 * -8.0f;
    for (j = 0; j < vnumh; j++)
    {
        xx = sclx2 * -8.0f;
        for (i = 0; i < vnumw; i++)
        {
            vt[k][0] = xx;
            vt[k][1] = yy;
            vt[k][2] = 0.0f;
            vt[k][3] = 1.0f;

            Vu0Func0000(stq[k], vt[k]);

            xx += sclx2;
            k++;
        }
        yy += scly2;
    }

    CalcPartsDeformSourceUV(src_uv, vnumh * vnumw, vt, wlm, stqparam[0][2]);

    switch (sbj)
    {
    case 0:
        return retnum;
    break;
    case 1:
        for (i = 0; i < vnumw*vnumh; i++)
        {
            pefp = &pefi->ep[i];

            wix = i % vnumw;
            wiy = i / vnumw;

            // if (wix != 0 && wix != pnumw && wiy != 0 && wiy != pnumh)
            // if (wix != 0 && wix != 0x10 && wiy != 0 && wiy != 0x10)
            if (wix != 0 && wix != vnumw-1 && wiy != 0 && wiy != vnumw-1)
            {
                l = SgSinf(((pefp->r + wiy * 50.0f) * PI) / 180.0f);
                l = l * pefp->h * comp * rate;
                vt[i][0] += l;

                l = SgSinf(((pefp->r + wix * 50.0f) * PI) / 180.0f);
                l = l * pefp->h * comp * rate;
                vt[i][1] += l;

                if (stop_effects == 0)
                {
                    if (vt[i][0] >= 0.0f && pefp->ox < 0.0f)
                    {
                        pefp->h = vu0Rand() * 0.4f + 0.1f;
                        pefp->add = vu0Rand() * 1.5f * spd + spd;
                    }
                }
            }

            if (stop_effects == 0)
            {
                pefp->r = pefp->r - pefp->add < -360.0f ? (pefp->r + 360.0f) - pefp->add : pefp->r - pefp->add;
                pefp->ox = vt[i][0];
            }
        }
    break;
    case 2:
        for (i = 0; i < vnumw*vnumh; i++)
        {
            wix = i % vnumw;
            wiy = i / vnumw;

            pefp = &pefi->ep[i];

            l = pefi->ep[i].lng;

            if (i == 0)
            {
                ml = l;
            }

            // if (wix != 0 && wix != pnumw && wiy != 0 && wiy != pnumh)
            // if (wix != 0 && wix != 0x10 && wiy != 0 && wiy != 0x10)
            if (wix != 0 && wix != vnumw-1 && wiy != 0 && wiy != vnumw-1)
            {
                vt[i][2] = SgSinf(((pefp->r + l) * PI) / 180.0f) * (1.0f - l / ml) * pefp->h * comp * rate;

                if (stop_effects == 0)
                {
                    if (vt[i][2] >= 0.0f && pefp->ox < 0.0f)
                    {
                        pefp->h = vu0Rand() * 4.0f + 1.0f;
                        pefp->add = (vu0Rand() * 3.0f + 2.0f) * spd;
                    }
                }
            }

            if (stop_effects == 0)
            {
                pefp->r = pefp->r - pefp->add < -360.0f ? (pefp->r + 360.0f) - pefp->add : pefp->r - pefp->add;
                pefp->ox = vt[i][2];
            }
        }
    break;
    case 3:
        add = spd * 2.0f;
        if (stop_effects == 0)
        {
            float vtrate = comp * rate;

            for (i = 0; i < vnumw*vnumh; i++)
            {
                wix = i % vnumw;
                wiy = i / vnumw;

                pefp = &pefi->ep[i];

                pefp->x = SgSinfd(pefi->r + wiy * 32.0f) * pefp->r * vtrate;
                pefp->y = SgSinfd(pefi->r + wix * 32.0f) * pefp->h * vtrate;

                if (pefp->y >= 0 && pefp->oy < 0.0f)
                {
                    if (wix != 0)
                    {
                        pefp->h = (pefi->ep[i-1].h + pr21 * vu0Rand()) - pr22;
                    }
                    else
                    {
                        pefp->h = pr11 * vu0Rand() + pr12;
                    }
                }

                if (pefp->x >= 0 && pefp->ox < 0.0f)
                {
                    if (wiy != 0)
                    {
                        pefp->r = (pefi->ep[i-vnumh].r + pr21 * vu0Rand()) - pr22;
                    }
                    else
                    {
                        pefp->r = pr11 * vu0Rand() + pr12;
                    }
                }

                pefp->ox = pefp->x;
                pefp->oy = pefp->y;

                vt[i][0] += pefp->x;
                vt[i][1] += pefp->y;
            }

            pefi->r += add;
            if (360.0f < pefi->r)
            {
                pefi->r = pefi->r - 360.0f;
            }
        }
        else
        {
            for (i = 0; i < vnumw*vnumh; i++)
            {
                pefp = &pefi->ep[i];
                vt[i][0] += pefp->x;
                vt[i][1] += pefp->y;
            }
        }
    break;
    }

    Reserve2DPacket(0x1000);
    MakePartsDeformPacket(pnumw, pnumh, vt, wlm, stq, src_uv, alpha, aprate, tex0, ec);

    return retnum;
}

int GetCornHitCheck(float *bpos, float power)
{
    float rrate;
    float lrate;

    return GetCornHitCheck2(bpos, power, &rrate, &lrate);
}

int GetCornHitCheck2(float *bpos, float power, float *rrate, float *lrate)
{
    sceVu0FMATRIX wlm1;
    sceVu0FMATRIX wlm2;
    sceVu0FVECTOR wpos;
    float rot_x;
    float rot_y;
    float lp;
    float lc;
    float ang;

    ang = 40.0f;

    rot_x = plyr_wrk.spot_rot[0] + plyr_wrk.move_box.rot[0];
    rot_y = plyr_wrk.spot_rot[1] + plyr_wrk.move_box.rot[1];

    while (rot_x < -PI) rot_x += PI2;
    while (PI <= rot_x) rot_x -= PI2;

    while (rot_y < -PI) rot_y += PI2;
    while (PI <= rot_y) rot_y -= PI2;

    sceVu0UnitMatrix(wlm1);
    sceVu0RotMatrixX(wlm1, wlm1, rot_x);
    sceVu0RotMatrixY(wlm1, wlm1, rot_y);
    sceVu0TransMatrix(wlm1, wlm1, plyr_wrk.spot_pos);
    sceVu0InversMatrix(wlm2, wlm1);
    sceVu0ApplyMatrix(wpos, wlm2, bpos);

    lc = wpos[2] * tanf((PI * ang) / 180.0f);
    lp = SgSqrtf(wpos[0] * wpos[0] + wpos[1] * wpos[1]);

    *rrate = lp / lc;
    *lrate = wpos[2] / power;

    if (wpos[2] > 0.0f && wpos[2] < power && lp < lc)
    {
        return 1;
    }

    return 0;
}

static void DrawStarRay(const float *center, float strength, int ray_count, float angle)
{
    constexpr float ray_vertices[4][3] = {
        {0.0f, 4.0f, 0.0f},
        {0.0f, 0.0f, 28.0f},
        {-100.0f, 0.0f, 0.0f},
        {0.0f, -4.0f, 0.0f},
    };
    constexpr int triangle_indices[] = {0, 1, 2, 2, 1, 3};
    const float red = MikuPan_ConvertColorFloat(monochrome_mode ? 0xda : 0xff);
    const float green = MikuPan_ConvertColorFloat(monochrome_mode ? 0xda : 0xc0);
    const float blue = MikuPan_ConvertColorFloat(monochrome_mode ? 0xda : 0xd0);
    const float window_width = static_cast<float>(MikuPan_GetWindowWidth());
    const float window_height = static_cast<float>(MikuPan_GetWindowHeight());
    const float angle_step = 360.0f / static_cast<float>(ray_count);
    const float peak_alpha = static_cast<u_char>(ray_vertices[1][2] * strength) / 128.0f;
    if (peak_alpha == 0.0f)
        return;

    for (int ray = 0; ray < ray_count; ++ray)
    {
        const float sine = SgSinfd(angle + ray * angle_step);
        const float cosine = SgCosfd(angle + ray * angle_step);
        float positions[4][2];
        for (int corner = 0; corner < 4; ++corner)
        {
            const float *point = ray_vertices[corner];
            const float x = center[0] + point[0] * sine - point[1] * cosine;
            // The original NTSC-J star spans 100 pixels in frame coordinates.
            const float y = center[1] + (point[0] * cosine + point[1] * sine) * 0.5f;
            MikuPan_ConvertPs2GSCoordToNDC(
                positions[corner], window_width, window_height,
                std::trunc(x * 16.0f) / 16.0f, std::trunc(y * 16.0f) / 16.0f);
        }

        float triangles[6][8];
        for (int vertex = 0; vertex < 6; ++vertex)
        {
            const int corner = triangle_indices[vertex];
            float *out = triangles[vertex];
            out[0] = red;
            out[1] = green;
            out[2] = blue;
            out[3] = corner == 1 ? peak_alpha : 0.0f;
            out[4] = positions[corner][0];
            out[5] = positions[corner][1];
            out[6] = center[2];
            out[7] = 1.0f;
        }
        MikuPan_RenderUntexturedTriangles3D(
            &triangles[0][0], 6, MIKUPAN_DEPTH_LEQUAL, MIKUPAN_GPU_BLEND_NORMAL);
    }
}

void SetRenzFlare(EFFECT_CONT *ec)
{
    static float flicker = 0.0f;
    sceVu0FVECTOR tpos;
    sceVu0FVECTOR vpos;
    sceVu0FVECTOR trot;
    #include "data/efrenz.h" // EFRENZ efrenz[9];

    Vu0CopyVector(tpos, ec->pnt[0]);
    Vu0CopyVector(trot, ec->pnt[1]);
    const int ray_count = ec->dat.uc8[2];
    const bool player_light = ec->pnt[0] == plyr_wrk.spot_pos;
    if (ec->dat.uc8[1] & 1)
        ResetEffects(ec);

    auto& view = nowcamera ? *nowcamera : camera;
    tpos[3] = 1.0f;
    sceVu0FVECTOR clip;
    sceVu0ApplyMatrix(
        clip, *reinterpret_cast<sceVu0FMATRIX *>(MikuPan_GetWorldClipView()), tpos);
    if (!(clip[3] > 0.00001f) || !MikuPan_IsFiniteFloat(clip[3]))
        return;

    const float ndc_x = clip[0] / clip[3];
    const float ndc_y = clip[1] / clip[3];
    const float ndc_z = clip[2] / clip[3];
    if (!MikuPan_IsFiniteFloat(ndc_x) || !MikuPan_IsFiniteFloat(ndc_y) ||
        !(ndc_z >= -1.0f && ndc_z <= 1.0f))
        return;

    float camera_pitch;
    float camera_yaw;
    Get2PosRot(view.i, view.p, &camera_pitch, &camera_yaw);
    if (!MikuPan_IsFiniteFloat(camera_pitch) || !MikuPan_IsFiniteFloat(camera_yaw) ||
        !MikuPan_IsFiniteFloat(trot[0]) || !MikuPan_IsFiniteFloat(trot[1]))
        return;

    const float player_pitch = std::remainder(trot[0], PI2) * (180.0f / PI);
    const float player_yaw = std::remainder(trot[1], PI2) * (180.0f / PI);
    const float pitch_delta = std::trunc(std::fabs(std::remainder(
        player_pitch - (camera_pitch * 180.0f) / PI + 180.0f, 360.0f)));
    const float yaw_delta = std::trunc(std::fabs(std::remainder(
        player_yaw - (camera_yaw * 180.0f) / PI, 360.0f)));
    float half_width, half_height;
    MikuPan_GetFullScreenHalfExtent(&half_width, &half_height);
    const float mx = ndc_x * half_width;
    const float my = -ndc_y * half_height * 0.5f;
    vpos[2] = ndc_z;
    if ((plyr_wrk.sta & 1) == 0)
    {
        // The PS2 compared the lamp to 31/32 of reversed depth at this pixel.
        // Move its query along the view ray to keep that tolerance at the lens.
        const float depth_scale = 31.0f / (32.0f - clip[3] / view.farz);
        sceVu0FVECTOR query_pos = {
            view.p[0] + (tpos[0] - view.p[0]) * depth_scale,
            view.p[1] + (tpos[1] - view.p[1]) * depth_scale,
            view.p[2] + (tpos[2] - view.p[2]) * depth_scale, 1.0f,
        };
        const int visible = MikuPan_GPUDepthQueryPointVisibleWorldScreenQueued(
            MIKUPAN_POINT_DEPTH_KEY_LENS_FLARE, player_light ? 0 : 1, 0, query_pos,
            mx + PS2_CENTER_X, my + PS2_CENTER_Y * 0.5f);
        if (visible <= 0)
            return;
        vpos[2] = MikuPan_ConvertGsDepthToNDC(2.683945e+08f);
    }

    if (stop_effects == 0)
    {
        flicker = vu0Rand() / 100.0f + 0.25f;
    }
    if (pitch_delta >= 60 || yaw_delta >= 60)
        return;

    const float strength = ((60.0f - pitch_delta) / 60.0f) *
                           ((60.0f - yaw_delta) / 60.0f) * flicker;
    if (strength <= 0.0f)
        return;

    const float ray_angle = (SgAtan2f(mx, my) * 180.0f) / PI + 45.0f;
    vpos[3] = 1.0f;
    for (int i = 0; i < 9; ++i)
    {
        const auto &flare = efrenz[i];
        vpos[0] = 2048.0f + mx * (1.0f + flare.lscl);
        vpos[1] = 2048.0f + my * (1.0f + flare.lscl);
        if (i == 3)
        {
            SetEffSQTex(0x16, vpos, 80.0f, 80.0f, 0xff, 0x80, 0x80,
                        static_cast<u_char>(strength * 16.0f));
            if (ray_count != 0)
                DrawStarRay(vpos, strength, ray_count, -ray_angle);
            SetEffSQTex(0x16, vpos, 24.0f, 24.0f, 0xff, 0xc0, 0xd0,
                        static_cast<u_char>(strength * 32.0f));
            SetEffSQTex(0x16, vpos, 12.0f, 12.0f, 0xff, 0xc0, 0xd0,
                        static_cast<u_char>(strength * 48.0f));
        }

        SetEffSQTex(flare.type, vpos, flare.tscl * 10.0f, flare.tscl * 10.0f,
                    flare.rgba[0], flare.rgba[1], flare.rgba[2],
                    static_cast<u_char>(flare.rgba[3] * strength));
    }
}

void SetNegaCircle(EFFECT_CONT *ec)
{
    int i;
    int n;
    int bak;
    int r;
    int g;
    int b;
    u_int alp;
    u_int z;
    float f;
    float add;
    float bx;
    float by;
    float rad;
    sceVu0FVECTOR ncf[37];
    sceVu0IVECTOR nci[37];
    sceVu0IVECTOR bipos;

    bx = ec->dat.fl32[1];
    by = ec->dat.fl32[2];
    rad = ec->dat.fl32[3];
    alp = ec->dat.uc8[3];

    r = ec->in;
    g = ec->keep;
    b = ec->out;
    z = 0xfffefff;

    add = 10.0f;

    n = 0;

    for (f = 0.0; f < 360.0f; f += add)
    {
        ncf[n][0] = rad * SgCosf((f * PI) / 180.0f);
        ncf[n][1] = rad * SgSinf((f * PI) / 180.0f);
        ncf[n][2] = 0.0f;
        ncf[n][3] = 1.0f;

        n++;
    }

    Vu0CopyVector(ncf[n], ncf[0]);

    n++;

    bipos[0] = (u_int)((bx + 2048.0f) * 16.0f);
    bipos[1] = (u_int)((by * 0.5f + 2048.0f) * 16.0f);

    for (i = 0; i < n; i++)
    {
        nci[i][0] = (u_int)((ncf[i][0] + bx + 2048.0f) * 16.0f);
        nci[i][1] = (u_int)(((ncf[i][1] + by) * 0.5f + 2048.0f) * 16.0f);
    }

    Reserve2DPacket(0x1000);

    bak = ndpkt;

    pbuf[ndpkt++].ul128 = u_long128_from_u64(0);

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(3, SCE_GS_TRUE, SCE_GS_FALSE, 0, SCE_GIF_PACKED, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GIF_PACKED_AD;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ALPHA_1(SCE_GS_ALPHA_CS, SCE_GS_ALPHA_CD, SCE_GS_ALPHA_AS, SCE_GS_ALPHA_ZERO, 0);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ALPHA_1;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_TEST_1(1, SCE_GS_ALPHA_GREATER, 0, SCE_GS_AFAIL_KEEP, 0, 0, 1, SCE_GS_DEPTH_GEQUAL);
    pbuf[ndpkt++].ul64[1] = SCE_GS_TEST_1;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_ZBUF_1(0x8c, SCE_GS_PSMCT24, 1);
    pbuf[ndpkt++].ul64[1] = SCE_GS_ZBUF_1;

    pbuf[ndpkt].ul64[0] = SCE_GS_SET_SCISSOR_2(0x8001, 0, 0xc000, 0x2022);
    pbuf[ndpkt++].ul64[1] = SCE_GS_SCISSOR_2;

    pbuf[ndpkt].ui32[0] = r;
    pbuf[ndpkt].ui32[1] = g;
    pbuf[ndpkt].ui32[2] = b;
    pbuf[ndpkt++].ui32[3] = alp;

    pbuf[ndpkt].ui32[0] = bipos[0];
    pbuf[ndpkt].ui32[1] = bipos[1];
    pbuf[ndpkt].ui32[2] = z;
    pbuf[ndpkt++].ui32[3] = 0;

    pbuf[ndpkt].ul64[0] = SCE_GIF_SET_TAG(n, SCE_GS_TRUE, SCE_GS_TRUE, 69, SCE_GIF_PACKED, 1);
    pbuf[ndpkt++].ul64[1] = 0 \
        | SCE_GS_XYZF2 << (4 * 0);

    for (i = 0; i < n; i++)
    {
        pbuf[ndpkt].ui32[0] = nci[i][0];
        pbuf[ndpkt].ui32[1] = nci[i][1];
        pbuf[ndpkt].ui32[2] = z;
        pbuf[ndpkt++].ui32[3] = (i > 1) ? 0 : 0x8000;
    }

    pbuf[bak].ui32[0] = ndpkt + DMAend - bak - 1;

    if (ec->dat.uc8[1] & 1)
    {
        ResetEffects(ec);
    }
}

void _SetPartsDeformSTQRegs(sceVu0FVECTOR *params)
{
    /* PS2: loaded params[0..2] into VF registers vf8-vf10.
     * On PC we store them in the same global that dummy2() uses. */
    Vu0CopyVector(g_vu0_stq_params[0], params[0]);
    Vu0CopyVector(g_vu0_stq_params[1], params[1]);
    Vu0CopyVector(g_vu0_stq_params[2], params[2]);
}

void _CalcParstDeformSTQ(float *stq, float *vt)
{
    /* PS2: same computation as Vu0Func0000 but called as a function.
     * Delegate to the C implementation. */
    Vu0Func0000(stq, vt);
}

EFFINFO2 efi[8] = {0};

MIKUPAN_NAMESPACE_END
