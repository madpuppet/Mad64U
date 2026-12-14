#include "common.h"
#include "TestRun.h"
#include "ViceBridge.h"
#include "LogManager.h"
#include <atomic>
#include <fstream>
#include <thread>

extern "C" {
#include "src/main.h"
};

extern "C" int helper_autostart_in_progress();
extern "C" int helper_is_jammed();
extern "C" int helper_basic_rom_visible();
extern "C" void helper_draw_next_frame();

extern u32 C64Palette[16];

// where BASIC prints "READY.", once a program or a typed command has ended
#define BASIC_READY 0xa474

// frames to go on for after the program ends, so that READY. is on the screen
#define FRAMES_AFTER_READY 3

// if the emulator gets nowhere at all
#define TIMEOUT_SECONDS 300

namespace TestRun
{
    enum class State { Starting, Running, Drawing };

    static std::filesystem::path s_program, s_screenshot, s_text;
    static int s_frameLimit = 3000;

    static std::atomic<bool> s_active = false;
    static State s_state = State::Starting;
    static int s_frames = 0;
    static int s_readyFrames = -1;          // frames since READY, -1 before it
    static int s_exitCode = Exit_Error;

    [[noreturn]] static void Exit(int code)
    {
        fflush(stdout);
        fflush(stderr);
        // the emulator's other threads are still running, so don't run destructors under them
        std::_Exit(code);
    }

    [[noreturn]] static void Fail(const std::string& message)
    {
        fprintf(stderr, "Mad64U: %s\n", message.c_str());
        Exit(Exit_Error);
    }

    static std::filesystem::path AbsolutePath(const char* utf8)
    {
        std::error_code ec;
        std::filesystem::path path((const char8_t*)utf8);
        auto absolute = std::filesystem::absolute(path, ec);
        return ec ? path : absolute;
    }

    static std::string Utf8(const std::filesystem::path& path)
    {
        auto text = path.u8string();
        return std::string((const char*)text.c_str());
    }

    bool Requested(int argc, char* argv[])
    {
        return std::any_of(argv + 1, argv + argc, [](const char* arg) { return strcmp(arg, "--headless") == 0; });
    }

    bool ParseArguments(int argc, char* argv[])
    {
        std::string error;
        for (int i = 1; i < argc && error.empty(); i++)
        {
            std::string arg = argv[i];
            if (arg == "--headless")
                continue;
            if (arg == "--frames" || arg == "--screenshot" || arg == "--text")
            {
                if (++i == argc)
                    error = arg + " needs a value";
                else if (arg == "--screenshot")
                    s_screenshot = AbsolutePath(argv[i]);
                else if (arg == "--text")
                    s_text = AbsolutePath(argv[i]);
                else
                {
                    char* end;
                    long frames = strtol(argv[i], &end, 10);
                    if (*end || frames < 1 || frames > 10000000)
                        error = std::format("--frames needs a number from 1, not {}", argv[i]);
                    s_frameLimit = (int)frames;
                }
            }
            else if (arg.starts_with("--"))
                error = "unknown option " + arg;
            else if (!s_program.empty())
                error = "more than one file to run";
            else
                s_program = AbsolutePath(argv[i]);
        }

        std::error_code ec;
        std::string ext = s_program.extension().string();
        for (char& c : ext)
            c = (char)tolower((unsigned char)c);

        if (error.empty())
        {
            if (s_program.empty())
                error = "no file to run";
            else if (ext != ".prg" && ext != ".d64" && ext != ".crt")
                error = "not a PRG, D64 or CRT file: " + Utf8(s_program);
            else if (!std::filesystem::is_regular_file(s_program, ec))
                error = "file not found: " + Utf8(s_program);
        }
        if (error.empty())
            return true;

        fprintf(stderr, "Mad64U: %s\n"
            "usage: Mad64U.exe <file.prg|file.d64|file.crt> --headless [--frames <n>] [--screenshot <file.png>] [--text <file.txt>]\n",
            error.c_str());
        return false;
    }

    void Run()
    {
        // the emulator lists the drive ROMs it doesn't have there
        freopen("NUL", "w", stdout);

        LogManager::Startup();
        ViceBridge::Startup();
        s_active = true;

        auto cmd = new VBC_RunPrg;
        cmd->m_path = Utf8(s_program);
        ViceBridge::Instance().SendMad2Vice(cmd);

        auto emulator = []()
            {
                // -default: leave out any vicerc file. -seed: every run is the same. -warp: as fast as it goes.
                const char* args[] = { "mad64u.exe", "-default", "-silent", "-seed", "1", "-pal", "-VICIImodel", "6569",
                                       "-sounddev", "dummy", "-warp", nullptr };
                main_program((int)std::size(args) - 1, (char**)args);
                Fail("the emulator didn't start");
            };
        std::thread(emulator).detach();

        // the emulation thread ends the process
        std::this_thread::sleep_for(std::chrono::seconds(TIMEOUT_SECONDS));
        Fail(std::format("gave up after {} seconds", TIMEOUT_SECONDS));
    }

    bool IsActive()
    {
        return s_active;
    }

    void StartFailed()
    {
        if (s_active)
            Fail("couldn't start " + Utf8(s_program));
    }

    // The text screen as ASCII, without trailing spaces or empty lines at the end. Characters with no ASCII
    // equivalent are ?, and reversed ones are as if they weren't.
    static std::string ScreenText()
    {
        auto state = std::make_unique<VicRasterState>();
        ViceBridge::Instance().GetVicRasterState(*state);
        u8 memory = state->m_regs[0x18];
        const u8* screen = state->m_ram + state->m_bank + (memory >> 4) * 0x400;
        bool lowerCase = (memory & 2) != 0;

        std::string text;
        for (int y = 0; y < 25; y++)
        {
            std::string line;
            for (int x = 0; x < 40; x++)
            {
                u8 code = screen[y * 40 + x] & 0x7f;
                char c = '?';
                if (code == 0)
                    c = '@';
                else if (code <= 26)
                    c = (char)((lowerCase ? 'a' : 'A') + code - 1);
                else if (code == 27)
                    c = '[';
                else if (code == 29)
                    c = ']';
                else if (code >= 32 && code < 64)
                    c = (char)code;
                else if (code == 96)
                    c = ' ';            // shifted space
                else if (lowerCase && code >= 65 && code <= 90)
                    c = (char)code;
                line += c;
            }
            line.erase(line.find_last_not_of(' ') + 1);
            text += line + "\n";
        }
        text.erase(text.find_last_not_of('\n') + 1);
        return text + "\n";
    }

    void Instruction(u16 pc)
    {
        if (pc == BASIC_READY && s_active && s_state == State::Running && s_readyFrames < 0 && helper_basic_rom_visible())
            s_readyFrames = 0;
    }

    void Frame()
    {
        if (!s_active)
            return;

        if (s_state == State::Starting)
        {
            if (!helper_autostart_in_progress())
                s_state = State::Running;
        }
        else if (s_state == State::Running)
        {
            s_frames++;
            if (helper_is_jammed())
                s_exitCode = Exit_Jammed;
            else if (s_readyFrames >= 0 && ++s_readyFrames > FRAMES_AFTER_READY)
                s_exitCode = Exit_Ready;
            else if (s_readyFrames < 0 && s_frames >= s_frameLimit)
                s_exitCode = Exit_FrameLimit;
            else
                return;

            s_state = State::Drawing;
            helper_draw_next_frame();
        }
    }

    void Picture(const u8* buffer, int width, int firstLine, int lastLine)
    {
        if (!s_active || s_state != State::Drawing)
            return;

        if (!s_screenshot.empty())
        {
            int height = lastLine - firstLine;
            SDL_Surface* surface = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_ARGB8888);
            if (!surface)
                Fail(SDL_GetError());
            for (int y = 0; y < height; y++)
            {
                u32* out = (u32*)((u8*)surface->pixels + y * surface->pitch);
                for (int x = 0; x < width; x++)
                    out[x] = C64Palette[buffer[(firstLine + y) * width + x] & 15];
            }
            if (!SDL_SavePNG(surface, Utf8(s_screenshot).c_str()))
                Fail(std::format("couldn't write {}: {}", Utf8(s_screenshot), SDL_GetError()));
        }

        if (!s_text.empty())
        {
            std::ofstream file(s_text, std::ios::binary);
            file << ScreenText();
            file.close();
            if (!file)
                Fail("couldn't write " + Utf8(s_text));
        }

        Exit(s_exitCode);
    }
}
