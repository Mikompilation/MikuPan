#include "mikupan/mikupan_region.h"
#include "mikupan_xbox_costume.h"

#include "mikupan/bake/mikupan_bake_format.h"
#include "mikupan/mikupan_config.h"
#include "mikupan/rendering/mikupan_baked_texture.h"
#include "mikupan/rendering/mikupan_gpu.h"
#include "mikupan_xbox_convert.h"

#include "spdlog/spdlog.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

/// Threads: the installed list, the loaded costume and Poll() belong to the
/// game thread. The import's worker only reads the Xbox folder and writes
/// into the user directory, and reports through g_job under its mutex.

MIKUPAN_NAMESPACE_BEGIN

namespace
{

using MikuPanXboxConvert::Bytes;
using MikuPanXboxConvert::Image;

/// --- The Xbox table -------------------------------------------------------
///
/// File names and sizes as the retail PAL default.xbe lists them. A size is
/// "unique" when no other costume file of that kind has it, which lets the
/// import recognise a file that was renamed (a modded copy keeps the
/// original m000_miku.mpx as "m000_miku - orig.mpx").

struct XboxFile
{
    const char *name;
    uint32_t size;
    bool unique;
};

struct Costume
{
    const char *key;  ///< bundle name under xbox/costumes/
    const char *name; ///< English, for the menus
    XboxFile mpx;
    XboxFile xpr;
    const char *acs;
};

constexpr XboxFile kMiku = {"m000_miku.mpx", 0x5cce0, true};
constexpr XboxFile kMiku2 = {"m000_miku2.mpx", 0x60280, true};
constexpr XboxFile kMiku4 = {"m000_miku4.mpx", 0x5eb40, true};
constexpr XboxFile kMiku5 = {"m000_miku5.mpx", 0x5c940, true};
constexpr XboxFile kMikuJ = {"m000_mikuj.mpx", 0x60650, true};

const Costume kCostumes[MIKUPAN_XBOX_COSTUME_COUNT] = {
    {"miku", "Normal (Xbox)", kMiku, {"m000_miku.xpr", 0x5c000, true}, "m000_miku.acs"},
    {"miku5", "China Dress", kMiku5, {"m000_miku5.xpr", 0x5d800, true}, "m000_miku.acs"},
    {"spe1", "Special 1 (Xbox)", kMiku2, {"m000_spe1.xpr", 0x66800, false}, "m000_miku.acs"},
    {"spe2", "Special 2 (Xbox)", kMiku2, {"m000_spe2.xpr", 0x66800, false}, "m000_miku.acs"},
    {"spe3", "Special 3 (Xbox)", kMiku2, {"m000_spe3.xpr", 0x66800, false}, "m000_miku.acs"},
    {"miku4", "Kimono (Red)", kMiku4, {"m000_miku4.xpr", 0x66800, false}, "m000_miku2.acs"},
    {"spe5", "Kimono (Blue)", kMiku4, {"m000_spe5.xpr", 0x66800, false}, "m000_miku2.acs"},
    {"spe6", "Kimono (Floral)", kMiku4, {"m000_spe6.xpr", 0x66800, false}, "m000_miku2.acs"},
    {"mikuj", "School Uniform", kMikuJ, {"m000_mikuj.xpr", 0x66800, false}, "m000_miku.acs"},
};

constexpr XboxFile kAnm = {"m000_miku.anm", 0x114aa0, true};

/// Model slots follow the player's black & white state, like the PS2
/// costume textures; accessory slots follow the map's, like m000_miku.acs.
constexpr uint32_t kModelInfo = MikuPanBake::kInfoBlackWhite | MikuPanBake::kInfoPlayerClut;
constexpr uint32_t kAccessoryInfo = MikuPanBake::kInfoBlackWhite;

/// --- Bundle ---------------------------------------------------------------

constexpr char kBundleMagic[4] = {'M', 'P', 'X', 'C'};
constexpr uint32_t kBundleVersion = 1;
constexpr uint32_t kBundleAccessories = 1;

struct BundleHeader
{
    char magic[4];
    uint32_t version;
    uint32_t costume;          ///< index into kCostumes
    uint32_t flags;            ///< kBundleAccessories
    uint32_t model_offset;     ///< PS2 .mpk
    uint32_t model_size;
    uint32_t accessory_offset; ///< PS2 .acs
    uint32_t accessory_size;
    uint32_t image_count;
    uint32_t image_offset;     ///< ImageEntry[image_count]
    uint32_t file_size;
    uint32_t reserved[5];
};
static_assert(sizeof(BundleHeader) == 64, "bundle header layout");

struct ImageEntry
{
    uint32_t offset; ///< RGBA8, width * height * 4 bytes
    uint16_t width;
    uint16_t height;
};
static_assert(sizeof(ImageEntry) == 8, "bundle image entry layout");

std::string BundleName(int index)
{
    return std::string("xbox/costumes/") + kCostumes[index].key + ".bin";
}

constexpr const char *kAnmName = "xbox/m000_miku.anm";

std::string UserPath(const std::string &relative)
{
    char path[1024];
    if (!MikuPan_ResolveUserPath(relative.c_str(), path, sizeof(path)))
    {
        return std::string();
    }
    return path;
}

bool LoadFile(const std::string &path, Bytes &out)
{
    size_t size = 0;
    void *data = path.empty() ? nullptr : SDL_LoadFile(path.c_str(), &size);
    if (data == nullptr)
    {
        return false;
    }
    const uint8_t *bytes = static_cast<const uint8_t *>(data);
    out.assign(bytes, bytes + size);
    SDL_free(data);
    return true;
}

int64_t FileSize(const std::string &path)
{
    SDL_PathInfo info;
    if (path.empty() || !SDL_GetPathInfo(path.c_str(), &info)
        || info.type != SDL_PATHTYPE_FILE)
    {
        return -1;
    }
    return (int64_t)info.size;
}

/// Every range of a bundle, checked before anything is read from it.
bool ValidBundle(const Bytes &b, int index, BundleHeader &h)
{
    if (b.size() < sizeof(BundleHeader))
    {
        return false;
    }
    std::memcpy(&h, b.data(), sizeof(h));
    const auto inside = [&b](uint64_t offset, uint64_t size) {
        return offset <= b.size() && size <= b.size() - offset;
    };
    if (std::memcmp(h.magic, kBundleMagic, 4) != 0 || h.version != kBundleVersion
        || h.costume != (uint32_t)index || h.file_size != b.size()
        || h.model_size == 0 || !inside(h.model_offset, h.model_size)
        || !inside(h.accessory_offset, h.accessory_size)
        || ((h.flags & kBundleAccessories) != 0) != (h.accessory_size != 0)
        || h.image_count == 0 || h.image_count > 4096
        || !inside(h.image_offset, (uint64_t)h.image_count * sizeof(ImageEntry)))
    {
        return false;
    }
    for (uint32_t i = 0; i < h.image_count; i++)
    {
        ImageEntry e;
        std::memcpy(&e, &b[h.image_offset + i * sizeof(ImageEntry)], sizeof(e));
        if (e.width == 0 || e.height == 0
            || !inside(e.offset, (uint64_t)e.width * e.height * 4))
        {
            return false;
        }
    }
    return true;
}

/// --- Installed costumes and the loaded one --------------------------------

bool g_scanned = false;
bool g_installed[MIKUPAN_XBOX_COSTUME_COUNT];
/// Bumped by every finished import: a loaded costume from an older
/// generation is read again.
uint32_t g_generation = 1;

struct Loaded
{
    int index = -1;
    uint32_t generation = 0;
    Bytes bundle;
    BundleHeader header{};
    std::vector<unsigned int> textures; ///< per image, 0 until created
};

Loaded g_loaded;
Bytes g_anm;
uint32_t g_anm_generation = 0;

void Scan()
{
    g_scanned = true;
    const bool anm = FileSize(UserPath(kAnmName)) == (int64_t)kAnm.size;
    int count = 0;
    for (int i = 0; i < MIKUPAN_XBOX_COSTUME_COUNT; i++)
    {
        g_installed[i] = false;
        if (!anm)
        {
            continue;
        }
        const std::string path = UserPath(BundleName(i));
        SDL_IOStream *io = path.empty() ? nullptr : SDL_IOFromFile(path.c_str(), "rb");
        if (io == nullptr)
        {
            continue;
        }
        BundleHeader h{};
        const bool read = SDL_ReadIO(io, &h, sizeof(h)) == sizeof(h);
        const Sint64 size = SDL_GetIOSize(io);
        SDL_CloseIO(io);
        g_installed[i] = read && std::memcmp(h.magic, kBundleMagic, 4) == 0
                         && h.version == kBundleVersion && h.costume == (uint32_t)i
                         && size == (Sint64)h.file_size;
        count += g_installed[i] ? 1 : 0;
    }
    if (count != 0)
    {
        spdlog::info("Xbox costumes: {} of {} installed", count,
                     MIKUPAN_XBOX_COSTUME_COUNT);
    }
}

bool Installed(int index)
{
    if (!g_scanned)
    {
        Scan();
    }
    return index >= 0 && index < MIKUPAN_XBOX_COSTUME_COUNT && g_installed[index];
}

void ReleaseTextures()
{
    for (unsigned int &t : g_loaded.textures)
    {
        if (t != 0)
        {
            MikuPan_GPUReleaseTexture(t);
            t = 0;
        }
    }
}

/// --- The import -----------------------------------------------------------

std::string Lower(std::string s)
{
    for (char &c : s)
    {
        c = (char)std::tolower((unsigned char)c);
    }
    return s;
}

bool IsDirectory(const std::string &path)
{
    SDL_PathInfo info;
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

std::string Join(const std::string &dir, const std::string &name)
{
    if (dir.empty() || dir.back() == '/' || dir.back() == '\\')
    {
        return dir + name;
    }
    return dir + "/" + name;
}

SDL_EnumerationResult SDLCALL CollectName(void *userdata, const char *dirname,
                                          const char *fname)
{
    (void)dirname;
    static_cast<std::vector<std::string> *>(userdata)->emplace_back(fname);
    return SDL_ENUM_CONTINUE;
}

std::vector<std::string> List(const std::string &dir)
{
    std::vector<std::string> names;
    SDL_EnumerateDirectory(dir.c_str(), CollectName, &names);
    std::sort(names.begin(), names.end());
    return names;
}

std::string Extension(const std::string &name)
{
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? std::string() : Lower(name.substr(dot));
}

/// The folder holding the player models: any folder with .mpx and .xpr
/// files in it. Anything from the game's root down is accepted, and a
/// dumped disc is often one folder deeper than it looks, so the search goes
/// a few levels down before it gives up.
bool IsModelFolder(const std::string &dir)
{
    bool mpx = false;
    bool xpr = false;
    for (const std::string &n : List(dir))
    {
        const std::string ext = Extension(n);
        mpx = mpx || ext == ".mpx";
        xpr = xpr || ext == ".xpr";
    }
    return mpx && xpr;
}

std::string FindModelFolder(std::string chosen)
{
    while (chosen.size() > 1 && (chosen.back() == '/' || chosen.back() == '\\'))
    {
        chosen.pop_back();
    }
    if (!IsDirectory(chosen))
    {
        return std::string();
    }
    std::deque<std::pair<std::string, int>> queue = {{chosen, 0}};
    int visited = 0;
    while (!queue.empty() && visited < 600)
    {
        const auto [dir, depth] = queue.front();
        queue.pop_front();
        visited++;
        if (IsModelFolder(dir))
        {
            return dir;
        }
        if (depth >= 6)
        {
            continue;
        }
        for (const std::string &n : List(dir))
        {
            const std::string sub = Join(dir, n);
            if (IsDirectory(sub))
            {
                queue.emplace_back(sub, depth + 1);
            }
        }
    }
    return std::string();
}

/// A file of `dir` by name, ignoring case, with the size the table gives;
/// failing that any m000_ file with that size and extension when the size
/// is the costume's own; failing that the name whatever its size (another
/// revision of the disc), which the converter then judges.
std::string FindFile(const std::string &dir, const XboxFile &file)
{
    const std::vector<std::string> names = List(dir);
    const std::string want = Lower(file.name);
    std::string by_name;
    for (const std::string &n : names)
    {
        if (Lower(n) == want)
        {
            by_name = Join(dir, n);
            if (FileSize(by_name) == (int64_t)file.size)
            {
                return by_name;
            }
        }
    }
    if (file.unique)
    {
        const std::string ext = Extension(file.name);
        for (const std::string &n : names)
        {
            const std::string path = Join(dir, n);
            if (Lower(n).rfind("m000_", 0) == 0 && Extension(n) == ext
                && FileSize(path) == (int64_t)file.size)
            {
                return path;
            }
        }
    }
    return by_name;
}

/// The Xbox m000_miku.anm: a pak of the motion top, the motions and the
/// morphs (types 3, 0, 1), like the PS2 one.
bool ValidAnm(const Bytes &b)
{
    if (b.size() != kAnm.size || b.size() < 16)
    {
        return false;
    }
    uint32_t n;
    std::memcpy(&n, b.data(), 4);
    size_t off = 16;
    const uint32_t types[3] = {3, 0, 1};
    if (n != 3)
    {
        return false;
    }
    for (uint32_t i = 0; i < n; i++)
    {
        uint32_t size;
        uint32_t type;
        if (off + 16 > b.size())
        {
            return false;
        }
        std::memcpy(&size, &b[off], 4);
        std::memcpy(&type, &b[off + 4], 4);
        if (type != types[i] || off + 16 + (size_t)size > b.size())
        {
            return false;
        }
        off += 16 + (size_t)size;
    }
    return true;
}

/// Into the user directory through a temporary file, so a half-written file
/// is never where the game looks.
bool Save(const std::string &relative, const Bytes &data, std::string &error)
{
    const std::string path = UserPath(relative);
    if (path.empty())
    {
        error = "could not create a folder for it";
        return false;
    }
    const std::string part = path + ".part";
    if (!SDL_SaveFile(part.c_str(), data.data(), data.size())
        || !SDL_RenamePath(part.c_str(), path.c_str()))
    {
        error = SDL_GetError();
        SDL_RemovePath(part.c_str());
        return false;
    }
    return true;
}

void Put32(Bytes &out, size_t o, uint32_t v)
{
    std::memcpy(&out[o], &v, 4);
}

Bytes MakeBundle(int index, const Bytes &model, const Bytes &accessories,
                 const std::vector<Image> &images)
{
    BundleHeader h{};
    std::memcpy(h.magic, kBundleMagic, 4);
    h.version = kBundleVersion;
    h.costume = (uint32_t)index;
    h.flags = accessories.empty() ? 0 : kBundleAccessories;
    h.image_count = (uint32_t)images.size();
    h.image_offset = sizeof(BundleHeader);
    h.model_offset = h.image_offset + h.image_count * (uint32_t)sizeof(ImageEntry);
    h.model_size = (uint32_t)model.size();
    h.accessory_offset = h.model_offset + h.model_size;
    h.accessory_size = (uint32_t)accessories.size();

    Bytes out(h.accessory_offset + h.accessory_size, 0);
    std::memcpy(&out[h.model_offset], model.data(), model.size());
    if (!accessories.empty())
    {
        std::memcpy(&out[h.accessory_offset], accessories.data(), accessories.size());
    }
    for (uint32_t i = 0; i < h.image_count; i++)
    {
        const Image &img = images[i];
        const ImageEntry e = {(uint32_t)out.size(), (uint16_t)img.width,
                              (uint16_t)img.height};
        std::memcpy(&out[h.image_offset + i * sizeof(ImageEntry)], &e, sizeof(e));
        out.insert(out.end(), img.rgba.begin(), img.rgba.end());
    }
    h.file_size = (uint32_t)out.size();
    std::memcpy(out.data(), &h, sizeof(h));
    return out;
}

/// The worker is detached: it is never waited for, so quitting mid-import
/// just leaves a .part file behind.
struct Job
{
    std::mutex mutex;
    std::atomic<bool> running{false};
    std::atomic<bool> finished{false};
    std::string status;   ///< guarded by mutex
    int converted = 0;
    int missing = 0;
    int failed = 0;
    int without_accessories = 0;
    bool fatal = false;   ///< status already says what went wrong
};

Job g_job;

void SetStatus(const std::string &text)
{
    std::lock_guard<std::mutex> lock(g_job.mutex);
    g_job.status = text;
}

void FailJob(const std::string &text)
{
    std::lock_guard<std::mutex> lock(g_job.mutex);
    g_job.fatal = true;
    g_job.status = text;
    g_job.finished = true;
}

/// Converts one costume; false (and why) when it cannot be.
bool ImportCostume(int index, const std::string &dir, std::string &why, bool &accessories)
{
    const Costume &c = kCostumes[index];
    const std::string mpx_path = FindFile(dir, c.mpx);
    const std::string xpr_path = FindFile(dir, c.xpr);
    Bytes mpx;
    Bytes xpr;
    if (mpx_path.empty() || xpr_path.empty())
    {
        why = "missing";
        return false;
    }
    if (!LoadFile(mpx_path, mpx) || !LoadFile(xpr_path, xpr))
    {
        why = SDL_GetError();
        return false;
    }

    std::vector<Image> images;
    if (!MikuPanXboxConvert::DecodeXpr(xpr, 0, xpr.size(), images, why))
    {
        why = xpr_path + ": " + why;
        return false;
    }
    Bytes model;
    MikuPanXboxConvert::Stats stats;
    if (!MikuPanXboxConvert::ConvertModel(mpx, 0, (uint32_t)images.size(), kModelInfo,
                                          model, stats, why))
    {
        why = mpx_path + ": " + why;
        return false;
    }

    /// The accessories are a bonus: the prototype disc's are in an older
    /// layout, and without them the PS2 camera and flashlight are used.
    Bytes acs_out;
    const std::string acs_path = FindFile(dir, {c.acs, 0, false});
    Bytes acs;
    if (!acs_path.empty() && LoadFile(acs_path, acs))
    {
        MikuPanXboxConvert::Stats acs_stats;
        std::string acs_why;
        if (!MikuPanXboxConvert::ConvertAccessories(acs, kAccessoryInfo, acs_out, images,
                                                    acs_stats, acs_why))
        {
            spdlog::info("Xbox costumes: {} not used ({}); the PS2 accessories stand in",
                         acs_path, acs_why);
            acs_out.clear();
        }
    }
    accessories = !acs_out.empty();

    if (model.size() + acs_out.size() > MIKUPAN_PLAYER_FILE_BLOCK)
    {
        why = "the converted model is too large for the player's memory";
        return false;
    }

    const Bytes bundle = MakeBundle(index, model, acs_out, images);
    if (!Save(BundleName(index), bundle, why))
    {
        return false;
    }
    spdlog::info("Xbox costumes: {} from {} and {}: {} SGDs, {} meshes in {} batches, "
                 "{} images, {} bytes of model, {} of accessories",
                 c.name, mpx_path, xpr_path, stats.sgds, stats.meshes, stats.batches,
                 images.size(), model.size(), acs_out.size());
    return true;
}

void ImportThread(std::string chosen)
{
    SetStatus("Looking for the game's files...");
    const std::string dir = FindModelFolder(chosen);
    if (dir.empty())
    {
        spdlog::warn("Xbox costumes: no folder of .mpx and .xpr files under {}", chosen);
        FailJob("That folder does not hold the Xbox game. Choose the one with "
                "default.xbe in it.");
        return;
    }
    spdlog::info("Xbox costumes: importing from {}", dir);

    /// The morphs of the Xbox meshes: without them blinking and hand grips
    /// would pull at the wrong vertices, so nothing is imported.
    const size_t cut = dir.find_last_of("/\\");
    const std::string anm_dir =
        cut == std::string::npos ? std::string() : Join(dir.substr(0, cut), "anm");
    const std::string anm_path = anm_dir.empty() ? std::string() : FindFile(anm_dir, kAnm);
    Bytes anm;
    if (anm_path.empty() || !LoadFile(anm_path, anm) || !ValidAnm(anm))
    {
        spdlog::warn("Xbox costumes: no Xbox m000_miku.anm beside {}", dir);
        FailJob("The game's animation file (3ddata/man/anm/m000_miku.anm) is "
                "missing, so nothing was imported.");
        return;
    }
    std::string why;
    if (!Save(kAnmName, anm, why))
    {
        spdlog::warn("Xbox costumes: cannot write {}: {}", kAnmName, why);
        FailJob("The animation file could not be written: " + why);
        return;
    }

    for (int i = 0; i < MIKUPAN_XBOX_COSTUME_COUNT; i++)
    {
        {
            char text[160];
            std::snprintf(text, sizeof(text), "Converting %s (%d of %d)...",
                          kCostumes[i].name, i + 1, MIKUPAN_XBOX_COSTUME_COUNT);
            SetStatus(text);
        }
        bool accessories = false;
        why.clear();
        const bool ok = ImportCostume(i, dir, why, accessories);
        std::lock_guard<std::mutex> lock(g_job.mutex);
        if (ok)
        {
            g_job.converted++;
            g_job.without_accessories += accessories ? 0 : 1;
        }
        else if (why == "missing")
        {
            spdlog::info("Xbox costumes: {} is not in that copy", kCostumes[i].name);
            g_job.missing++;
        }
        else
        {
            spdlog::warn("Xbox costumes: {} failed: {}", kCostumes[i].name, why);
            g_job.failed++;
        }
    }
    g_job.finished = true;
}

}// namespace

MIKUPAN_EXTERN_C {

int MikuPan_IsXboxCostume(int costume)
{
    return costume >= MIKUPAN_PS2_COSTUME_COUNT && costume < MIKUPAN_COSTUME_COUNT;
}

int MikuPan_CostumeInstalled(int costume)
{
    if (costume >= 0 && costume < MIKUPAN_PS2_COSTUME_COUNT)
    {
        return 1;
    }
    return MikuPan_IsXboxCostume(costume)
           && Installed(costume - MIKUPAN_PS2_COSTUME_COUNT);
}

const char *MikuPan_XboxCostumeName(int costume)
{
    return MikuPan_IsXboxCostume(costume)
               ? kCostumes[costume - MIKUPAN_PS2_COSTUME_COUNT].name
               : "";
}

int MikuPan_XboxCostumeInstalledCount(void)
{
    int count = 0;
    for (int i = 0; i < MIKUPAN_XBOX_COSTUME_COUNT; i++)
    {
        count += Installed(i) ? 1 : 0;
    }
    return count;
}

int MikuPan_CostumeStep(int costume, int ps2_last, int direction)
{
    int list[MIKUPAN_COSTUME_COUNT];
    int n = 0;
    ps2_last = std::clamp(ps2_last, 0, MIKUPAN_PS2_COSTUME_COUNT - 1);
    for (int i = 0; i <= ps2_last; i++)
    {
        list[n++] = i;
    }
    for (int i = 0; i < MIKUPAN_XBOX_COSTUME_COUNT; i++)
    {
        if (Installed(i))
        {
            list[n++] = MIKUPAN_PS2_COSTUME_COUNT + i;
        }
    }
    int at = 0;
    for (int i = 0; i < n; i++)
    {
        if (list[i] == costume)
        {
            at = i;
            break;
        }
    }
    at = (at + (direction < 0 ? n - 1 : 1)) % n;
    return list[at];
}

int MikuPan_XboxCostumeBegin(int costume, unsigned int ps2_accessory_size)
{
    const int index = costume - MIKUPAN_PS2_COSTUME_COUNT;
    if (!MikuPan_IsXboxCostume(costume) || !Installed(index))
    {
        return 0;
    }

    if (g_loaded.index != index || g_loaded.generation != g_generation)
    {
        ReleaseTextures();
        g_loaded = Loaded();
        Bytes bundle;
        BundleHeader h{};
        if (!LoadFile(UserPath(BundleName(index)), bundle)
            || !ValidBundle(bundle, index, h))
        {
            spdlog::error("Xbox costume {} cannot be read; loading Normal instead",
                          kCostumes[index].name);
            return 0;
        }
        g_loaded.index = index;
        g_loaded.generation = g_generation;
        g_loaded.bundle = std::move(bundle);
        g_loaded.header = h;
        g_loaded.textures.assign(h.image_count, 0);
    }
    if (g_anm_generation != g_generation)
    {
        g_anm.clear();
        if (!LoadFile(UserPath(kAnmName), g_anm) || !ValidAnm(g_anm))
        {
            g_anm.clear();
        }
        g_anm_generation = g_generation;
    }

    const BundleHeader &h = g_loaded.header;
    const uint64_t accessories =
        h.accessory_size != 0 ? h.accessory_size : (uint64_t)ps2_accessory_size;
    if (g_anm.empty() || g_anm.size() > MIKUPAN_PLAYER_ANM_BLOCK
        || (uint64_t)h.model_size + accessories > MIKUPAN_PLAYER_FILE_BLOCK)
    {
        spdlog::error("Xbox costume {} does not fit the player's memory or misses its "
                      "animations; loading Normal instead",
                      kCostumes[index].name);
        return 0;
    }

    /// What a costume's texture list does on the PS2 path: its TIM2 files
    /// uploaded colour CLUTs.
    MikuPan_BakedTexture_SetPlayerBlackWhite(0);
    spdlog::info("Loading Xbox costume {}", kCostumes[index].name);
    return 1;
}

unsigned int MikuPan_XboxCostumeCopyModel(void *dst)
{
    const BundleHeader &h = g_loaded.header;
    if (g_loaded.index < 0 || dst == nullptr)
    {
        return 0;
    }
    std::memcpy(dst, &g_loaded.bundle[h.model_offset], h.model_size);
    return h.model_size;
}

unsigned int MikuPan_XboxCostumeCopyAccessories(void *dst)
{
    const BundleHeader &h = g_loaded.header;
    if (g_loaded.index < 0 || dst == nullptr || h.accessory_size == 0)
    {
        return 0;
    }
    std::memcpy(dst, &g_loaded.bundle[h.accessory_offset], h.accessory_size);
    return h.accessory_size;
}

unsigned int MikuPan_XboxCostumeCopyAnimation(void *dst)
{
    if (g_anm.empty() || dst == nullptr)
    {
        return 0;
    }
    std::memcpy(dst, g_anm.data(), g_anm.size());
    return (unsigned int)g_anm.size();
}

unsigned int MikuPan_XboxCostumeTexture(unsigned int id)
{
    if (g_loaded.index < 0 || id >= g_loaded.textures.size())
    {
        return 0;
    }
    unsigned int &texture = g_loaded.textures[id];
    if (texture == 0)
    {
        ImageEntry e;
        std::memcpy(&e,
                    &g_loaded.bundle[g_loaded.header.image_offset + id * sizeof(ImageEntry)],
                    sizeof(e));
        texture = MikuPan_GPUCreateTextureRGBA8(e.width, e.height,
                                                &g_loaded.bundle[e.offset],
                                                e.width * 4, 1, 0);
    }
    return texture;
}

void MikuPan_XboxCostumePoll(void)
{
    if (!g_job.finished.exchange(false))
    {
        return;
    }
    g_job.running = false;
    g_generation++;
    Scan();

    std::lock_guard<std::mutex> lock(g_job.mutex);
    if (g_job.fatal)
    {
        return; /// the worker's own message stands
    }
    char text[256];
    if (g_job.converted == 0)
    {
        std::snprintf(text, sizeof(text),
                      "Nothing was imported: none of the Xbox costumes are in that "
                      "copy of the game.");
    }
    else
    {
        const int installed = MikuPan_XboxCostumeInstalledCount();
        std::snprintf(text, sizeof(text), "Imported %d costume%s; %d of %d are installed.%s%s",
                      g_job.converted, g_job.converted == 1 ? "" : "s", installed,
                      MIKUPAN_XBOX_COSTUME_COUNT,
                      g_job.failed != 0
                          ? " Some could not be converted; the log says which."
                          : "",
                      g_job.without_accessories != 0
                          ? " This copy's camera and flashlight models are too old to "
                            "use, so the PS2 ones stand in."
                          : "");
    }
    g_job.status = text;
    spdlog::info("Xbox costumes: import done -- {} converted, {} missing, {} failed",
                 g_job.converted, g_job.missing, g_job.failed);
}

void MikuPan_XboxCostumeShutdown(void)
{
    ReleaseTextures();
    g_loaded = Loaded();
}

}// MIKUPAN_EXTERN_C

namespace MikuPanXbox
{

bool StartImport(const std::string &folder)
{
    if (g_job.running.load())
    {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(g_job.mutex);
        g_job.status.clear();
        g_job.converted = 0;
        g_job.missing = 0;
        g_job.failed = 0;
        g_job.without_accessories = 0;
        g_job.fatal = false;
    }
    g_job.finished = false;
    g_job.running = true;
    std::thread(ImportThread, folder).detach();
    return true;
}

bool ImportRunning()
{
    return g_job.running.load();
}

std::string ImportStatus()
{
    std::lock_guard<std::mutex> lock(g_job.mutex);
    return g_job.status;
}

}// namespace MikuPanXbox

MIKUPAN_NAMESPACE_END
