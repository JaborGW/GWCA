// Loads gwca_open.dll exactly like a consumer does and checks that every export binds.
#include <GWCA/Runtime.h>
#include <GWCA/Utilities/Version.h>

#include <cstdio>
#include <filesystem>

int main(int argc, char** argv)
{
    const auto dll = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path(argv[0]).parent_path() / "gwca_open.dll";
    if (!GW::Runtime::LoadGWCA(dll.c_str())) {
        std::printf("FAILED to bind %s (error %lu)\n", dll.string().c_str(), GetLastError());
        return 1;
    }
    if (!GW::AbiVersionMatches()) {
        std::printf("FAILED: abi version 0x%X, headers expect 0x%X\n", GW::GetAbiVersion(), GWCA_ABI_VERSION);
        return 1;
    }
    std::printf("bound %zu exports from %s\n", GW::Runtime::ExportCount, dll.string().c_str());
    return 0;
}
