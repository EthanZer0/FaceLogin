#include "fl/boot_evidence.hpp"
#include <cwchar>
#include <string>
#include <vector>
#include <winevt.h>

namespace fl
{
namespace
{
class EvtHandle
{
    EVT_HANDLE value_ = nullptr;

  public:
    explicit EvtHandle(EVT_HANDLE value = nullptr) : value_(value) {}
    ~EvtHandle()
    {
        if (value_)
            EvtClose(value_);
    }
    EVT_HANDLE get() const
    {
        return value_;
    }
    EVT_HANDLE *put()
    {
        return &value_;
    }
};

bool ExtractElement(const std::wstring &xml, const wchar_t *element, std::wstring &value)
{
    const std::wstring open = std::wstring(L"<") + element + L">";
    const std::wstring close = std::wstring(L"</") + element + L">";
    const size_t begin = xml.find(open);
    if (begin == std::wstring::npos)
        return false;
    const size_t valueBegin = begin + open.size();
    const size_t end = xml.find(close, valueBegin);
    if (end == std::wstring::npos)
        return false;
    value.assign(xml, valueBegin, end - valueBegin);
    return true;
}

bool ExtractNamedData(const std::wstring &xml, const wchar_t *name, std::wstring &value)
{
    const std::wstring single = std::wstring(L"Name='") + name + L"'";
    const std::wstring quoted = std::wstring(L"Name=\"") + name + L"\"";
    size_t attribute = xml.find(single);
    if (attribute == std::wstring::npos)
        attribute = xml.find(quoted);
    if (attribute == std::wstring::npos)
        return false;
    const size_t valueBegin = xml.find(L'>', attribute);
    if (valueBegin == std::wstring::npos)
        return false;
    const size_t end = xml.find(L"</Data>", valueBegin + 1);
    if (end == std::wstring::npos)
        return false;
    value.assign(xml, valueBegin + 1, end - valueBegin - 1);
    return true;
}

bool ParseUnsigned(const std::wstring &text, uint64_t &value)
{
    wchar_t *end = nullptr;
    const unsigned long long parsed = wcstoull(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0')
        return false;
    value = static_cast<uint64_t>(parsed);
    return true;
}

KernelBootKind ToKind(DWORD bootType)
{
    switch (bootType)
    {
    case 0:
        return KernelBootKind::FullStartup;
    case 1:
        return KernelBootKind::FastStartup;
    case 2:
        return KernelBootKind::HibernateResume;
    default:
        return KernelBootKind::Unknown;
    }
}
} // namespace

KernelBootEvidence QueryLatestKernelBootEvidence()
{
    constexpr wchar_t queryText[] =
        L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Boot'] and EventID=27]]";
    KernelBootEvidence result;
    EvtHandle query(EvtQuery(nullptr, L"System", queryText,
                             EvtQueryChannelPath | EvtQueryReverseDirection));
    if (!query.get())
    {
        result.error = GetLastError();
        return result;
    }
    EvtHandle event;
    DWORD returned = 0;
    if (!EvtNext(query.get(), 1, event.put(), 0, 0, &returned) || returned != 1)
    {
        result.error = GetLastError();
        return result;
    }
    DWORD bytes = 0, properties = 0;
    EvtRender(nullptr, event.get(), EvtRenderEventXml, 0, nullptr, &bytes, &properties);
    const DWORD sizeError = GetLastError();
    if (sizeError != ERROR_INSUFFICIENT_BUFFER || !bytes)
    {
        result.error = sizeError;
        return result;
    }
    std::vector<wchar_t> xml(bytes / sizeof(wchar_t));
    if (!EvtRender(nullptr, event.get(), EvtRenderEventXml, bytes, xml.data(), &bytes, &properties))
    {
        result.error = GetLastError();
        return result;
    }
    const std::wstring text(xml.data());
    std::wstring recordText, bootTypeText;
    uint64_t recordId = 0, bootType = 0;
    if (!ExtractElement(text, L"EventRecordID", recordText) ||
        !ExtractNamedData(text, L"BootType", bootTypeText) ||
        !ParseUnsigned(recordText, recordId) || !ParseUnsigned(bootTypeText, bootType) ||
        bootType > MAXDWORD)
    {
        result.error = ERROR_INVALID_DATA;
        return result;
    }
    result.valid = true;
    result.recordId = recordId;
    result.bootType = static_cast<DWORD>(bootType);
    result.kind = ToKind(result.bootType);
    return result;
}

const wchar_t *KernelBootKindName(KernelBootKind kind)
{
    switch (kind)
    {
    case KernelBootKind::FullStartup:
        return L"full";
    case KernelBootKind::FastStartup:
        return L"fast-startup";
    case KernelBootKind::HibernateResume:
        return L"hibernate-resume";
    default:
        return L"unknown";
    }
}
} // namespace fl
