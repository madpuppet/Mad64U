#pragma once

#include "WindowBase.h"

// Shows a 16k VIC bank as screen maps: every byte is a character code, drawn 40 characters per row using a
// selectable character set (the character ROM or any of the 8 charset slots in the same VIC bank).
class ScreenMapViewWindow : public WindowBase
{
public:
    ScreenMapViewWindow();
    ~ScreenMapViewWindow();
    void Paint(SDL_Renderer* renderer, const Recti& dirtyArea) override;
    bool HandleEvent(SDL_Event* e) override;
    void MessageChild(WindowLayout* layout, struct WindowMessageStruct& msg) override;
    bool Tick() override;

    void SaveTokens(std::vector<std::string>& layoutTokens) override;
    static bool CreateFromLayoutTokens(struct WindowLayout* layout, const std::vector<std::string>& layoutTokens, size_t& idx);

    void UpdateTexture(SDL_Renderer* renderer);

protected:
    // charset selection: 0 = ROM upper case, 1 = ROM lower case, 2..9 = RAM slot $0000-$3800 inside the bank
    enum { CHARSET_ROM_UPPER = 0, CHARSET_ROM_LOWER = 1, CHARSET_SLOT0 = 2, CHARSET_COUNT = 10 };

    const u8* GetCharset(const u8* ram);
    std::string CharsetName();

    SDL_Renderer* m_renderer = nullptr;
    SDL_Texture* m_viceTexture = nullptr;
    int m_viceTextureWidth = 0;
    int m_viceTextureHeight = 0;

    int m_zoom = 2;
    float m_animTime = 0.0f;
    bool m_multicolour = false;
    bool m_aligned = true;          // aligned: 16 screens of 25 rows at 1k boundaries. Unaligned: continuous 40 byte rows
    int m_bank = 0;                 // VIC bank 0-3 ($0000, $4000, $8000, $C000)
    int m_charset = CHARSET_ROM_UPPER;

    u8 m_charRom[0x1000] = {};
    bool m_haveCharRom = false;
};
