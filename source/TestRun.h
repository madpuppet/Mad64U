#pragma once

// A run without windows or sound, at full speed, for automated tests:
//   Mad64U.exe <file.prg|file.d64|file.crt> --headless [--frames <n>] [--screenshot <file.png>] [--text <file.txt>]
// It ends when the program returns to BASIC's READY prompt, the CPU jams, or the program has run for <n> frames
// (default 3000, which is a minute of C64 time). Frames are counted from when the program is started, so the
// same program and <n> give the same picture. It's always a PAL C64 with a 6581, and no settings are read or written.
namespace TestRun
{
    enum ExitCode
    {
        Exit_Ready = 0,         // the program ended
        Exit_Error = 1,         // bad arguments, or the file couldn't be started; the reason is on stderr
        Exit_FrameLimit = 2,    // still running after <n> frames
        Exit_Jammed = 3         // the CPU ran an instruction that stops it
    };

    // is there a --headless in the arguments?
    bool Requested(int argc, char* argv[]);

    // reads the arguments, making paths absolute. False (with a message on stderr) if they're wrong.
    bool ParseArguments(int argc, char* argv[]);

    // runs the emulator; the process ends with an ExitCode
    [[noreturn]] void Run();

    // the rest is called by ViceBridge on the emulation thread, and does nothing unless Run() is running
    bool IsActive();
    void StartFailed();                                         // the file couldn't be autostarted
    void Frame();                                               // once a frame
    void Instruction(u16 pc);                                   // before each CPU instruction
    void Picture(const u8* buffer, int width, int firstLine, int lastLine);     // a frame was drawn, in colour numbers
}
