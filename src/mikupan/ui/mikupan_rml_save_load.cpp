#include "mikupan/mikupan_region.h"
#include "mikupan/ui/mikupan_rml_save_load.h"
#include "mikupan/ui/mikupan_rmlui.h"
#include "mikupan/save/mikupan_save_paths.h"

#include "common.h"
#include "enums.h"
#include "graphics/graph2d/message.h"
#include "graphics/graph2d/tim2.h"
#include "ingame/event/ev_load.h"
#include "ingame/info/inf_disp.h"
#include "ingame/menu/ig_menu.h"
#include "main/glob.h"
#include "mc/mc.h"
#include "mc/mc_exec.h"
#include "mc/mc_main.h"
#include "mikupan/mikupan_config.h"
#include "mikupan/mikupan_i18n.h"
#include "mikupan/mikupan_memory.h"
#include "mikupan/mikupan_utils.h"
#include "mikupan/mikupan_screenshot.h"
#include "mikupan/io/mikupan_file.h"
#include "os/eeiop/cdvd/eecdvd.h"

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>
#include "RmlUi/Core.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/EventListener.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <vector>


MIKUPAN_NAMESPACE_BEGIN

int MikuPan_ReadResolvedFramebufferRGBA8TopLeft(int width,
                                                int height,
                                                unsigned char* out_rgba);

extern SPRT_DAT msel_sprt[148];

struct MikuPanSaveGameplayData
{
    INGAME_WRK ingame{};
    CAM_CUSTOM_WRK camera{};
    std::array<u_char, sizeof(poss_item)> items{};
    bool available = false;
};

struct MikuPanChapterCardRequest
{
    std::filesystem::path cache_path;
    std::vector<unsigned char> package_data;
    int mission = -1;
    int language = 0;
    int load_id = -1;
    bool complete = false;
    bool failed = false;
};

struct MikuPanSaveLoadFilmHeaderRequest
{
    std::filesystem::path cache_path;
    std::vector<unsigned char> package_data;
    int load_id = -1;
    bool complete = false;
    bool failed = false;
};

struct MikuPanSaveEntry
{
    std::filesystem::path path;
    std::filesystem::path thumbnail_path;
    std::string night_name;
    std::string room_name;
    std::string saved_at;
    MC_GAME_HEADER header{};
    MikuPanSaveGameplayData gameplay{};
    std::time_t modified_time = 0;
    int file_number = -1;
    int display_slot_number = -1;
    bool mikupan_save = false;
};

class MikuPanSaveLoadSelectionListener final : public Rml::EventListener
{
public:
    MikuPanSaveLoadSelectionListener(int in_selection, bool in_activate)
        : selection(in_selection), activate(in_activate)
    {
    }

    void ProcessEvent(Rml::Event& event) override;

private:
    int selection = 0;
    bool activate = false;
};

class MikuPanSaveLoadCancelListener final : public Rml::EventListener
{
public:
    void ProcessEvent(Rml::Event& event) override;
};

class MikuPanSaveLoadExitSelectionListener final : public Rml::EventListener
{
public:
    void ProcessEvent(Rml::Event& event) override;
};

class MikuPanSaveLoadConfirmListener final : public Rml::EventListener
{
public:
    explicit MikuPanSaveLoadConfirmListener(bool in_confirm)
        : confirm(in_confirm)
    {
    }

    void ProcessEvent(Rml::Event& event) override;

private:
    bool confirm = false;
};

enum class MikuPanSaveLoadDialogMode
{
    None,
    Entry,
    NewSave,
    SaveComplete
};

struct MikuPanRmlSaveLoadState
{
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;
    Rml::Element* root = nullptr;
    Rml::Element* film_strip = nullptr;
    Rml::Element* title = nullptr;
    Rml::Element* exit_button = nullptr;
    Rml::Element* exit_label = nullptr;
    Rml::Element* list = nullptr;
    Rml::Element* detail = nullptr;
    Rml::Element* status = nullptr;
    Rml::Element* confirm_dialog = nullptr;
    Rml::Element* confirm_message = nullptr;
    Rml::Element* confirm_yes = nullptr;
    Rml::Element* confirm_yes_label = nullptr;
    Rml::Element* confirm_no = nullptr;
    std::vector<MikuPanSaveEntry> entries;
    std::vector<std::unique_ptr<Rml::EventListener>> static_listeners;
    std::vector<std::unique_ptr<Rml::EventListener>> dynamic_listeners;
    std::vector<unsigned char> preview_pixels;
    int selected = 0;
    int detail_selection = -2;
    int confirm_entry = -1;
    int confirm_selection = 1;
    int queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_NONE;
    int language = 0;
    bool initialized = false;
    bool open = false;
    bool save_mode = false;
    MikuPanSaveLoadDialogMode dialog_mode = MikuPanSaveLoadDialogMode::None;
    bool exit_selected = false;
    bool mc_active = false;
    bool detail_icons_ready = false;
};

static MikuPanRmlSaveLoadState g_save_load;
static std::vector<MikuPanChapterCardRequest> g_chapter_card_requests;
static int g_chapter_card_active_request = -1;
static MikuPanSaveLoadFilmHeaderRequest g_film_header_request;
/// The other menus' copy, in the user folder: theirs cannot ask the memory
/// card code for the save folder (mcSetPathDir changes its state).
static MikuPanSaveLoadFilmHeaderRequest g_menu_film_header_request;
static constexpr int kPreviewWidth = 320;
static constexpr int kPreviewHeight = 180;
static constexpr int kChapterCardWidth = 640;
static constexpr int kChapterCardHeight = 448;
static bool MikuPan_RmlSaveLoadPreviewUsable(
    const std::vector<unsigned char>& pixels)
{
    const size_t expected_size = static_cast<size_t>(
        kPreviewWidth * kPreviewHeight * 4);
    if (pixels.size() != expected_size)
    {
        return false;
    }

    size_t sampled = 0;
    size_t visible = 0;
    for (size_t pixel = 0; pixel < expected_size; pixel += 64)
    {
        const unsigned char red = pixels[pixel];
        const unsigned char green = pixels[pixel + 1];
        const unsigned char blue = pixels[pixel + 2];
        sampled++;
        if (std::max({red, green, blue}) > 10)
        {
            visible++;
        }
    }

    return sampled > 0 && visible * 200 >= sampled;
}

static Rml::Element* MikuPan_RmlSaveLoadGetElement(const char* id)
{
    return g_save_load.document != nullptr
        ? g_save_load.document->GetElementById(id)
        : nullptr;
}

enum MikuPanSaveLoadString
{
    kSaveLoadStrSaveFile,
    kSaveLoadStrLoadFile,
    kSaveLoadStrBackHint,
    kSaveLoadStrControlsHint,
    kSaveLoadStrYes,
    kSaveLoadStrNo,
    kSaveLoadStrOk,
    kSaveLoadStrSaveComplete,
    kSaveLoadStrConfirmNewSave,
    kSaveLoadStrConfirmReplace,
    kSaveLoadStrConfirmLoad,
    kSaveLoadStrCreateNewSave,
    kSaveLoadStrNoSaveFilesFound,
    kSaveLoadStrCreateNewSaveFile,
    kSaveLoadStrNoSaveSelected,
    kSaveLoadStrSelectSaveHint,
    kSaveLoadStrSaveModeHint,
    kSaveLoadStrLoadModeEmptyHint,
    kSaveLoadStrSelectToContinue,
    kSaveLoadStrSaveNotReady,
    kSaveLoadStrCouldNotCreateFolder,
    kSaveLoadStrCouldNotOpenSave,
    kSaveLoadStrCouldNotWriteSave,
    kSaveLoadStrSaveDataUpdated,
    kSaveLoadStrLoadNotReady,
    kSaveLoadStrInvalidSize,
    kSaveLoadStrCouldNotReadSave,
    kSaveLoadStrCorrupt,
    kSaveLoadStrIntro,
    kSaveLoadStrNight1st,
    kSaveLoadStrNight2nd,
    kSaveLoadStrNight3rd,
    kSaveLoadStrNight4th,
    kSaveLoadStrClearData,
    kSaveLoadStrPrologue,
    kSaveLoadStrNightPrefix,
    kSaveLoadStrRoomPrefix,
    kSaveLoadStrNormal,
    kSaveLoadStrNightmare,
    kSaveLoadStrDifficultyPrefix,
    kSaveLoadStrUnknownDate,
    kSaveLoadStrLegacySave,
    kSaveLoadStrSavePrefix,
    kSaveLoadStrClearPrefix,
    kSaveLoadStrItemDataUnavailable,
    kSaveLoadStrPlayLabel,
    kSaveLoadStrShotsLabel,
    kSaveLoadStrPointsLabel,
    kSaveLoadStrCount
};

static const char* MikuPan_RmlSaveLoadTr(MikuPanSaveLoadString id)
{
    static const char* const kStrings[kSaveLoadStrCount] = {
        "SAVE FILE", "LOAD FILE", "Back: Y / Esc",
        "Move: D-Pad / Stick&#160;&#160;&#160; Select: A / Enter",
        "Yes", "No", "OK", "Save Complete.",
        "Create a new save file?", "Replace this save?", "Load this save?",
        "Create a new save", "No save files found.", "Create a new save file",
        "No save selected", "Select a save from the list above.",
        "Create a new save or select an existing save to replace.",
        "No save files were found.", "Select a save to continue.",
        "Save system is not ready.", "Could not create the save folder.",
        "Could not open the save file.", "Could not write the save file.",
        "Save data updated.", "Load system is not ready.",
        "This save file has an invalid size.",
        "Could not read the save file.", "The save file is corrupt.",
        "Intro", "1st Night", "2nd Night", "3rd Night", "4th Night",
        "Clear Data", "Prologue", "Night", "Room",
        "Normal", "Nightmare", "Difficulty",
        "Unknown date", "Legacy Save", "Save", "Clear",
        "Item data unavailable", "Play", "Shots", "Points",
    };

    return MikuPan_Translate(kStrings[id]);
}

static void MikuPan_RmlSaveLoadSetHidden(Rml::Element* element, bool hidden)
{
    if (element != nullptr)
    {
        element->SetClass("hidden", hidden);
    }
}

static std::string MikuPan_RmlSaveLoadEscape(const std::string& value,
                                             bool attribute)
{
    std::string escaped;
    escaped.reserve(value.size() + 16);
    for (char ch : value)
    {
        switch (ch)
        {
        case '&':
            escaped += "&amp;";
            break;
        case '<':
            escaped += "&lt;";
            break;
        case '>':
            escaped += "&gt;";
            break;
        case '"':
            escaped += attribute ? "&quot;" : "\"";
            break;
        default:
            escaped += ch;
            break;
        }
    }
    return escaped;
}

static std::time_t MikuPan_RmlSaveLoadToTimeT(
    std::filesystem::file_time_type file_time)
{
    const auto system_time = std::chrono::time_point_cast<
        std::chrono::system_clock::duration>(
            file_time - std::filesystem::file_time_type::clock::now()
            + std::chrono::system_clock::now());
    return std::chrono::system_clock::to_time_t(system_time);
}

static std::string MikuPan_RmlSaveLoadFormatDate(std::time_t time)
{
    SDL_DateTime local{};
    SDL_TimeToDateTime(SDL_SECONDS_TO_NS(static_cast<SDL_Time>(time)),
                       &local, true);
    char buffer[64];
    std::snprintf(buffer,
                  sizeof(buffer),
                  "%04d/%02d/%02d %02d:%02d",
                  local.year,
                  local.month,
                  local.day,
                  local.hour,
                  local.minute);
    return buffer;
}

static std::filesystem::path MikuPan_RmlSaveLoadDirectory(void)
{
    mcSetPathDir(0);
    return std::filesystem::u8path(MikuPan_GetRelativePath(mc_ctrl.rw.path));
}

static bool MikuPan_RmlSaveLoadIsMikuPanSaveFilename(
    const std::filesystem::path& path)
{
    return MikuPanSave::IsModernSaveFilename(path);
}

static std::string MikuPan_RmlSaveLoadLegacyPrefix(
    const std::filesystem::path& directory)
{
    std::string prefix = MikuPanSave::PathUtf8(directory.filename());
    if (!prefix.empty() && prefix.back() == '0')
        prefix.pop_back();
    return prefix;
}

static bool MikuPan_RmlSaveLoadIsSaveFilename(
    const std::filesystem::path& directory,
    const std::filesystem::path& path)
{
    return MikuPanSave::IsPcSaveFilename(path,
        MikuPan_RmlSaveLoadLegacyPrefix(directory));
}

static int MikuPan_RmlSaveLoadFileNumber(
    const std::filesystem::path& directory,
    const std::filesystem::path& path)
{
    return MikuPanSave::PcSaveFileNumber(path,
        MikuPan_RmlSaveLoadLegacyPrefix(directory));
}

static bool MikuPan_RmlSaveLoadReadHeader(const std::filesystem::path& path,
                                          MC_GAME_HEADER& header)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return false;
    }

    input.seekg(16, std::ios::beg);
    input.read(reinterpret_cast<char*>(&header), sizeof(header));
    return input.good() && header.map_flg == 1;
}

static bool MikuPan_RmlSaveLoadReadGameplayData(
    const std::filesystem::path& path,
    MikuPanSaveGameplayData& gameplay)
{
    gameplay = MikuPanSaveGameplayData();

    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        return false;
    }

    input.seekg(16, std::ios::beg);
    if (!input)
    {
        return false;
    }

    bool found_ingame = false;
    bool found_camera = false;
    bool found_items = false;

    for (u_long index = 0; index < mc_gamedata_str_num; index++)
    {
        const MC_DATA_STR& section = mc_gamedata_str[index];
        if (section.size < 0)
        {
            return false;
        }

        void* destination = nullptr;
        size_t destination_size = 0;
        if (section.addr == reinterpret_cast<uintptr_t>(&ingame_wrk))
        {
            destination = &gameplay.ingame;
            destination_size = sizeof(gameplay.ingame);
            found_ingame = true;
        }
        else if (section.addr == reinterpret_cast<uintptr_t>(&cam_custom_wrk))
        {
            destination = &gameplay.camera;
            destination_size = sizeof(gameplay.camera);
            found_camera = true;
        }
        else if (section.addr == reinterpret_cast<uintptr_t>(poss_item))
        {
            destination = gameplay.items.data();
            destination_size = gameplay.items.size();
            found_items = true;
        }

        if (destination == nullptr)
        {
            input.seekg(section.size, std::ios::cur);
        }
        else
        {
            const size_t copy_size = std::min(
                static_cast<size_t>(section.size), destination_size);
            input.read(static_cast<char*>(destination),
                       static_cast<std::streamsize>(copy_size));
            if (static_cast<size_t>(section.size) > copy_size)
            {
                input.seekg(
                    static_cast<std::streamoff>(
                        static_cast<size_t>(section.size) - copy_size),
                    std::ios::cur);
            }
        }

        if (!input)
        {
            return false;
        }

        if (found_ingame && found_camera && found_items)
        {
            gameplay.available = true;
            return true;
        }
    }

    return false;
}

static char MikuPan_RmlSaveLoadGlyphToAscii(u_char glyph)
{
    if (glyph == 0)
    {
        return ' ';
    }

    for (int character = 32; character <= 126; character++)
    {
        if (ascii_font_tbl[character - 32] == glyph)
        {
            return static_cast<char>(character);
        }
    }

    return '\0';
}

static std::string MikuPan_RmlSaveLoadGameText(u_char kind, int number)
{
    const auto* source = reinterpret_cast<const u_char*>(
        GetIngameMSGAddr(kind, number));
    if (source == nullptr)
    {
        return {};
    }

    std::string result;
    bool previous_space = true;
    for (int consumed = 0; consumed < 512;)
    {
        const u_char code = *source++;
        consumed++;

        if (code == 0xff)
        {
            break;
        }

        switch (code)
        {
        case 0xf0:
        case 0xf1:
        case 0xf2:
        case 0xf3:
        case 0xf7:
        case 0xf8:
            source++;
            consumed++;
            continue;
        case 0xf5:
        case 0xf9:
        case 0xfd:
            source += 3;
            consumed += 3;
            continue;
        case 0xf6:
            source += 4;
            consumed += 4;
            continue;
        case 0xfb:
            source += 2;
            consumed += 2;
            continue;
        case 0xfa:
        case 0xfe:
            if (!previous_space)
            {
                result.push_back(' ');
                previous_space = true;
            }
            continue;
        case 0xfc:
            continue;
        default:
            break;
        }

        const char character = MikuPan_RmlSaveLoadGlyphToAscii(code);
        if (character == '\0')
        {
            continue;
        }

        if (character == ' ')
        {
            if (!previous_space)
            {
                result.push_back(character);
                previous_space = true;
            }
        }
        else
        {
            result.push_back(character);
            previous_space = false;
        }
    }

    while (!result.empty() && result.back() == ' ')
    {
        result.pop_back();
    }
    return result;
}

static std::string MikuPan_RmlSaveLoadNightName(
    const MC_GAME_HEADER& header)
{
    int mission = header.msn_no;
    if (header.msn_flg != 0)
    {
        mission = std::min(mission, 5);
    }

    std::string name = MikuPan_RmlSaveLoadGameText(
        8, mission + 101);
    if (!name.empty())
    {
        return name;
    }

    if (mission == 0)
    {
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrPrologue);
    }
    return std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrNightPrefix)) + " "
        + std::to_string(mission);
}

static std::string MikuPan_RmlSaveLoadNightLabel(
    const MC_GAME_HEADER& header)
{
    switch (header.msn_no)
    {
    case 0:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrIntro);
    case 1:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrNight1st);
    case 2:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrNight2nd);
    case 3:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrNight3rd);
    case 4:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrNight4th);
    default:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrClearData);
    }
}

static std::string MikuPan_RmlSaveLoadRoomName(
    const MC_GAME_HEADER& header)
{
    std::string name = MikuPan_RmlSaveLoadGameText(30, header.room_no);
    if (!name.empty())
    {
        return name;
    }

    char buffer[64];
    std::snprintf(buffer,
                  sizeof(buffer),
                  "%s %03u",
                  MikuPan_RmlSaveLoadTr(kSaveLoadStrRoomPrefix),
                  header.room_no);
    return buffer;
}

static bool MikuPan_RmlSaveLoadIsChapterSave(
    const MC_GAME_HEADER& header)
{
    return header.msn_flg != 0 && header.msn_no <= 4;
}

static int MikuPan_RmlSaveLoadChapterLanguage(
    const MC_GAME_HEADER& header)
{
#ifdef BUILD_EU_VERSION
    return std::clamp<int>(header.language & 0x7f, 0, 4);
#else
    (void)header;
    return 0;
#endif
}

static int MikuPan_RmlSaveLoadChapterFileNumber(int mission, int language)
{
#ifdef BUILD_EU_VERSION
    return MSN00TTL_E_PK2 + mission * 5 + language;
#else
    (void)language;
    return MSN00TTL_PK2 + mission;
#endif
}

static std::filesystem::path MikuPan_RmlSaveLoadChapterCardPath(
    const std::filesystem::path& directory,
    int mission,
    int language)
{
    char filename[80];
#ifdef BUILD_EU_VERSION
    std::snprintf(filename,
                  sizeof(filename),
                  "chapter_card_%02d_lang_%d.png",
                  mission,
                  language);
#else
    (void)language;
    std::snprintf(filename,
                  sizeof(filename),
                  "chapter_card_%02d.png",
                  mission);
#endif
    return directory / "MikuPanPreviewCache" / filename;
}

static MikuPanChapterCardRequest* MikuPan_RmlSaveLoadFindChapterCardRequest(
    int mission,
    int language)
{
    const auto request = std::find_if(
        g_chapter_card_requests.begin(),
        g_chapter_card_requests.end(),
        [mission, language](const MikuPanChapterCardRequest& entry) {
            return entry.mission == mission && entry.language == language;
        });
    return request != g_chapter_card_requests.end() ? &*request : nullptr;
}

static void MikuPan_RmlSaveLoadRequestChapterCard(
    const std::filesystem::path& directory,
    const MC_GAME_HEADER& header)
{
    if (!MikuPan_RmlSaveLoadIsChapterSave(header))
    {
        return;
    }

    const int mission = static_cast<int>(header.msn_no);
    const int language = MikuPan_RmlSaveLoadChapterLanguage(header);
    if (MikuPan_RmlSaveLoadFindChapterCardRequest(mission, language) != nullptr)
    {
        return;
    }

    MikuPanChapterCardRequest request;
    request.mission = mission;
    request.language = language;
    request.cache_path = MikuPan_RmlSaveLoadChapterCardPath(
        directory, mission, language);
    g_chapter_card_requests.push_back(std::move(request));
}

static void MikuPan_RmlSaveLoadRequestAllChapterCards(
    const std::filesystem::path& directory)
{
#ifdef BUILD_EU_VERSION
    const int language = std::clamp<int>(sys_wrk.language, 0, 4);
#else
    const int language = 0;
#endif

    for (int mission = 0; mission <= 4; mission++)
    {
        MC_GAME_HEADER header{};
        header.msn_flg = 1;
        header.msn_no = static_cast<u_int>(mission);
#ifdef BUILD_EU_VERSION
        header.language = static_cast<u_char>(language);
#endif
        MikuPan_RmlSaveLoadRequestChapterCard(directory, header);
    }
}

static std::filesystem::path MikuPan_RmlSaveLoadFilmHeaderPath(
    const std::filesystem::path& directory)
{
    return directory / "MikuPanPreviewCache" / "film_header_full.png";
}

static int MikuPan_RmlSaveLoadFilmHeaderFileNumber(void)
{
#ifdef BUILD_EU_VERSION
    return M_SLCT_CMN_E_PK2 + std::clamp<int>(sys_wrk.language, 0, 4);
#else
    return M_SLCT_CMN_PK2;
#endif
}

static TIM2_PICTUREHEADER* MikuPan_RmlSaveLoadFindFilmHeaderPicture(
    std::vector<unsigned char>& package_data,
    const SPRT_DAT& sprite)
{
    if (package_data.size() < 20)
    {
        return nullptr;
    }

    const auto* package = reinterpret_cast<const uint32_t*>(
        package_data.data());
    const int texture_count = static_cast<int>(package[0]);
    if (texture_count <= 0 || texture_count > 256)
    {
        return nullptr;
    }

    const auto* sprite_tex0 = reinterpret_cast<const sceGsTex0*>(&sprite.tex0);
    for (int texture_index = 0; texture_index < texture_count; texture_index++)
    {
        const size_t table_offset = static_cast<size_t>(4 + texture_index)
            * sizeof(uint32_t);
        if (table_offset + sizeof(uint32_t) > package_data.size())
        {
            break;
        }

        const uint32_t offset = package[4 + texture_index];
        if (offset < 16 || offset >= package_data.size())
        {
            continue;
        }

        void* tim2 = package_data.data() + offset;
        if (Tim2CheckFileHeaer(tim2) == 0)
        {
            continue;
        }

        const auto* file_header = reinterpret_cast<const TIM2_FILEHEADER*>(tim2);
        const int picture_count = std::clamp<int>(file_header->Pictures, 0, 64);
        for (int picture_index = 0; picture_index < picture_count; picture_index++)
        {
            TIM2_PICTUREHEADER* picture = Tim2GetPictureHeader(
                tim2, picture_index);
            if (picture == nullptr || picture->TotalSize == 0
                || picture->TotalSize > package_data.size() - offset
                || picture->ImageWidth == 0 || picture->ImageHeight == 0
                || static_cast<int>(sprite.u) + static_cast<int>(sprite.w)
                       > picture->ImageWidth
                || static_cast<int>(sprite.v) + static_cast<int>(sprite.h)
                       > picture->ImageHeight)
            {
                continue;
            }

            const auto* picture_tex0 = reinterpret_cast<const sceGsTex0*>(
                &picture->GsTex0);
            if (picture_tex0->TBP0 == sprite_tex0->TBP0
                && picture_tex0->TBW == sprite_tex0->TBW
                && picture_tex0->PSM == sprite_tex0->PSM
                && picture_tex0->TW == sprite_tex0->TW
                && picture_tex0->TH == sprite_tex0->TH
                && picture_tex0->CBP == sprite_tex0->CBP)
            {
                return picture;
            }
        }
    }

    return nullptr;
}

static void MikuPan_RmlSaveLoadBlendFilmHeaderPixel(
    unsigned char* destination,
    u_int color)
{
    const unsigned int source_alpha = std::min(
        255u, ((color >> 24) & 0xffu) * 2u);
    if (source_alpha == 0)
    {
        return;
    }

    const unsigned int source_red = color & 0xffu;
    const unsigned int source_green = (color >> 16) & 0xffu;
    const unsigned int source_blue = (color >> 8) & 0xffu;
    const unsigned int destination_alpha = destination[3];
    const unsigned int inverse_alpha = 255u - source_alpha;
    const unsigned int output_alpha = source_alpha
        + (destination_alpha * inverse_alpha + 127u) / 255u;

    const auto blend_channel = [&](unsigned int source_channel,
                                   unsigned int destination_channel) {
        const unsigned int source_premultiplied =
            source_channel * source_alpha;
        const unsigned int destination_premultiplied =
            (destination_channel * destination_alpha * inverse_alpha + 127u)
            / 255u;
        return static_cast<unsigned char>(
            (source_premultiplied + destination_premultiplied
             + output_alpha / 2u)
            / output_alpha);
    };

    destination[0] = blend_channel(source_red, destination[0]);
    destination[1] = blend_channel(source_green, destination[1]);
    destination[2] = blend_channel(source_blue, destination[2]);
    destination[3] = static_cast<unsigned char>(output_alpha);
}

static bool MikuPan_RmlSaveLoadWriteFilmHeader(
    MikuPanSaveLoadFilmHeaderRequest& request)
{
    static constexpr std::array<int, 2> sprite_indices = {0, 7};

    int minimum_x = std::numeric_limits<int>::max();
    int minimum_y = std::numeric_limits<int>::max();
    int maximum_x = std::numeric_limits<int>::min();
    int maximum_y = std::numeric_limits<int>::min();
    for (const int sprite_index : sprite_indices)
    {
        const SPRT_DAT& sprite = msel_sprt[sprite_index];
        minimum_x = std::min(minimum_x, static_cast<int>(sprite.x));
        minimum_y = std::min(minimum_y, static_cast<int>(sprite.y));
        maximum_x = std::max(
            maximum_x, static_cast<int>(sprite.x) + sprite.w);
        maximum_y = std::max(
            maximum_y, static_cast<int>(sprite.y) + sprite.h);
    }

    const int width = maximum_x - minimum_x;
    const int height = maximum_y - minimum_y;
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    std::vector<unsigned char> pixels(
        static_cast<size_t>(width * height * 4), 0);

    for (const int sprite_index : sprite_indices)
    {
        const SPRT_DAT& sprite = msel_sprt[sprite_index];
        TIM2_PICTUREHEADER* picture = MikuPan_RmlSaveLoadFindFilmHeaderPicture(
            request.package_data, sprite);
        if (picture == nullptr || sprite.w <= 0 || sprite.h <= 0)
        {
            return false;
        }

        const int destination_x = static_cast<int>(sprite.x) - minimum_x;
        const int destination_y = static_cast<int>(sprite.y) - minimum_y;
        for (int y = 0; y < sprite.h; y++)
        {
            for (int x = 0; x < sprite.w; x++)
            {
                const u_int color = Tim2GetTextureColor(
                    picture, 0, 0, sprite.u + x, sprite.v + y);
                const size_t destination = static_cast<size_t>(
                    ((destination_y + y) * width + destination_x + x) * 4);
                MikuPan_RmlSaveLoadBlendFilmHeaderPixel(
                    pixels.data() + destination, color);
            }
        }
    }

    std::error_code error;
    std::filesystem::create_directories(
        request.cache_path.parent_path(), error);
    if (error)
    {
        return false;
    }

    return MikuPan_ScreenshotWritePngRgba(
        MikuPanSave::PathUtf8(request.cache_path).c_str(),
        pixels.data(),
        width,
        height) != 0;
}

static void MikuPan_RmlSaveLoadApplyFilmHeader(void)
{
    if (g_save_load.film_strip == nullptr
        || g_film_header_request.cache_path.empty())
    {
        return;
    }

    std::string source = "mikupan-save-preview://"
        + MikuPanSave::PathGenericUtf8(g_film_header_request.cache_path)
        + "?v=film-header-full";
    g_save_load.film_strip->SetAttribute("src", source);
    MikuPan_RmlSaveLoadSetHidden(g_save_load.film_strip, false);
}

/// Starts building the film header at cache_path, unless it is there
/// already (complete) or on its way.
static void MikuPan_RmlSaveLoadStartFilmHeader(
    MikuPanSaveLoadFilmHeaderRequest& request,
    const std::filesystem::path& cache_path)
{
    if (request.cache_path != cache_path)
    {
        request = MikuPanSaveLoadFilmHeaderRequest();
        request.cache_path = cache_path;
    }

    std::error_code error;
    if (std::filesystem::is_regular_file(cache_path, error))
    {
        request.complete = true;
        return;
    }

    if (request.load_id >= 0 || request.failed)
    {
        return;
    }

    const int file_number = MikuPan_RmlSaveLoadFilmHeaderFileNumber();
    IMG_ARRANGEMENT* arrangement = GetImgArrangementP(file_number);
    if (arrangement == nullptr || arrangement->size == 0
        || arrangement->size > 32 * 1024 * 1024)
    {
        request.failed = true;
        return;
    }

    request.package_data.assign(arrangement->size, 0);
    request.load_id = LoadReqToHostPointer(
        file_number, request.package_data.data());
    if (request.load_id < 0)
    {
        request.package_data.clear();
        request.failed = true;
    }
}

/// True on the frame the film header has just been written.
static bool MikuPan_RmlSaveLoadPollFilmHeader(
    MikuPanSaveLoadFilmHeaderRequest& request)
{
    if (request.complete || request.failed || request.load_id < 0)
    {
        return false;
    }

    if (IsLoadEnd(request.load_id) == 0)
    {
        return false;
    }

    request.load_id = -1;
    request.complete = MikuPan_RmlSaveLoadWriteFilmHeader(request);
    request.failed = !request.complete;
    request.package_data.clear();
    return request.complete;
}

static void MikuPan_RmlSaveLoadRequestFilmHeader(
    const std::filesystem::path& directory)
{
    MikuPan_RmlSaveLoadStartFilmHeader(
        g_film_header_request, MikuPan_RmlSaveLoadFilmHeaderPath(directory));
    if (g_film_header_request.complete)
    {
        MikuPan_RmlSaveLoadApplyFilmHeader();
    }
}

static void MikuPan_RmlSaveLoadUpdateFilmHeader(void)
{
    if (MikuPan_RmlSaveLoadPollFilmHeader(g_film_header_request))
    {
        MikuPan_RmlSaveLoadApplyFilmHeader();
    }
}

const char* MikuPan_RmlFilmHeaderSource(void)
{
    static std::string source;
    MikuPanSaveLoadFilmHeaderRequest& request = g_menu_film_header_request;
    if (request.failed)
    {
        return "";
    }

    if (!request.complete && request.load_id < 0)
    {
        char path[1024];
        if (!MikuPan_ResolveUserPath("MikuPanPreviewCache/film_header_full.png",
                                     path, sizeof(path)))
        {
            request.failed = true;
            return "";
        }
        MikuPan_RmlSaveLoadStartFilmHeader(
            request, std::filesystem::u8path(path));
    }
    (void) MikuPan_RmlSaveLoadPollFilmHeader(request);
    if (!request.complete)
    {
        return "";
    }

    source = "mikupan-save-preview://" + MikuPanSave::PathGenericUtf8(request.cache_path)
             + "?v=film-header-full";
    return source.c_str();
}

static TIM2_PICTUREHEADER* MikuPan_RmlSaveLoadChapterPicture(
    std::vector<unsigned char>& package_data,
    int texture_index)
{
    if (package_data.size() < 20 || texture_index < 0)
    {
        return nullptr;
    }

    const auto* package = reinterpret_cast<const uint32_t*>(
        package_data.data());
    const int texture_count = static_cast<int>(package[0]);
    if (texture_count <= texture_index || texture_count > 128)
    {
        return nullptr;
    }

    const size_t table_offset = static_cast<size_t>(4 + texture_index)
        * sizeof(uint32_t);
    if (table_offset + sizeof(uint32_t) > package_data.size())
    {
        return nullptr;
    }

    const uint32_t offset = package[4 + texture_index];
    if (offset < 16 || offset >= package_data.size())
    {
        return nullptr;
    }

    void* tim2 = package_data.data() + offset;
    if (Tim2CheckFileHeaer(tim2) == 0)
    {
        return nullptr;
    }

    TIM2_PICTUREHEADER* picture = Tim2GetPictureHeader(tim2, 0);
    if (picture == nullptr || picture->TotalSize == 0
        || picture->TotalSize > package_data.size() - offset
        || picture->ImageWidth == 0 || picture->ImageHeight == 0
        || picture->ImageWidth > 2048 || picture->ImageHeight > 2048)
    {
        return nullptr;
    }
    return picture;
}

static void MikuPan_RmlSaveLoadBlendChapterSprite(
    std::vector<unsigned char>& canvas,
    TIM2_PICTUREHEADER* picture,
    const SPRT_SDAT& sprite,
    unsigned int opacity)
{
    if (picture == nullptr || opacity == 0)
    {
        return;
    }

    for (int y = 0; y < sprite.h; y++)
    {
        const int destination_y = sprite.y + y;
        const int source_y = sprite.v + y;
        if (destination_y < 0 || destination_y >= kChapterCardHeight
            || source_y < 0 || source_y >= picture->ImageHeight)
        {
            continue;
        }

        for (int x = 0; x < sprite.w; x++)
        {
            const int destination_x = sprite.x + x;
            const int source_x = sprite.u + x;
            if (destination_x < 0 || destination_x >= kChapterCardWidth
                || source_x < 0 || source_x >= picture->ImageWidth)
            {
                continue;
            }

            const u_int color = Tim2GetTextureColor(
                picture, 0, 0, source_x, source_y);
            const unsigned int texture_alpha = std::min(
                255u, ((color >> 24) & 0xffu) * 2u);
            const unsigned int alpha = texture_alpha * opacity / 255u;
            if (alpha == 0)
            {
                continue;
            }

            const unsigned int source_red = color & 0xffu;
            const unsigned int source_green = (color >> 16) & 0xffu;
            const unsigned int source_blue = (color >> 8) & 0xffu;
            const size_t destination = static_cast<size_t>(
                (destination_y * kChapterCardWidth + destination_x) * 4);
            const unsigned int inverse_alpha = 255u - alpha;
            canvas[destination + 0] = static_cast<unsigned char>(
                (source_red * alpha
                 + canvas[destination + 0] * inverse_alpha + 127u) / 255u);
            canvas[destination + 1] = static_cast<unsigned char>(
                (source_green * alpha
                 + canvas[destination + 1] * inverse_alpha + 127u) / 255u);
            canvas[destination + 2] = static_cast<unsigned char>(
                (source_blue * alpha
                 + canvas[destination + 2] * inverse_alpha + 127u) / 255u);
        }
    }
}

static void MikuPan_RmlSaveLoadScaleChapterCard(
    const std::vector<unsigned char>& source,
    std::vector<unsigned char>& destination)
{
    destination.assign(
        static_cast<size_t>(kPreviewWidth * kPreviewHeight * 4), 0);
    for (size_t alpha = 3; alpha < destination.size(); alpha += 4)
    {
        destination[alpha] = 255;
    }

    int output_width = kPreviewWidth;
    int output_height = kChapterCardHeight * kPreviewWidth
        / kChapterCardWidth;
    if (output_height > kPreviewHeight)
    {
        output_height = kPreviewHeight;
        output_width = kChapterCardWidth * kPreviewHeight
            / kChapterCardHeight;
    }
    output_width = std::max(output_width, 1);
    output_height = std::max(output_height, 1);

    const int output_x = (kPreviewWidth - output_width) / 2;
    const int output_y = (kPreviewHeight - output_height) / 2;
    for (int y = 0; y < output_height; y++)
    {
        const float source_y = ((static_cast<float>(y) + 0.5f)
            * static_cast<float>(kChapterCardHeight)
            / static_cast<float>(output_height)) - 0.5f;
        const int y0 = std::clamp(static_cast<int>(source_y),
                                  0,
                                  kChapterCardHeight - 1);
        const int y1 = std::min(y0 + 1, kChapterCardHeight - 1);
        const float fy = std::clamp(source_y - static_cast<float>(y0),
                                    0.0f,
                                    1.0f);

        for (int x = 0; x < output_width; x++)
        {
            const float source_x = ((static_cast<float>(x) + 0.5f)
                * static_cast<float>(kChapterCardWidth)
                / static_cast<float>(output_width)) - 0.5f;
            const int x0 = std::clamp(static_cast<int>(source_x),
                                      0,
                                      kChapterCardWidth - 1);
            const int x1 = std::min(x0 + 1, kChapterCardWidth - 1);
            const float fx = std::clamp(source_x - static_cast<float>(x0),
                                        0.0f,
                                        1.0f);

            const size_t top_left = static_cast<size_t>(
                (y0 * kChapterCardWidth + x0) * 4);
            const size_t top_right = static_cast<size_t>(
                (y0 * kChapterCardWidth + x1) * 4);
            const size_t bottom_left = static_cast<size_t>(
                (y1 * kChapterCardWidth + x0) * 4);
            const size_t bottom_right = static_cast<size_t>(
                (y1 * kChapterCardWidth + x1) * 4);
            const size_t output = static_cast<size_t>(
                ((output_y + y) * kPreviewWidth + output_x + x) * 4);

            for (int channel = 0; channel < 3; channel++)
            {
                const float top = source[top_left + channel]
                    + (source[top_right + channel]
                       - source[top_left + channel]) * fx;
                const float bottom = source[bottom_left + channel]
                    + (source[bottom_right + channel]
                       - source[bottom_left + channel]) * fx;
                destination[output + channel] = static_cast<unsigned char>(
                    std::clamp(top + (bottom - top) * fy, 0.0f, 255.0f));
            }
        }
    }
}

static bool MikuPan_RmlSaveLoadWriteChapterCard(
    MikuPanChapterCardRequest& request)
{
    if (request.mission < 0 || request.mission > 4)
    {
        return false;
    }

    std::vector<unsigned char> canvas(
        static_cast<size_t>(kChapterCardWidth * kChapterCardHeight * 4), 0);
    for (size_t alpha = 3; alpha < canvas.size(); alpha += 4)
    {
        canvas[alpha] = 255;
    }

    for (int index = 0; index < 11; index++)
    {
        MikuPan_RmlSaveLoadBlendChapterSprite(
            canvas,
            MikuPan_RmlSaveLoadChapterPicture(request.package_data, index),
            msn_title_sp_bak[index],
            255);
    }

    const int mission = request.mission;
    TIM2_PICTUREHEADER* floor_picture = MikuPan_RmlSaveLoadChapterPicture(
        request.package_data, msn_title_sp_flr_no[mission]);
    for (int index = 0; index < msn_title_flr_sp_num[mission]; index++)
    {
        MikuPan_RmlSaveLoadBlendChapterSprite(
            canvas,
            floor_picture,
            msn_title_sp_flr[mission][index],
            140);
    }

    TIM2_PICTUREHEADER* title_picture = MikuPan_RmlSaveLoadChapterPicture(
        request.package_data, msn_title_sp_ttl_no[mission]);
    for (int index = 0; index < msn_title_ttl_sp_num[mission]; index++)
    {
        MikuPan_RmlSaveLoadBlendChapterSprite(
            canvas,
            title_picture,
            msn_title_sp_ttl[mission][index],
            255);
    }

    std::vector<unsigned char> preview;
    MikuPan_RmlSaveLoadScaleChapterCard(canvas, preview);

    std::error_code error;
    std::filesystem::create_directories(
        request.cache_path.parent_path(), error);
    if (error)
    {
        return false;
    }

    return MikuPan_ScreenshotWritePng(MikuPanSave::PathUtf8(request.cache_path).c_str(),
                                      preview.data(),
                                      kPreviewWidth,
                                      kPreviewHeight) != 0;
}

static void MikuPan_RmlSaveLoadApplyChapterCard(
    const MikuPanChapterCardRequest& request)
{
    bool changed = false;
    for (MikuPanSaveEntry& entry : g_save_load.entries)
    {
        if (!MikuPan_RmlSaveLoadIsChapterSave(entry.header)
            || static_cast<int>(entry.header.msn_no) != request.mission
            || MikuPan_RmlSaveLoadChapterLanguage(entry.header)
                   != request.language)
        {
            continue;
        }

        entry.thumbnail_path = request.cache_path;
        changed = true;
    }

    if (changed)
    {
        g_save_load.detail_selection = -2;
    }
}

static void MikuPan_RmlSaveLoadUpdateChapterCards(void)
{
    if (g_chapter_card_active_request >= 0)
    {
        MikuPanChapterCardRequest& request =
            g_chapter_card_requests[g_chapter_card_active_request];
        if (IsLoadEnd(request.load_id) == 0)
        {
            return;
        }

        request.load_id = -1;
        request.complete = MikuPan_RmlSaveLoadWriteChapterCard(request);
        request.failed = !request.complete;
        request.package_data.clear();
        if (request.complete)
        {
            MikuPan_RmlSaveLoadApplyChapterCard(request);
        }
        g_chapter_card_active_request = -1;
    }

    for (size_t index = 0; index < g_chapter_card_requests.size(); index++)
    {
        MikuPanChapterCardRequest& request = g_chapter_card_requests[index];
        if (request.complete || request.failed || request.load_id >= 0)
        {
            continue;
        }

        std::error_code error;
        if (std::filesystem::is_regular_file(request.cache_path, error))
        {
            request.complete = true;
            MikuPan_RmlSaveLoadApplyChapterCard(request);
            continue;
        }

        const int file_number = MikuPan_RmlSaveLoadChapterFileNumber(
            request.mission, request.language);
        IMG_ARRANGEMENT* arrangement = GetImgArrangementP(file_number);
        if (arrangement == nullptr || arrangement->size == 0
            || arrangement->size > 32 * 1024 * 1024)
        {
            request.failed = true;
            continue;
        }

        request.package_data.assign(arrangement->size, 0);
        request.load_id = LoadReqToHostPointer(
            file_number, request.package_data.data());
        if (request.load_id < 0)
        {
            request.package_data.clear();
            return;
        }

        g_chapter_card_active_request = static_cast<int>(index);
        return;
    }
}

static bool MikuPan_RmlSaveLoadShouldPreferOriginalPreview(
    const MC_GAME_HEADER& header)
{
    return header.clear_flg != 0 || header.msn_flg != 0;
}

static int MikuPan_RmlSaveLoadOriginalPreviewSprite(
    const MC_GAME_HEADER& header)
{
    if (header.msn_flg == 0)
    {
        switch (header.room_no)
        {
        case 0:
            return SP_R000;
        case 6:
            return SP_R006;
        case 14:
            return SP_R014;
        case 15:
            return SP_R015;
        case 21:
            return SP_R021;
        case 31:
            return SP_R031;
        case 41:
            return SP_R041;
        default:
            return -1;
        }
    }

    switch (std::min<int>(header.msn_no, 5))
    {
    case 0:
        return SP_R046;
    case 1:
        return SP_R042;
    case 2:
        return SP_R043;
    case 3:
        return SP_R044;
    case 4:
        return SP_R045;
    case 5:
        return SP_R046;
    default:
        return -1;
    }
}

static bool MikuPan_RmlSaveLoadTextureMatches(
    const TIM2_PICTUREHEADER& picture,
    const SPRT_DAT& sprite)
{
    const auto* picture_tex0 = reinterpret_cast<const sceGsTex0*>(
        &picture.GsTex0);
    const auto* sprite_tex0 = reinterpret_cast<const sceGsTex0*>(
        &sprite.tex0);

    return picture_tex0->TBP0 == sprite_tex0->TBP0
        && picture_tex0->TBW == sprite_tex0->TBW
        && picture_tex0->PSM == sprite_tex0->PSM
        && picture_tex0->TW == sprite_tex0->TW
        && picture_tex0->TH == sprite_tex0->TH
        && picture_tex0->CBP == sprite_tex0->CBP;
}

static TIM2_PICTUREHEADER* MikuPan_RmlSaveLoadFindPreviewPicture(
    const SPRT_DAT& sprite)
{
    // Keep the artwork independent of the PS2 scratch area used by the original menus.
    static std::vector<unsigned char> package_data;
    static bool attempted = false;
    if (!attempted)
    {
        attempted = true;
        const IMG_ARRANGEMENT* arrangement = GetImgArrangementP(SV_PHT_PK2);
        if (arrangement != nullptr && arrangement->size >= 16
            && arrangement->size <= 16 * 1024 * 1024)
        {
            package_data.resize(arrangement->size);
            if (!MikuPan_ReadDataFileRange("IMG_BD.BIN",
                    int64_t(arrangement->start) * 2048,
                    package_data.data(), package_data.size()))
                package_data.clear();
        }
    }
    if (package_data.size() < 16)
        return nullptr;

    const auto* package = reinterpret_cast<const int*>(package_data.data());
    const int texture_count = package[0];
    if (texture_count <= 0 || texture_count > 128
        || size_t(texture_count) > (package_data.size() - 16) / 4)
        return nullptr;

    const int* offsets = package + 4;
    for (int index = 0; index < texture_count; index++)
    {
        const int offset = offsets[index];
        if (offset < 16 || size_t(offset) > package_data.size() - sizeof(TIM2_FILEHEADER))
            continue;

        auto* tim2 = package_data.data() + offset;
        if (Tim2CheckFileHeaer(tim2) == 0)
            continue;
        const auto* header = reinterpret_cast<const TIM2_FILEHEADER*>(tim2);
        const size_t picture_offset = header->FormatId == 0 ? sizeof(*header) : 0x80;
        const size_t remaining = package_data.size() - offset;
        if (picture_offset > remaining
            || sizeof(TIM2_PICTUREHEADER) > remaining - picture_offset)
            continue;

        auto* picture = Tim2GetPictureHeader(tim2, 0);
        if (picture != nullptr && picture->HeaderSize >= sizeof(*picture)
            && picture->TotalSize <= remaining - picture_offset
            && picture->HeaderSize <= picture->TotalSize
            && uint64_t(picture->ImageSize) + picture->ClutSize
                   <= picture->TotalSize - picture->HeaderSize
            && MikuPan_RmlSaveLoadTextureMatches(*picture, sprite))
            return picture;
    }
    return nullptr;
}

static bool MikuPan_RmlSaveLoadBuildOriginalPreview(
    const MC_GAME_HEADER& header, std::vector<unsigned char>& pixels)
{
    const int sprite_index = MikuPan_RmlSaveLoadOriginalPreviewSprite(header);
    if (sprite_index < 0)
    {
        return false;
    }

    const SPRT_DAT& sprite = spr_dat[sprite_index];
    TIM2_PICTUREHEADER* picture =
        MikuPan_RmlSaveLoadFindPreviewPicture(sprite);
    if (picture == nullptr || sprite.w <= 0 || sprite.h <= 0
        || sprite.u < 0 || sprite.v < 0
        || sprite.u + sprite.w > picture->ImageWidth
        || sprite.v + sprite.h > picture->ImageHeight)
    {
        return false;
    }

    std::vector<unsigned char> source_pixels(
        static_cast<size_t>(sprite.w * sprite.h * 4));
    for (int y = 0; y < sprite.h; y++)
    {
        for (int x = 0; x < sprite.w; x++)
        {
            const u_int color = Tim2GetTextureColor(
                picture, 0, 0, sprite.u + x, sprite.v + y);
            const size_t destination = static_cast<size_t>(
                (y * sprite.w + x) * 4);
            source_pixels[destination + 0] =
                static_cast<unsigned char>(color & 0xff);
            source_pixels[destination + 1] =
                static_cast<unsigned char>((color >> 16) & 0xff);
            source_pixels[destination + 2] =
                static_cast<unsigned char>((color >> 8) & 0xff);
            source_pixels[destination + 3] =
                static_cast<unsigned char>(
                    std::min(255u, ((color >> 24) & 0xff) * 2u));
        }
    }

    int preview_width = kPreviewWidth;
    int preview_height = sprite.h * kPreviewWidth / sprite.w;
    if (preview_height > kPreviewHeight)
    {
        preview_height = kPreviewHeight;
        preview_width = sprite.w * kPreviewHeight / sprite.h;
    }
    preview_width = std::max(preview_width, 1);
    preview_height = std::max(preview_height, 1);

    const int preview_x = (kPreviewWidth - preview_width) / 2;
    const int preview_y = (kPreviewHeight - preview_height) / 2;
    pixels.assign(static_cast<size_t>(kPreviewWidth * kPreviewHeight * 4), 0);
    for (size_t index = 3; index < pixels.size(); index += 4)
    {
        pixels[index] = 255;
    }

    for (int y = 0; y < preview_height; y++)
    {
        const int source_y = y * sprite.h / preview_height;
        for (int x = 0; x < preview_width; x++)
        {
            const int source_x = x * sprite.w / preview_width;
            const size_t source = static_cast<size_t>(
                (source_y * sprite.w + source_x) * 4);
            const size_t destination = static_cast<size_t>(
                ((preview_y + y) * kPreviewWidth + preview_x + x) * 4);
            std::copy_n(source_pixels.data() + source,
                        4,
                        pixels.data() + destination);
        }
    }

    return true;
}

bool MikuPan_RmlSaveLoadBuildTransferPreview(unsigned mission, unsigned room, bool chapter,
                                           std::vector<unsigned char>& pixels)
{
    MC_GAME_HEADER header{};
    header.msn_no=mission;header.room_no=room;header.msn_flg=chapter;
    return MikuPan_RmlSaveLoadBuildOriginalPreview(header,pixels);
}

static bool MikuPan_RmlSaveLoadWriteOriginalPreview(const std::filesystem::path& path,
                                                  const MC_GAME_HEADER& header)
{
    std::vector<unsigned char> pixels;
    if(!MikuPan_RmlSaveLoadBuildOriginalPreview(header,pixels)) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
    {
        return false;
    }

    return MikuPan_ScreenshotWritePng(MikuPanSave::PathUtf8(path).c_str(),
                                      pixels.data(),
                                      kPreviewWidth,
                                      kPreviewHeight) != 0;
}

static std::filesystem::path MikuPan_RmlSaveLoadOriginalPreviewPath(
    const std::filesystem::path& directory,
    const MC_GAME_HEADER& header)
{
    char filename[64];
    if (header.msn_flg == 0)
    {
        std::snprintf(filename,
                      sizeof(filename),
                      "room_%03u.png",
                      header.room_no);
    }
    else
    {
        std::snprintf(filename,
                      sizeof(filename),
                      "ending_%02u.png",
                      std::min<int>(header.msn_no, 5));
    }
    return directory / "MikuPanPreviewCache" / filename;
}

static void MikuPan_RmlSaveLoadScan(void)
{
    g_save_load.entries.clear();

    const std::filesystem::path directory = MikuPan_RmlSaveLoadDirectory();
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    error.clear();

    MikuPan_RmlSaveLoadRequestAllChapterCards(directory);
    MikuPan_RmlSaveLoadRequestFilmHeader(directory);

    std::filesystem::directory_iterator iterator(directory, error);
    std::filesystem::directory_iterator end;
    for (; !error && iterator != end; iterator.increment(error))
    {
        const std::filesystem::directory_entry& directory_entry = *iterator;
        if (!directory_entry.is_regular_file(error)
            || !MikuPan_RmlSaveLoadIsSaveFilename(directory,
                                                  directory_entry.path()))
        {
            error.clear();
            continue;
        }

        MikuPanSaveEntry entry;
        if (!MikuPan_RmlSaveLoadReadHeader(directory_entry.path(), entry.header))
        {
            continue;
        }

        entry.path = directory_entry.path();
        MikuPan_RmlSaveLoadReadGameplayData(entry.path, entry.gameplay);
        entry.mikupan_save = MikuPan_RmlSaveLoadIsMikuPanSaveFilename(
            entry.path);
        entry.file_number = MikuPan_RmlSaveLoadFileNumber(directory, entry.path);
        entry.night_name = MikuPan_RmlSaveLoadNightName(entry.header);
        entry.room_name = MikuPan_RmlSaveLoadRoomName(entry.header);

        std::filesystem::path captured_preview = entry.path;
        captured_preview.replace_extension(".png");

        const std::filesystem::path original_preview =
            MikuPan_RmlSaveLoadOriginalPreviewPath(directory, entry.header);
        const bool chapter_save =
            MikuPan_RmlSaveLoadIsChapterSave(entry.header);
        const int chapter_language =
            MikuPan_RmlSaveLoadChapterLanguage(entry.header);
        const std::filesystem::path chapter_preview = chapter_save
            ? MikuPan_RmlSaveLoadChapterCardPath(
                  directory,
                  static_cast<int>(entry.header.msn_no),
                  chapter_language)
            : std::filesystem::path();
        const bool prefer_original_preview =
            MikuPan_RmlSaveLoadShouldPreferOriginalPreview(entry.header);

        error.clear();
        if (chapter_save
            && std::filesystem::is_regular_file(chapter_preview, error))
        {
            entry.thumbnail_path = chapter_preview;
        }
        else if (chapter_save)
        {
            MikuPan_RmlSaveLoadRequestChapterCard(directory, entry.header);
        }

        error.clear();
        if (entry.thumbnail_path.empty() && prefer_original_preview
            && (std::filesystem::is_regular_file(original_preview, error)
                || MikuPan_RmlSaveLoadWriteOriginalPreview(original_preview,
                                                           entry.header)))
        {
            entry.thumbnail_path = original_preview;
        }

        error.clear();
        if (entry.thumbnail_path.empty() && entry.mikupan_save
            && std::filesystem::is_regular_file(captured_preview, error))
        {
            entry.thumbnail_path = captured_preview;
        }

        error.clear();
        if (entry.thumbnail_path.empty()
            && (std::filesystem::is_regular_file(original_preview, error)
                || MikuPan_RmlSaveLoadWriteOriginalPreview(original_preview,
                                                           entry.header)))
        {
            entry.thumbnail_path = original_preview;
        }
        error.clear();

        const auto modified = directory_entry.last_write_time(error);
        if (!error)
        {
            entry.modified_time = MikuPan_RmlSaveLoadToTimeT(modified);
            entry.saved_at = MikuPan_RmlSaveLoadFormatDate(entry.modified_time);
        }
        else
        {
            entry.saved_at = MikuPan_RmlSaveLoadTr(kSaveLoadStrUnknownDate);
            error.clear();
        }

        g_save_load.entries.push_back(std::move(entry));
    }

    for (MikuPanSaveEntry& entry : g_save_load.entries)
    {
        entry.display_slot_number = entry.mikupan_save && entry.file_number >= 0
            ? entry.file_number
            : -1;
    }

    std::sort(g_save_load.entries.begin(),
              g_save_load.entries.end(),
              [](const MikuPanSaveEntry& left, const MikuPanSaveEntry& right) {
                  if (left.mikupan_save != right.mikupan_save)
                  {
                      return left.mikupan_save;
                  }
                  if (left.mikupan_save
                      && left.file_number != right.file_number)
                  {
                      return left.file_number > right.file_number;
                  }
                  return left.modified_time > right.modified_time;
              });
}

static std::string MikuPan_RmlSaveLoadPlayTime(const MC_GAME_HEADER& header)
{
    char buffer[64];
    std::snprintf(buffer,
                  sizeof(buffer),
                  "%02u:%02u:%02u",
                  header.hour,
                  header.minute,
                  header.sec);
    return buffer;
}

static std::string MikuPan_RmlSaveLoadDifficulty(const MC_GAME_HEADER& header)
{
    switch (header.difficult)
    {
    case 0:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrNormal);
    case 1:
        return MikuPan_RmlSaveLoadTr(kSaveLoadStrNightmare);
    default:
        return std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrDifficultyPrefix))
            + " " + std::to_string(header.difficult);
    }
}

static std::string MikuPan_RmlSaveLoadFormatNumber(uint64_t value)
{
    std::string result = std::to_string(value);
    for (size_t position = result.size(); position > 3; position -= 3)
    {
        result.insert(position - 3, 1, ',');
    }
    return result;
}

static unsigned int MikuPan_RmlSaveLoadItemCount(
    const MikuPanSaveEntry& entry,
    int item_no)
{
    if (!entry.gameplay.available || item_no < 0
        || item_no >= static_cast<int>(entry.gameplay.items.size()))
    {
        return 0;
    }
    return entry.gameplay.items[static_cast<size_t>(item_no)];
}

static std::string MikuPan_RmlSaveLoadItemCell(
    const MikuPanSaveEntry& entry,
    int item_no,
    bool icons_ready)
{
    const unsigned int count = MikuPan_RmlSaveLoadItemCount(entry, item_no);
    std::string classes = "save-detail-item";
    if (count == 0)
    {
        classes += " empty";
    }

    std::string rml = "<span class=\"" + classes + "\">";
    if (icons_ready)
    {
        rml += "<img class=\"save-detail-item-icon\" src=\""
            "mikupan-item-icon://"
            + std::to_string(item_no)
            + "\"/>";
    }
    else
    {
        rml += "<span class=\"save-detail-item-icon loading\"></span>";
    }

    rml += "<span class=\"save-detail-item-count\">&#215;"
        + std::to_string(count)
        + "</span></span>";
    return rml;
}

static std::string MikuPan_RmlSaveLoadItemRows(
    const MikuPanSaveEntry& entry,
    bool icons_ready)
{
    std::string rml =
        "<div class=\"save-detail-items-panel\">"
        "<span class=\"save-detail-items-backing "
        "save-detail-items-backing-left\"></span>"
        "<span class=\"save-detail-items-backing "
        "save-detail-items-backing-center\"></span>"
        "<span class=\"save-detail-items-backing "
        "save-detail-items-backing-right\"></span>"
        "<div class=\"save-detail-items-row\">";
    rml += MikuPan_RmlSaveLoadItemCell(entry, 6, icons_ready);
    rml += MikuPan_RmlSaveLoadItemCell(entry, 7, icons_ready);
    rml += MikuPan_RmlSaveLoadItemCell(entry, 8, icons_ready);
    rml += MikuPan_RmlSaveLoadItemCell(entry, 1, icons_ready);
    rml += MikuPan_RmlSaveLoadItemCell(entry, 2, icons_ready);
    rml += MikuPan_RmlSaveLoadItemCell(entry, 3, icons_ready);
    rml += MikuPan_RmlSaveLoadItemCell(entry, 4, icons_ready);
    rml += "</div></div>";
    return rml;
}

static std::string MikuPan_RmlSaveLoadThumbnailSource(
    const MikuPanSaveEntry& entry)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(entry.thumbnail_path, error))
    {
        return {};
    }

    std::error_code absolute_error;
    const std::filesystem::path absolute = std::filesystem::absolute(
        entry.thumbnail_path, absolute_error);
    std::string source = "mikupan-save-preview://"
        + MikuPanSave::PathGenericUtf8(
            absolute_error ? entry.thumbnail_path : absolute);
    const auto modified = std::filesystem::last_write_time(entry.thumbnail_path,
                                                            error);
    if (!error)
    {
        source += "?v="
            + std::to_string(MikuPan_RmlSaveLoadToTimeT(modified));
    }
    return source;
}

static void MikuPan_RmlSaveLoadAddDynamicListener(
    Rml::Element* element,
    Rml::EventId event_id,
    std::unique_ptr<Rml::EventListener> listener)
{
    if (element == nullptr || listener == nullptr)
    {
        return;
    }

    element->AddEventListener(event_id, listener.get());
    g_save_load.dynamic_listeners.push_back(std::move(listener));
}

static std::string MikuPan_RmlSaveLoadEntryBacking(void)
{
    return
        "<span class=\"save-entry-backing save-entry-backing-left\"></span>"
        "<span class=\"save-entry-backing save-entry-backing-center\"></span>"
        "<span class=\"save-entry-backing save-entry-backing-right\"></span>"
        "<span class=\"save-entry-divider save-entry-divider-left\"></span>"
        "<span class=\"save-entry-divider save-entry-divider-center\"></span>"
        "<span class=\"save-entry-divider save-entry-divider-right\"></span>";
}

static void MikuPan_RmlSaveLoadBuildList(void)
{
    if (g_save_load.list == nullptr)
    {
        return;
    }

    const std::string entry_backing = MikuPan_RmlSaveLoadEntryBacking();
    std::string rml;
    int selection = 0;
    if (g_save_load.save_mode)
    {
        rml +=
            "<button id=\"save-entry-0\" class=\"save-list-item save-create-item\">"
            + entry_backing
            + "<div class=\"save-create-copy\">"
            "<div class=\"save-create-title\">"
            + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrCreateNewSave))
            + "</div>"
            "</div></button>";
        selection = 1;
    }

    for (const MikuPanSaveEntry& entry : g_save_load.entries)
    {
        std::string save_label;
        if (entry.mikupan_save && entry.display_slot_number >= 0)
        {
            char slot_label[32];
            std::snprintf(slot_label,
                          sizeof(slot_label),
                          "%s %03d",
                          MikuPan_RmlSaveLoadTr(kSaveLoadStrSavePrefix),
                          entry.display_slot_number);
            save_label = slot_label;
        }
        else
        {
            save_label = MikuPan_RmlSaveLoadTr(kSaveLoadStrLegacySave);
        }

        const std::string item_class = entry.mikupan_save
            ? "save-list-item"
            : "save-list-item legacy-save";
        rml += "<button id=\"save-entry-"
            + std::to_string(selection)
            + "\" class=\""
            + item_class
            + "\">"
            + entry_backing;
        if (!save_label.empty())
        {
            rml += "<span class=\"save-entry-index\">"
                + save_label
                + "</span>";
        }
        rml += "<span class=\"save-entry-night-row\">"
            + MikuPan_RmlSaveLoadEscape(entry.night_name, false)
            + "</span><span class=\"save-entry-room-row\">"
            + MikuPan_RmlSaveLoadEscape(entry.room_name, false)
            + "</span><span class=\"save-entry-date-row\">"
            + MikuPan_RmlSaveLoadEscape(entry.saved_at, false)
            + "</span></button>";
        selection++;
    }

    if (g_save_load.entries.empty() && !g_save_load.save_mode)
    {
        rml += "<div class=\"save-empty-list\">"
            + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrNoSaveFilesFound))
            + "</div>";
    }

    g_save_load.list->SetInnerRML(rml);
    g_save_load.dynamic_listeners.clear();
    g_save_load.detail_selection = -2;

    const int total = static_cast<int>(g_save_load.entries.size())
        + (g_save_load.save_mode ? 1 : 0);
    g_save_load.selected = total > 0
        ? std::clamp(g_save_load.selected, 0, total - 1)
        : 0;

    for (int i = 0; i < total; i++)
    {
        Rml::Element* element = MikuPan_RmlSaveLoadGetElement(
            ("save-entry-" + std::to_string(i)).c_str());
        MikuPan_RmlSaveLoadAddDynamicListener(
            element,
            Rml::EventId::Mouseover,
            std::make_unique<MikuPanSaveLoadSelectionListener>(i, false));
        MikuPan_RmlSaveLoadAddDynamicListener(
            element,
            Rml::EventId::Click,
            std::make_unique<MikuPanSaveLoadSelectionListener>(i, true));
    }
}

static void MikuPan_RmlSaveLoadSetDetailPlaceholder(
    const std::string& title,
    const std::string& copy)
{
    if (g_save_load.detail == nullptr)
    {
        return;
    }

    std::string classes = "save-detail-placeholder";
    if (copy.empty())
    {
        classes += " single-line";
    }

    std::string rml =
        "<div class=\"" + classes + "\">"
        "<div class=\"save-detail-placeholder-title\">"
        + MikuPan_RmlSaveLoadEscape(title, false)
        + "</div>";
    if (!copy.empty())
    {
        rml +=
            "<div class=\"save-detail-placeholder-copy\">"
            + MikuPan_RmlSaveLoadEscape(copy, false)
            + "</div>";
    }
    rml += "</div>";
    g_save_load.detail->SetInnerRML(rml);
}

static void MikuPan_RmlSaveLoadSyncDetail(void)
{
    if (g_save_load.detail == nullptr
        || g_save_load.detail_selection == g_save_load.selected)
    {
        return;
    }

    g_save_load.detail_selection = g_save_load.selected;
    if (g_save_load.save_mode && g_save_load.selected == 0)
    {
        MikuPan_RmlSaveLoadSetDetailPlaceholder(
            MikuPan_RmlSaveLoadTr(kSaveLoadStrCreateNewSaveFile),
            {});
        return;
    }

    const int entry_index = g_save_load.selected
        - (g_save_load.save_mode ? 1 : 0);
    if (entry_index < 0
        || entry_index >= static_cast<int>(g_save_load.entries.size()))
    {
        MikuPan_RmlSaveLoadSetDetailPlaceholder(
            MikuPan_RmlSaveLoadTr(kSaveLoadStrNoSaveSelected),
            MikuPan_RmlSaveLoadTr(kSaveLoadStrSelectSaveHint));
        return;
    }

    const MikuPanSaveEntry& entry = g_save_load.entries[entry_index];
    const std::string thumbnail = MikuPan_RmlSaveLoadThumbnailSource(entry);
    const std::string new_game_plus = entry.header.clear_flg != 0
        ? " new-game-plus"
        : "";
    const std::string legacy_class = entry.mikupan_save
        ? ""
        : " legacy-save";

    std::string save_label = MikuPan_RmlSaveLoadTr(kSaveLoadStrLegacySave);
    if (entry.mikupan_save && entry.display_slot_number >= 0)
    {
        char slot_label[32];
        std::snprintf(slot_label,
                      sizeof(slot_label),
                      "%s %03d",
                      MikuPan_RmlSaveLoadTr(kSaveLoadStrSavePrefix),
                      entry.display_slot_number);
        save_label = slot_label;
    }

    std::string thumbnail_rml;
    if (thumbnail.empty())
    {
        thumbnail_rml =
            "<div class=\"save-detail-thumbnail-crop "
            "save-detail-thumbnail-empty\">"
            + MikuPan_RmlSaveLoadEscape(entry.room_name, false)
            + "</div>";
    }
    else
    {
        thumbnail_rml =
            "<div class=\"save-detail-thumbnail-crop\"><img src=\""
            + MikuPan_RmlSaveLoadEscape(thumbnail, true)
            + "\"/></div>";
    }

    const unsigned int clear_count = entry.gameplay.available
        ? entry.gameplay.ingame.clear_count
        : entry.header.clear_flg;
    const std::string clear_rml = clear_count != 0
        ? "<span class=\"save-detail-clear\">"
            + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrClearPrefix))
            + " &#215;"
            + std::to_string(clear_count)
            + "</span>"
        : "";

    const std::string shots = entry.gameplay.available
        ? MikuPan_RmlSaveLoadFormatNumber(entry.gameplay.ingame.pht_cnt)
        : "--";
    const std::string points = entry.gameplay.available
        ? MikuPan_RmlSaveLoadFormatNumber(entry.gameplay.camera.point)
        : "--";

    const std::string item_rows = entry.gameplay.available
        ? MikuPan_RmlSaveLoadItemRows(entry, g_save_load.detail_icons_ready)
        : "<div class=\"save-detail-items-unavailable\">"
          + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrItemDataUnavailable))
          + "</div>";

    g_save_load.detail->SetInnerRML(
        "<div class=\"save-detail-content"
        + legacy_class
        + "\"><div class=\"save-detail-thumbnail-frame"
        + new_game_plus
        + "\">"
        + thumbnail_rml
        + "<span class=\"save-detail-thumbnail-border\"></span></div>"
        "<div class=\"save-detail-copy\">"
        "<div class=\"save-detail-heading\">"
        "<span class=\"save-detail-label\">"
        + MikuPan_RmlSaveLoadEscape(save_label, false)
        + "</span><span class=\"save-detail-date\">"
        + MikuPan_RmlSaveLoadEscape(entry.saved_at, false)
        + "</span></div>"
        "<div class=\"save-detail-location-line\">"
        "<span class=\"save-detail-location\">"
        "<span class=\"save-detail-night\">"
        + MikuPan_RmlSaveLoadNightLabel(entry.header)
        + "</span><span class=\"save-detail-location-copy\">  ·  "
        + MikuPan_RmlSaveLoadEscape(entry.night_name, false)
        + "  -  "
        + MikuPan_RmlSaveLoadEscape(entry.room_name, false)
        + "</span></span>"
        + clear_rml
        + "</div>"
        "<div class=\"save-detail-stats\">"
        "<span class=\"save-detail-difficulty\">"
        + MikuPan_RmlSaveLoadDifficulty(entry.header)
        + "</span>"
        "<span class=\"save-detail-time\">"
        + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrPlayLabel)) + " "
        + MikuPan_RmlSaveLoadPlayTime(entry.header)
        + "</span>"
        "<span class=\"save-detail-shots\">"
        + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrShotsLabel)) + " "
        + shots
        + "</span>"
        "<span class=\"save-detail-points\">"
        + std::string(MikuPan_RmlSaveLoadTr(kSaveLoadStrPointsLabel)) + " "
        + points
        + "</span>"
        "</div><div class=\"save-detail-rule\"></div>"
        + item_rows
        + "</div></div>");
}

static int MikuPan_RmlSaveLoadTotalItems(void)
{
    return static_cast<int>(g_save_load.entries.size())
        + (g_save_load.save_mode ? 1 : 0);
}

static void MikuPan_RmlSaveLoadSyncSelection(bool scroll)
{
    const int total = MikuPan_RmlSaveLoadTotalItems();
    for (int i = 0; i < total; i++)
    {
        Rml::Element* element = MikuPan_RmlSaveLoadGetElement(
            ("save-entry-" + std::to_string(i)).c_str());
        if (element != nullptr)
        {
            element->SetClass(
                "selected", !g_save_load.exit_selected
                    && i == g_save_load.selected);
        }
    }

    if (g_save_load.exit_button != nullptr)
    {
        g_save_load.exit_button->SetClass("selected",
                                          g_save_load.exit_selected);
    }

    MikuPan_RmlSaveLoadSyncDetail();

    if (scroll && total > 0 && !g_save_load.exit_selected)
    {
        Rml::Element* selected = MikuPan_RmlSaveLoadGetElement(
            ("save-entry-" + std::to_string(g_save_load.selected)).c_str());
        if (selected != nullptr)
        {
            selected->ScrollIntoView(false);
        }
    }
}

static void MikuPan_RmlSaveLoadSetStatus(const std::string& text,
                                         bool error)
{
    if (g_save_load.status != nullptr)
    {
        g_save_load.status->SetInnerRML(MikuPan_RmlSaveLoadEscape(text, false));
        g_save_load.status->SetClass("error", error);
    }
}

static void MikuPan_RmlSaveLoadSyncConfirm(void)
{
    const bool open = g_save_load.dialog_mode
        != MikuPanSaveLoadDialogMode::None;
    const bool notice = g_save_load.dialog_mode
        == MikuPanSaveLoadDialogMode::SaveComplete;

    if (g_save_load.root != nullptr)
    {
        g_save_load.root->SetClass("modal-open", open);
    }
    MikuPan_RmlSaveLoadSetHidden(g_save_load.confirm_dialog, !open);
    if (g_save_load.confirm_dialog != nullptr)
    {
        g_save_load.confirm_dialog->SetClass("notice", notice);
    }
    if (g_save_load.confirm_yes_label != nullptr)
    {
        g_save_load.confirm_yes_label->SetInnerRML(
            notice ? MikuPan_RmlSaveLoadTr(kSaveLoadStrOk) : MikuPan_RmlSaveLoadTr(kSaveLoadStrYes));
    }
    if (g_save_load.confirm_yes != nullptr)
    {
        g_save_load.confirm_yes->SetClass(
            "selected", notice || g_save_load.confirm_selection == 0);
    }
    if (g_save_load.confirm_no != nullptr)
    {
        MikuPan_RmlSaveLoadSetHidden(g_save_load.confirm_no, notice);
        g_save_load.confirm_no->SetClass(
            "selected", !notice && g_save_load.confirm_selection != 0);
    }
    if (open)
    {
        if (notice || g_save_load.confirm_selection == 0)
        {
            if (g_save_load.confirm_yes != nullptr)
            {
                g_save_load.confirm_yes->Focus();
            }
        }
        else if (g_save_load.confirm_no != nullptr)
        {
            g_save_load.confirm_no->Focus();
        }
    }
}

static std::filesystem::path MikuPan_RmlSaveLoadNewPath(void)
{
    const std::filesystem::path directory = MikuPan_RmlSaveLoadDirectory();
    int highest = 0;
    std::error_code error;
    std::filesystem::directory_iterator iterator(directory, error);
    std::filesystem::directory_iterator end;
    for (; !error && iterator != end; iterator.increment(error))
    {
        const std::filesystem::directory_entry& entry = *iterator;
        if (!entry.is_regular_file(error)
            || !MikuPan_RmlSaveLoadIsMikuPanSaveFilename(entry.path()))
        {
            error.clear();
            continue;
        }

        highest = std::max(
            highest, MikuPan_RmlSaveLoadFileNumber(directory, entry.path()));
    }

    if (highest == std::numeric_limits<int>::max())
        return {};
    return directory / MikuPanSave::ModernSaveFilename(highest + 1);
}

static void MikuPan_RmlSaveLoadCloseInternal(void)
{
    if (!g_save_load.open)
    {
        return;
    }

    g_save_load.open = false;
    g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::None;
    g_save_load.confirm_entry = -1;
    g_save_load.exit_selected = false;
    if (g_save_load.root != nullptr)
    {
        g_save_load.root->SetClass("modal-open", false);
    }
    MikuPan_RmlSaveLoadSetHidden(g_save_load.root, true);
    if (g_save_load.document != nullptr)
    {
        g_save_load.document->Hide();
    }
    if (g_save_load.mc_active)
    {
        mcEnd();
        g_save_load.mc_active = false;
    }
}

static bool MikuPan_RmlSaveLoadWrite(const std::filesystem::path& path)
{
    if (!g_save_load.mc_active || mc_ctrl.work_addr == nullptr
        || mc_game_size == 0)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrSaveNotReady), true);
        return false;
    }

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrCouldNotCreateFolder), true);
        return false;
    }

    mcMakeHeaderFile();
    mcMakeSaveFile(mc_ctrl.work_addr, MC_FILE_GAMEDATA1);

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrCouldNotOpenSave), true);
        return false;
    }

    output.write(reinterpret_cast<const char*>(mc_ctrl.work_addr), mc_game_size);
    output.close();
    if (!output)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrCouldNotWriteSave), true);
        return false;
    }

    std::filesystem::path thumbnail = path;
    thumbnail.replace_extension(".png");
    bool thumbnail_written = false;
    if (MikuPan_RmlSaveLoadPreviewUsable(g_save_load.preview_pixels))
    {
        thumbnail_written = MikuPan_ScreenshotWritePng(
            MikuPanSave::PathUtf8(thumbnail).c_str(),
            g_save_load.preview_pixels.data(),
            kPreviewWidth,
            kPreviewHeight) != 0;
    }
    if (!thumbnail_written)
    {
        std::error_code thumbnail_error;
        std::filesystem::remove(thumbnail, thumbnail_error);
    }

    const std::filesystem::path saved_path = path.lexically_normal();
    MikuPan_RmlSaveLoadScan();
    g_save_load.selected = 0;
    for (size_t index = 0; index < g_save_load.entries.size(); index++)
    {
        if (g_save_load.entries[index].path.lexically_normal() == saved_path)
        {
            g_save_load.selected = static_cast<int>(index) + 1;
            break;
        }
    }

    MikuPan_RmlSaveLoadBuildList();
    MikuPan_RmlSaveLoadSyncSelection(true);
    MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrSaveDataUpdated), false);
    g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::SaveComplete;
    g_save_load.confirm_entry = -1;
    g_save_load.confirm_selection = 0;
    if (g_save_load.confirm_message != nullptr)
    {
        g_save_load.confirm_message->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrSaveComplete));
    }
    MikuPan_RmlSaveLoadSyncConfirm();
    return true;
}

static bool MikuPan_RmlSaveLoadRead(const MikuPanSaveEntry& entry)
{
    if (!g_save_load.mc_active || mc_ctrl.work_addr == nullptr
        || mc_game_size == 0)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrLoadNotReady), true);
        return false;
    }

    std::error_code error;
    const uintmax_t size = std::filesystem::file_size(entry.path, error);
    if (error || size == 0 || size > mc_game_size)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrInvalidSize), true);
        return false;
    }

    std::memset(mc_ctrl.work_addr, 0, mc_game_size);
    std::ifstream input(entry.path, std::ios::binary);
    if (!input)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrCouldNotOpenSave), true);
        return false;
    }

    input.read(reinterpret_cast<char*>(mc_ctrl.work_addr),
               static_cast<std::streamsize>(size));
    if (!input)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrCouldNotReadSave), true);
        return false;
    }

    mc_ctrl.rw.header_flg = 0;
    mc_ctrl.rw.size = static_cast<int>(size);
    if (mcSetLoadFile(mc_ctrl.work_addr, MC_FILE_GAMEDATA1) != 0)
    {
        MikuPan_RmlSaveLoadSetStatus(MikuPan_RmlSaveLoadTr(kSaveLoadStrCorrupt), true);
        return false;
    }

    mcSetHeaderFile();
    g_save_load.queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_LOADED;
    MikuPan_RmlSaveLoadCloseInternal();
    return true;
}

static int MikuPan_RmlSaveLoadSelectedEntry(void)
{
    const int index = g_save_load.selected - (g_save_load.save_mode ? 1 : 0);
    return index >= 0 && index < static_cast<int>(g_save_load.entries.size())
        ? index
        : -1;
}

static bool MikuPan_RmlSaveLoadLoadDocument(void)
{
    char document_path[1024];
    if (!MikuPan_ResolveBasePath("resources/rml/save_load.rml",
                                 document_path,
                                 sizeof(document_path)))
    {
        return false;
    }

    g_save_load.document = g_save_load.context->LoadDocument(document_path);
    if (g_save_load.document == nullptr)
    {
        return false;
    }

    g_save_load.root = MikuPan_RmlSaveLoadGetElement("save-load-root");
    g_save_load.film_strip =
        MikuPan_RmlSaveLoadGetElement("save-load-film-strip");
    g_save_load.title = MikuPan_RmlSaveLoadGetElement("save-load-title");
    g_save_load.exit_button =
        MikuPan_RmlSaveLoadGetElement("save-load-exit");
    g_save_load.exit_label =
        MikuPan_RmlSaveLoadGetElement("save-load-exit-label");
    g_save_load.list = MikuPan_RmlSaveLoadGetElement("save-load-list");
    g_save_load.detail = MikuPan_RmlSaveLoadGetElement("save-load-detail");
    g_save_load.status = MikuPan_RmlSaveLoadGetElement("save-load-status");
    g_save_load.confirm_dialog =
        MikuPan_RmlSaveLoadGetElement("save-load-confirm");
    g_save_load.confirm_message =
        MikuPan_RmlSaveLoadGetElement("save-load-confirm-message");
    g_save_load.confirm_yes =
        MikuPan_RmlSaveLoadGetElement("save-load-confirm-yes");
    g_save_load.confirm_yes_label =
        MikuPan_RmlSaveLoadGetElement("save-load-confirm-yes-label");
    g_save_load.confirm_no =
        MikuPan_RmlSaveLoadGetElement("save-load-confirm-no");

    auto cancel_listener = std::make_unique<MikuPanSaveLoadCancelListener>();
    g_save_load.exit_button->AddEventListener(Rml::EventId::Click,
                                              cancel_listener.get());
    g_save_load.static_listeners.push_back(std::move(cancel_listener));

    auto exit_selection_listener =
        std::make_unique<MikuPanSaveLoadExitSelectionListener>();
    g_save_load.exit_button->AddEventListener(Rml::EventId::Mouseover,
                                              exit_selection_listener.get());
    g_save_load.static_listeners.push_back(
        std::move(exit_selection_listener));

    auto yes_listener = std::make_unique<MikuPanSaveLoadConfirmListener>(true);
    g_save_load.confirm_yes->AddEventListener(Rml::EventId::Click,
                                              yes_listener.get());
    g_save_load.static_listeners.push_back(std::move(yes_listener));

    auto no_listener = std::make_unique<MikuPanSaveLoadConfirmListener>(false);
    g_save_load.confirm_no->AddEventListener(Rml::EventId::Click,
                                             no_listener.get());
    g_save_load.static_listeners.push_back(std::move(no_listener));

    MikuPan_RmlSaveLoadSetHidden(g_save_load.root, true);
    MikuPan_RmlSaveLoadSetHidden(g_save_load.confirm_dialog, true);
    g_save_load.document->Hide();
    return true;
}

void MikuPanSaveLoadSelectionListener::ProcessEvent(Rml::Event& event)
{
    (void) event;
    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        return;
    }

    g_save_load.selected = selection;
    g_save_load.exit_selected = false;
    MikuPan_RmlSaveLoadSyncSelection(false);
    if (activate)
    {
        MikuPan_RmlSaveLoadActivate();
    }
}

void MikuPanSaveLoadCancelListener::ProcessEvent(Rml::Event& event)
{
    (void) event;
    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        return;
    }

    MikuPan_RmlSaveLoadHandleCancel();
}

void MikuPanSaveLoadExitSelectionListener::ProcessEvent(Rml::Event& event)
{
    (void) event;
    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        return;
    }

    g_save_load.exit_selected = true;
    MikuPan_RmlSaveLoadSyncSelection(false);
}

void MikuPanSaveLoadConfirmListener::ProcessEvent(Rml::Event& event)
{
    (void) event;
    if (g_save_load.dialog_mode == MikuPanSaveLoadDialogMode::None)
    {
        return;
    }

    g_save_load.confirm_selection = confirm ? 0 : 1;
    MikuPan_RmlSaveLoadActivate();
}

bool MikuPan_RmlSaveLoadInit(Rml::Context* context)
{
    if (g_save_load.initialized)
    {
        return true;
    }

    g_save_load.context = context;
    if (context == nullptr || !MikuPan_RmlSaveLoadLoadDocument())
    {
        g_save_load = MikuPanRmlSaveLoadState();
        return false;
    }

    g_save_load.initialized = true;
    return true;
}

void MikuPan_RmlSaveLoadStartFrame(void)
{
    if (!g_save_load.initialized || !g_save_load.open)
    {
        return;
    }

    MikuPan_RmlSaveLoadUpdateFilmHeader();
    if (g_film_header_request.load_id < 0)
    {
        MikuPan_RmlSaveLoadUpdateChapterCards();
    }

    const bool icons_ready = MikuPan_RmlUiItemIconsReady() != 0;
    if (icons_ready != g_save_load.detail_icons_ready)
    {
        g_save_load.detail_icons_ready = icons_ready;
        g_save_load.detail_selection = -2;
    }

    MikuPan_RmlSaveLoadSyncSelection(false);
    MikuPan_RmlSaveLoadSyncConfirm();
}

void MikuPan_RmlSaveLoadPrepareShutdown(void)
{
    if (g_save_load.open)
    {
        MikuPan_RmlSaveLoadCloseInternal();
    }
}

void MikuPan_RmlSaveLoadShutdown(void)
{
    g_save_load = MikuPanRmlSaveLoadState();
}

MIKUPAN_EXTERN_C {

void MikuPan_RmlSaveLoadOpenSave(int mission_flag)
{
    if (!g_save_load.initialized || g_save_load.document == nullptr)
    {
        return;
    }

    if (g_save_load.open)
    {
        MikuPan_RmlSaveLoadCloseInternal();
    }

    mcInit(MC_MODE_GAMESAVE,
           static_cast<u_int*>(MikuPan_GetHostPointer(MC_WORK_ADDRESS)),
           static_cast<u_char>(mission_flag));
    g_save_load.mc_active = true;
    MikuPan_RmlUiRequestItemIcons();
    g_save_load.detail_icons_ready = MikuPan_RmlUiItemIconsReady() != 0;
    g_save_load.save_mode = true;
    g_save_load.open = true;
    g_save_load.selected = 0;
    g_save_load.confirm_entry = -1;
    g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::None;
    g_save_load.confirm_selection = 1;
    g_save_load.exit_selected = false;
    g_save_load.queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_NONE;
    MikuPan_RmlSaveLoadScan();
    MikuPan_RmlSaveLoadBuildList();
    MikuPan_RmlSaveLoadSetStatus(
        MikuPan_RmlSaveLoadTr(kSaveLoadStrSaveModeHint), false);
    if (g_save_load.title != nullptr)
    {
        g_save_load.title->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrSaveFile));
    }
    if (g_save_load.exit_label != nullptr)
    {
        g_save_load.exit_label->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrBackHint));
    }
    MikuPan_RmlSaveLoadSetHidden(g_save_load.root, false);
    g_save_load.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    g_save_load.document->PullToFront();
    MikuPan_RmlSaveLoadSyncSelection(true);
    MikuPan_RmlSaveLoadApplyLanguage(MikuPan_GetUiLanguage());
}

void MikuPan_RmlSaveLoadOpenLoad(void)
{
    if (!g_save_load.initialized || g_save_load.document == nullptr)
    {
        return;
    }

    if (g_save_load.open)
    {
        MikuPan_RmlSaveLoadCloseInternal();
    }

    mcInit(MC_MODE_GAMELOAD,
           static_cast<u_int*>(MikuPan_GetHostPointer(MC_WORK_ADDRESS)),
           0);
    g_save_load.mc_active = true;
    MikuPan_RmlUiRequestItemIcons();
    g_save_load.detail_icons_ready = MikuPan_RmlUiItemIconsReady() != 0;
    g_save_load.save_mode = false;
    g_save_load.open = true;
    g_save_load.selected = 0;
    g_save_load.confirm_entry = -1;
    g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::None;
    g_save_load.confirm_selection = 1;
    g_save_load.exit_selected = false;
    g_save_load.queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_NONE;
    MikuPan_RmlSaveLoadScan();
    MikuPan_RmlSaveLoadBuildList();
    MikuPan_RmlSaveLoadSetStatus(
        g_save_load.entries.empty()
            ? MikuPan_RmlSaveLoadTr(kSaveLoadStrLoadModeEmptyHint)
            : MikuPan_RmlSaveLoadTr(kSaveLoadStrSelectToContinue),
        false);
    if (g_save_load.title != nullptr)
    {
        g_save_load.title->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrLoadFile));
    }
    if (g_save_load.exit_label != nullptr)
    {
        g_save_load.exit_label->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrBackHint));
    }
    MikuPan_RmlSaveLoadSetHidden(g_save_load.root, false);
    g_save_load.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
    g_save_load.document->PullToFront();
    MikuPan_RmlSaveLoadSyncSelection(true);
    MikuPan_RmlSaveLoadApplyLanguage(MikuPan_GetUiLanguage());
}

void MikuPan_RmlSaveLoadClose(void)
{
    MikuPan_RmlSaveLoadCloseInternal();
}

int MikuPan_RmlSaveLoadIsOpen(void)
{
    return g_save_load.open ? 1 : 0;
}

int MikuPan_RmlSaveLoadHandleVerticalInput(int direction)
{
    if (!g_save_load.open)
    {
        return 0;
    }

    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::SaveComplete)
        {
            g_save_load.confirm_selection = direction < 0 ? 0 : 1;
            MikuPan_RmlSaveLoadSyncConfirm();
        }
        return 1;
    }

    const int total = MikuPan_RmlSaveLoadTotalItems();
    if (total <= 0)
    {
        g_save_load.exit_selected = true;
        MikuPan_RmlSaveLoadSyncSelection(false);
        return 1;
    }
    if (g_save_load.exit_selected)
    {
        if (direction < 0)
        {
            g_save_load.exit_selected = false;
            g_save_load.selected = total - 1;
            MikuPan_RmlSaveLoadSyncSelection(true);
        }
        return 1;
    }

    if (direction > 0 && g_save_load.selected >= total - 1)
    {
        g_save_load.exit_selected = true;
        MikuPan_RmlSaveLoadSyncSelection(false);
        return 1;
    }

    const int next = std::clamp(g_save_load.selected + (direction < 0 ? -1 : 1),
                                0,
                                total - 1);
    if (next != g_save_load.selected)
    {
        g_save_load.selected = next;
        MikuPan_RmlSaveLoadSyncSelection(true);
    }
    return 1;
}

int MikuPan_RmlSaveLoadHandleHorizontalInput(int direction)
{
    if (!g_save_load.open)
    {
        return 0;
    }

    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::SaveComplete)
        {
            g_save_load.confirm_selection = direction < 0 ? 0 : 1;
            MikuPan_RmlSaveLoadSyncConfirm();
        }
        return 1;
    }

    if (direction > 0)
    {
        g_save_load.exit_selected = true;
        MikuPan_RmlSaveLoadSyncSelection(false);
    }
    else if (direction < 0 && g_save_load.exit_selected)
    {
        g_save_load.exit_selected = false;
        MikuPan_RmlSaveLoadSyncSelection(true);
    }
    return 1;
}

int MikuPan_RmlSaveLoadActivate(void)
{
    if (!g_save_load.open)
    {
        return 0;
    }

    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        const MikuPanSaveLoadDialogMode dialog_mode = g_save_load.dialog_mode;
        const int entry_index = g_save_load.confirm_entry;
        const bool confirmed = g_save_load.confirm_selection == 0;

        if (dialog_mode == MikuPanSaveLoadDialogMode::SaveComplete)
        {
            g_save_load.queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_SAVED;
            g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::None;
            MikuPan_RmlSaveLoadSyncConfirm();
            MikuPan_RmlSaveLoadCloseInternal();
            return 1;
        }

        g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::None;
        g_save_load.confirm_entry = -1;
        MikuPan_RmlSaveLoadSyncConfirm();

        if (!confirmed)
        {
            return 1;
        }

        if (dialog_mode == MikuPanSaveLoadDialogMode::NewSave)
        {
            MikuPan_RmlSaveLoadWrite(MikuPan_RmlSaveLoadNewPath());
            return 1;
        }

        if (entry_index < 0
            || entry_index >= static_cast<int>(g_save_load.entries.size()))
        {
            return 1;
        }

        if (g_save_load.save_mode)
        {
            MikuPan_RmlSaveLoadWrite(g_save_load.entries[entry_index].path);
        }
        else
        {
            MikuPan_RmlSaveLoadRead(g_save_load.entries[entry_index]);
        }
        return 1;
    }

    if (g_save_load.exit_selected)
    {
        return MikuPan_RmlSaveLoadHandleCancel();
    }

    if (g_save_load.save_mode && g_save_load.selected == 0)
    {
        g_save_load.confirm_entry = -1;
        g_save_load.confirm_selection = 1;
        g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::NewSave;
        if (g_save_load.confirm_message != nullptr)
        {
            g_save_load.confirm_message->SetInnerRML(
                MikuPan_RmlSaveLoadTr(kSaveLoadStrConfirmNewSave));
        }
        MikuPan_RmlSaveLoadSyncConfirm();
        return 1;
    }

    const int entry_index = MikuPan_RmlSaveLoadSelectedEntry();
    if (entry_index < 0)
    {
        return 1;
    }

    g_save_load.confirm_entry = entry_index;
    g_save_load.confirm_selection = 1;
    g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::Entry;
    if (g_save_load.confirm_message != nullptr)
    {
        if (g_save_load.save_mode)
        {
            g_save_load.confirm_message->SetInnerRML(
                MikuPan_RmlSaveLoadTr(kSaveLoadStrConfirmReplace));
        }
        else
        {
            g_save_load.confirm_message->SetInnerRML(
                MikuPan_RmlSaveLoadTr(kSaveLoadStrConfirmLoad));
        }
    }
    MikuPan_RmlSaveLoadSyncConfirm();
    return 1;
}

int MikuPan_RmlSaveLoadHandleCancel(void)
{
    if (!g_save_load.open)
    {
        return 0;
    }

    if (g_save_load.dialog_mode != MikuPanSaveLoadDialogMode::None)
    {
        if (g_save_load.dialog_mode == MikuPanSaveLoadDialogMode::SaveComplete)
        {
            return 1;
        }
        g_save_load.dialog_mode = MikuPanSaveLoadDialogMode::None;
        g_save_load.confirm_entry = -1;
        MikuPan_RmlSaveLoadSyncConfirm();
        return 1;
    }

    g_save_load.queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_CANCELLED;
    MikuPan_RmlSaveLoadCloseInternal();
    return 1;
}

int MikuPan_RmlSaveLoadConsumeResult(void)
{
    const int result = g_save_load.queued_result;
    g_save_load.queued_result = MIKUPAN_RML_SAVE_LOAD_RESULT_NONE;
    return result;
}

void MikuPan_RmlSaveLoadCapturePreview(void)
{
    g_save_load.preview_pixels.resize(kPreviewWidth * kPreviewHeight * 4);
    if (!MikuPan_ReadResolvedFramebufferRGBA8TopLeft(
            kPreviewWidth,
            kPreviewHeight,
            g_save_load.preview_pixels.data()))
    {
        g_save_load.preview_pixels.clear();
        return;
    }

    for (size_t alpha = 3; alpha < g_save_load.preview_pixels.size();
         alpha += 4)
    {
        g_save_load.preview_pixels[alpha] = 255;
    }

    if (!MikuPan_RmlSaveLoadPreviewUsable(g_save_load.preview_pixels))
    {
        g_save_load.preview_pixels.clear();
    }
}

void MikuPan_RmlSaveLoadApplyLanguage(int language)
{
    if (!g_save_load.initialized)
    {
        return;
    }

    g_save_load.language = std::clamp(language, 0, 4);

    if (g_save_load.title != nullptr)
    {
        g_save_load.title->SetInnerRML(MikuPan_RmlSaveLoadTr(
            g_save_load.save_mode ? kSaveLoadStrSaveFile : kSaveLoadStrLoadFile));
    }
    if (g_save_load.exit_label != nullptr)
    {
        g_save_load.exit_label->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrBackHint));
    }
    if (g_save_load.confirm_no != nullptr)
    {
        if (Rml::Element* label = g_save_load.confirm_no->QuerySelector(".ff-prompt-button-label"))
        {
            label->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrNo));
        }
    }
    if (Rml::Element* hint = MikuPan_RmlSaveLoadGetElement("save-load-controls"))
    {
        hint->SetInnerRML(MikuPan_RmlSaveLoadTr(kSaveLoadStrControlsHint));
    }

    MikuPan_RmlSaveLoadBuildList();
    MikuPan_RmlSaveLoadSyncSelection(false);
}

}

MIKUPAN_NAMESPACE_END
