#include "common.h"
#include "Application.h"
#include "WindowTree.h"
#include "IconRenderer.h"
#include "WindowBase.h"
#include "WindowMenuList.h"
#include "Settings.h"
#include "SourceFileManager.h"
#include "LogManager.h"
#include "ProjectListWindow.h"
#include "MemViewWindow.h"
#include "OutputWindow.h"
#include "UndoBufferWindow.h"
#include "NetworkManager.h"
#include "SearchWindow.h"
#include "EmuScreenWindow.h"
#include "VicScreenWindow.h"
#include "SidWindow.h"
#include "DriveIOWindow.h"
#include "InputScreenWindow.h"
#include "SpriteViewWindow.h"
#include "BitmapViewWindow.h"
#include "ScreenMapViewWindow.h"
#include "DisAssemblyWindow.h"
#include "ViceBridge.h"
#include "FunctionsWindow.h"
#include "Cpu6502.h"
#include "Importer.h"
#include <filesystem>

extern "C" {
#include "src/main.h"
};

u32 CustomEvent_Timer = 0;

typedef void (SDLCALL* SDL_DialogFileCallback)(void* userdata, const char* const* filelist, int filter);

u32 C64Palette[16] = {
    0xff000000,  0xffffffff,  0xff68372b,  0xff70a4b2,  0xff6f3d86,  0xff588d43,  0xff352879,  0xffb8c76f,
    0xff6f4f25,  0xff433900,  0xff9a6759,  0xff444444,  0xff6c6c6c,  0xff9ad284,  0xff6c5eb5,  0xff959595
};

u32 ViewColours[4] = { 2,3,4,5 };

void WriteViewColourSettings()
{
    Settings::Instance().SetInt(SETTING_COLOUR_1, ViewColours[0]);
    Settings::Instance().SetInt(SETTING_COLOUR_2, ViewColours[1]);
    Settings::Instance().SetInt(SETTING_COLOUR_3, ViewColours[2]);
    Settings::Instance().SetInt(SETTING_COLOUR_4, ViewColours[3]);
}

static const char* s_themecolor_name[NumThemeColor] =
{
    "TitleBar",
    "MenuText",
    "MenuItemText",
    "MenuItemBackground",
    "MenuItemBackgroundSelected",
    "WindowBackground",
    "WindowClientEmpty",
    "LayoutSplit",
    "TabBackground",
    "TabText",
    "TabTextModified",
    "TabTextSelected",
    "TabHighlight",
    "SourceBackground",
    "SourceBackgroundSelected",
    "ScrollBarBackground",
    "ScrollBar",
    "ScrollBarSelected",
    "Cursor",
    "TextHighlight",
    "HighlightLine",
    "HighlightArea",
    "WindowEdgeLight",
    "WindowEdgeDark",
    "WindowEdgeLightSelected",
    "WindowEdgeDarkSelected",
    "SearchTitleBack",
    "SearchTextBack",
    "SearchTextBackSelected",
    "SearchTitle",
    "SearchText",
    "TextGeneral",
    "TextOperator",
    "TextString",
    "TextLabel",
    "TextComment"
};


SDL_DialogFileFilter s_filters[] =
{
    { "Asm Files", "asm" },
    { "C Files", "c" },
    { "Text Files", "txt" },
    { "All Files", "*" }
};

SDL_DialogFileFilter s_autoStartFilters[] =
{
    { "Executables", "prg;d64;crt" }
};

SDL_DialogFileFilter s_mountDiskFilters[] =
{
    { "Executables", "d64" }
};

SDL_DialogFileFilter s_importFilters[] =
{
    { "PRG / SID / KLA / ART files", "prg;sid;kla;koa;art" },
    { "All Files", "*" }
};

// directory the file requestors (File and Vice menus) open in: the one the last file was picked from, else the
// current directory
static std::string GetViceFileDir()
{
    std::string dir = Settings::Instance().GetString(SETTING_VICE_LAST_DIR);
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec))
        dir = std::filesystem::current_path().string();
    return dir;
}

// remember the directory of a file picked from a file requestor.
// SDL may call the dialog callbacks on another thread, so the settings are updated on the main thread.
static void RememberViceFileDir(const char* file)
{
    auto dir = new std::string(std::filesystem::path(file).parent_path().string());
    SDL_RunOnMainThread([](void* userdata)
        {
            auto dir = (std::string*)userdata;
            if (!dir->empty())
            {
                Settings::Instance().SetString(SETTING_VICE_LAST_DIR, *dir);
                Settings::Instance().Save();
            }
            delete dir;
        }, dir, false);
}

void LoadFileCallback(void* userdata, const char* const* filelist, int filter)
{
    if (filelist && *filelist)
    {
        RememberViceFileDir(*filelist);
        std::vector<std::string> paths;
        while (*filelist)
        {
            paths.push_back(std::string(*filelist));
            filelist++;
        }

        SourceFileManager::Instance().RequestLoadFiles(paths);
    }
    else
    {
        Log("No File Selected\n");
    }
}

void DeplayPrgToU64Callback(void* userdata, const char* const* filelist, int filter)
{
    if (filelist && *filelist)
    {
        std::filesystem::path path = *filelist;
        SourceFileManager::Instance().Deploy(path);
    }
}

static void AutoStartFile(const std::string& path)
{
    auto cmd = new VBC_RunPrg;
    cmd->m_path = path;
    ViceBridge::Instance().SendMad2Vice(cmd);
}

// autostart the file given on the command line
void Application::AutoStartFromCommandLine()
{
    if (m_autoStartPath.empty())
        return;

    std::filesystem::path path((const char8_t*)m_autoStartPath.c_str());
    std::string ext = path.extension().string();
    for (char& c : ext)
        c = (char)tolower((unsigned char)c);

    std::error_code ec;
    if (ext != ".prg" && ext != ".d64" && ext != ".crt")
        Log(LogGroup::System, "Can't autostart {}: not a PRG, D64 or CRT file\n", m_autoStartPath);
    else if (!std::filesystem::is_regular_file(path, ec))
        Log(LogGroup::System, "Can't autostart {}: file not found\n", m_autoStartPath);
    else
    {
        Log(LogGroup::System, "Autostart {}\n", m_autoStartPath);
        AutoStartFile(m_autoStartPath);
    }
}

void AutoStartFileCallback(void* userdata, const char* const* filelist, int filter)
{
    if (filelist && *filelist)
    {
        RememberViceFileDir(*filelist);
        AutoStartFile(*filelist);
    }
}

// File/Import: disassemble PRG / SID files into runnable KickAssembler source and open them
void ImportFileCallback(void* userdata, const char* const* filelist, int filter)
{
    if (!filelist || !*filelist)
        return;

    RememberViceFileDir(*filelist);
    std::vector<std::string> paths;
    for (; *filelist; filelist++)
    {
        std::string asmPath, error;
        if (ImportBinary(*filelist, asmPath, error))
        {
            Log(LogGroup::System, "Imported {} -> {}\n", *filelist, asmPath);
            paths.push_back(asmPath);
        }
        else
        {
            Log(LogGroup::System, "Import of {} failed: {}\n", *filelist, error);
        }
    }
    if (!paths.empty())
        SourceFileManager::Instance().RequestLoadFiles(paths);
}

void MountDiskFileCallback(void* userdata, const char* const* filelist, int filter)
{
    if (filelist && *filelist)
    {
        RememberViceFileDir(*filelist);
        auto cmd = new VBC_MountDisk;
        cmd->m_path = std::string(*filelist);
        ViceBridge::Instance().SendMad2Vice(cmd);
    }
}



void SaveFileCallback(void* userdata, const char* const* filelist, int filter)
{
    SourceFile* file = (SourceFile*)userdata;
    if (filelist && *filelist)
    {
        RememberViceFileDir(*filelist);
        SourceFileManager::Instance().RenameFile(file, *filelist);
        SourceFileManager::Instance().SaveFile(file);
    }
    else
    {
        Log("No File Selected\n");
    }
}

void Application::CreateMenus()
{
    auto& wm = WindowManager::Instance();

    auto newFile = []()
        {
            SourceFileManager::Instance().NewFile("");
        };

    auto loadFile = []()
        {
            std::string cwd = GetViceFileDir();

            SDL_ShowOpenFileDialog(
                LoadFileCallback,
                nullptr,
                nullptr,        // parent window
                s_filters,
                SDL_arraysize(s_filters),
                cwd.c_str(),
                true
            );
        };

    auto importFile = []()
        {
            std::string dir = GetViceFileDir();
            SDL_ShowOpenFileDialog(
                ImportFileCallback,
                nullptr,
                nullptr,        // parent window
                s_importFilters,
                SDL_arraysize(s_importFilters),
                dir.c_str(),
                true
            );
        };

    auto saveFile = []()
        {
            auto& sm = SourceFileManager::Instance();
            auto file = sm.GetActiveSourceFile();
            if (file)
            {
                if (file->m_path.empty())
                {
                    std::string cwd = GetViceFileDir();

                    SDL_ShowSaveFileDialog(
                        SaveFileCallback,
                        file,
                        nullptr,        // parent window
                        s_filters,
                        SDL_arraysize(s_filters),
                        cwd.c_str()        // default location
                    );
                }
                else
                {
                    sm.SaveFile(file);
                }
            }
        };

    auto saveAsFile = []()
        {
            auto& sm = SourceFileManager::Instance();
            auto file = sm.GetActiveSourceFile();
            if (file)
            {
                std::string cwd = GetViceFileDir();

                SDL_ShowSaveFileDialog(
                    SaveFileCallback,
                    file,
                    nullptr,        // parent window
                    s_filters,
                    SDL_arraysize(s_filters),
                    cwd.c_str()        // default location
                );
            }
        };

    auto exitEditor = []()
        {
            Application::Instance().Quit();
        };

    auto fileMenu = new WindowMenu;
    fileMenu->m_name = "File";

    std::string versionStr = std::format("Mad64U {}", VERSION);
    fileMenu->m_items.push_back(new WindowMenuItem(versionStr, []() {}));
    fileMenu->m_items.push_back(new WindowMenuItem("- - - - - - - - - -", []() {}));
    fileMenu->m_items.push_back(new WindowMenuItem("New", newFile));
    fileMenu->m_items.push_back(new WindowMenuItem("Load", loadFile));
    fileMenu->m_items.push_back(new WindowMenuItem("Import PRG/SID/KLA/ART", importFile));
    fileMenu->m_items.push_back(new WindowMenuItem("Save", saveFile));
    fileMenu->m_items.push_back(new WindowMenuItem("SaveAs", saveAsFile));
    fileMenu->m_items.push_back(new WindowMenuItem("Quit Mad64U", exitEditor));
    wm.AddWindowMenu(fileMenu);

    auto styleMenu = new WindowMenu;
    styleMenu->m_name = "Style";
    m_themeMenu = new WindowMenuItem("Theme");
    for (auto theme : m_themes)
    {
        auto activateTheme = [theme]()
            {
                Application::Instance().SelectTheme(theme->m_name.c_str());
                WindowManager::Instance().PaintAll();
            };
        m_themeMenu->m_subMenus.push_back(new WindowMenuItem(theme->m_name, activateTheme));
    }
    styleMenu->m_items.push_back(m_themeMenu);

    m_showLinesMenu = new WindowMenuItem("Line Numbers");
    auto showLinesTrue = []() { Application::Instance().ShowLines(true); };
    auto showLinesFalse = []() { Application::Instance().ShowLines(false); };
    m_showLinesMenu->m_subMenus.push_back(new WindowMenuItem("Show", showLinesTrue));
    m_showLinesMenu->m_subMenus.push_back(new WindowMenuItem("Hide", showLinesFalse));
    styleMenu->m_items.push_back(m_showLinesMenu);

    m_showBytesMenu = new WindowMenuItem("Code Bytes");
    auto showBytesTrue = []() { Application::Instance().ShowBytes(true); };
    auto showBytesFalse = []() { Application::Instance().ShowBytes(false); };
    m_showBytesMenu->m_subMenus.push_back(new WindowMenuItem("Show", showBytesTrue));
    m_showBytesMenu->m_subMenus.push_back(new WindowMenuItem("Hide", showBytesFalse));
    styleMenu->m_items.push_back(m_showBytesMenu);

    wm.AddWindowMenu(styleMenu);

    auto ultimateMenu = new WindowMenu;
    ultimateMenu->m_name = "C64 Ultimate";
    ultimateMenu->m_items.push_back(new WindowMenuItem("Reset", []() {NetworkManager::Instance().SendReset(); }));
    ultimateMenu->m_items.push_back(new WindowMenuItem("LoadStar", []()
        {
            NetworkManager::Instance().Message(new NMS_Command("machine:writemem?address=0277&data=4CCF222A222C382C310D"));
            NetworkManager::Instance().Message(new NMS_Command("machine:writemem?address=00C6&data=0A"));

            NetworkManager::Instance().Message(new NMS_Command("machine:writemem?address=0277&data=52554E0D"));
            NetworkManager::Instance().Message(new NMS_Command("machine:writemem?address=00C6&data=04"));
        }));

    auto screenCol = []()
        {
            auto& nm = NetworkManager::Instance();
            for (int i = 0; i < 64; i++)
            {
                int border = i & 15;
                int back = i / 4;
                std::string str = std::format("machine:writemem?address=D020&data={:02X}{:02X}", border, back);
                nm.Message(new NMS_Command(str));
            }
        };
    ultimateMenu->m_items.push_back(new WindowMenuItem("ScreenCol",screenCol));
    ultimateMenu->m_items.push_back(new WindowMenuItem("Pause", []() {NetworkManager::Instance().SendPause(); }));
    ultimateMenu->m_items.push_back(new WindowMenuItem("Resume", []() {NetworkManager::Instance().SendResume(); }));
    ultimateMenu->m_items.push_back(new WindowMenuItem("Power Off", []() {NetworkManager::Instance().SendPowerOff(); }));

    auto deployPrg = []()
        {
            std::string cwd = std::filesystem::current_path().string();

            SDL_ShowOpenFileDialog(
                DeplayPrgToU64Callback,
                nullptr,
                nullptr,        // parent window
                s_autoStartFilters,
                SDL_arraysize(s_autoStartFilters),
                cwd.c_str(),
                true
            );
        };
    ultimateMenu->m_items.push_back(new WindowMenuItem("Deploy PRG/D64/CRT", deployPrg));
    wm.AddWindowMenu(ultimateMenu);

    auto viceMenu = new WindowMenu;
    viceMenu->m_name = "Vice";

    m_viceVideoStandardMenu = new WindowMenuItem("Video Standard");
    auto setToPAL = []() { Application::Instance().Vice_EnablePAL(true); };
    auto setToNTSC = []() { Application::Instance().Vice_EnablePAL(false); };
    m_viceVideoStandardMenu->m_subMenus.push_back(new WindowMenuItem("PAL", setToPAL));
    m_viceVideoStandardMenu->m_subMenus.push_back(new WindowMenuItem("NTSC", setToNTSC));
    viceMenu->m_items.push_back(m_viceVideoStandardMenu);

    m_viceVolumeMenu = new WindowMenuItem("Volume");
    auto volumeMute = []() { Application::Instance().Vice_SetVolume(0); };
    auto volume20 = []() { Application::Instance().Vice_SetVolume(20); };
    auto volume40 = []() { Application::Instance().Vice_SetVolume(40); };
    auto volume60 = []() { Application::Instance().Vice_SetVolume(60); };
    auto volume80 = []() { Application::Instance().Vice_SetVolume(80); };
    auto volumeMax = []() { Application::Instance().Vice_SetVolume(100); };
    m_viceVolumeMenu->m_subMenus.push_back(new WindowMenuItem("Mute", volumeMute));
    m_viceVolumeMenu->m_subMenus.push_back(new WindowMenuItem("20", volume20));
    m_viceVolumeMenu->m_subMenus.push_back(new WindowMenuItem("20", volume40));
    m_viceVolumeMenu->m_subMenus.push_back(new WindowMenuItem("60", volume60));
    m_viceVolumeMenu->m_subMenus.push_back(new WindowMenuItem("80", volume80));
    m_viceVolumeMenu->m_subMenus.push_back(new WindowMenuItem("Max", volumeMax));
    viceMenu->m_items.push_back(m_viceVolumeMenu);

    m_viceSidModelMenu = new WindowMenuItem("SID Chip");
    auto setSid6581 = []() { Application::Instance().Vice_SetSidModel(false); };
    auto setSid8580 = []() { Application::Instance().Vice_SetSidModel(true); };
    m_viceSidModelMenu->m_subMenus.push_back(new WindowMenuItem("6581", setSid6581));
    m_viceSidModelMenu->m_subMenus.push_back(new WindowMenuItem("8580", setSid8580));
    viceMenu->m_items.push_back(m_viceSidModelMenu);

    m_viceControllerModeMenu = new WindowMenuItem("Controller Mode");
    for (int m = 0; m < (int)ControllerMode::Count; m++)
    {
        auto setMode = [m]() { Application::Instance().Vice_SetControllerMode((ControllerMode)m); };
        m_viceControllerModeMenu->m_subMenus.push_back(new WindowMenuItem(ControllerModeName((ControllerMode)m), setMode));
    }
    viceMenu->m_items.push_back(m_viceControllerModeMenu);

    auto autoStart = []()
        {
            std::string cwd = GetViceFileDir();

            SDL_ShowOpenFileDialog(
                AutoStartFileCallback,
                nullptr,
                nullptr,        // parent window
                s_autoStartFilters,
                SDL_arraysize(s_autoStartFilters),
                cwd.c_str(),
                true
            );
        };
    viceMenu->m_items.push_back(new WindowMenuItem("Autostart PRG/D64/CRT", autoStart));

    auto mountDisk = []()
        {
            std::string cwd = GetViceFileDir();
            SDL_ShowOpenFileDialog(
                MountDiskFileCallback,
                nullptr,
                nullptr,        // parent window
                s_mountDiskFilters,
                SDL_arraysize(s_mountDiskFilters),
                cwd.c_str(),
                true
            );
        };
    viceMenu->m_items.push_back(new WindowMenuItem("Mount D64 as Drive 8", mountDisk));

    auto coldReboot = []() { ViceBridge::Instance().ColdReboot(); };
    viceMenu->m_items.push_back(new WindowMenuItem("Cold Reboot", coldReboot));

    wm.AddWindowMenu(viceMenu);

    auto newWindowProjectList = []()
        {
            WindowManager::Instance().AddWindow(new ProjectListWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowMemView = []()
        {
            WindowManager::Instance().AddWindow(new MemViewWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowSystemOutput = []()
        {
            WindowManager::Instance().AddWindow(new OutputWindow(LogGroup::System));
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowBuildOutput = []()
        {
            WindowManager::Instance().AddWindow(new OutputWindow(LogGroup::Build));
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowUndoBuffer = []()
        {
            WindowManager::Instance().AddWindow(new UndoBufferWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowSearch = []()
        {
            WindowManager::Instance().AddWindow(new SearchWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowEmuScreen = []()
        {
            WindowManager::Instance().AddWindow(new EmuScreenWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowVicScreen = []()
        {
            WindowManager::Instance().AddWindow(new VicScreenWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowDriveIO = []()
        {
            WindowManager::Instance().AddWindow(new DriveIOWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowInputScreen = []()
        {
            WindowManager::Instance().AddWindow(new InputScreenWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowSid = []()
        {
            WindowManager::Instance().AddWindow(new SidWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowBitmapView = []()
        {
            WindowManager::Instance().AddWindow(new BitmapViewWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowSpriteView = []()
        {
            WindowManager::Instance().AddWindow(new SpriteViewWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowDisassembly = []()
        {
            WindowManager::Instance().AddWindow(new DisAssemblyWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto newWindowFunctions = []()
        {
            WindowManager::Instance().AddWindow(new FunctionsWindow);
            WindowManager::Instance().LayoutWindows();
        };

    auto toggleFrameLock = []()
        {
            auto layout = WindowManager::Instance().GetActiveWindowLayout();
            if (layout)
                layout->m_locked = !layout->m_locked;
        };

    auto windowMenu = new WindowMenu;
    windowMenu->m_name = "Windows";
    windowMenu->m_items.push_back(new WindowMenuItem("Project Files", newWindowProjectList ));
    windowMenu->m_items.push_back(new WindowMenuItem("Function List", newWindowFunctions));
    windowMenu->m_items.push_back(new WindowMenuItem("Debug Output", newWindowSystemOutput));
    windowMenu->m_items.push_back(new WindowMenuItem("Build Output", newWindowBuildOutput));
    windowMenu->m_items.push_back(new WindowMenuItem("Undo Buffer", newWindowUndoBuffer));
    windowMenu->m_items.push_back(new WindowMenuItem("Search And Replace", newWindowSearch));
    windowMenu->m_items.push_back(new WindowMenuItem("- - - - - - - - - -", []() {}));
    windowMenu->m_items.push_back(new WindowMenuItem("Emulator Screen", newWindowEmuScreen));
    windowMenu->m_items.push_back(new WindowMenuItem("VIC-II Raster View", newWindowVicScreen));
    windowMenu->m_items.push_back(new WindowMenuItem("SID View", newWindowSid));
    windowMenu->m_items.push_back(new WindowMenuItem("Drive IO", newWindowDriveIO));
    windowMenu->m_items.push_back(new WindowMenuItem("Input Screen", newWindowInputScreen));
    windowMenu->m_items.push_back(new WindowMenuItem("Memory View", newWindowMemView));
    windowMenu->m_items.push_back(new WindowMenuItem("Sprite View", newWindowSpriteView));
    windowMenu->m_items.push_back(new WindowMenuItem("Bitmap View", newWindowBitmapView));
    windowMenu->m_items.push_back(new WindowMenuItem("Screen Map View", []() { WindowManager::Instance().AddWindow(new ScreenMapViewWindow); WindowManager::Instance().LayoutWindows(); }));
    windowMenu->m_items.push_back(new WindowMenuItem("Dissasembly", newWindowDisassembly));
    windowMenu->m_items.push_back(new WindowMenuItem("- - - - - - - - - -", []() {}));
    windowMenu->m_items.push_back(new WindowMenuItem("Toggle Frame Lock", toggleFrameLock));
    windowMenu->m_items.push_back(new WindowMenuItem("Save Window Layout", []() { WindowManager::Instance().SaveWindowLayout(); Settings::Instance().Save(); }));
    wm.AddWindowMenu(windowMenu);

    auto buildMenu = new WindowMenu;
    buildMenu->m_name = "Build";

    auto buildCB = []()
        {
            auto& sfm = SourceFileManager::Instance();
            auto file = sfm.GetActiveSourceFile();
            if (file)
            {
                sfm.Compile(file, false);
            }
        };

    buildMenu->m_items.push_back(new WindowMenuItem("Build", buildCB));
    buildMenu->m_items.push_back(new WindowMenuItem("Run", []() {Log("Run\n"); }));
    buildMenu->m_items.push_back(new WindowMenuItem("Launch on U64", []() {Log("Launch\n"); }));
    wm.AddWindowMenu(buildMenu);
    wm.LayoutMenu();
}

ThemeProperties* Application::FindTheme(const char* name)
{
    for (auto theme : m_themes)
    {
        if (theme->m_name == name)
            return theme;
    }
    return nullptr;
}

std::pair<std::string, std::string> SplitNameItem(std::string_view text)
{
    const size_t separator = text.find('_');

    if (separator == std::string_view::npos)
        return { std::string(text), {} };

    return {
        std::string(text.substr(0, separator)),
        std::string(text.substr(separator + 1))
    };
}

void Application::LoadThemesFromSettings()
{
    auto& settings = Settings::Instance();
    std::vector<std::string> themeItems = settings.GetItemsStartWith(SETTING_THEME_PREFIX);
    for (auto themeItem : themeItems)
    {
        std::string itemStr = themeItem.substr(6);
        auto split = SplitNameItem(itemStr);

        auto theme = FindTheme(split.first.c_str());
        if (!theme)
        {
            theme = new ThemeProperties;
            theme->m_name = split.first;
            m_themes.push_back(theme);
        }

        for (int i = 0; i < NumThemeColor; i++)
        {
            if (split.second.c_str() == s_themecolor_name[i])
            {
                theme->m_colors[i] = settings.GetColor(themeItem.c_str());
                break;
            }
        }
    }
}
void Application::SaveThemesToSettings()
{
    auto& settings = Settings::Instance();
    for (auto theme : m_themes)
    {
        if (theme->m_system)
            continue;

        for (int i = 0; i < NumThemeColor; i++)
        {
            std::string colorName = std::format("theme_{}_{}", theme->m_name, s_themecolor_name[i]);
            settings.SetColor(colorName.c_str(), theme->m_colors[i]);
        }
    }
}

static Uint32 SDLCALL TimerCallback(void* userdata, SDL_TimerID timerID, Uint32 interval)
{
    SDL_Event event{};
    event.type = CustomEvent_Timer;
    event.user.code = 123;
    event.user.data1 = userdata;

    SDL_PushEvent(&event);

    // Return the next interval.
    // Return 0 to make this a one-shot timer.
    return interval;
}

void Application::AddCustomEvents()
{
    u32 eventRange = SDL_RegisterEvents(1);
    if (eventRange == 0)
    {
        Log("SDL_RegisterEvents failed: %s\n", SDL_GetError());
        return;
    }
    CustomEvent_Timer = eventRange;

    SDL_TimerID timer = SDL_AddTimer(WINDOW_TICK_MS, TimerCallback, nullptr);
    if (timer == 0)
    {
        Log("SDL_AddTimer failed: %s\n", SDL_GetError());
    }
}

void Application::CreateSettings()
{
    Settings::Startup();

    auto &settings = Settings::Instance();
    settings.SetString(SETTING_RENDERER, "direct3d11");
    settings.SetString(SETTING_ACTIVE_THEME, "light" );

    // default themes
    // these can be overriden by settings.txt
    {
        auto& theme = *(new ThemeProperties);
        theme.m_system = true;
        theme.m_name = "Dark";
        theme.m_colors[(int)ThemeColor::TitleBar] = SDL_Color(64, 32, 16, 255);
        theme.m_colors[(int)ThemeColor::MenuText] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemText] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemBackground] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemBackgroundSelected] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::WindowBackground] = SDL_Color(16, 16, 16, 255);
        theme.m_colors[(int)ThemeColor::WindowClientEmpty] = SDL_Color(32, 32, 32, 255);
        theme.m_colors[(int)ThemeColor::LayoutSplit] = SDL_Color(255, 255, 0, 255);
        theme.m_colors[(int)ThemeColor::TabBackground] = SDL_Color(48, 48, 48, 255);
        theme.m_colors[(int)ThemeColor::TabText] = SDL_Color(200, 200, 200, 255);
        theme.m_colors[(int)ThemeColor::TabTextModified] = SDL_Color(255, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::TabTextSelected] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::TabHighlight] = SDL_Color(255, 128, 255, 255);
        theme.m_colors[(int)ThemeColor::SourceBackground] = SDL_Color(16, 16, 16, 255);
        theme.m_colors[(int)ThemeColor::SourceBackgroundSelected] = SDL_Color(24, 24, 24, 255);
        theme.m_colors[(int)ThemeColor::ScrollBarBackground] = SDL_Color(32, 0, 32, 255);
        theme.m_colors[(int)ThemeColor::ScrollBar] = SDL_Color(64, 16, 64, 255);
        theme.m_colors[(int)ThemeColor::ScrollBarSelected] = SDL_Color(128, 128, 128, 255);
        theme.m_colors[(int)ThemeColor::Cursor] = SDL_Color(255, 255, 128, 255);
        theme.m_colors[(int)ThemeColor::TextHighlight] = SDL_Color(128, 128, 128, 255);
        theme.m_colors[(int)ThemeColor::HighlightLine] = SDL_Color(32, 32, 32, 255);
        theme.m_colors[(int)ThemeColor::HighlightArea] = SDL_Color(255, 255, 0, 32);
        theme.m_colors[(int)ThemeColor::WindowEdgeLight] = SDL_Color(64, 64, 64, 255);
        theme.m_colors[(int)ThemeColor::WindowEdgeDark] = SDL_Color(0, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::WindowEdgeLightSelected] = SDL_Color(96, 96, 96, 255);
        theme.m_colors[(int)ThemeColor::WindowEdgeDarkSelected] = SDL_Color(0, 0, 0, 255);

        theme.m_colors[(int)ThemeColor::SearchTitleBack] = SDL_Color(32, 32, 32, 255);
        theme.m_colors[(int)ThemeColor::SearchTextBack] = SDL_Color(0, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::SearchTextBackSelected] = SDL_Color(16, 16, 16, 255);
        theme.m_colors[(int)ThemeColor::SearchTitle] = SDL_Color(200, 190, 60, 255);
        theme.m_colors[(int)ThemeColor::SearchText] = SDL_Color(128, 128, 128, 255);

        theme.m_colors[(int)ThemeColor::TextGeneral] = SDL_Color(200, 200, 200, 255);
        theme.m_colors[(int)ThemeColor::TextOperator] = SDL_Color(240, 220, 100, 255);
        theme.m_colors[(int)ThemeColor::TextString] = SDL_Color(128, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::TextLabel] = SDL_Color(64, 64, 255, 255);
        theme.m_colors[(int)ThemeColor::TextComment] = SDL_Color(128, 255, 128, 255);
        m_themes.push_back(&theme);
    }

    {
        auto& theme = *(new ThemeProperties);
        theme.m_system = true;
        theme.m_name = "C64 Blue";
        theme.m_colors[(int)ThemeColor::TitleBar] = SDL_Color(64, 32, 16, 255);
        theme.m_colors[(int)ThemeColor::MenuText] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemText] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemBackground] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemBackgroundSelected] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::WindowBackground] = SDL_Color(0, 0, 32, 255);
        theme.m_colors[(int)ThemeColor::WindowClientEmpty] = SDL_Color(8, 16, 48, 255);
        theme.m_colors[(int)ThemeColor::LayoutSplit] = SDL_Color(255, 255, 0, 255);
        theme.m_colors[(int)ThemeColor::TabBackground] = SDL_Color(48, 48, 48, 255);
        theme.m_colors[(int)ThemeColor::TabText] = SDL_Color(200, 200, 200, 255);
        theme.m_colors[(int)ThemeColor::TabTextModified] = SDL_Color(255, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::TabTextSelected] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::TabHighlight] = SDL_Color(255, 128, 255, 255);
        theme.m_colors[(int)ThemeColor::SourceBackground] = SDL_Color(0, 0, 64, 255);
        theme.m_colors[(int)ThemeColor::SourceBackgroundSelected] = SDL_Color(0, 0, 78, 255);
        theme.m_colors[(int)ThemeColor::ScrollBarBackground] = SDL_Color(0, 32, 132, 255);
        theme.m_colors[(int)ThemeColor::ScrollBar] = SDL_Color(0, 100, 255, 255);
        theme.m_colors[(int)ThemeColor::ScrollBarSelected] = SDL_Color(0, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::Cursor] = SDL_Color(255, 255, 128, 255);
        theme.m_colors[(int)ThemeColor::TextHighlight] = SDL_Color(128, 128, 128, 128);
        theme.m_colors[(int)ThemeColor::HighlightLine] = SDL_Color(0, 16, 96, 255);
        theme.m_colors[(int)ThemeColor::HighlightArea] = SDL_Color(255, 255, 0, 64);
        theme.m_colors[(int)ThemeColor::WindowEdgeLight] = SDL_Color(128, 196, 196, 64);
        theme.m_colors[(int)ThemeColor::WindowEdgeDark] = SDL_Color(0, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::WindowEdgeLightSelected] = SDL_Color(128, 220, 220, 64);
        theme.m_colors[(int)ThemeColor::WindowEdgeDarkSelected] = SDL_Color(0, 0, 0, 255);

        theme.m_colors[(int)ThemeColor::SearchTitleBack] = SDL_Color(16, 32, 64, 255);
        theme.m_colors[(int)ThemeColor::SearchTextBack] = SDL_Color(8, 16, 32, 255);
        theme.m_colors[(int)ThemeColor::SearchTextBackSelected] = SDL_Color(10, 20, 40, 255);
        theme.m_colors[(int)ThemeColor::SearchTitle] = SDL_Color(240, 220, 60, 255);
        theme.m_colors[(int)ThemeColor::SearchText] = SDL_Color(128, 140, 128, 255);

        theme.m_colors[(int)ThemeColor::TextGeneral] = SDL_Color(0, 200, 255, 255);
        theme.m_colors[(int)ThemeColor::TextOperator] = SDL_Color(255, 128, 64, 255);
        theme.m_colors[(int)ThemeColor::TextString] = SDL_Color(200, 170, 128, 255);
        theme.m_colors[(int)ThemeColor::TextLabel] = SDL_Color(255, 240, 64, 255);
        theme.m_colors[(int)ThemeColor::TextComment] = SDL_Color(128, 255, 128, 255);
        m_themes.push_back(&theme);
    }

    {
        auto& theme = *(new ThemeProperties);
        theme.m_system = true;
        theme.m_name = "Light";
        theme.m_colors[(int)ThemeColor::TitleBar] = SDL_Color(64, 32, 16, 255);
        theme.m_colors[(int)ThemeColor::MenuText] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemText] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemBackground] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::MenuItemBackgroundSelected] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::WindowBackground] = SDL_Color(64, 64, 64, 255);
        theme.m_colors[(int)ThemeColor::WindowClientEmpty] = SDL_Color(32, 32, 32, 255);
        theme.m_colors[(int)ThemeColor::LayoutSplit] = SDL_Color(255, 255, 0, 255);
        theme.m_colors[(int)ThemeColor::TabBackground] = SDL_Color(100, 100, 100, 255);
        theme.m_colors[(int)ThemeColor::TabText] = SDL_Color(200, 200, 200, 255);
        theme.m_colors[(int)ThemeColor::TabTextSelected] = SDL_Color(255, 255, 255, 255);
        theme.m_colors[(int)ThemeColor::TabTextModified] = SDL_Color(255, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::TabHighlight] = SDL_Color(255, 128, 255, 255);
        theme.m_colors[(int)ThemeColor::SourceBackground] = SDL_Color(180, 170, 160, 255);
        theme.m_colors[(int)ThemeColor::SourceBackgroundSelected] = SDL_Color(200, 180, 150, 255);
        theme.m_colors[(int)ThemeColor::ScrollBarBackground] = SDL_Color(0, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::ScrollBar] = SDL_Color(128, 128, 0, 255);
        theme.m_colors[(int)ThemeColor::ScrollBarSelected] = SDL_Color(255, 255, 0, 255);
        theme.m_colors[(int)ThemeColor::Cursor] = SDL_Color(64, 64, 0, 255);
        theme.m_colors[(int)ThemeColor::TextHighlight] = SDL_Color(128, 128, 128, 255);
        theme.m_colors[(int)ThemeColor::HighlightLine] = SDL_Color(170, 160, 150, 255);
        theme.m_colors[(int)ThemeColor::HighlightArea] = SDL_Color(255, 255, 0, 64);
        theme.m_colors[(int)ThemeColor::WindowEdgeLight] = SDL_Color(164, 164, 164, 64);
        theme.m_colors[(int)ThemeColor::WindowEdgeDark] = SDL_Color(0, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::WindowEdgeLightSelected] = SDL_Color(196, 196, 196, 64);
        theme.m_colors[(int)ThemeColor::WindowEdgeDarkSelected] = SDL_Color(64, 64, 64, 255);

        theme.m_colors[(int)ThemeColor::SearchTitleBack] = SDL_Color(16, 32, 64, 255);
        theme.m_colors[(int)ThemeColor::SearchTextBack] = SDL_Color(8, 16, 32, 255);
        theme.m_colors[(int)ThemeColor::SearchTextBackSelected] = SDL_Color(10, 20, 40, 255);
        theme.m_colors[(int)ThemeColor::SearchTitle] = SDL_Color(240, 220, 60, 255);
        theme.m_colors[(int)ThemeColor::SearchText] = SDL_Color(128, 200, 128, 255);


        theme.m_colors[(int)ThemeColor::TextGeneral] = SDL_Color(0, 0, 0, 255);
        theme.m_colors[(int)ThemeColor::TextOperator] = SDL_Color(0, 0, 255, 255);
        theme.m_colors[(int)ThemeColor::TextString] = SDL_Color(64, 48, 16, 255);
        theme.m_colors[(int)ThemeColor::TextLabel] = SDL_Color(64, 64, 255, 255);
        theme.m_colors[(int)ThemeColor::TextComment] = SDL_Color(0, 96, 0, 255);
        m_themes.push_back(&theme);

        m_activeTheme = &theme;
    }

    // load settings from existing settings file
    Settings::Instance().Load();

    ViewColours[0] = Settings::Instance().GetInt(SETTING_COLOUR_1);
    ViewColours[1] = Settings::Instance().GetInt(SETTING_COLOUR_2);
    ViewColours[2] = Settings::Instance().GetInt(SETTING_COLOUR_3);
    ViewColours[3] = Settings::Instance().GetInt(SETTING_COLOUR_4);
    if (!ViewColours[0] && !ViewColours[1] && !ViewColours[2] && !ViewColours[3])
    {
        ViewColours[0] = 2;
        ViewColours[1] = 3;
        ViewColours[2] = 4;
        ViewColours[3] = 5;
    }

    // pull any changed themes
    LoadThemesFromSettings();
}

int Application::Run()
{
    Log("START\n");

    LogManager::Startup();

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD))
    {
        Log("SDL could not initialize! SDL Error: %s\n", SDL_GetError());
        exit(0);
    }
    // dump renderers
    for (int i = 0; i < SDL_GetNumRenderDrivers(); i++)
    {
        auto name = SDL_GetRenderDriver(i);
        Log("RENDERER: %s\n", name);
    }

    CreateShellProcess();

    // create 
    CreateSettings();
    Cpu6502::Startup();
    NetworkManager::Startup();
    FontRenderer::Startup();
    IconRenderer::Startup();
    WindowManager::Startup();
    SourceFileManager::Startup();
    SourceFileManager::Instance().RestoreFilesFromSettings();

    auto& wm = WindowManager::Instance();

    // Create some test windows
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");

    auto win = new WindowTree(Recti{ 300,100,640,512 });
    win->m_layout.m_locked = true;
    wm.AddWindowTree(win);
    wm.SetActiveTree(win);

    CreateMenus();
    AddCustomEvents();

    auto themeName = Settings::Instance().GetString(SETTING_ACTIVE_THEME);
    SelectTheme(themeName.c_str());

    bool showLines = Settings::Instance().GetBool(SETTING_SHOW_LINES);
    bool showBytes = Settings::Instance().GetBool(SETTING_SHOW_BYTES);
    ShowLines(showLines);
    ShowBytes(showBytes);

    wm.LoadWindowLayout();

    std::string u64ip = Settings::Instance().GetString(SETTING_U64_IP);
    if (u64ip.empty())
    {
        u64ip = "192.168.50.15";
        Settings::Instance().SetString(SETTING_U64_IP, u64ip);
    }
    auto& nm = NetworkManager::Instance();
    nm.Message(new NMS_SetIP(u64ip));

    ViceBridge::Startup();

    int volume = Settings::Instance().GetInt(SETTING_VICE_VOLUME);
    bool isPal = Settings::Instance().GetBool(SETTING_VICE_IS_PAL);

    auto emulator = [this]()
        {
            std::vector<const char*> args;
            args.push_back("mad64u.exe");
            args.push_back("-soundbufsize");
            args.push_back("200");
            args.push_back("-soundfragsize");
            args.push_back("3");
            args.push_back(m_vice_pal ? "-pal" : "-ntsc");
            args.push_back("-VICIImodel");
            args.push_back("6569");
            main_program((int)args.size(), (char**)args.data());
        };
    std::thread(emulator).detach();

    Vice_EnablePAL(isPal);
    Vice_SetSidModel(Settings::Instance().GetBool(SETTING_VICE_SID_8580));
    {
        // stored as mode + 1; before controller modes there was only the joystick port
        int storedMode = Settings::Instance().GetInt(SETTING_VICE_CONTROLLER_MODE);
        ControllerMode mode;
        if (storedMode > 0 && storedMode <= (int)ControllerMode::Count)
            mode = (ControllerMode)(storedMode - 1);
        else
            mode = Settings::Instance().GetInt(SETTING_VICE_JOY_PORT) == 1 ? ControllerMode::Joy1 : ControllerMode::Joy2;
        Vice_SetControllerMode(mode);
    }

    AutoStartFromCommandLine();

    SDL_Event e;
    while (!m_quit)
    {
        while (!m_quit && SDL_PollEvent(&e))
        {
            if (e.type == CustomEvent_Timer)
            {
                WindowManager::Instance().Tick();
                ProcessShellOutput();
                wm.SendDeferredMessages();
            }
            else if (!ViceBridge::Instance().HandleControllerEvent(&e) && !ViceBridge::Instance().HandleMouseEvent(&e))
                wm.HandleEvent(&e);
        }
        ViceBridge::Instance().ExecuteMadCmds();

        wm.Paint();

        SourceFileManager::Instance().LoadRequestedFiles(true);
        SourceFileManager::Instance().UpdateDisassemblies();
    }

    DestroyShellProcess();
    SourceFileManager::Instance().SaveFilesToSettings();
    WindowManager::Instance().SaveWindowLayout();
    Settings::Instance().Save();

    SourceFileManager::Shutdown();
    WindowManager::Shutdown();
    IconRenderer::Shutdown();
    FontRenderer::Shutdown();
    NetworkManager::Shutdown();

    return 1;
}

void Application::SelectTheme(const char *themeName)
{
    auto theme = FindTheme(themeName);
    if (!theme)
    {
        theme = m_themes[1];
    }
    if (theme)
    {
        m_activeTheme = theme;
        m_themeMenu->m_name = std::format("Theme : {}", themeName);
        Settings::Instance().SetString(SETTING_ACTIVE_THEME, m_activeTheme->m_name);
        Settings::Instance().Save();
        WindowManager::Instance().LayoutMenu();
    }
}

void Application::Vice_SetVolume(int vol)
{
    m_vice_vol = vol;

    auto cmd = new VBC_SetVolume;
    cmd->m_volume = vol;
    ViceBridge::Instance().SendMad2Vice(cmd);

  
    m_viceVolumeMenu->m_name = std::format("Volume : {}%", m_vice_vol);
    Settings::Instance().SetInt(SETTING_VICE_VOLUME, m_vice_vol);
    Settings::Instance().Save();
    WindowManager::Instance().LayoutMenu();
}


void Application::Vice_SetSidModel(bool is8580)
{
    m_vice_sid8580 = is8580;

    auto cmd = new VBC_SetSidModel;
    cmd->m_is8580 = is8580;
    ViceBridge::Instance().SendMad2Vice(cmd);

    m_viceSidModelMenu->m_name = std::format("SID Chip : {}", is8580 ? "8580" : "6581");
    Settings::Instance().SetInt(SETTING_VICE_SID_8580, is8580);
    Settings::Instance().Save();
    WindowManager::Instance().LayoutMenu();
}

void Application::Vice_SetControllerMode(ControllerMode mode)
{
    ViceBridge::Instance().SetControllerMode(mode);
    mode = ViceBridge::Instance().GetControllerMode();

    m_viceControllerModeMenu->m_name = std::format("Controller Mode : {}", ControllerModeName(mode));
    Settings::Instance().SetInt(SETTING_VICE_CONTROLLER_MODE, (int)mode + 1);
    Settings::Instance().Save();
    WindowManager::Instance().LayoutMenu();
}

void Application::Vice_SwapControllerPorts()
{
    switch (ViceBridge::Instance().GetControllerMode())
    {
        case ControllerMode::Joy1:    Vice_SetControllerMode(ControllerMode::Joy2); break;
        case ControllerMode::Joy2:    Vice_SetControllerMode(ControllerMode::Joy1); break;
        case ControllerMode::Paddle1: Vice_SetControllerMode(ControllerMode::Paddle2); break;
        case ControllerMode::Paddle2: Vice_SetControllerMode(ControllerMode::Paddle1); break;
        case ControllerMode::MousePad1: Vice_SetControllerMode(ControllerMode::MousePad2); break;
        case ControllerMode::MousePad2: Vice_SetControllerMode(ControllerMode::MousePad1); break;
        default: break;     // the dual modes already use both ports
    }
}

void Application::Vice_EnablePAL(bool enable)
{
    m_vice_pal = enable;

    auto cmd = new VBC_SetVideoStandard;
    cmd->m_palMode = enable;
    ViceBridge::Instance().SendMad2Vice(cmd);

    std::string mode = enable ? "PAL" : "NTSC";
    m_viceVideoStandardMenu->m_name = std::format("Video Standard : {}", mode);
    Settings::Instance().SetInt(SETTING_VICE_IS_PAL, enable);
    Settings::Instance().Save();
    WindowManager::Instance().LayoutMenu();
}

void Application::ShowLines(bool enable)
{
    std::string result = enable ? "Show" : "Hide";
    m_showLinesMenu->m_name = std::format("Line Numbers : {}", result);
    Settings::Instance().SetBool(SETTING_SHOW_LINES, enable);
    Settings::Instance().Save();
    WindowManager::Instance().LayoutMenu();
}

void Application::ShowBytes(bool enable)
{
    std::string result = enable ? "Show" : "Hide";
    m_showBytesMenu->m_name = std::format("Code Bytes : {}", result);
    Settings::Instance().SetBool(SETTING_SHOW_BYTES, enable);
    Settings::Instance().Save();
    WindowManager::Instance().LayoutMenu();
}


void Application::DestroyShellProcess()
{
    SDL_DestroyProcess(m_shellProcess);
}

void Application::CreateShellProcess()
{
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_CMDLINE_STRING, "cmd.exe");
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
    m_shellProcess = SDL_CreateProcessWithProperties(props);
    m_shellInput = SDL_GetProcessInput(m_shellProcess);
    m_shellOutput = SDL_GetProcessOutput(m_shellProcess);
}

bool Application::SendShellCommand(const std::string& command)
{
    if (!m_shellInput)
        return false;

    std::string line = command;
    line += '\n';

    const size_t written =
        SDL_WriteIO(m_shellInput, line.data(), line.size());

    return written == line.size();
}

void Application::AddShellWatcher(OutputWatcherFunc watchFunc)
{
    m_watcherLock.lock();
    m_watchers.push_back(watchFunc);
    m_watcherLock.unlock();
}

void Application::AddShellWatcherOnce(OutputWatcherFunc watchFunc)
{
    m_watcherLock.lock();
    m_watchersOnce.push_back(watchFunc);
    m_watcherLock.unlock();
}

void Application::ProcessShellOutput()
{
    if (!m_shellOutput)
        return;

    char buffer[1024];
    size_t bytesRead = SDL_ReadIO(m_shellOutput, buffer, sizeof(buffer));
    for (int i = 0; i < bytesRead; i++)
    {
        if (buffer[i] == '\n')
        {
            Log(LogGroup::Build, m_shellOutputLine);

            m_watcherLock.lock();
            std::string line = m_shellOutputLine;
            for (auto& watch : m_watchers)
            {
                watch(line);
            }
            std::erase_if(m_watchersOnce, [line](auto watcher)->bool {return watcher(line); });
            m_watcherLock.unlock();
 
            m_shellOutputLine.clear();
        }
        else if (buffer[i] != '\t' && buffer[i] != '\r')
        {
            m_shellOutputLine.push_back(buffer[i]);
        }
    }
}

void Application::StartupNetwork()
{
}

void Application::PostTestNetwork()
{
}

void Application::ShutdownNetwork()
{
}


bool StrEqualNoCase(const std::string& a, const std::string& b)
{
    return std::ranges::equal(a, b,
        [](unsigned char lhs, unsigned char rhs)
        {
            return std::tolower(lhs) == std::tolower(rhs);
        });
}

