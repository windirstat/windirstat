// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

// Own a Windows resource and store its cleanup callable directly.
// The constructor deduces both types from calls such as SmartPointer handle(CloseHandle, rawHandle).
// Both nullptr and INVALID_HANDLE_VALUE are exempt from cleanup.
template <typename T, typename Cleanup = void(*)(T) noexcept>
class SmartPointer final
{
public:

    SmartPointer(const SmartPointer&) = delete;
    SmartPointer& operator=(const SmartPointer&) = delete;

    SmartPointer(Cleanup cleanup, T data = T{}) : m_cleanup(cleanup), m_data(data) {}

    ~SmartPointer() noexcept
    {
        Release();
    }

    SmartPointer(SmartPointer&& src) noexcept : m_cleanup(src.m_cleanup), m_data(src.Detach()) {}

    SmartPointer& operator=(SmartPointer&& src) noexcept
    {
        if (std::addressof(*this) == std::addressof(src)) return *this;
        Release();
        m_cleanup = std::move(src.m_cleanup);
        m_data = src.Detach();
        return *this;
    }

    T Get() const noexcept
    {
        return m_data;
    }

    bool IsValid() const noexcept
    {
        return m_data != nullptr && m_data != INVALID_HANDLE_VALUE;
    }

    void Release() noexcept
    {
        if (IsValid())
        {
            m_cleanup(m_data);
            m_data = nullptr;
        }
    }

    T Detach() noexcept { return std::exchange(m_data, nullptr); }

    T operator=(T resource) noexcept
    {
        Release();
        return m_data = resource;
    }

    operator T() const noexcept { return m_data; }
    decltype(auto) operator*(this auto&& self) noexcept { return (self.m_data); }
    // Pass the address only to an output parameter after releasing any owned resource.
    T* operator&() noexcept { return &m_data; }
    T operator->() const noexcept { return m_data; }
    bool operator!() const noexcept { return m_data == nullptr; }

private:

    Cleanup m_cleanup;
    T m_data;
};

// CTAD: SmartPointer(cleanup, data) deduces T from data, Cleanup from cleanup.
template <typename Cleanup, typename T>
SmartPointer(Cleanup, T) -> SmartPointer<T, Cleanup>;
