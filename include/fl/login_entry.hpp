#pragma once
#include <windows.h>
#include <cstdint>

namespace fl::login_entry
{
// Service-owned, one-shot authorization for a cold-boot/logoff login entry.
// The credential provider reads this state, claims the current generation once,
// and then starts recognition; ordinary lock/unlock never creates a generation.
struct State
{
    uint64_t generation = 0;
    uint64_t autoAttemptGeneration = 0;
    uint64_t session = 0xFFFFFFFFull;
    uint64_t bootRecord = 0;
    bool active = false;
};

State Read();
uint64_t GetGeneration();
uint64_t GetAutoAttemptGeneration();
bool IsPending(uint64_t generation, DWORD session);
bool TryClaim(uint64_t generation, DWORD session);
uint64_t Begin(DWORD session, uint64_t bootRecord = 0);
bool Complete(DWORD session);
uint64_t LastBootRecord();
bool SetLastBootRecord(uint64_t record);
} // namespace fl::login_entry
