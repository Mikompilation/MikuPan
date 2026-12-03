#pragma once

#include "cd_file_dat.h"

namespace MikuPanJp
{
inline constexpr const char* file_name[] = {
#define MIKUPAN_JP_FILE(id, path) path,
#include "file_index.inc"
#undef MIKUPAN_JP_FILE
};
static_assert(sizeof(file_name) / sizeof(file_name[0]) == FileCount);
}
