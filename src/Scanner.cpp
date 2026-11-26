// Pattern scanner. Scans a fresh image mapping of the module's file rather than the module in memory: other libraries'
// hooks (the toolbox's own GWCA, for one) overwrite function starts in memory, and the file still has the original bytes.
// Results are translated back to the module's addresses, so callers never see the file mapping.
#include "GWCA_All.h"
#include "Internal.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {
    using GW::ScannerSection;

    struct Range {
        uintptr_t start = 0;
        uintptr_t end = 0;
    };

    struct Image {
        uintptr_t module = 0;          // the module as loaded (what callers get addresses in)
        uintptr_t file = 0;            // image mapping of the module's file (what is scanned)
        uintptr_t preferred_base = 0;  // ImageBase from the headers: absolute references in the file use it
        Range module_sections[GW::Section_Count];
        Range file_sections[GW::Section_Count];
    };

    Image image;
    std::mutex init_mutex;

    uintptr_t ToFile(const uintptr_t address) { return address - image.module + image.file; }
    uintptr_t ToModule(const uintptr_t address) { return address - image.file + image.module; }

    bool InFileSection(const uintptr_t address, const size_t size, const ScannerSection section)
    {
        const auto& range = image.file_sections[section];
        return address >= range.start && address + size <= range.end;
    }

    bool Matches(const uint8_t* at, const char* pattern, const char* mask, const size_t length)
    {
        for (size_t i = 0; i < length; ++i) {
            if ((!mask || mask[i] == 'x') && static_cast<uint8_t>(pattern[i]) != at[i]) {
                return false;
            }
        }
        return true;
    }

    // Scans [start, end) of the file mapping, or backwards from start down to end when end < start.
    uintptr_t ScanFile(const char* pattern, const char* mask, uintptr_t start, uintptr_t end, size_t nth = 0)
    {
        const size_t length = strlen(mask ? mask : pattern);
        if (!length || !image.file) {
            return 0;
        }
        if (start <= end) {
            if (end - start < length) {
                return 0;
            }
            for (uintptr_t at = start; at <= end - length; ++at) {
                if (Matches(reinterpret_cast<const uint8_t*>(at), pattern, mask, length) && nth-- == 0) {
                    return at;
                }
            }
        }
        else {
            for (uintptr_t at = start; at >= end; --at) {
                if (Matches(reinterpret_cast<const uint8_t*>(at), pattern, mask, length) && nth-- == 0) {
                    return at;
                }
                if (at == 0) {
                    break;
                }
            }
        }
        return 0;
    }

    void ReadSections(const uintptr_t base, Range* sections)
    {
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
        const auto headers = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            const auto& header = headers[i];
            char name[9] = {};
            memcpy(name, header.Name, 8);
            int section = -1;
            if (strcmp(name, ".text") == 0) section = GW::Section_TEXT;
            else if (strcmp(name, ".rdata") == 0) section = GW::Section_RDATA;
            else if (strcmp(name, ".data") == 0) section = GW::Section_DATA;
            if (section >= 0) {
                sections[section] = {base + header.VirtualAddress, base + header.VirtualAddress + header.Misc.VirtualSize};
            }
        }
    }

    uintptr_t MapFile(const wchar_t* path)
    {
        const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return 0;
        }
        const HANDLE mapping = CreateFileMappingW(file, nullptr, SEC_IMAGE_NO_EXECUTE | PAGE_READONLY, 0, 0, nullptr);
        CloseHandle(file);
        if (!mapping) {
            return 0;
        }
        const auto view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        CloseHandle(mapping);
        return reinterpret_cast<uintptr_t>(view);
    }

    bool MapImage(const HMODULE module)
    {
        wchar_t path[MAX_PATH];
        if (!module || !GetModuleFileNameW(module, path, MAX_PATH)) {
            return false;
        }
        const auto file = MapFile(path);
        if (!file) {
            return false;
        }
        if (image.file) {
            UnmapViewOfFile(reinterpret_cast<void*>(image.file));
        }
        image = {};
        image.module = reinterpret_cast<uintptr_t>(module);
        image.file = file;
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file);
        image.preferred_base = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file + dos->e_lfanew)->OptionalHeader.ImageBase;
        ReadSections(image.module, image.module_sections);
        ReadSections(image.file, image.file_sections);
        return image.file_sections[GW::Section_TEXT].start != 0;
    }

    std::string Lower(std::string text)
    {
        for (auto& c : text) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        return text;
    }

    void Put32(char* at, const uint32_t value) { memcpy(at, &value, 4); }

    // Address the file's code uses for a byte of the file mapping (unrelocated, so relative to the preferred base).
    uint32_t Encoded(const uintptr_t file_address) { return static_cast<uint32_t>(file_address - image.file + image.preferred_base); }
}

namespace GWCAOpen {
    // An assertion is `push line / mov edx, file / mov ecx, message` before the assert call. Returns every place that
    // sequence occurs for the message and file, at the `mov edx` (where the original GWCA's offsets count from).
    std::vector<uintptr_t> AssertionSites(const char* assertion_file, const char* assertion_msg, const uint32_t line_number)
    {
        if (!EnsureScanner() || !assertion_file || !assertion_msg) {
            return {};
        }
        char bytes[] = "\x68????\xBA????\xB9????";
        const char* mask = "xxxxxxxxxxxxxxx";
        size_t first = 5;
        if (line_number) {
            if (line_number <= 0x7F) {
                first = 3;
                bytes[3] = '\x6A';
                bytes[4] = static_cast<char>(line_number);
            }
            else {
                first = 0;
                Put32(bytes + 1, line_number);
            }
        }
        const auto& rdata = image.file_sections[GW::Section_RDATA];
        const auto& text = image.file_sections[GW::Section_TEXT];
        // Paths change case between client builds ("p:\code\engine\frame\frapi.cpp" became "P:\Code\Engine\Frame\FrApi.cpp"),
        // so the file is matched case-insensitively. They are absolute: the code's operand points at the drive letter.
        const auto wanted = Lower(assertion_file);
        std::set<uintptr_t> found;
        std::set<uintptr_t> paths;
        for (uintptr_t at = rdata.start; at + wanted.size() <= rdata.end; ++at) {
            if (_strnicmp(reinterpret_cast<const char*>(at), wanted.c_str(), wanted.size()) != 0) {
                continue;
            }
            uintptr_t path = at;
            if (reinterpret_cast<const char*>(at)[1] != ':') {
                path = ScanFile(":", nullptr, at, at > rdata.start + 128 ? at - 128 : rdata.start);
                if (!path) {
                    continue;
                }
                --path;
            }
            paths.insert(path);
        }
        for (uintptr_t message = rdata.start; (message = ScanFile(assertion_msg, nullptr, message, rdata.end)) != 0; ++message) {
            if (reinterpret_cast<const char*>(message)[strlen(assertion_msg)] != 0) {
                continue;
            }
            Put32(bytes + 11, Encoded(message));
            for (const auto path : paths) {
                Put32(bytes + 6, Encoded(path));
                const size_t length = 15 - first;
                for (uintptr_t at = text.start; at + length <= text.end; ++at) {
                    if (Matches(reinterpret_cast<const uint8_t*>(at), bytes + first, mask + first, length)) {
                        found.insert(ToModule(at) + (5 - first));
                    }
                }
            }
        }
        return {found.begin(), found.end()};
    }

    size_t FindAssertions(const char* assertion_file, const char* assertion_msg, const uint32_t line_number, uintptr_t* first_found)
    {
        const auto sites = AssertionSites(assertion_file, assertion_msg, line_number);
        if (first_found) {
            *first_found = sites.empty() ? 0 : sites.front();
        }
        return sites.size();
    }

    // The module's bytes at an address match a pattern ('x' = must match, '?' = any), as the file has them.
    bool MatchesAt(const uintptr_t module_address, const char* pattern, const char* mask)
    {
        const size_t length = strlen(mask);
        const auto bytes = FileBytes(module_address, length);
        return bytes && Matches(bytes, pattern, mask, length);
    }

    uintptr_t Relocate(const uint32_t encoded)
    {
        return encoded - image.preferred_base + image.module;
    }

    bool EnsureScanner()
    {
        std::lock_guard lock(init_mutex);
        return image.file || MapImage(GetModuleHandleW(nullptr));
    }

    const uint8_t* FileBytes(const uintptr_t module_address, const size_t size)
    {
        if (!image.file || module_address < image.module) {
            return nullptr;
        }
        const auto file = ToFile(module_address);
        for (const auto section : {GW::Section_TEXT, GW::Section_RDATA, GW::Section_DATA}) {
            if (InFileSection(file, size, section)) {
                return reinterpret_cast<const uint8_t*>(file);
            }
        }
        return nullptr;
    }

    size_t CountMatches(const char* pattern, const char* mask, const ScannerSection section)
    {
        const size_t length = strlen(mask ? mask : pattern);
        const auto& range = image.file_sections[section];
        size_t count = 0;
        for (uintptr_t at = range.start; at + length <= range.end; ++at) {
            count += Matches(reinterpret_cast<const uint8_t*>(at), pattern, mask, length);
        }
        return count;
    }
}

namespace GW::Scanner {
    extern "C" void __cdecl GW_Scanner_InitializeForModule(HMODULE hModule) noexcept
    {
        std::lock_guard lock(init_mutex);
        MapImage(hModule);
    }

    extern "C" void __cdecl GW_Scanner_InitializeByName(const char* moduleName) noexcept
    {
        GW_Scanner_InitializeForModule(GetModuleHandleA(moduleName));
    }

    extern "C" bool __cdecl GW_Scanner_IsInitialized() noexcept
    {
        return image.file != 0;
    }

    extern "C" DWORD __cdecl GW_Scanner_GetGameTlsIndex() noexcept
    {
        if (!image.module) {
            return TLS_OUT_OF_INDEXES;
        }
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image.module);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image.module + dos->e_lfanew);
        const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
        if (!directory.VirtualAddress) {
            return TLS_OUT_OF_INDEXES;
        }
        const auto tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY32*>(image.module + directory.VirtualAddress);
        return tls->AddressOfIndex ? *reinterpret_cast<const DWORD*>(tls->AddressOfIndex) : TLS_OUT_OF_INDEXES;
    }

    extern "C" void __cdecl GW_Scanner_GetSectionAddressRange(ScannerSection section, uintptr_t* start, uintptr_t* end) noexcept
    {
        const auto range = section < Section_Count ? image.module_sections[section] : Range{};
        if (start) *start = range.start;
        if (end) *end = range.end;
    }

    extern "C" bool __cdecl GW_Scanner_IsValidPtr(uintptr_t address, ScannerSection section) noexcept
    {
        if (section >= Section_Count) {
            return false;
        }
        const auto& range = image.module_sections[section];
        return address && address > range.start && address < range.end;
    }

    extern "C" uintptr_t __cdecl GW_Scanner_FindInRange(const char* pattern, const char* mask, int offset, DWORD start, DWORD end) noexcept
    {
        if (!GWCAOpen::EnsureScanner()) {
            return 0;
        }
        const auto found = ScanFile(pattern, mask, ToFile(start), ToFile(end));
        return found ? ToModule(found) + offset : 0;
    }

    extern "C" uintptr_t __cdecl GW_Scanner_FindNth(const char* pattern, const char* mask, size_t nth, int offset, ScannerSection section) noexcept
    {
        if (!GWCAOpen::EnsureScanner() || section >= Section_Count) {
            return 0;
        }
        const auto& range = image.file_sections[section];
        const auto found = ScanFile(pattern, mask, range.start, range.end, nth);
        return found ? ToModule(found) + offset : 0;
    }

    extern "C" uintptr_t __cdecl GW_Scanner_Find(const char* pattern, const char* mask, int offset, ScannerSection section) noexcept
    {
        return GW_Scanner_FindNth(pattern, mask, 0, offset, section);
    }

    extern "C" uintptr_t __cdecl GW_Scanner_FunctionFromNearCall(uintptr_t call_instruction_address, bool check_valid_ptr) noexcept
    {
        // Follows call/jmp chains (thunks) by reading the file's bytes, so a hook placed on the call site doesn't redirect us.
        for (int depth = 0; depth < 8; ++depth) {
            const auto bytes = GWCAOpen::FileBytes(call_instruction_address, 5);
            if (!bytes || !GW_Scanner_IsValidPtr(call_instruction_address, Section_TEXT)) {
                return depth ? call_instruction_address : 0;
            }
            uintptr_t target;
            if (bytes[0] == 0xE8 || bytes[0] == 0xE9) {
                int32_t relative;
                memcpy(&relative, bytes + 1, 4);
                target = call_instruction_address + 5 + relative;
            }
            else if (bytes[0] == 0xEB) {
                target = call_instruction_address + 2 + static_cast<int8_t>(bytes[1]);
            }
            else {
                return depth ? call_instruction_address : 0;
            }
            if (check_valid_ptr && !GW_Scanner_IsValidPtr(target, Section_TEXT)) {
                return 0;
            }
            call_instruction_address = target;
        }
        return call_instruction_address;
    }

    extern "C" uintptr_t __cdecl GW_Scanner_ToFunctionStart(uintptr_t call_instruction_address, uint32_t scan_range) noexcept
    {
        return call_instruction_address ? GW_Scanner_FindInRange("\x55\x8B\xEC", "xxx", 0, call_instruction_address, call_instruction_address - scan_range) : 0;
    }

    extern "C" uintptr_t __cdecl GW_Scanner_FindAssertion(const char* assertion_file, const char* assertion_msg, uint32_t line_number, int offset) noexcept
    {
        uintptr_t first = 0;
        return GWCAOpen::FindAssertions(assertion_file, assertion_msg, line_number, &first) ? first + offset : 0;
    }
}
