#pragma once
#include <windows.h>
#include <cstdint>

namespace fl
{
enum class KernelBootKind
{
    Unknown,
    FullStartup,
    FastStartup,
    HibernateResume
};

struct KernelBootEvidence
{
    bool valid = false;
    DWORD error = ERROR_SUCCESS;
    uint64_t recordId = 0;
    DWORD bootType = 0;
    KernelBootKind kind = KernelBootKind::Unknown;
};

KernelBootEvidence QueryLatestKernelBootEvidence();
const wchar_t *KernelBootKindName(KernelBootKind kind);
} // namespace fl
