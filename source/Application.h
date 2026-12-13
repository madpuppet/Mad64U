#pragma once

#include "WindowTree.h"
#include "FontRenderer.h"
#include "IconRenderer.h"
#include "WindowManager.h"
#include "Singleton.h"
#include <array>

enum class ControllerMode;      // ViceBridge.h

#define VERSION "1.1.0"

extern u32 C64Palette[16];
extern u32 ViewColours[4];
extern void WriteViewColourSettings();

enum class ThemeColor
{
    TitleBar,
    MenuText,
    MenuItemText,
    MenuItemBackground,
    MenuItemBackgroundSelected,
    WindowBackground,
    WindowClientEmpty,
    LayoutSplit,
    TabBackground,
    TabText,
    TabTextModified,
    TabTextSelected,
    TabHighlight,
    SourceBackground,
    SourceBackgroundSelected,
    ScrollBarBackground,
    ScrollBar,
    ScrollBarSelected,
    Cursor,
    TextHighlight,
    HighlightLine,
    HighlightArea,
    WindowEdgeLight,
    WindowEdgeDark,
    WindowEdgeLightSelected,
    WindowEdgeDarkSelected,

    SearchTitleBack,
    SearchTextBack,
    SearchTextBackSelected,
    SearchTitle,
    SearchText,

    TextGeneral,
    TextOperator,
    TextString,
    TextLabel,
    TextComment,

    MAX
};
constexpr size_t NumThemeColor = static_cast<size_t>(ThemeColor::MAX);

using OutputWatcherFunc = std::function<bool(const std::string&)>;

struct ThemeProperties
{
    bool m_system = false;      // system themes don't get written to properties
    std::string m_name;
    std::array<SDL_Color, NumThemeColor> m_colors;

    const SDL_Color &Col(ThemeColor col)
    {
        return m_colors[(int)col];
    }
    void SetRenderDrawColor(SDL_Renderer *renderer, ThemeColor tc)
    {
        auto& c = m_colors[(int)tc];
        SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
    }
};



class Application : public Singleton<Application>
{
public:
    int Run();

    void Quit() { m_quit = true; }

    // PRG / D64 / CRT (full path) to autostart in the emulator once Run() has started it
    void SetAutoStart(const std::string& path) { m_autoStartPath = path; }

    void SelectTheme(const char *theme);
    ThemeProperties& GetThemeProperties() { return *m_activeTheme; }

    bool SendShellCommand(const std::string& command);
    void AddShellWatcher(OutputWatcherFunc watchFunc);
    void AddShellWatcherOnce(OutputWatcherFunc watchFunc);

    void PostTestNetwork();

    void ShowLines(bool enable);
    void ShowBytes(bool enable);

    void Vice_EnablePAL(bool enable);
    void Vice_SetVolume(int volume);
    void Vice_SetSidModel(bool is8580);
    void Vice_SetControllerMode(ControllerMode mode);
    // Ctrl+J: swap the ports the controllers drive (Joy 1 <-> Joy 2, Paddle 1 <-> Paddle 2)
    void Vice_SwapControllerPorts();
    bool IsPAL() { return m_vice_pal; }

protected:
    void CreateShellProcess();
    void ProcessShellOutput();
    void DestroyShellProcess();

    void StartupNetwork();
    void ShutdownNetwork();

    void CreateSettings();
    void CreateMenus();
    void CreateThemes();
    void AddCustomEvents();
    void LoadThemesFromSettings();
    void SaveThemesToSettings();
    ThemeProperties* FindTheme(const char* name);

    void AutoStartFromCommandLine();

    bool m_quit = false;
    std::string m_autoStartPath;
    ThemeProperties* m_activeTheme;
    std::vector<ThemeProperties*> m_themes;

    SDL_Process* m_shellProcess;
    SDL_IOStream* m_shellInput;
    SDL_IOStream* m_shellOutput;
    std::string m_shellOutputLine;

    WindowMenuItem* m_themeMenu;
    WindowMenuItem* m_showLinesMenu;
    WindowMenuItem* m_showBytesMenu;

    WindowMenuItem* m_viceVideoStandardMenu;
    WindowMenuItem* m_viceVolumeMenu;
    WindowMenuItem* m_viceSidModelMenu;
    WindowMenuItem* m_viceControllerModeMenu;

    bool m_vice_pal = true;
    int m_vice_vol = 100;
    bool m_vice_sid8580 = false;

    std::mutex m_watcherLock;
    std::vector<OutputWatcherFunc> m_watchers;
    std::vector<OutputWatcherFunc> m_watchersOnce;
};

