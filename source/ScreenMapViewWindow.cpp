#include "common.h"
#include "ScreenMapViewWindow.h"
#include "WindowLayout.h"
#include "ViceBridge.h"
#include "LogManager.h"
#include "WindowManager.h"
#include "Application.h"
#include "Settings.h"

#define SCREEN_COLS 40
#define SCREEN_ROWS 25
#define SCREENS_PER_BANK 16
#define BANK_SIZE 0x4000

#define TEX_WIDTH (SCREEN_COLS * 8)
#define TEX_HEIGHT_ALIGNED (SCREENS_PER_BANK * SCREEN_ROWS * 8)
#define TEX_ROWS_FREE ((BANK_SIZE + SCREEN_COLS - 1) / SCREEN_COLS)
#define TEX_HEIGHT_FREE (TEX_ROWS_FREE * 8)

#define ICON_X_ZOOM 16
#define ICON_X_MULTI 36
#define ICON_X_ALIGNED 56
#define ICON_X_COLOURS 76
#define ICON_X_BANK 166
#define ICON_X_CHARSET 186
#define TEXT_X 206

static const Icons s_bankIcons[4] = { Icons::Digit1, Icons::Digit2, Icons::Digit3, Icons::Digit4 };

ScreenMapViewWindow::ScreenMapViewWindow()
{
    m_name = "ScreenMapView";
}

ScreenMapViewWindow::~ScreenMapViewWindow()
{
    if (m_viceTexture)
        SDL_DestroyTexture(m_viceTexture);
}

void ScreenMapViewWindow::MessageChild(WindowLayout* layout, struct WindowMessageStruct& msg)
{
    switch (msg.m_type)
    {
        case WindowMessage::Query_Highlight:
        {
            auto query = (WindowHighlightQuery*)msg.m_query;

            auto testIcon = [this, layout, query, &msg](Icons icon, int x, int y) -> bool
                {
                    Recti area = IconRenderer::Instance().CalcIconArea(icon, x, y);
                    if (area.Contains(msg.m_x, msg.m_y))
                    {
                        query->m_area = area;
                        query->m_highlight = WindowHighlightType::EmuScreenIcon;
                        query->m_id = 0;
                        query->m_emuScreen.m_icon = icon;
                        query->m_tree = msg.m_tree;
                        query->m_layout = layout;
                        query->m_window = this;
                        msg.m_response++;
                        return true;
                    }
                    return false;
                };

            int iy = m_clientArea.y + 12;
            if (testIcon(Icons::Zoom, m_clientArea.x + ICON_X_ZOOM, iy))
                return;
            if (testIcon(Icons::Multicolour, m_clientArea.x + ICON_X_MULTI, iy))
                return;
            if (testIcon(Icons::Aligned, m_clientArea.x + ICON_X_ALIGNED, iy))
                return;
            for (int i = 0; i < 4; i++)
            {
                if (testIcon(Icons::ColourBall, m_clientArea.x + ICON_X_COLOURS + i * 20, iy))
                {
                    query->m_id = i;
                    return;
                }
            }
            if (testIcon(s_bankIcons[m_bank & 3], m_clientArea.x + ICON_X_BANK, iy))
                return;
            if (testIcon(Icons::CharGrid, m_clientArea.x + ICON_X_CHARSET, iy))
                return;

            if (m_clientArea.Contains(msg.m_x, msg.m_y))
            {
                msg.m_response++;
                query->m_area = m_clientArea;
                query->m_highlight = WindowHighlightType::ClientArea;
                query->m_tree = msg.m_tree;
                query->m_layout = layout;
                query->m_window = this;
                return;
            }
        }
        break;
    }
}

bool ScreenMapViewWindow::Tick()
{
    m_animTime += WINDOW_TICK_MS * (1.0f / 1000.0f);
    if (m_animTime > 1.0f)
        m_animTime -= 1.0f;
    return true;
}

std::string ScreenMapViewWindow::CharsetName()
{
    if (m_charset == CHARSET_ROM_UPPER)
        return "ROM Upper";
    if (m_charset == CHARSET_ROM_LOWER)
        return "ROM Lower";

    int slot = m_charset - CHARSET_SLOT0;
    int addr = m_bank * BANK_SIZE + slot * 0x800;
    // the VIC sees the character ROM instead of RAM at $1000-$1FFF in banks 0 and 2
    bool romShadow = ((m_bank & 1) == 0) && (slot == 2 || slot == 3);
    return std::format("${:04X}{}", addr, romShadow ? " (ROM)" : "");
}

const u8* ScreenMapViewWindow::GetCharset(const u8* ram)
{
    if (m_charset == CHARSET_ROM_UPPER)
        return m_charRom;
    if (m_charset == CHARSET_ROM_LOWER)
        return m_charRom + 0x800;

    int slot = m_charset - CHARSET_SLOT0;
    if (((m_bank & 1) == 0) && (slot == 2 || slot == 3))
        return m_charRom + (slot - 2) * 0x800;
    return ram + m_bank * BANK_SIZE + slot * 0x800;
}

static const char* s_zoomText[] = { "Auto", "1x", "2x", "4x", "8x" };
void ScreenMapViewWindow::Paint(SDL_Renderer* renderer, const Recti& dirtyArea)
{
    UpdateTexture(renderer);

    bool fixed = (m_zoom != 0);
    int level = 1 << (m_zoom - 1);

    auto& wm = WindowManager::Instance();
    auto& highlight = wm.GetWindowHighlightQuery();

    // draw background
    auto& tp = Application::Instance().GetThemeProperties();
    auto window = WindowManager::Instance().GetActiveWindowBase();
    if (window == this)
        tp.SetRenderDrawColor(renderer, ThemeColor::SourceBackgroundSelected);
    else
        tp.SetRenderDrawColor(renderer, ThemeColor::SourceBackground);

    SDL_FRect body = m_clientArea.AsSDLFRect();
    body.y += LINE_HEIGHT;
    SDL_RenderFillRect(renderer, &body);

    if (m_viceTexture)
    {
        if (!fixed)
        {
            body.h = body.w / m_viceTextureWidth * m_viceTextureHeight;
        }
        else
        {
            float zoom = (float)level;
            body.w = m_viceTextureWidth * zoom;
            body.h = m_viceTextureHeight * zoom;
        }
        body.x -= m_clientContentOffset.x;
        body.y -= m_clientContentOffset.y;
        SDL_RenderTexture(renderer, m_viceTexture, nullptr, &body);

        m_clientContentSize.x = (int)body.w;
        m_clientContentSize.y = (int)body.h;
        LayoutScrollbars();
    }

    // draw icons
    auto& ir = IconRenderer::Instance();

    SDL_FRect headerArea = m_clientArea.AsSDLFRect();
    headerArea.h = LINE_HEIGHT;
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderFillRect(renderer, &headerArea);

    int iy = m_clientArea.y + 12;
    ir.DrawIcon(renderer, Icons::Zoom, m_clientArea.x + ICON_X_ZOOM, iy);
    ir.DrawIcon(renderer, Icons::Multicolour, m_clientArea.x + ICON_X_MULTI, iy);
    ir.DrawIcon(renderer, Icons::Aligned, m_clientArea.x + ICON_X_ALIGNED, iy);
    for (int i = 0; i < 4; i++)
    {
        ir.SetIconColor(renderer, Icons::ColourBall, C64Palette[ViewColours[i]]);
        ir.DrawIcon(renderer, Icons::ColourBall, m_clientArea.x + ICON_X_COLOURS + i * 20, iy);
    }
    ir.DrawIcon(renderer, s_bankIcons[m_bank & 3], m_clientArea.x + ICON_X_BANK, iy);
    ir.DrawIcon(renderer, Icons::CharGrid, m_clientArea.x + ICON_X_CHARSET, iy);

    if (highlight.m_highlight == WindowHighlightType::EmuScreenIcon && highlight.m_window == this)
    {
        int ix = highlight.m_area.x + 8;
        int hy = highlight.m_area.y + 8;
        ir.DrawIcon(renderer, Icons::Highlight, ix, hy);
    }

    // draw view state
    auto& fr = FontRenderer::Instance();
    SDL_Color stateCol{ 255,255,255,255 };
    std::string text = std::format("Bank ${:04X}  Chars {}  {} {} Zoom {}",
        m_bank * BANK_SIZE, CharsetName(),
        m_multicolour ? "Multicol" : "Hires",
        m_aligned ? "Aligned" : "Unaligned",
        s_zoomText[m_zoom]);
    fr.RenderText(renderer, text, stateCol, m_clientArea.x + TEXT_X, m_clientArea.y, FontType::UI);
}

bool ScreenMapViewWindow::HandleEvent(SDL_Event* e)
{
    switch (e->type)
    {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        {
            if (e->button.button != SDL_BUTTON_LEFT)
                break;

            auto& selected = WindowManager::Instance().GetWindowSelectionQuery();
            if (selected.m_highlight == WindowHighlightType::EmuScreenIcon && selected.m_window == this)
            {
                // shift+click steps backwards through the bank / charset lists
                bool back = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
                switch (selected.m_emuScreen.m_icon)
                {
                    case Icons::Zoom:
                        m_zoom = (m_zoom + 1) % 5;
                        break;

                    case Icons::Multicolour:
                        m_multicolour = !m_multicolour;
                        break;

                    case Icons::Aligned:
                        m_aligned = !m_aligned;
                        break;

                    case Icons::ColourBall:
                        ViewColours[selected.m_id] = (ViewColours[selected.m_id] + 1) & 15;
                        WriteViewColourSettings();
                        break;

                    case Icons::Digit1:
                    case Icons::Digit2:
                    case Icons::Digit3:
                    case Icons::Digit4:
                        m_bank = (m_bank + (back ? 3 : 1)) & 3;
                        break;

                    case Icons::CharGrid:
                        m_charset = (m_charset + (back ? CHARSET_COUNT - 1 : 1)) % CHARSET_COUNT;
                        break;
                }
            }
        }
        break;
    }
    return false;
}

void ScreenMapViewWindow::SaveTokens(std::vector<std::string>& layoutTokens)
{
    layoutTokens.push_back("SCREENMAPVIEW");
}

void ScreenMapViewWindow::UpdateTexture(SDL_Renderer* renderer)
{
    int wantHeight = m_aligned ? TEX_HEIGHT_ALIGNED : TEX_HEIGHT_FREE;
    if (renderer != m_renderer || !m_viceTexture || m_viceTextureHeight != wantHeight)
    {
        if (m_viceTexture)
            SDL_DestroyTexture(m_viceTexture);

        m_renderer = renderer;
        m_viceTextureWidth = TEX_WIDTH;
        m_viceTextureHeight = wantHeight;
        m_viceTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, m_viceTextureWidth, m_viceTextureHeight);
        if (!m_viceTexture)
            return;
        SDL_SetTextureScaleMode(m_viceTexture, SDL_SCALEMODE_NEAREST);
    }

    // the character ROM only changes when a different ROM is loaded, but it's only 4k so just refresh it
    u8 keyTables[4 * 64];
    ViceBridge::Instance().GetKeyboardTables(keyTables, m_charRom);

    u8* ram = ViceBridge::Instance().GetRam();
    const u8* bank = ram + m_bank * BANK_SIZE;
    const u8* charset = GetCharset(ram);

    u32* pixels;
    int pitch;
    if (!SDL_LockTexture(m_viceTexture, nullptr, (void**)&pixels, &pitch))
        return;
    int stride = pitch / 4;

    u32 hiresCol[2] = { 0xff000000, 0xffffffff };
    u32 multiCol[4];
    for (int i = 0; i < 4; i++)
        multiCol[i] = C64Palette[ViewColours[i]];

    int rows = m_aligned ? SCREENS_PER_BANK * SCREEN_ROWS : TEX_ROWS_FREE;
    for (int row = 0; row < rows; row++)
    {
        // offset of the first character of this row inside the bank
        int rowOffset = m_aligned
            ? (row / SCREEN_ROWS) * 0x400 + (row % SCREEN_ROWS) * SCREEN_COLS
            : row * SCREEN_COLS;

        for (int col = 0; col < SCREEN_COLS; col++)
        {
            int offset = rowOffset + col;
            u32* dest = pixels + (row * 8) * stride + col * 8;

            if (offset >= BANK_SIZE)
            {
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++)
                        dest[y * stride + x] = 0xff000000;
                continue;
            }

            const u8* glyph = charset + bank[offset] * 8;
            for (int y = 0; y < 8; y++)
            {
                u8 bits = glyph[y];
                u32* line = dest + y * stride;
                if (m_multicolour)
                {
                    for (int x = 0; x < 4; x++)
                    {
                        u32 c = multiCol[(bits >> (6 - x * 2)) & 3];
                        line[x * 2] = c;
                        line[x * 2 + 1] = c;
                    }
                }
                else
                {
                    for (int x = 0; x < 8; x++)
                        line[x] = hiresCol[(bits >> (7 - x)) & 1];
                }
            }
        }
    }

    SDL_UnlockTexture(m_viceTexture);
}

bool ScreenMapViewWindow::CreateFromLayoutTokens(WindowLayout* layout, const std::vector<std::string>& layoutTokens, size_t& idx)
{
    if (layoutTokens[idx] != "SCREENMAPVIEW")
        return false;

    idx++;
    auto win = new ScreenMapViewWindow();
    layout->m_tabs.push_back(win);
    return true;
}
