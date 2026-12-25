#include "mikupan/mikupan_region.h"
#ifndef MIKUPAN_EFFECT_COMPAT_H
#define MIKUPAN_EFFECT_COMPAT_H

#include "common.h"
#include "typedefs.h"
#include "sce/libgraph.h"


MIKUPAN_NAMESPACE_BEGIN

#ifdef __cplusplus
MIKUPAN_EXTERN_C {
#endif

int MikuPan_TryScreenNegativeOverlay(u_char r, u_char g, u_char b, u_char alp, u_char alp2);
void MikuPan_QueueGusTriangles(u_long tex0, const float *vertices, int vertex_count);
void MikuPan_DrawQueuedGusObjects(void);
int MikuPan_IsScreenDitherTexture(const sceGsTex0 *tex);
int MikuPan_GetScreenDitherNearestSampler(const sceGsTex0 *tex, int original_nearest_sampler);
int MikuPan_IsScreenDitherSoft(const sceGsTex0 *tex);
int MikuPan_IsScreenDitherHidden(const sceGsTex0 *tex);
void MikuPan_ApplyScreenDitherPresentationScale(const sceGsTex0 *tex, float *vertices, int vertex_count);
void MikuPan_ExpandScreenEffectQuadNoStretch(float *vertices, int vertex_count);
void MikuPan_MatchScreenDitherToRenderResolution(const sceGsTex0 *tex, float *vertices, int vertex_count);

#ifdef __cplusplus
}
#endif


MIKUPAN_NAMESPACE_END
#endif
