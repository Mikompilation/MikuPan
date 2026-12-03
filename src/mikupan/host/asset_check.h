#pragma once
#include "engine_api.h"

#include <cstdint>

enum class GameDataCheck
{
    Playable,
    /// A recognized release whose engine is unavailable.
    RecognizedUnsupported,
    /// A read failed, or a file is not there.
    Unreadable,
    /// An unrecognized release.
    UnsupportedRelease,
    /// IMG_HD.BIN and IMG_BD.BIN are of different releases, or cut short.
    Mismatched,
};

enum class DiscBoot { LooseFiles, Japanese, Other };

/// Whether SYSTEM.CNF boots the Japanese SLPS-25074 executable.
bool IsJapaneseDiscBoot(SDL_IOStream* system_cnf);

/// Every release has its own number of files, and IMG_HD.BIN an 8-byte entry
/// for each. Size identifies a candidate for the archive checks.
bool RegionOfIndexSize(int64_t size, MikuPanHost::Region* region);

/// Whether IMG_HD.BIN and IMG_BD.BIN belong together and can be played, and
/// by which engine. The streams stay the caller's; either may be NULL.
GameDataCheck CheckGameData(SDL_IOStream* index, SDL_IOStream* archive,
                            MikuPanHost::Region* region,
                            DiscBoot boot = DiscBoot::LooseFiles);
