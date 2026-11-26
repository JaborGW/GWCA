#include "GWCA_All.h"
#include "Internal.h"
#include "Stub.h"

#include <mutex>
#include <set>
#include <string>

using namespace GW::Runtime;

namespace {
    std::mutex stub_mutex;
    std::set<std::string> reported_stubs;
}

// Hooks jump into this dll, so once one exists it must outlive every consumer: keep it loaded until the process exits.
void GWCAOpen::PinModule() noexcept
{
    static const bool pinned = [] {
        HMODULE self;
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                  reinterpret_cast<LPCWSTR>(&GWCAOpen::PinModule), &self) != FALSE;
    }();
    (void)pinned;
}

void GWCAOpen::ReportStub(const char* name) noexcept
{
    {
        std::lock_guard lock(stub_mutex);
        if (!reported_stubs.insert(name).second) {
            return;
        }
    }
    OutputDebugStringA((std::string("[gwca_open] unported export called: ") + name + "\n").c_str());
}

// What BindGWCA calls before resolving the exports: the consumer's headers must be the ones this dll was built from.
extern "C" __declspec(dllexport) Status __cdecl GWCA_ValidateApi(const Request* request)
{
    if (!request || request->size < sizeof(Request)) {
        return Status::InvalidArgument;
    }
    if (request->pointer_size != sizeof(void*)) {
        return Status::IncompatibleArchitecture;
    }
    if (request->abi != AbiVersion || request->schema != Schema) {
        return Status::IncompatibleApi;
    }
    return Status::Success;
}

namespace GW {
    extern "C" uint32_t __cdecl GW_GetAbiVersion() noexcept
    {
        return AbiVersion;
    }
}

// The headers' inline wrappers call through GW::Runtime::api, so the dll binds its own table to itself: code here can
// use GW::Agents::GetAgentArray() etc. exactly like a consumer does.
BOOL WINAPI DllMain(const HMODULE module, const DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        return BindGWCA(module, &api) == Status::Success;
    }
    return TRUE;
}
