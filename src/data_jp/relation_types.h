#pragma once

#include "graphics/graph2d/sprt.h"

MIKUPAN_NAMESPACE_BEGIN

// SLPS-25074 relationship screen layouts for name_plate and rel_com.
struct RELATION_NAME_PLATE
{
    short x;
    short y;
    short u;
    short v;
    short exp_u;
    short exp_v;
    short n_rabel;
    short pad;
};

struct RELATION_COM
{
    short disp_pos;
    short attribute;
    SPRT_DAT* ssd_p[4];
    short dat_idx[2];
    short pad;
};

MIKUPAN_NAMESPACE_END
