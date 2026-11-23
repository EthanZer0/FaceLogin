#pragma once
#include "login_entry.hpp"
#include "provider_attempt.hpp"

namespace fl::provider
{
enum class TileSelection { Unknown, Selected, Deselected };
// Guarded by Credential::control_. UI binding lifetime is deliberately absent.
struct LoginActivation
{
    uint64_t generation = 0;
    uint64_t revocation = 0;
    DWORD session = MAXDWORD;
    bool entry = false, eligible = false, claimTried = false, armed = false, automaticAttempt = false;
    bool entrySurface = false;
    TileSelection selection = TileSelection::Unknown;

    bool Observe(const login_entry::State &state, DWORD console, CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario)
    {
        const bool changed = generation != state.generation || session != console;
        if (changed)
        {
            claimTried = armed = automaticAttempt = entrySurface = false;
            generation = state.generation;
            session = console;
        }
        entry = scenario == CPUS_LOGON && console != MAXDWORD && state.active &&
                generation != 0 && state.session == console;
        eligible = entry && state.autoAttemptGeneration != generation;
        if (!entry) armed = automaticAttempt = entrySurface = false;
        return changed;
    }
    bool CanClaim(Phase phase) const
    {
        return eligible && !claimTried && selection != TileSelection::Deselected && phase == Phase::Waiting;
    }
    void Claimed(bool allowed)
    {
        claimTried = true;
        armed = allowed;
        if (allowed) eligible = false;
    }
    bool AcceptsClaim(uint64_t claimedGeneration, DWORD claimedSession, uint64_t revision) const
    {
        return entry && generation == claimedGeneration && session == claimedSession &&
               revocation == revision && selection != TileSelection::Deselected;
    }
    bool CanStart(bool advised, const AttemptSnapshot &attempt) const
    {
        return entry && armed && advised && selection != TileSelection::Deselected &&
               !attempt.running && attempt.phase == Phase::Waiting;
    }
    void Started()
    {
        armed = false;
        automaticAttempt = true;
        entrySurface = true;
    }
    bool UseSurface(bool selected) const
    {
        return selection != TileSelection::Deselected &&
               (selected || (entry && entrySurface && selection == TileSelection::Unknown));
    }
    bool CanSubmit(bool selected, bool advised) const { return advised && UseSurface(selected); }
    bool AutoFlow(Phase phase) const
    {
        return entry && selection != TileSelection::Deselected &&
               ((((eligible && !claimTried) || armed) && phase == Phase::Waiting) ||
                (automaticAttempt && (phase == Phase::Recognizing || phase == Phase::Ready)));
    }
    void Deselect()
    {
        selection = TileSelection::Deselected;
        ++revocation;
        claimTried = true; // Re-selecting this entry must wait for explicit input.
        armed = automaticAttempt = entrySurface = false;
    }
};
} // namespace fl::provider
