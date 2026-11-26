#pragma once

#include <type_traits>

namespace GWCAOpen {
    // Logs an unported export once (OutputDebugString), so a plugin that relies on one shows up in DebugView.
    void ReportStub(const char* name) noexcept;

    template <typename T>
    T Stub(const char* name) noexcept
    {
        ReportStub(name);
        if constexpr (std::is_void_v<T>) {
            return;
        }
        else if constexpr (std::is_reference_v<T>) {
            static std::remove_cvref_t<T> value{};
            return value;
        }
        else {
            return T{};
        }
    }
}
