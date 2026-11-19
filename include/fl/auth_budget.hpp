#pragma once
#include <windows.h>
#include <stdexcept>
namespace fl::auth
{
// One authentication attempt owns a single wall-clock budget. The worker gets
// a small grace period on top so it cannot close its pipe while the broker is
// still writing a progress or terminal frame.
inline constexpr DWORD TotalMs = 20000;
inline constexpr DWORD WorkerGraceMs = 3000;
inline constexpr DWORD WorkerTimeoutMs = TotalMs + WorkerGraceMs;
inline constexpr DWORD ConnectMs = 3000;
inline constexpr DWORD ProgressAckMs = 10000;
inline constexpr DWORD TerminalAckMs = 2000;
inline constexpr DWORD SubmissionAckMs = 10000;
// The provider waits for progress/terminal frames for the whole attempt budget
// plus one worker grace period and a small scheduling allowance.
inline constexpr DWORD ProviderReadMs = TotalMs + WorkerGraceMs + 2000;
inline constexpr DWORD Remaining(ULONGLONG deadline, ULONGLONG now, DWORD cap = MAXDWORD)
{
    return deadline > now ? static_cast<DWORD>(deadline - now < cap ? deadline - now : cap) : 0;
}
inline DWORD TimeLeft(ULONGLONG deadline, DWORD cap = MAXDWORD)
{
    const auto left = Remaining(deadline, GetTickCount64(), cap);
    if (!left)
        throw std::runtime_error("vision.timeout");
    return left;
}
} // namespace fl::auth
