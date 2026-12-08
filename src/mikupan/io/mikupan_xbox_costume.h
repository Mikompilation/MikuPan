#include "mikupan/mikupan_region.h"
#ifndef MIKUPAN_XBOX_COSTUME_H
#define MIKUPAN_XBOX_COSTUME_H

/// Miku's costumes from the Xbox port, imported from the player's own Xbox
/// copy of the game through Options > Special (mikupan_rml_options.cpp).
///
/// The Xbox table of player models (default.xbe) has nine Miku costumes:
/// the default, the China dress (miku5), Special 1-3 rebuilt on their own
/// mesh (miku2), three kimonos (miku4, spe5, spe6) and, on the retail PAL
/// disc only, mikuj. Each is a mesh (.mpx), DXT textures (.xpr) and an
/// accessory file (.acs: the camera, the flashlight -- a paper lantern for
/// the kimonos -- and the shadow). The import converts each costume
/// (mikupan_xbox_convert.h) into one bundle under the user directory's
/// xbox/, beside a copy of the Xbox m000_miku.anm: its motions are the
/// PS2's byte for byte, but its morphs (blinks, hand grips) index the Xbox
/// meshes' vertex pools, which the Xbox re-exported.
///
/// cribo.costume keeps its PS2 meaning for 0-3 (Normal, Special 1-3); 4 and
/// up are the Xbox costumes in the Xbox table's order. An Xbox costume
/// whose files are gone loads as Normal, so a save made with one still
/// loads.

/// PS2 costumes: Normal, Special 1-3.
#define MIKUPAN_PS2_COSTUME_COUNT 4
#define MIKUPAN_XBOX_COSTUME_COUNT 9
#define MIKUPAN_COSTUME_COUNT \
    (MIKUPAN_PS2_COSTUME_COUNT + MIKUPAN_XBOX_COSTUME_COUNT)

/// PLYR_FILE_ADDRESS up to the next block (0xa30000, ghost animations):
/// the model, then the accessories (and on the PS2 path its CLUT files).
#define MIKUPAN_PLAYER_FILE_BLOCK 0x90000
/// PLAYER_ANM_ADDRESS up to PLYR_FILE_ADDRESS.
#define MIKUPAN_PLAYER_ANM_BLOCK 0x130000

#ifdef __cplusplus
#include <string>
#endif

MIKUPAN_NAMESPACE_BEGIN

#ifdef __cplusplus
MIKUPAN_EXTERN_C {
#endif

/// 1 for a costume number of the Xbox range, installed or not.
int MikuPan_IsXboxCostume(int costume);
/// 1 for a PS2 costume, or an Xbox one whose files are installed.
int MikuPan_CostumeInstalled(int costume);
/// English name of an Xbox costume (for MikuPan_Translate()); "" otherwise.
const char *MikuPan_XboxCostumeName(int costume);
/// How many of the Xbox costumes are installed.
int MikuPan_XboxCostumeInstalledCount(void);
/// The costume one step (`direction` +1 or -1) from `costume` in the
/// story mode list: the unlocked PS2 costumes 0..`ps2_last`, then every
/// installed Xbox one. Wraps at both ends.
int MikuPan_CostumeStep(int costume, int ps2_last, int direction);

/// Player loading (MsnInitPlyr). Reads the costume's bundle and the Xbox
/// animation file into memory and checks that the model and accessories
/// (its own, or the PS2 ones of `ps2_accessory_size` bytes) fit the player
/// block. Returns 0 when they cannot be used: load the PS2 Normal costume.
int MikuPan_XboxCostumeBegin(int costume, unsigned int ps2_accessory_size);
/// Copy the loaded costume's parts; each returns the bytes copied. The
/// accessories copy 0 bytes when the bundle has none of its own (an import
/// from the prototype disc): load the PS2 ones.
unsigned int MikuPan_XboxCostumeCopyModel(void *dst);
unsigned int MikuPan_XboxCostumeCopyAccessories(void *dst);
unsigned int MikuPan_XboxCostumeCopyAnimation(void *dst);

/// The GPU texture of image `id` of the loaded costume (a mesh slot with
/// kInfoXbox), created on first use; 0 when there is none.
unsigned int MikuPan_XboxCostumeTexture(unsigned int id);

/// Game thread, every frame: once an import has finished, re-reads which
/// costumes are installed so the menus offer them straight away.
void MikuPan_XboxCostumePoll(void);
/// Releases the costume's GPU textures.
void MikuPan_XboxCostumeShutdown(void);

#ifdef __cplusplus
}

namespace MikuPanXbox
{
/// Converts the costumes out of an Xbox copy of the game on a worker
/// thread. `folder` (UTF-8) may be the game's root (the one holding
/// default.xbe) or any folder down to Media/3ddata/man/mdl. Returns false
/// when one is already running.
bool StartImport(const std::string &folder);
bool ImportRunning();
/// One line for the options screen: what the import is doing, else how the
/// last one went, else empty.
std::string ImportStatus();
}// namespace MikuPanXbox
#endif

MIKUPAN_NAMESPACE_END

#endif// MIKUPAN_XBOX_COSTUME_H
