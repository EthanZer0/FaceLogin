#include "fl/broker.hpp"
#include <wtsapi32.h>
namespace
{
std::atomic_bool stopping = false;
SERVICE_STATUS_HANDLE serviceHandle = nullptr;
SERVICE_STATUS status{};
std::mutex brokerMutex;
fl::Broker *activeBroker = nullptr;
void Publish(DWORD state, DWORD hint = 0)
{
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwControlsAccepted = state == SERVICE_RUNNING
                                    ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN |
                                          SERVICE_ACCEPT_SESSIONCHANGE | SERVICE_ACCEPT_POWEREVENT
                                    : 0;
    status.dwWaitHint = hint;
    status.dwCheckPoint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 1 : 0;
    if (serviceHandle)
        SetServiceStatus(serviceHandle, &status);
}
DWORD WINAPI Control(DWORD control, DWORD event, LPVOID data, LPVOID)
{
    if (control == SERVICE_CONTROL_SESSIONCHANGE && data)
    {
        const auto receivedTick = GetTickCount64();
        std::lock_guard lock(brokerMutex);
        if (activeBroker)
            activeBroker->SessionChanged(event, static_cast<WTSSESSION_NOTIFICATION *>(data)->dwSessionId, receivedTick);
    }
    if (control == SERVICE_CONTROL_POWEREVENT &&
        (event == PBT_APMRESUMEAUTOMATIC || event == PBT_APMRESUMESUSPEND))
    {
        std::lock_guard lock(brokerMutex);
        if (activeBroker)
            activeBroker->PowerResume();
    }
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN)
    {
        Publish(SERVICE_STOP_PENDING, 30000);
        stopping = true;
    }
    return NO_ERROR;
}
void WINAPI Service(DWORD, LPWSTR *)
{
    serviceHandle = RegisterServiceCtrlHandlerExW(fl::ServiceName, Control, nullptr);
    if (!serviceHandle)
        return;
    Publish(SERVICE_START_PENDING, 10000);
    try
    {
        fl::Broker broker(stopping);
        struct ActiveGuard
        {
            ~ActiveGuard()
            {
                std::lock_guard lock(brokerMutex);
                activeBroker = nullptr;
            }
        } guard;
        {
            std::lock_guard lock(brokerMutex);
            activeBroker = &broker;
        }
        broker.InitializeLoginEntry();
        Publish(SERVICE_RUNNING);
        broker.Run();
        {
            std::lock_guard lock(brokerMutex);
            activeBroker = nullptr;
        }
    }
    catch (...)
    {
        status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
        status.dwServiceSpecificExitCode = 1;
    }
    Publish(SERVICE_STOPPED);
}
} // namespace
int wmain()
{
    SERVICE_TABLE_ENTRYW table[] = {{const_cast<LPWSTR>(fl::ServiceName), Service}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : static_cast<int>(GetLastError());
}
