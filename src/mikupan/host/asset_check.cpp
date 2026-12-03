#include "asset_check.h"

#include "data_jp/cd_file_dat.h"

#include <array>
#include <cstring>
#include <string_view>
#include <vector>

using MikuPanHost::Engine;
using MikuPanHost::Region;

static constexpr uint64_t kSectorSize = 2048;
static constexpr size_t kIndexEntrySize = 8;
static constexpr uint32_t kJapaneseMessageCategories = 53;

static uint32_t Read32(const unsigned char* p)
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16
        | uint32_t(p[3]) << 24;
}

static bool ReadAt(SDL_IOStream* io, uint64_t offset, void* buffer, size_t size)
{
    if (SDL_SeekIO(io, static_cast<Sint64>(offset), SDL_IO_SEEK_SET) < 0)
    {
        return false;
    }

    auto* dst = static_cast<unsigned char*>(buffer);
    while (size > 0)
    {
        const size_t got = SDL_ReadIO(io, dst, size);
        if (got == 0)
        {
            return false;
        }
        dst += got;
        size -= got;
    }

    return true;
}

static bool IsRetailJapaneseArchive(SDL_IOStream* archive, Sint64 size)
{
    /// A loose NTSC-U or PAL index can be paired with the Japanese IMG_BD
    /// by mistake. Identify the retail archive without trusting that index.
    constexpr Sint64 archive_size = 0x44830000;
    constexpr uint64_t message_sector = 0x330;
    constexpr uint32_t message_offsets_crc = 0x619b95c8;
    std::array<unsigned char, kJapaneseMessageCategories * 4> offsets;
    return size == archive_size
        && ReadAt(archive, message_sector * kSectorSize, offsets.data(), offsets.size())
        && SDL_crc32(0, offsets.data(), offsets.size()) == message_offsets_crc;
}

bool IsJapaneseDiscBoot(SDL_IOStream* system_cnf)
{
    char text[1024];
    const Sint64 size = system_cnf == nullptr ? -1 : SDL_GetIOSize(system_cnf);
    if (size <= 0 || size > Sint64(sizeof(text))
        || !ReadAt(system_cnf, 0, text, static_cast<size_t>(size)))
    {
        return false;
    }

    const auto trim = [](std::string_view field) {
        constexpr std::string_view whitespace = " \t\r";
        const auto first = field.find_first_not_of(whitespace);
        return first == field.npos ? std::string_view()
            : field.substr(first, field.find_last_not_of(whitespace) - first + 1);
    };
    const auto equals = [](std::string_view lhs, std::string_view rhs) {
        return lhs.size() == rhs.size()
            && SDL_strncasecmp(lhs.data(), rhs.data(), lhs.size()) == 0;
    };

    for (std::string_view lines(text, static_cast<size_t>(size)); !lines.empty();)
    {
        const auto end = lines.find('\n');
        const auto line = lines.substr(0, end);
        lines.remove_prefix(end == lines.npos ? lines.size() : end + 1);

        const auto separator = line.find('=');
        if (separator == line.npos || !equals(trim(line.substr(0, separator)), "BOOT2"))
        {
            continue;
        }

        auto path = trim(line.substr(separator + 1));
        if (path.ends_with(";1"))
        {
            path.remove_suffix(2);
        }
        constexpr std::string_view device = "cdrom0:";
        if (path.size() <= device.size()
            || !equals(path.substr(0, device.size()), device))
        {
            return false;
        }
        path.remove_prefix(device.size());
        return (path.front() == '\\' || path.front() == '/')
            && equals(path.substr(1), "SLPS_250.74");
    }

    return false;
}

bool RegionOfIndexSize(int64_t size, Region* region)
{
    for (const Engine* engine :
         {&MikuPanHost::GetUsEngine(), &MikuPanHost::GetEuEngine()})
    {
        if (size == int64_t(engine->file_count()) * int64_t(kIndexEntrySize))
        {
            *region = engine->region;
            return true;
        }
    }

    if (size == int64_t(MikuPanJp::FileCount) * int64_t(kIndexEntrySize))
    {
        *region = Region::JP;
        return true;
    }

    return false;
}

GameDataCheck CheckGameData(SDL_IOStream* index, SDL_IOStream* archive,
                            Region* region, DiscBoot boot)
{
    const Sint64 index_size = index != nullptr ? SDL_GetIOSize(index) : -1;
    const Sint64 archive_size = archive != nullptr ? SDL_GetIOSize(archive) : -1;

    if (index_size <= 0 || archive_size <= 0)
    {
        return GameDataCheck::Unreadable;
    }

    if (!RegionOfIndexSize(index_size, region))
    {
        return GameDataCheck::UnsupportedRelease;
    }

    const bool japanese = *region == Region::JP;
    if ((boot != DiscBoot::LooseFiles && (boot == DiscBoot::Japanese) != japanese)
        || (!japanese && IsRetailJapaneseArchive(archive, archive_size)))
    {
        return GameDataCheck::Mismatched;
    }

    std::vector<unsigned char> header(static_cast<size_t>(index_size));
    if (!ReadAt(index, 0, header.data(), header.size()))
    {
        return GameDataCheck::Unreadable;
    }

    for (size_t i = 0; i < header.size(); i += kIndexEntrySize)
    {
        const uint64_t start = uint64_t(Read32(&header[i])) * kSectorSize;
        const uint64_t size = Read32(&header[i + 4]);

        if (start > uint64_t(archive_size)
            || size > uint64_t(archive_size) - start)
        {
            return GameDataCheck::Mismatched;
        }
    }

    /// An archive of the other release may still be large enough for this
    /// index, so look at an entry that can be recognized: the message bank
    /// starts with a table of offsets into itself.
    const int message_file = japanese ? int(MikuPanJp::IG_MSG_OBJ)
        : (*region == Region::EU ? MikuPanHost::GetEuEngine()
                                 : MikuPanHost::GetUsEngine()).message_file;
    const unsigned char* entry =
        &header[size_t(message_file) * kIndexEntrySize];
    const uint64_t start = uint64_t(Read32(entry)) * kSectorSize;
    const uint32_t size = Read32(entry + 4);
    unsigned char first[4];

    if (size < sizeof(first))
    {
        return GameDataCheck::Mismatched;
    }

    if (!ReadAt(archive, start, first, sizeof(first)))
    {
        return GameDataCheck::Unreadable;
    }

    /// Categories may share text or be stored out of order.
    const uint32_t first_offset = Read32(first);
    if (first_offset < 200 || first_offset > 512 || first_offset % 4 != 0
        || first_offset > size
        || (japanese && first_offset != kJapaneseMessageCategories * 4))
    {
        return GameDataCheck::Mismatched;
    }

    std::vector<unsigned char> offsets(first_offset);
    if (!ReadAt(archive, start, offsets.data(), offsets.size()))
    {
        return GameDataCheck::Unreadable;
    }

    for (size_t i = 0; i < offsets.size(); i += 4)
    {
        const uint32_t offset = Read32(&offsets[i]);
        if (offset < first_offset || offset > size)
        {
            return GameDataCheck::Mismatched;
        }
    }

    if (!japanese)
    {
        return GameDataCheck::Playable;
    }

    /// The first rare-ghost thumbnail is at a different index in the other
    /// releases. Check its TIM2 signature at the location given by this index.
    entry = &header[size_t(MikuPanJp::REA00_LIST_TM2) * kIndexEntrySize];
    if (Read32(entry + 4) < 16)
    {
        return GameDataCheck::Mismatched;
    }

    unsigned char magic[4];
    if (!ReadAt(archive, uint64_t(Read32(entry)) * kSectorSize, magic, sizeof(magic)))
    {
        return GameDataCheck::Unreadable;
    }
    return std::memcmp(magic, "TIM2", sizeof(magic)) == 0
        ? GameDataCheck::RecognizedUnsupported : GameDataCheck::Mismatched;
}
