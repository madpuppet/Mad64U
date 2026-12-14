#include "common.h"
#include "Application.h"
#include "TestRun.h"
#include <SDL3/SDL_main.h>
#include <fstream>

int main(int argc, char* argv[])
{
    // Mad64U.exe <file> --headless ...: an automated test, without windows (see TestRun.h)
    bool testRun = TestRun::Requested(argc, argv);
    if (testRun && !TestRun::ParseArguments(argc, argv))
        return TestRun::Exit_Error;

    // Mad64U.exe <file.prg|file.d64|file.crt>: autostart the file in the emulator.
    // SDL_main hands over UTF-8 arguments. Resolve the path before the current directory changes.
    std::string autoStartPath;
    if (argc > 1)
    {
        std::error_code ec;
        std::filesystem::path path((const char8_t*)argv[1]);
        auto absPath = std::filesystem::absolute(path, ec).u8string();
        autoStartPath = ec ? argv[1] : std::string((const char*)absPath.c_str());
    }

    // data files are loaded relative to the current directory, which is somewhere else when started from a
    // command prompt, a build script or a file association
    if (const char* basePath = SDL_GetBasePath())
    {
        std::error_code ec;
        std::filesystem::path base((const char8_t*)basePath);
        if (std::filesystem::is_directory(base / "data", ec))
            std::filesystem::current_path(base, ec);
    }

    if (testRun)
        TestRun::Run();

    Application::Startup();
    if (!autoStartPath.empty())
        Application::Instance().SetAutoStart(autoStartPath);
    return Application::Instance().Run();
}

void Log(const char* pFormat, ...)
{
    va_list va;
    va_start(va, pFormat);
    char buffer[1024];
    vsprintf(buffer, pFormat, va);

    FILE* fh = fopen("log.txt", "a");
    if (fh)
    {
        fprintf(fh, "%s", buffer);
        fclose(fh);
    }

#if defined(_WIN64)
    OutputDebugStringA(buffer);
#endif
}

bool LoadFile(const std::filesystem::path& path, u8*& mem, u32& size)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        return {};

    const std::streamsize fsize = file.tellg();
    if (fsize < 0)
        return {};

    size = (u32)fsize;
    file.seekg(0, std::ios::beg);

    if (size == 0)
    {
        mem = nullptr;
        size = 0;
        return false;
    }

    mem = new u8[size];
    if (!file.read((char*)mem, size))
    {
        delete[] mem;
        mem = nullptr;
        return false;
    }

    return true;
}

