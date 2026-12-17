#include "mikupan/mikupan_region.h"
#include "mikupan_automation.h"
#include "common.h"
#include "enums.h"
#include "main/glob.h"
#include "mikupan/debug/mikupan_logging_c.h"
#include "mikupan/mikupan_screenshot.h"
#include "mikupan/rendering/mikupan_gpu.h"

#include <SDL3/SDL.h>
#include <sstream>
#include <string>


MIKUPAN_NAMESPACE_BEGIN

static int g_automation_state = 0; /* 0 = not checked, 1 = running, -1 = off */
static std::string g_script_path;
static Sint64 g_script_offset = 0;
static int g_wait_frames = 0;
static unsigned int g_frame = 0;
static SDL_JoystickID g_pad_id = 0;
static SDL_Joystick *g_pad = nullptr;
static int g_release_button = SDL_GAMEPAD_BUTTON_INVALID;
static std::string g_shot_path;

static SDL_GamepadButton ButtonFromName(const std::string &name)
{
    if (name == "cross") return SDL_GAMEPAD_BUTTON_SOUTH;
    if (name == "circle") return SDL_GAMEPAD_BUTTON_EAST;
    if (name == "square") return SDL_GAMEPAD_BUTTON_WEST;
    if (name == "triangle") return SDL_GAMEPAD_BUTTON_NORTH;
    if (name == "select") return SDL_GAMEPAD_BUTTON_BACK;
    if (name == "up") return SDL_GAMEPAD_BUTTON_DPAD_UP;
    if (name == "down") return SDL_GAMEPAD_BUTTON_DPAD_DOWN;
    if (name == "left") return SDL_GAMEPAD_BUTTON_DPAD_LEFT;
    if (name == "right") return SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
    if (name == "l1") return SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
    if (name == "r1") return SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
    if (name == "l3") return SDL_GAMEPAD_BUTTON_LEFT_STICK;
    if (name == "r3") return SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    return SDL_GetGamepadButtonFromString(name.c_str());
}

static bool IsTrigger(int axis)
{
    return axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER
           || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
}

/// `value` runs -1..1 for sticks and 0..1 for triggers.
static void SetAxis(int axis, float value)
{
    value = SDL_clamp(value, IsTrigger(axis) ? 0.0f : -1.0f, 1.0f);
    /* A virtual trigger rests at the bottom of the axis range, not at 0. */
    const float raw = IsTrigger(axis)
                          ? value * 65535.0f + SDL_JOYSTICK_AXIS_MIN
                          : value * SDL_JOYSTICK_AXIS_MAX;
    SDL_SetJoystickVirtualAxis(g_pad, axis, (Sint16) raw);
}

static void AttachPad(void)
{
    /* The script must keep working while another window has the focus. */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "MikuPan automation";
    g_pad_id = SDL_AttachVirtualJoystick(&desc);
    g_pad = g_pad_id != 0 ? SDL_OpenJoystick(g_pad_id) : nullptr;

    if (g_pad == nullptr)
    {
        info_log("Automation: no virtual gamepad: %s", SDL_GetError());
        return;
    }

    SetAxis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0.0f);
    SetAxis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0.0f);
}

static void SaveShot(const unsigned char *rgba, int width, int height)
{
    const int ok = MikuPan_ScreenshotWritePng(g_shot_path.c_str(), rgba, width,
                                              height);
    info_log("Automation: %s %s (%dx%d)", ok ? "saved" : "could not write",
             g_shot_path.c_str(), width, height);
}

/// Next complete line, or false when the script has no more for now. The file
/// is reopened each time so that commands can be appended while the game runs.
static bool ReadLine(std::string *line)
{
    SDL_IOStream *file = SDL_IOFromFile(g_script_path.c_str(), "rb");
    if (file == nullptr)
    {
        return false;
    }

    line->clear();
    bool complete = false;
    char c = 0;
    if (SDL_SeekIO(file, g_script_offset, SDL_IO_SEEK_SET) >= 0)
    {
        while (!complete && SDL_ReadIO(file, &c, 1) == 1)
        {
            complete = c == '\n';
            if (!complete && c != '\r')
            {
                line->push_back(c);
            }
        }
    }

    if (complete)
    {
        g_script_offset = SDL_TellIO(file);
    }
    SDL_CloseIO(file);
    return complete;
}

/// Returns false when the command ends the game.
static bool RunCommand(const std::string &line)
{
    std::istringstream in(line);
    std::string command;
    std::string name;
    if (!(in >> command) || command[0] == '#')
    {
        return true;
    }

    info_log("Automation: frame %u mode %d/%d: %s", g_frame, sys_wrk.game_mode,
             ingame_wrk.mode, line.c_str());

    if (command == "quit")
    {
        return false;
    }

    if (command == "wait")
    {
        in >> g_wait_frames;
        return true;
    }

    in >> name;

    if (command == "shot" && !name.empty())
    {
        const size_t slash = g_script_path.find_last_of("/\\");
        const std::string folder = slash == std::string::npos
                                       ? std::string()
                                       : g_script_path.substr(0, slash + 1);
        g_shot_path = folder + name + ".png";
        MikuPan_GPURequestWindowCapture(SaveShot);
        /* Let this frame finish, so that two shots cannot share one frame. */
        g_wait_frames = 1;
        return true;
    }

    if (command == "axis")
    {
        const SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(name.c_str());
        float value = 0.0f;
        if (axis != SDL_GAMEPAD_AXIS_INVALID && in >> value)
        {
            SetAxis(axis, value);
            return true;
        }
    }

    if (command == "press" || command == "down" || command == "up")
    {
        const SDL_GamepadButton button = ButtonFromName(name);
        if (button != SDL_GAMEPAD_BUTTON_INVALID)
        {
            SDL_SetJoystickVirtualButton(g_pad, button, command != "up");
            if (command == "press")
            {
                g_release_button = button;
                if (!(in >> g_wait_frames))
                {
                    g_wait_frames = 4;
                }
            }
            return true;
        }
    }

    info_log("Automation: cannot run \"%s\"", line.c_str());
    return true;
}

int MikuPan_AutomationStep(void)
{
    if (g_automation_state == 0)
    {
        const char *path = SDL_getenv("MIKUPAN_AUTOMATION");
        g_automation_state = path != nullptr && path[0] != '\0' ? 1 : -1;
        if (g_automation_state > 0)
        {
            g_script_path = path;
            AttachPad();
        }
    }

    if (g_automation_state < 0)
    {
        return 1;
    }

    g_frame++;
    if (g_wait_frames > 0)
    {
        g_wait_frames--;
        return 1;
    }

    if (g_release_button != SDL_GAMEPAD_BUTTON_INVALID)
    {
        SDL_SetJoystickVirtualButton(g_pad, g_release_button, false);
        g_release_button = SDL_GAMEPAD_BUTTON_INVALID;
        /* The game must see the release before the next press. */
        g_wait_frames = 1;
        return 1;
    }

    std::string line;
    while (g_wait_frames <= 0 && ReadLine(&line))
    {
        if (!RunCommand(line))
        {
            return 0;
        }
    }

    return 1;
}

void MikuPan_AutomationShutdown(void)
{
    if (g_pad != nullptr)
    {
        SDL_CloseJoystick(g_pad);
        g_pad = nullptr;
    }
    if (g_pad_id != 0)
    {
        SDL_DetachVirtualJoystick(g_pad_id);
        g_pad_id = 0;
    }
}

MIKUPAN_NAMESPACE_END
