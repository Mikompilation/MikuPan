#include "mikupan/mikupan_region.h"
#ifndef MIKUPAN_XBOX_CONVERT_H
#define MIKUPAN_XBOX_CONVERT_H

/// Xbox Fatal Frame models into the PS2 formats MikuPan loads.
///
/// The Xbox port kept the PS2 scene graph: SGD 0x1060 has the same
/// coordinates, bounding boxes, vertex pools and unit chains as the PS2's
/// 0x1050. What it replaced is the VU1 work (a D3D vertex buffer and one
/// stitched strip per mesh instead of VUVN + MESH packets) and the textures
/// (DXT in an XPR0 instead of TIM2 pictures). This converts them back:
/// meshes become the VUVN + MESH templates the PS2 disc carries, and their
/// texture slots are written already baked (mikupan_bake_format.h), naming
/// the decoded images by index with kInfoXbox set.
///
/// Pure C++: no SDL, no game state, so a tool can run it too. Errors never
/// throw; every read is bounds-checked.

#include <cstdint>
#include <string>
#include <vector>

MIKUPAN_NAMESPACE_BEGIN

namespace MikuPanXboxConvert
{

using Bytes = std::vector<uint8_t>;

/// A decoded texture, straight alpha 0..255, top row first.
struct Image
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

struct Stats
{
    int sgds = 0;
    int meshes = 0;
    int strips = 0;
    int batches = 0;
};

/// Decodes the textures of an XPR0 that starts at `base` and spans `size`
/// bytes of `b` (a whole .xpr file, or an entry of an .acs). Only the top
/// mip level is kept.
bool DecodeXpr(const Bytes& b, size_t base, size_t size,
               std::vector<Image>& images, std::string& error);

/// Slot info word for the meshes a conversion writes: a combination of the
/// bake format's kInfo* bits. kInfoXbox is always added.
///
/// .mpx (a pak of SGDs) into a PS2 .mpk. Each textured mesh names image
/// `texture_base + material texture index`; `texture_count` is how many
/// images the model's .xpr has.
bool ConvertModel(const Bytes& mpx, uint32_t texture_base,
                  uint32_t texture_count, uint32_t slot_info, Bytes& out,
                  Stats& stats, std::string& error);

/// A retail .acs (XPR0, camera, XPR0, flashlight, shadow) into a PS2 .acs:
/// camera, flashlight, shadow. Their textures are appended to `images`,
/// starting at index `images.size()`.
bool ConvertAccessories(const Bytes& acs, uint32_t slot_info, Bytes& out,
                        std::vector<Image>& images, Stats& stats,
                        std::string& error);

}// namespace MikuPanXboxConvert

MIKUPAN_NAMESPACE_END

#endif// MIKUPAN_XBOX_CONVERT_H
