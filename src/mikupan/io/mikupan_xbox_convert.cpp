#include "mikupan/mikupan_region.h"
#include "mikupan_xbox_convert.h"

#include "mikupan/bake/mikupan_bake_format.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

/// What changes between the formats, and what was checked
/// --------------------------------------------------------
///
/// Xbox SGD 0x1060 header: version, 0, model type, materials, vertex buffer
/// offset and size, coordinates, materials, vector info, block count, then
/// one chain offset per block (PS2 0x1050: version, map flag, kind,
/// materials, coordinates, materials, vector info, block count, chains).
/// The vertex buffer sits at the end of the SGD; Fatal Frame 2's Xbox port
/// moved it to a .ppd, which is the only layout difference from
/// MioPan-Mikompilation's converter this one was adapted from.
///
/// Xbox mesh unit: [next, category, 0, vertex buffer offset, 0, vertices,
/// 0, index offset, 0, indices, 0, format, -1, 0], indices (one stitched
/// strip, u16) at the SGD-relative index offset, then for the pool kinds
/// one (vertex id, normal id) u16 pair per vertex.
///
///     category format  vertex                      PS2
///     1        0       pos, normal (24)            VUVN preset + MESH 0x80
///     1        1       pos, normal, uv (32)        VUVN preset + MESH 0x82
///     1        3       pos, normal, colour, uv (36) VUVN preset + MESH 0x82
///     0        1       pos, normal, uv (32)        VUVN type 0 + MESH 0x02
///     0        4       pos, normal (24)            VUVN type 4 + MESH 0x08
///     0        5       pos, normal, uv (32)        VUVN type 4 + MESH 0x0a
///
/// Format 3 only appears in the retail accessories, which have no vector
/// pools; format 4 is the untextured skinned mesh both discs give Miku's
/// body (the PS2 file's one MESH 0x08). The packet templates are the ones
/// every character mesh of the PS2 disc carries (checked against
/// m000_miku.mpk: VUVN kinds 5 and 6, MESH 0x02/0x08/0x0a/0x80/0x82).
///
/// Materials: Xbox 0x90 bytes (diffuse, ambient, specular, emission, power,
/// 0, texture index, name), PS2 0xb0 (prim type, name, ambient, diffuse
/// with alpha 0..128, specular and power, emission, cache, GIF packet).
///
/// Textures: DXT1/3/5 or swizzled 32-bit, decoded to RGBA8. The PS2 model
/// textures are baked to the same form, so a mesh just names its image.

MIKUPAN_NAMESPACE_BEGIN

namespace MikuPanXboxConvert
{
namespace
{

// ---------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------

struct Ctx
{
    std::string error;
    Stats* stats = nullptr;

    bool ok() const
    {
        return error.empty();
    }

    void Fail(const char* fmt, long long a = 0, long long b = 0)
    {
        if (error.empty())
        {
            char text[200];
            std::snprintf(text, sizeof(text), fmt, a, b);
            error = text;
        }
    }
};

uint32_t U32(Ctx& c, const Bytes& b, size_t o)
{
    if (o + 4 > b.size() || o + 4 < o)
    {
        c.Fail("read past the end of the file at %#llx", (long long)o);
        return 0;
    }
    return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8)
           | ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24);
}

uint16_t U16(Ctx& c, const Bytes& b, size_t o)
{
    if (o + 2 > b.size() || o + 2 < o)
    {
        c.Fail("read past the end of the file at %#llx", (long long)o);
        return 0;
    }
    return (uint16_t)(b[o] | (b[o + 1] << 8));
}

float F32(Ctx& c, const Bytes& b, size_t o)
{
    const uint32_t v = U32(c, b, o);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

bool Tag(const Bytes& b, size_t o, const char* tag)
{
    const size_t n = std::strlen(tag);
    return o + n <= b.size() && std::memcmp(&b[o], tag, n) == 0;
}

size_t Align(size_t n, size_t a = 16)
{
    return (n + a - 1) & ~(a - 1);
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

void Pad16(Bytes& out)
{
    out.resize(Align(out.size()), 0);
}

void Put32(Bytes& out, uint32_t v)
{
    out.push_back((uint8_t)v);
    out.push_back((uint8_t)(v >> 8));
    out.push_back((uint8_t)(v >> 16));
    out.push_back((uint8_t)(v >> 24));
}

void Put64(Bytes& out, uint64_t v)
{
    Put32(out, (uint32_t)v);
    Put32(out, (uint32_t)(v >> 32));
}

void PutF(Bytes& out, float f)
{
    uint32_t v;
    std::memcpy(&v, &f, 4);
    Put32(out, v);
}

void Poke32(Bytes& out, size_t o, uint32_t v)
{
    out[o] = (uint8_t)v;
    out[o + 1] = (uint8_t)(v >> 8);
    out[o + 2] = (uint8_t)(v >> 16);
    out[o + 3] = (uint8_t)(v >> 24);
}

void Append(Bytes& out, const Bytes& b, size_t from, size_t to)
{
    out.insert(out.end(), b.begin() + (std::ptrdiff_t)from,
               b.begin() + (std::ptrdiff_t)to);
}

// ---------------------------------------------------------------------------
// Containers
// ---------------------------------------------------------------------------

/// The pak both platforms use for .mpk/.mpx/.acs: count, three zero words,
/// then per entry [size, type, 0, 0] + data, 16-byte aligned.
struct Entry
{
    size_t off;
    uint32_t size;
};

std::vector<Entry> Pak(Ctx& c, const Bytes& b)
{
    std::vector<Entry> out;
    const uint32_t n = U32(c, b, 0);
    if (n == 0 || n > 64)
    {
        c.Fail("not a model pack (%lld entries)", n);
        return out;
    }
    size_t off = 16;
    for (uint32_t i = 0; i < n && c.ok(); i++)
    {
        const uint32_t size = U32(c, b, off);
        if (off + 16 + (size_t)size > b.size())
        {
            c.Fail("pack entry %lld runs past the end of the file", i);
            break;
        }
        out.push_back({off + 16, size});
        off = Align(off + 16 + size);
    }
    return out;
}

/// count, then [padded size, 0, 0, 0] + data per SGD, then a 0xff header:
/// PlayerModelInit() and PlayerAccessoryInit() stop on a size of -1.
Bytes RecordPak(const std::vector<Bytes>& records)
{
    Bytes out;
    Put32(out, (uint32_t)records.size());
    out.resize(16, 0);
    for (const Bytes& r : records)
    {
        const size_t padded = Align(r.size());
        Put32(out, (uint32_t)padded);
        Put32(out, 0);
        Put32(out, 0);
        Put32(out, 0);
        out.insert(out.end(), r.begin(), r.end());
        out.resize(out.size() + (padded - r.size()), 0);
    }
    out.resize(out.size() + 16, 0xff);
    return out;
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------

constexpr int kXboxArgb8 = 0x06;    ///< D3DFMT_A8R8G8B8, swizzled
constexpr int kXboxXrgb8 = 0x07;    ///< D3DFMT_X8R8G8B8, swizzled
constexpr int kXboxDxt1 = 0x0c;
constexpr int kXboxDxt3 = 0x0e;     ///< also DXT2
constexpr int kXboxDxt5 = 0x0f;     ///< also DXT4

void Color565(uint16_t v, uint8_t rgb[3])
{
    const int r = (v >> 11) & 31;
    const int g = (v >> 5) & 63;
    const int b = v & 31;
    rgb[0] = (uint8_t)((r << 3) | (r >> 2));
    rgb[1] = (uint8_t)((g << 2) | (g >> 4));
    rgb[2] = (uint8_t)((b << 3) | (b >> 2));
}

/// The 16 colours of a DXT colour block. DXT1 uses the 3-colour mode with
/// transparent black when c0 <= c1; DXT3/5 always use four colours.
void ColorBlock(const uint8_t* p, bool dxt1, uint8_t out[16][4])
{
    const uint16_t c0 = (uint16_t)(p[0] | (p[1] << 8));
    const uint16_t c1 = (uint16_t)(p[2] | (p[3] << 8));
    const uint32_t bits = (uint32_t)p[4] | ((uint32_t)p[5] << 8)
                          | ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
    uint8_t pal[4][4];
    Color565(c0, pal[0]);
    Color565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    if (c0 > c1 || !dxt1)
    {
        for (int k = 0; k < 3; k++)
        {
            pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
            pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    }
    else
    {
        for (int k = 0; k < 3; k++)
        {
            pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    for (int i = 0; i < 16; i++)
    {
        std::memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
    }
}

void DecodeDxt(const uint8_t* src, int format, int w, int h, Image& img)
{
    const int bw = std::max(1, (w + 3) / 4);
    const int bh = std::max(1, (h + 3) / 4);
    const int block = format == kXboxDxt1 ? 8 : 16;
    for (int by = 0; by < bh; by++)
    {
        for (int bx = 0; bx < bw; bx++)
        {
            const uint8_t* p = src + (size_t)(by * bw + bx) * (size_t)block;
            uint8_t px[16][4];
            ColorBlock(format == kXboxDxt1 ? p : p + 8, format == kXboxDxt1, px);
            if (format == kXboxDxt3)
            {
                for (int i = 0; i < 16; i++)
                {
                    const int a = (p[i / 2] >> ((i & 1) * 4)) & 15;
                    px[i][3] = (uint8_t)(a * 17);
                }
            }
            else if (format == kXboxDxt5)
            {
                const int a0 = p[0];
                const int a1 = p[1];
                uint64_t bits = 0;
                for (int i = 0; i < 6; i++)
                {
                    bits |= (uint64_t)p[2 + i] << (8 * i);
                }
                int table[8] = {a0, a1};
                if (a0 > a1)
                {
                    for (int i = 0; i < 6; i++)
                    {
                        table[2 + i] = ((6 - i) * a0 + (i + 1) * a1) / 7;
                    }
                }
                else
                {
                    for (int i = 0; i < 4; i++)
                    {
                        table[2 + i] = ((4 - i) * a0 + (i + 1) * a1) / 5;
                    }
                    table[6] = 0;
                    table[7] = 255;
                }
                for (int i = 0; i < 16; i++)
                {
                    px[i][3] = (uint8_t)table[(bits >> (3 * i)) & 7];
                }
            }
            for (int i = 0; i < 16; i++)
            {
                const int x = bx * 4 + (i & 3);
                const int y = by * 4 + (i >> 2);
                if (x < w && y < h)
                {
                    std::memcpy(&img.rgba[((size_t)y * (size_t)w + (size_t)x) * 4],
                                px[i], 4);
                }
            }
        }
    }
}

/// Swizzled textures interleave x and y bits from bit 0, x first, until the
/// shorter side runs out.
size_t Swizzle(int x, int y, int w, int h)
{
    size_t o = 0;
    int bit = 0;
    for (int sx = 1, sy = 1, i = 0; sx < w || sy < h; i++)
    {
        if (sx < w)
        {
            o |= (size_t)((x >> i) & 1) << bit++;
            sx <<= 1;
        }
        if (sy < h)
        {
            o |= (size_t)((y >> i) & 1) << bit++;
            sy <<= 1;
        }
    }
    return o;
}

size_t LevelBytes(int format, int w, int h)
{
    switch (format)
    {
    case kXboxDxt1:
        return (size_t)std::max(1, (w + 3) / 4) * (size_t)std::max(1, (h + 3) / 4) * 8;
    case kXboxDxt3:
    case kXboxDxt5:
        return (size_t)std::max(1, (w + 3) / 4) * (size_t)std::max(1, (h + 3) / 4) * 16;
    case kXboxArgb8:
    case kXboxXrgb8:
        return (size_t)w * (size_t)h * 4;
    default:
        return 0;
    }
}

void DecodeTextures(Ctx& c, const Bytes& b, size_t base, size_t size,
                    std::vector<Image>& images)
{
    if (!Tag(b, base, "XPR0") || base + size > b.size() || size < 12)
    {
        c.Fail("texture bundle at %#llx is not an XPR0", (long long)base);
        return;
    }
    const uint32_t header = U32(c, b, base + 8);
    if (header < 12 || header > size)
    {
        c.Fail("XPR0 header size %#llx is wrong", header);
        return;
    }
    const size_t bits = base + header;
    const size_t end = base + size;
    size_t p = base + 12;
    while (c.ok())
    {
        if (p + 4 > base + header)
        {
            c.Fail("XPR0 resource list does not end");
            return;
        }
        const uint32_t common = U32(c, b, p);
        if (common == 0xffffffffu)
        {
            break;
        }
        const uint32_t type = (common >> 16) & 7;
        if (type == 3)  /// D3DCOMMON_TYPE_PALETTE: no palettised format is read
        {
            p += 12;
            continue;
        }
        if (type != 4)  /// D3DCOMMON_TYPE_TEXTURE
        {
            c.Fail("XPR0 resource type %lld is not handled", type);
            return;
        }
        const uint32_t data = U32(c, b, p + 4);
        const uint32_t fmt = U32(c, b, p + 12);
        const int format = (int)((fmt >> 8) & 0xff);
        const int w = 1 << ((fmt >> 20) & 0xf);
        const int h = 1 << ((fmt >> 24) & 0xf);
        const size_t bytes = LevelBytes(format, w, h);
        if (bytes == 0)
        {
            c.Fail("texture %lld has D3D format %#llx, which is not handled",
                   (long long)images.size(), format);
            return;
        }
        if (bits + data + bytes > end)
        {
            c.Fail("texture %lld lies outside its bundle", (long long)images.size());
            return;
        }
        Image img;
        img.width = w;
        img.height = h;
        img.rgba.assign((size_t)w * (size_t)h * 4, 0);
        const uint8_t* src = &b[bits + data];
        if (format == kXboxArgb8 || format == kXboxXrgb8)
        {
            for (int y = 0; y < h; y++)
            {
                for (int x = 0; x < w; x++)
                {
                    const uint8_t* s = src + Swizzle(x, y, w, h) * 4;
                    uint8_t* d = &img.rgba[((size_t)y * (size_t)w + (size_t)x) * 4];
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = format == kXboxXrgb8 ? 255 : s[3];
                }
            }
        }
        else
        {
            DecodeDxt(src, format, w, h, img);
        }
        images.push_back(std::move(img));
        p += 20;
    }
}

// ---------------------------------------------------------------------------
// Strips
// ---------------------------------------------------------------------------

using Strip = std::vector<int>;

bool Degenerate(int a, int b, int c)
{
    return a == b || b == c || a == c;
}

/// The Xbox stitches every mesh's strips into one, joining them with
/// degenerate triangles and an extra duplicate wherever the next strip
/// would otherwise start on an odd triangle. Cut it back into strips at
/// every degenerate triangle. A run that starts on an odd triangle keeps
/// its winding by gaining one leading duplicate.
std::vector<Strip> SplitStrips(const std::vector<int>& idx)
{
    std::vector<Strip> strips;
    const size_t n = idx.size();
    size_t t = 0;
    while (t + 2 < n)
    {
        if (Degenerate(idx[t], idx[t + 1], idx[t + 2]))
        {
            t++;
            continue;
        }
        const size_t start = t;
        while (t + 3 < n && !Degenerate(idx[t + 1], idx[t + 2], idx[t + 3]))
        {
            t++;
        }
        Strip strip(idx.begin() + (std::ptrdiff_t)start,
                    idx.begin() + (std::ptrdiff_t)(t + 3));
        if (start & 1)
        {
            strip.insert(strip.begin(), strip[0]);
        }
        strips.push_back(std::move(strip));
        t++;
    }
    return strips;
}

/// A strip longer than a batch can hold is cut into overlapping pieces that
/// each start on an even triangle.
std::vector<Strip> ChopStrip(const Strip& strip, int limit)
{
    if ((int)strip.size() <= limit)
    {
        return {strip};
    }
    const int step = (limit - 2) & ~1;
    std::vector<Strip> out;
    for (size_t o = 0; o + 2 < strip.size(); o += (size_t)step)
    {
        const size_t end = std::min(strip.size(), o + (size_t)step + 2);
        out.emplace_back(strip.begin() + (std::ptrdiff_t)o,
                         strip.begin() + (std::ptrdiff_t)end);
    }
    return out;
}

// ---------------------------------------------------------------------------
// PS2 units
// ---------------------------------------------------------------------------

/// VU1 limits the exporter kept to: the most vertices in one batch and the
/// highest VU address one reaches.
constexpr int kVuMaxVerts = 90;
constexpr int kVuMaxQwords = 454;

constexpr uint32_t kVifStcycl44 = 0x01000404;
constexpr uint32_t kVifStcycl31 = 0x01000103;
constexpr uint32_t kVifStmask = 0x20000000;

struct Batch
{
    bool textured;
    int stride;
    std::vector<Strip> strips;
    int verts = 0;
    int qwords;

    explicit Batch(bool tex)
        : textured(tex), stride(tex ? 3 : 2), qwords(1 + (tex ? 2 : 0))
    {
    }

    int Cost(int count) const
    {
        return 2 * count + 1 + stride * count;
    }

    bool Fits(int count) const
    {
        return verts + count <= kVuMaxVerts && qwords + Cost(count) <= kVuMaxQwords;
    }

    void Add(const Strip& s)
    {
        strips.push_back(s);
        verts += (int)s.size();
        qwords += Cost((int)s.size());
    }
};

std::vector<Batch> MakeBatches(const std::vector<Strip>& strips, bool textured)
{
    const Batch probe(textured);
    int limit = kVuMaxVerts;
    while (!probe.Fits(limit))
    {
        limit--;
    }
    std::vector<Batch> batches;
    Batch cur(textured);
    for (const Strip& s : strips)
    {
        for (const Strip& piece : ChopStrip(s, limit))
        {
            if (!cur.Fits((int)piece.size()))
            {
                batches.push_back(std::move(cur));
                cur = Batch(textured);
            }
            cur.Add(piece);
        }
    }
    if (!cur.strips.empty())
    {
        batches.push_back(std::move(cur));
    }
    return batches;
}

struct VuLayout
{
    int gif;
    int first;
    std::vector<int> addrs;
};

VuLayout Layout(const Batch& batch)
{
    VuLayout l;
    l.gif = 1 + 2 * batch.verts;
    l.first = batch.textured ? l.gif + 2 : l.gif;
    int a = l.first;
    for (const Strip& s : batch.strips)
    {
        l.addrs.push_back(a);
        a += 1 + batch.stride * (int)s.size();
    }
    return l;
}

/// A procedure unit: [next, category, 8-byte descriptor] + payload, padded
/// to a quadword. `next` is the unit's own size.
void Unit(Bytes& out, int category, const uint8_t desc[8], Bytes body)
{
    Pad16(body);
    Put32(out, (uint32_t)(16 + body.size()));
    Put32(out, (uint32_t)category);
    out.insert(out.end(), desc, desc + 8);
    out.insert(out.end(), body.begin(), body.end());
}

void MatUnit(Bytes& out, uint32_t index)
{
    Put32(out, 16);
    Put32(out, 2);
    Put32(out, index);
    Put32(out, 0);
}

void VuHeader(Bytes& out, uint32_t x, const Batch& batch)
{
    const VuLayout l = Layout(batch);
    Put32(out, x);
    Put32(out, (uint32_t)l.first);
    Put32(out, (uint32_t)l.gif);
    Put32(out, (uint32_t)batch.strips.size());
}

struct Vertex
{
    uint32_t pos[3];
    uint32_t nrm[3];
    uint32_t uv[2];
};

/// MESH: [GIF tag + texture slot when textured], each strip's point count,
/// then each strip's STs one qword in three (STCYCL CL=3 WL=1). The slot is
/// written baked: { image, info, kSlotMarker, 0 } at unit + 0x28.
void MeshUnit(Bytes& out, const Batch& batch, uint8_t mesh_type, uint32_t image,
              uint32_t slot_info, const std::vector<const Vertex*>& seq)
{
    const VuLayout l = Layout(batch);
    Bytes body;
    if (batch.textured)
    {
        Put32(body, kVifStcycl44);
        Put32(body, 0x6c028000u | (uint32_t)l.gif);
        Put32(body, 0x00000001);    /// GIF tag: NLOOP 1, A+D
        Put32(body, 0x10000000);
        Put32(body, 0x0000000e);
        Put32(body, 0);
        Put32(body, image);
        Put32(body, slot_info);
        Put32(body, MikuPanBake::kSlotMarker);
        Put32(body, 0);
    }
    Put32(body, kVifStmask);
    Put32(body, 0xfcfcfcfc);
    for (size_t i = 0; i < batch.strips.size(); i++)
    {
        Put32(body, 0x70018000u | (uint32_t)l.addrs[i]);
        Put32(body, (uint32_t)batch.strips[i].size());
    }
    if (batch.textured)
    {
        Put32(body, kVifStmask);
        Put32(body, 0xd0d0d0d0);
        Put32(body, kVifStcycl31);
        size_t k = 0;
        for (size_t i = 0; i < batch.strips.size(); i++)
        {
            const uint32_t n = (uint32_t)batch.strips[i].size();
            Put32(body, 0x74008000u | (n << 16) | (uint32_t)(l.addrs[i] + 1));
            for (uint32_t j = 0; j < n; j++, k++)
            {
                Put32(body, seq[k]->uv[0]);
                Put32(body, seq[k]->uv[1]);
            }
        }
    }
    Pad16(body);
    const int qwc = (int)(body.size() / 16);
    const uint8_t desc[8] = {(uint8_t)qwc, (uint8_t)(qwc >> 8), (uint8_t)(qwc >> 16),
                             (uint8_t)(qwc >> 24), 0, mesh_type,
                             (uint8_t)batch.strips.size(), 0};
    Unit(out, 1, desc, std::move(body));
}

/// Rigid geometry inline: the header qword, then V3-32 position/normal
/// pairs with W from the row register (STMASK 0x40404040).
void VuvnPresetUnit(Bytes& out, const Batch& batch, const std::vector<const Vertex*>& seq)
{
    const int n = batch.verts;
    Bytes body;
    Put32(body, kVifStcycl44);
    Put32(body, 0x6c018000);
    VuHeader(body, batch.textured ? 0x12 : 0x10, batch);
    Put32(body, kVifStcycl44);
    Put32(body, kVifStmask);
    Put32(body, 0x40404040);
    Put32(body, 0x78008001u | ((uint32_t)(2 * n) << 16));
    for (const Vertex* v : seq)
    {
        for (uint32_t w : v->pos)
        {
            Put32(body, w);
        }
        for (uint32_t w : v->nrm)
        {
            Put32(body, w);
        }
    }
    Pad16(body);
    const uint8_t desc[8] = {(uint8_t)n, (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)(n >> 8),
                             (uint8_t)(body.size() / 16), 0, 5, 0};
    Unit(out, 0, desc, std::move(body));
}

/// Pool geometry: SetVUVNData() builds the packet at draw time out of
/// these (vertex id, normal id) pairs.
void VuvnIndexedUnit(Bytes& out, const Batch& batch, uint8_t vector_type,
                     const std::vector<std::pair<uint16_t, uint16_t>>& ids)
{
    const int n = batch.verts;
    Bytes body;
    Put32(body, 0);
    Put32(body, 0);
    Put32(body, kVifStcycl44);
    Put32(body, 0x6c008000u | ((uint32_t)(2 * n + 1) << 16));
    VuHeader(body, 1, batch);
    for (const auto& id : ids)
    {
        Put32(body, id.first);
        Put32(body, id.second);
    }
    const uint8_t desc[8] = {(uint8_t)n, (uint8_t)(n >> 8), (uint8_t)n, (uint8_t)(n >> 8),
                             (uint8_t)(2 * n + 3), vector_type, 6, 0};
    Unit(out, 0, desc, std::move(body));
}

// ---------------------------------------------------------------------------
// SGD
// ---------------------------------------------------------------------------

constexpr uint32_t kXboxSgdVersion = 0x1060;
constexpr uint32_t kPs2SgdVersion = 0x1050;
constexpr size_t kCoord = 0xe0;
constexpr size_t kXboxMat = 0x90;
constexpr size_t kPs2Mat = 0xb0;

/// The images one SGD's materials can name.
struct TextureRange
{
    uint32_t base;
    uint32_t count;
    uint32_t slot_info;
};

void ConvertMaterial(Ctx& c, const Bytes& b, size_t o, const TextureRange& tex,
                     Bytes& out, bool& textured)
{
    const int32_t tex_index = (int32_t)U32(c, b, o + 0x48);
    textured = tex_index >= 0;
    if (textured && (uint32_t)tex_index >= tex.count)
    {
        c.Fail("a material names texture %lld of %lld", tex_index, tex.count);
        return;
    }

    char name[12] = {};
    for (size_t i = 0; i < 11 && o + 0x4c + i < b.size() && b[o + 0x4c + i] != 0; i++)
    {
        name[i] = (char)b[o + 0x4c + i];
    }

    const size_t start = out.size();
    Put32(out, textured ? 1 : 0);
    out.insert(out.end(), name, name + 12);
    for (int i = 0; i < 3; i++)    /// ambient
    {
        Put32(out, U32(c, b, o + 0x10 + 4 * (size_t)i));
    }
    PutF(out, 0.0f);
    for (int i = 0; i < 3; i++)    /// diffuse, alpha on the PS2's 0..128 scale
    {
        Put32(out, U32(c, b, o + 4 * (size_t)i));
    }
    PutF(out, F32(c, b, o + 12) * 128.0f);
    /// Specular and power: the Xbox writes 60.0 everywhere; the PS2 file
    /// has 0, which is what a zero specular colour gives.
    float spec_max = 0.0f;
    for (int i = 0; i < 3; i++)
    {
        const float s = F32(c, b, o + 0x20 + 4 * (size_t)i);
        spec_max = std::max(spec_max, s);
        PutF(out, s);
    }
    Put32(out, spec_max > 0.0f ? 50 : 0);
    for (int i = 0; i < 4; i++)    /// emission
    {
        Put32(out, U32(c, b, o + 0x30 + 4 * (size_t)i));
    }
    /// Cache words, then DIRECT 2 with the material's own GIF packet: A+D
    /// TEX0 (unused once textures are baked) and the TEX1/MIPTBP slots.
    const uint32_t cache[] = {0, 0, 0, 0x51000002, 0x00008001, 0x10000000, 0x0000000e, 0};
    for (uint32_t w : cache)
    {
        Put32(out, w);
    }
    Put64(out, 0);
    Put32(out, 0x06);
    Put32(out, 0);
    for (uint32_t reg : {0x14u, 0x34u, 0x36u})
    {
        Put32(out, 0);
        Put32(out, 0);
        Put32(out, reg);
        Put32(out, 0);
    }
    if (out.size() - start != kPs2Mat)
    {
        c.Fail("a material came out %lld bytes", (long long)(out.size() - start));
    }
}

enum class MeshKind
{
    kPreset,
    kUnique,
    kWeighted,
};

void ConvertMesh(Ctx& c, const Bytes& b, size_t base, size_t p, size_t vb,
                 size_t vb_size, bool material_textured, uint32_t image,
                 uint32_t slot_info, bool pools, Bytes& out)
{
    const uint32_t cat = U32(c, b, p + 4);
    const uint32_t vb_off = U32(c, b, p + 12);
    const uint32_t nverts = U32(c, b, p + 20);
    const uint32_t idx_off = U32(c, b, p + 28);
    const uint32_t nidx = U32(c, b, p + 36);
    const uint32_t fmt = U32(c, b, p + 44);
    if (!c.ok())
    {
        return;
    }

    MeshKind kind;
    size_t stride;
    int uv = -1;
    if (cat == 1 && (fmt == 0 || fmt == 1 || fmt == 3))
    {
        kind = MeshKind::kPreset;
        stride = fmt == 0 ? 24 : fmt == 1 ? 32 : 36;
        uv = fmt == 0 ? -1 : fmt == 1 ? 24 : 28;
    }
    else if (cat == 0 && (fmt == 1 || fmt == 4 || fmt == 5))
    {
        kind = fmt == 1 ? MeshKind::kUnique : MeshKind::kWeighted;
        stride = fmt == 4 ? 24 : 32;
        uv = fmt == 4 ? -1 : 24;
    }
    else
    {
        c.Fail("mesh category %lld format %lld is not handled", cat, fmt);
        return;
    }
    if (kind != MeshKind::kPreset && !pools)
    {
        c.Fail("a pool mesh in an SGD without vector pools");
        return;
    }
    const bool textured = material_textured && uv >= 0;
    if (nverts == 0 || nidx < 3 || nverts > 0xffff)
    {
        c.Fail("mesh with %lld vertices and %lld indices", nverts, nidx);
        return;
    }
    if ((size_t)vb_off + (size_t)nverts * stride > vb_size)
    {
        c.Fail("mesh vertices lie outside the vertex buffer");
        return;
    }

    std::vector<int> indices(nidx);
    for (uint32_t i = 0; i < nidx && c.ok(); i++)
    {
        indices[i] = U16(c, b, base + idx_off + 2 * (size_t)i);
        if (c.ok() && (uint32_t)indices[i] >= nverts)
        {
            c.Fail("index %lld past the %lld vertices", indices[i], nverts);
        }
    }

    std::vector<Vertex> verts(nverts);
    for (uint32_t i = 0; i < nverts && c.ok(); i++)
    {
        const size_t o = vb + vb_off + stride * i;
        Vertex& v = verts[i];
        for (int k = 0; k < 3; k++)
        {
            v.pos[k] = U32(c, b, o + 4 * (size_t)k);
            v.nrm[k] = U32(c, b, o + 12 + 4 * (size_t)k);
        }
        v.uv[0] = uv >= 0 ? U32(c, b, o + (size_t)uv) : 0;
        v.uv[1] = uv >= 0 ? U32(c, b, o + (size_t)uv + 4) : 0;
    }
    std::vector<std::pair<uint16_t, uint16_t>> ids;
    if (kind != MeshKind::kPreset)
    {
        const size_t o = base + idx_off + 2 * (size_t)nidx;
        for (uint32_t i = 0; i < nverts && c.ok(); i++)
        {
            ids.emplace_back(U16(c, b, o + 4 * (size_t)i), U16(c, b, o + 4 * (size_t)i + 2));
        }
    }
    if (!c.ok())
    {
        return;
    }

    const std::vector<Strip> strips = SplitStrips(indices);
    const std::vector<Batch> batches = MakeBatches(strips, textured);
    c.stats->meshes++;
    c.stats->strips += (int)strips.size();
    c.stats->batches += (int)batches.size();

    for (const Batch& batch : batches)
    {
        std::vector<const Vertex*> seq;
        std::vector<std::pair<uint16_t, uint16_t>> seq_ids;
        for (const Strip& s : batch.strips)
        {
            for (int i : s)
            {
                seq.push_back(&verts[(size_t)i]);
                if (kind != MeshKind::kPreset)
                {
                    seq_ids.push_back(ids[(size_t)i]);
                }
            }
        }
        uint8_t mesh_type;
        if (kind == MeshKind::kPreset)
        {
            VuvnPresetUnit(out, batch, seq);
            mesh_type = textured ? 0x82 : 0x80;
        }
        else if (kind == MeshKind::kUnique)
        {
            VuvnIndexedUnit(out, batch, 0, seq_ids);
            mesh_type = textured ? 0x02 : 0x00;
        }
        else
        {
            VuvnIndexedUnit(out, batch, 4, seq_ids);
            mesh_type = textured ? 0x0a : 0x08;
        }
        MeshUnit(out, batch, mesh_type, image, slot_info, seq);
    }
}

/// One Xbox SGD into a PS2 one. Both lay out: header and block table,
/// coordinates (blocks - 1 of them), materials, vector info, vector pools,
/// unit chains (and on the Xbox, the vertex buffer). Only the header and
/// the materials change size, so the pools move as one blob and the vector
/// info's offsets move by the same delta.
Bytes ConvertSgd(Ctx& c, const Bytes& b, size_t base, size_t size,
                 const TextureRange& tex, bool keep_coords)
{
    Bytes out;
    uint32_t h[10];
    for (int i = 0; i < 10; i++)
    {
        h[i] = U32(c, b, base + 4 * (size_t)i);
    }
    if (!c.ok())
    {
        return out;
    }
    const uint32_t ver = h[0], nmat = h[3], vb_off = h[4], vb_size = h[5];
    const uint32_t coord = h[6], mat = h[7], vinfo = h[8], nblk = h[9];
    if (ver != kXboxSgdVersion)
    {
        c.Fail("SGD version %#llx, expected %#llx", ver, kXboxSgdVersion);
        return out;
    }
    if (nblk == 0 || nblk > 512 || nmat > 255)
    {
        c.Fail("implausible SGD header (%lld blocks, %lld materials)", nblk, nmat);
        return out;
    }
    if ((size_t)vb_off + vb_size > size)
    {
        c.Fail("the vertex buffer runs past the SGD");
        return out;
    }
    std::vector<uint32_t> heads(nblk);
    uint32_t chains_start = 0;
    for (uint32_t i = 0; i < nblk; i++)
    {
        heads[i] = U32(c, b, base + 0x28 + 4 * (size_t)i);
        if (heads[i] >= size)
        {
            c.Fail("block %lld starts past the SGD", i);
            return out;
        }
        if (heads[i] != 0 && (chains_start == 0 || heads[i] < chains_start))
        {
            chains_start = heads[i];
        }
    }

    const size_t xb_hdr = 0x28 + 4 * (size_t)nblk;
    const size_t ps2_hdr = Align(0x18 + 4 * (size_t)nblk);
    const size_t ncoord = coord ? nblk - 1 : 0;
    if (coord && coord < xb_hdr)
    {
        c.Fail("coordinates overlap the header");
        return out;
    }
    if (nmat && (!mat || (coord && mat != coord + kCoord * ncoord)))
    {
        c.Fail("materials do not follow the coordinates");
        return out;
    }
    const size_t after_mat = mat ? mat + kXboxMat * nmat : coord + kCoord * ncoord;
    if (vinfo && vinfo != after_mat)
    {
        c.Fail("vector info does not follow the materials");
        return out;
    }
    if (after_mat > size)
    {
        c.Fail("the SGD's materials run past its end");
        return out;
    }

    out.resize(ps2_hdr, 0);
    const size_t ps2_coord = coord && keep_coords ? out.size() : 0;
    if (ps2_coord)
    {
        Append(out, b, base + coord, base + coord + kCoord * ncoord);
    }
    const size_t ps2_mat = mat ? out.size() : 0;
    std::vector<bool> mat_textured(nmat);
    std::vector<int32_t> mat_texture(nmat);
    for (uint32_t k = 0; k < nmat && c.ok(); k++)
    {
        bool textured = false;
        const size_t o = base + mat + kXboxMat * k;
        ConvertMaterial(c, b, o, tex, out, textured);
        mat_textured[k] = textured;
        mat_texture[k] = (int32_t)U32(c, b, o + 0x48);
    }

    /// The vector info: SgMapUnit() reads it whatever the meshes are, so an
    /// SGD without pools (the retail accessories) gets an empty one.
    const size_t ps2_vinfo = out.size();
    if (vinfo)
    {
        const uint32_t naddr = U32(c, b, base + vinfo);
        const size_t vsize = Align(4 + 16 * (size_t)naddr);
        const size_t blob_end = chains_start ? chains_start : vb_off;
        if (naddr == 0 || naddr > 16 || vinfo + vsize > blob_end)
        {
            c.Fail("vector info is malformed");
            return out;
        }
        const long long delta = (long long)ps2_vinfo - (long long)vinfo;
        Append(out, b, base + vinfo, base + vinfo + vsize);
        for (uint32_t k = 0; k < naddr; k++)
        {
            for (int f = 1; f < 4; f++)
            {
                const size_t o = 4 + 16 * (size_t)k + 4 * (size_t)f;
                const uint32_t v = U32(c, b, base + vinfo + o);
                if (v == 0)
                {
                    continue;
                }
                if (v < vinfo + vsize || v >= blob_end)
                {
                    c.Fail("vector pool offset %#llx lies outside the pools", v);
                    return out;
                }
                Poke32(out, ps2_vinfo + o, (uint32_t)((long long)v + delta));
            }
        }
        Append(out, b, base + vinfo + vsize, base + blob_end);
    }
    else
    {
        Put32(out, 3);
        for (int k = 0; k < 3; k++)
        {
            Put32(out, 4);
            Put32(out, 0);
            Put32(out, 0);
            Put32(out, 0);
        }
    }
    /// Xbox unit chains are only word aligned; PS2 ones sit on quadwords.
    Pad16(out);

    std::vector<uint32_t> new_heads(nblk, 0);
    for (uint32_t i = 0; i < nblk && c.ok(); i++)
    {
        if (heads[i] == 0)
        {
            continue;
        }
        new_heads[i] = (uint32_t)out.size();
        size_t p = base + heads[i];
        int64_t cur_mat = -1;
        int64_t last_mat_written = -1;
        for (int guard = 0; c.ok(); guard++)
        {
            const uint32_t next = U32(c, b, p);
            if (next == 0 || !c.ok())
            {
                break;
            }
            if (guard > 100000 || next < 12 || p + next > base + size)
            {
                c.Fail("unit chain of block %lld is broken", i);
                break;
            }
            const uint32_t cat = U32(c, b, p + 4);
            if (cat == 3)    /// COORDINATE
            {
                Append(out, b, p, p + 16);
                Poke32(out, out.size() - 16, 16);
            }
            else if (cat == 4)    /// BOUNDING_BOX
            {
                if (next != 0x90)
                {
                    c.Fail("bounding box unit of %lld bytes", next);
                    break;
                }
                Append(out, b, p, p + 0x90);
            }
            else if (cat == 2)    /// MATERIAL
            {
                const uint32_t m = U32(c, b, p + 8);
                if (m >= nmat)
                {
                    c.Fail("material unit names %lld of %lld", m, nmat);
                    break;
                }
                cur_mat = m;
            }
            else if (cat == 0 || cat == 1)
            {
                if (cur_mat < 0)
                {
                    c.Fail("mesh before any material");
                    break;
                }
                if (cur_mat != last_mat_written)
                {
                    MatUnit(out, (uint32_t)cur_mat);
                    last_mat_written = cur_mat;
                }
                const bool textured = mat_textured[(size_t)cur_mat];
                const uint32_t image =
                    textured ? tex.base + (uint32_t)mat_texture[(size_t)cur_mat]
                             : MikuPanBake::kNoTexture;
                ConvertMesh(c, b, base, p, base + vb_off, vb_size, textured, image,
                            tex.slot_info | MikuPanBake::kInfoXbox, vinfo != 0, out);
            }
            else
            {
                c.Fail("unit category %lld is not handled", cat);
                break;
            }
            p += next;
        }
        out.resize(out.size() + 16, 0);    /// the terminator unit
    }
    if (!c.ok())
    {
        return Bytes();
    }

    Poke32(out, 0, kPs2SgdVersion);
    out[4] = 0;    /// map flag
    out[5] = 0;    /// kind: drawn by SgSortUnit, like every character part
    out[6] = (uint8_t)nmat;
    out[7] = 0;
    Poke32(out, 8, (uint32_t)ps2_coord);
    Poke32(out, 12, (uint32_t)ps2_mat);
    Poke32(out, 16, (uint32_t)ps2_vinfo);
    Poke32(out, 20, nblk);
    for (uint32_t i = 0; i < nblk; i++)
    {
        Poke32(out, 0x18 + 4 * (size_t)i, new_heads[i]);
    }
    c.stats->sgds++;
    return out;
}

bool Finish(Ctx& c, std::string& error)
{
    error = c.error;
    return c.ok();
}

}// namespace

bool DecodeXpr(const Bytes& b, size_t base, size_t size, std::vector<Image>& images,
               std::string& error)
{
    Ctx c;
    Stats stats;
    c.stats = &stats;
    DecodeTextures(c, b, base, size, images);
    return Finish(c, error);
}

bool ConvertModel(const Bytes& mpx, uint32_t texture_base, uint32_t texture_count,
                  uint32_t slot_info, Bytes& out, Stats& stats, std::string& error)
{
    Ctx c;
    c.stats = &stats;
    const std::vector<Entry> entries = Pak(c, mpx);
    std::vector<Bytes> sgds;
    const TextureRange tex{texture_base, texture_count, slot_info};
    for (size_t k = 0; k < entries.size() && c.ok(); k++)
    {
        if (!Tag(mpx, entries[k].off, "\x60\x10"))
        {
            c.Fail("model pack entry %lld is not an Xbox SGD", (long long)k);
            break;
        }
        /// Only the body keeps its coordinates: DrawGirlSubObj() draws every
        /// other part with the body's, and the PS2 file gives them none.
        sgds.push_back(ConvertSgd(c, mpx, entries[k].off, entries[k].size, tex, k == 0));
    }
    if (c.ok())
    {
        out = RecordPak(sgds);
    }
    return Finish(c, error);
}

bool ConvertAccessories(const Bytes& acs, uint32_t slot_info, Bytes& out,
                        std::vector<Image>& images, Stats& stats, std::string& error)
{
    Ctx c;
    c.stats = &stats;
    const std::vector<Entry> e = Pak(c, acs);
    if (c.ok()
        && (e.size() != 5 || !Tag(acs, e[0].off, "XPR0") || !Tag(acs, e[2].off, "XPR0")))
    {
        c.Fail("not a retail accessory pack (%lld entries)", (long long)e.size());
    }
    if (!c.ok())
    {
        return Finish(c, error);
    }

    const uint32_t camera_base = (uint32_t)images.size();
    DecodeTextures(c, acs, e[0].off, e[0].size, images);
    const uint32_t light_base = (uint32_t)images.size();
    if (c.ok())
    {
        DecodeTextures(c, acs, e[2].off, e[2].size, images);
    }
    const uint32_t end = (uint32_t)images.size();

    std::vector<Bytes> sgds;
    const TextureRange ranges[3] = {
        {camera_base, light_base - camera_base, slot_info},
        {light_base, end - light_base, slot_info},
        {end, 0, slot_info},
    };
    const size_t which[3] = {1, 3, 4};
    for (int k = 0; k < 3 && c.ok(); k++)
    {
        sgds.push_back(
            ConvertSgd(c, acs, e[which[k]].off, e[which[k]].size, ranges[k], true));
    }
    if (c.ok())
    {
        out = RecordPak(sgds);
    }
    else
    {
        images.resize(camera_base);
    }
    return Finish(c, error);
}

}// namespace MikuPanXboxConvert

MIKUPAN_NAMESPACE_END
