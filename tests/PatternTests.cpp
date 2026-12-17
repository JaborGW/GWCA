// Offline check of every lookup gwca_open makes in the client. Maps a client with DONT_RESOLVE_DLL_REFERENCES (relocated,
// nothing runs), points the scanner at it and resolves every registered Lookup through the real code path.
//
//   gwca_pattern_tests <Gw.exe or folder of clients> ...
//
// Per lookup: it resolves, the result is the right kind (function start / .data pointer / .text address), and every
// anchor matches as many places as it declares (once, by default) and leads to the same address. An anchor matching more
// places resolves to nothing, as in the dll. A broken or ambiguous anchor is a warning while another anchor still
// resolves (the lookup works, but has lost its redundancy); a lookup nothing resolves fails.
//
// A folder is searched for Gw.exe and GwNNNNN.exe, so dated backup folders and a collection of builds both work.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {
    using namespace GWCAOpen;

    enum class Status { Passed, Warning, Failed };

    const char* KindName(const Kind kind)
    {
        switch (kind) {
            case Kind::Function: return "function";
            case Kind::Data: return "data";
            case Kind::Code: return "code";
            case Kind::Constant: return "constant";
        }
        return "?";
    }

    bool IsKind(const Kind kind, const uintptr_t address)
    {
        switch (kind) {
            case Kind::Function: return IsFunctionStart(address);
            case Kind::Data: return GW::Scanner::IsValidPtr(address, GW::Section_DATA);
            case Kind::Code: return GW::Scanner::IsValidPtr(address, GW::Section_TEXT);
            case Kind::Constant: return GW::Scanner::IsValidPtr(address, GW::Section_RDATA);
        }
        return false;
    }

    std::string Hex(const uintptr_t value)
    {
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "0x%X", static_cast<unsigned>(value));
        return buffer;
    }

    Status Check(const Lookup& lookup, const uintptr_t module, std::string& detail)
    {
        lookup.cached.store(0);
        const auto result = lookup.Resolve();
        if (!result) {
            if (lookup.layout_checked) {
                for (const auto& anchor : lookup.anchors) {
                    if (const auto unchecked = ResolveAnchor(anchor); unchecked && CountAnchor(anchor) == anchor.count && IsKind(lookup.kind, unchecked)) {
                        detail = "rva " + Hex(unchecked - module) + ": anchor ok, data layout older than the headers";
                        return Status::Passed;
                    }
                }
            }
            detail = "nothing resolves";
            for (size_t i = 0; i < std::size(lookup.anchors); ++i) {
                const auto& anchor = lookup.anchors[i];
                if (anchor.pattern) {
                    detail += ", anchor " + std::to_string(i + 1) + ": " + std::to_string(CountAnchor(anchor)) + " matches (expected " + std::to_string(anchor.count) + ")";
                }
            }
            return Status::Failed;
        }
        if (!IsKind(lookup.kind, result)) {
            detail = Hex(result - module) + " is not a " + KindName(lookup.kind);
            return Status::Failed;
        }
        detail = "rva " + Hex(result - module);
        auto status = Status::Passed;
        for (size_t i = 0; i < std::size(lookup.anchors); ++i) {
            const auto& anchor = lookup.anchors[i];
            if (!anchor.pattern) {
                continue;
            }
            const auto matches = CountAnchor(anchor);
            auto resolved = ResolveAnchor(anchor);
            if (resolved && lookup.refine) {
                resolved = lookup.refine(resolved);
            }
            std::string problem;
            if (matches == 0 && anchor.variant) {
                detail += ", anchor " + std::to_string(i + 1) + ": shape not in this client";
                continue;
            }
            if (matches == 0) {
                problem = "no match";
            }
            else if (matches != anchor.count) {
                problem = std::to_string(matches) + " matches (expected " + std::to_string(anchor.count) + ")";
            }
            else if (resolved != result) {
                problem = resolved ? "leads to " + Hex(resolved - module) : "doesn't resolve";
            }
            if (!problem.empty()) {
                detail += ", anchor " + std::to_string(i + 1) + ": " + problem;
                status = Status::Warning;
            }
        }
        const auto anchors = std::ranges::count_if(lookup.anchors, [](const Anchor& anchor) { return anchor.pattern != nullptr; });
        detail += ", " + std::to_string(anchors) + (anchors == 1 ? " anchor" : " anchors");
        return status;
    }

    int RunClient(const std::filesystem::path& client)
    {
        const auto module = LoadLibraryExW(client.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (!module) {
            std::printf("FAILED to map %s (error %lu)\n", client.string().c_str(), GetLastError());
            return 1;
        }
        if (std::getenv("GWCA_TEST_VERBOSE")) std::printf("  mapped at %p\n", static_cast<void*>(module));
        GW::Scanner::InitializeForModule(module);
        std::printf("== %s\n", client.string().c_str());
        auto lookups = Registry();
        std::ranges::sort(lookups, [](const Lookup* a, const Lookup* b) { return std::strcmp(a->name, b->name) < 0; });
        int counts[3] = {};
        for (const auto lookup : lookups) {
            if (std::getenv("GWCA_TEST_VERBOSE")) std::printf("  .. %s\n", lookup->name);
            std::string detail;
            const auto status = Check(*lookup, reinterpret_cast<uintptr_t>(module), detail);
            ++counts[static_cast<int>(status)];
            const char* label = status == Status::Passed ? "ok  " : status == Status::Warning ? "WARN" : "FAIL";
            std::printf("  %s %-40s %s\n", label, lookup->name, detail.c_str());
        }
        std::printf("  %d passed, %d warnings, %d failed\n", counts[0], counts[1], counts[2]);
        FreeLibrary(module);
        return counts[2] ? 1 : 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // The test links the dll's objects, so its own exports are the GWCA table, like the dll binds itself.
    if (GW::Runtime::BindGWCA(GetModuleHandleW(nullptr), &GW::Runtime::api) != GW::Runtime::Status::Success) {
        std::printf("FAILED to bind the test's own exports\n");
        return 1;
    }
    std::vector<std::filesystem::path> clients;
    for (int i = 1; i < argc; ++i) {
        const std::filesystem::path path = argv[i];
        if (std::filesystem::is_directory(path)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(path)) {
                // Gw.exe in dated backup folders, GwNNNNN.exe in a collection of builds.
                const auto name = entry.path().filename().wstring();
                if (entry.is_regular_file() && name.size() >= 6 && _wcsnicmp(name.c_str(), L"Gw", 2) == 0 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) {
                    clients.push_back(entry.path());
                }
            }
            std::ranges::sort(clients);
        }
        else {
            clients.push_back(path);
        }
    }
    if (clients.empty()) {
        std::printf("usage: gwca_pattern_tests <Gw.exe or folder> ...\n");
        return 1;
    }
    int failed = 0;
    for (const auto& client : clients) {
        failed |= RunClient(client);
    }
    return failed;
}
