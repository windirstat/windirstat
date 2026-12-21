// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Property.h"

class PersistedSettingStorage final
{
public:
    void UseRegistry() noexcept { m_iniPath.reset(); }
    void UseIni(std::wstring path) { m_iniPath = std::move(path); }

    int ReadInt(const std::wstring& section, const std::wstring& entry, int defaultValue) const;
    bool WriteInt(const std::wstring& section, const std::wstring& entry, int value) const;
    std::wstring ReadString(const std::wstring& section, const std::wstring& entry,
        const std::wstring& defaultValue = {}) const;
    bool WriteString(const std::wstring& section, const std::wstring& entry, const std::wstring& value) const;
    bool ReadBinary(const std::wstring& section, const std::wstring& entry, std::span<std::byte> destination) const;
    bool WriteBinary(const std::wstring& section, const std::wstring& entry, std::span<const std::byte> data) const;

private:
    static std::wstring RegistryPath(const std::wstring& section)
    {
        return L"Software\\WinDirStat\\WinDirStat\\" + section;
    }

    std::optional<std::wstring> m_iniPath;
};

static PersistedSettingStorage& GetPersistedSettingStorage()
{
    static PersistedSettingStorage storage;
    return storage;
}

int PersistedSettingStorage::ReadInt(const std::wstring& section, const std::wstring& entry,
    const int defaultValue) const
{
    if (m_iniPath)
        return static_cast<int>(GetPrivateProfileIntW(section.c_str(), entry.c_str(), defaultValue,
            m_iniPath->c_str()));

    DWORD value = 0;
    if (CRegKey key; key.Open(HKEY_CURRENT_USER, RegistryPath(section).c_str(), KEY_READ) != ERROR_SUCCESS ||
        key.QueryDWORDValue(entry.c_str(), value) != ERROR_SUCCESS) return defaultValue;
    return static_cast<int>(value);
}

bool PersistedSettingStorage::WriteInt(const std::wstring& section, const std::wstring& entry,
    const int value) const
{
    if (m_iniPath) return WriteString(section, entry, std::to_wstring(value));

    CRegKey key;
    return key.Create(HKEY_CURRENT_USER, RegistryPath(section).c_str(), nullptr, REG_OPTION_NON_VOLATILE,
        KEY_WRITE) == ERROR_SUCCESS && key.SetDWORDValue(entry.c_str(), static_cast<DWORD>(value)) == ERROR_SUCCESS;
}

std::wstring PersistedSettingStorage::ReadString(const std::wstring& section, const std::wstring& entry,
    const std::wstring& defaultValue) const
{
    if (m_iniPath)
    {
        constexpr DWORD initialBufferSize = 8192;
        constexpr DWORD maximumValueLength = 1024 * 1024;
        // Allow a terminator and one spare character so a maximum-length value cannot look truncated.
        constexpr DWORD maximumBufferSize = maximumValueLength + 2;
        const size_t defaultBufferSize = std::min<size_t>(defaultValue.size(), maximumValueLength) + 1;
        DWORD bufferSize = static_cast<DWORD>(std::max<size_t>(defaultBufferSize, initialBufferSize));

        while (true)
        {
            std::wstring value;
            value.resize_and_overwrite(bufferSize, [&](wchar_t* buffer, size_t) noexcept {
                return GetPrivateProfileStringW(section.c_str(), entry.c_str(), defaultValue.c_str(),
                    buffer, bufferSize, m_iniPath->c_str());
            });
            if (value.size() < bufferSize - 1) return value;
            // Do not return a truncated setting that could later be saved destructively.
            if (bufferSize == maximumBufferSize) return defaultValue;
            bufferSize = std::min(bufferSize * 2, maximumBufferSize);
        }
    }

    CRegKey key;
    if (key.Open(HKEY_CURRENT_USER, RegistryPath(section).c_str(), KEY_READ) != ERROR_SUCCESS) return defaultValue;

    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(key, entry.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
        type != REG_SZ || size == 0) return defaultValue;

    const size_t chars = (static_cast<size_t>(size) + sizeof(wchar_t) - 1) / sizeof(wchar_t);
    std::wstring value(chars + 1, L'\0');
    DWORD bytesRead = size;
    if (RegQueryValueExW(key, entry.c_str(), nullptr, &type, reinterpret_cast<LPBYTE>(value.data()),
        &bytesRead) != ERROR_SUCCESS || type != REG_SZ) return defaultValue;

    value.resize(std::min(chars, static_cast<size_t>(bytesRead) / sizeof(wchar_t)));
    while (value.ends_with(L'\0')) value.pop_back();
    return value;
}

bool PersistedSettingStorage::WriteString(const std::wstring& section, const std::wstring& entry,
    const std::wstring& value) const
{
    if (m_iniPath)
    {
        // Skip unchanged profile writes. A missing key must differ even when saving an empty string.
        if (ReadString(section, entry, value.empty() ? L"1" : L"") == value) return true;

        // INI profile reads discard unquoted boundary spaces.
        const std::wstring stored = value.starts_with(L' ') || value.ends_with(L' ')
            ? std::format(L"\"{}\"", value) : value;
        return WritePrivateProfileStringW(section.c_str(), entry.c_str(), stored.c_str(), m_iniPath->c_str());
    }
    if (value.size() >= std::numeric_limits<DWORD>::max() / sizeof(wchar_t)) return false;

    CRegKey key;
    if (key.Create(HKEY_CURRENT_USER, RegistryPath(section).c_str(), nullptr, REG_OPTION_NON_VOLATILE,
        KEY_WRITE) != ERROR_SUCCESS) return false;
    const DWORD size = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    return RegSetValueExW(key, entry.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), size) ==
        ERROR_SUCCESS;
}

bool PersistedSettingStorage::ReadBinary(const std::wstring& section, const std::wstring& entry,
    const std::span<std::byte> destination) const
{
    if (destination.empty() || destination.size() > std::numeric_limits<DWORD>::max()) return false;

    if (!m_iniPath)
    {
        CRegKey key;
        if (key.Open(HKEY_CURRENT_USER, RegistryPath(section).c_str(), KEY_READ) != ERROR_SUCCESS) return false;

        DWORD type = 0;
        DWORD size = 0;
        if (RegQueryValueExW(key, entry.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
            type != REG_BINARY || std::cmp_not_equal(size, destination.size())) return false;

        return RegQueryValueExW(key, entry.c_str(), nullptr, &type,
            reinterpret_cast<LPBYTE>(destination.data()), &size) == ERROR_SUCCESS &&
            type == REG_BINARY && size == destination.size();
    }

    // Each byte takes two hex digits, plus one terminator for the complete string.
    if (destination.size() > (std::numeric_limits<DWORD>::max() - 1) / 2) return false;
    const DWORD expectedLength = static_cast<DWORD>(destination.size() * 2);
    std::wstring hex(static_cast<size_t>(expectedLength) + 1, L'\0');
    const DWORD length = GetPrivateProfileStringW(section.c_str(), entry.c_str(), L"", hex.data(),
        static_cast<DWORD>(hex.size()), m_iniPath->c_str());
    if (length != expectedLength) return false;

    const auto hexValue = [](const wchar_t value)
    {
        if (value >= L'0' && value <= L'9') return value - L'0';
        if (value >= L'a' && value <= L'f') return value - L'a' + 10;
        if (value >= L'A' && value <= L'F') return value - L'A' + 10;
        return -1;
    };
    for (const auto [i, byte] : std::views::enumerate(destination))
    {
        const int high = hexValue(hex[i * 2]);
        const int low = hexValue(hex[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        byte = static_cast<std::byte>((high << 4) | low);
    }
    return true;
}

bool PersistedSettingStorage::WriteBinary(const std::wstring& section, const std::wstring& entry,
    const std::span<const std::byte> data) const
{
    if (data.size() > std::numeric_limits<DWORD>::max()) return false;
    if (!m_iniPath)
    {
        CRegKey key;
        if (key.Create(HKEY_CURRENT_USER, RegistryPath(section).c_str(), nullptr, REG_OPTION_NON_VOLATILE,
            KEY_WRITE) != ERROR_SUCCESS) return false;
        return RegSetValueExW(key, entry.c_str(), 0, REG_BINARY, reinterpret_cast<const BYTE*>(data.data()),
            static_cast<DWORD>(data.size())) == ERROR_SUCCESS;
    }

    if (data.size() > std::wstring{}.max_size() / 2) return false;
    return WriteString(section, entry, FormatHex({ reinterpret_cast<const BYTE*>(data.data()), data.size() }));
}

PersistedSetting::PersistedSetting()
{
    GetPropertySet().push_back(this);
}

PersistedSetting::~PersistedSetting()
{
    std::erase(GetPropertySet(), this);
}

void PersistedSetting::UseRegistryStorage() noexcept
{
    GetPersistedSettingStorage().UseRegistry();
}

void PersistedSetting::UseIniStorage(std::wstring path)
{
    GetPersistedSettingStorage().UseIni(std::move(path));
}

void PersistedSetting::ReadPersistedProperties()
{
    for (PersistedSetting* property : GetPropertySet()) property->ReadPersistedProperty();
}

void PersistedSetting::WritePersistedProperties()
{
    // Include owned dialogs as well as the main frame's child controls.
    EnumThreadWindows(GetCurrentThreadId(), [](const HWND window, LPARAM) -> BOOL
    {
        const auto capture = [](const HWND control, LPARAM) -> BOOL
        {
            if (const CWnd* attached = CWnd::FindAttached(control)) attached->SavePersistentAttributes();
            return true;
        };
        capture(window, 0);
        EnumChildWindows(window, capture, 0);
        return true;
    }, 0);

    for (PersistedSetting* property : GetPropertySet())
    {
        if (!property->m_section.empty()) property->WritePersistedProperty();
    }
}

std::vector<PersistedSetting*>& PersistedSetting::GetPropertySet()
{
    static std::vector<PersistedSetting*> _properties;
    return _properties;
}

// Setting<int> Processing

template <> void Setting<int>::ReadPersistedProperty()
{
    const int def = m_value;
    m_value = GetPersistedSettingStorage().ReadInt(m_section, m_entry, m_value);
    if (m_value != def && m_min != m_max) m_value = std::clamp(m_value, m_min, m_max);
}

template <> void Setting<int>::WritePersistedProperty()
{
    GetPersistedSettingStorage().WriteInt(m_section, m_entry, m_value);
}

// Setting<bool> Processing

template <> void Setting<bool>::ReadPersistedProperty()
{
    m_value = GetPersistedSettingStorage().ReadInt(m_section, m_entry, m_value) != 0;
}

template <> void Setting<bool>::WritePersistedProperty()
{
    GetPersistedSettingStorage().WriteInt(m_section, m_entry, m_value);
}

// Setting<std::wstring> Processing

template <> void Setting<std::wstring>::ReadPersistedProperty()
{
    m_value = GetPersistedSettingStorage().ReadString(m_section, m_entry, m_value);
    // Multiline settings store each line break as a record separator.
    if (!m_value.contains(L'\x1E')) return;
    static const std::wregex reRead(LR"(\x1E)");
    m_value = std::regex_replace(m_value, reRead, L"\r\n");
}

template <> void Setting<std::wstring>::WritePersistedProperty()
{
    auto& storage = GetPersistedSettingStorage();
    if (m_value.find_first_of(L"\r\n") == m_value.npos) storage.WriteString(m_section, m_entry, m_value);
    else
    {
        static const std::wregex lineBreak(LR"(\r\n|\r|\n)");
        storage.WriteString(m_section, m_entry, std::regex_replace(m_value, lineBreak, L"\x1E"));
    }
}

// Setting<WINDOWPLACEMENT> Processing

template <> void Setting<WINDOWPLACEMENT>::ReadPersistedProperty()
{
    if (GetPersistedSettingStorage().ReadBinary(m_section, m_entry, std::as_writable_bytes(std::span{ &m_value, 1 })))
    {
        // The user owns the main-window size; only adjust it for the display DPI.
        auto& rect = m_value.rcNormalPosition;
        rect.left = ScaleForScreenDpi(rect.left);
        rect.top = ScaleForScreenDpi(rect.top);
        rect.right = ScaleForScreenDpi(rect.right);
        rect.bottom = ScaleForScreenDpi(rect.bottom);
    }
}

template <> void Setting<WINDOWPLACEMENT>::WritePersistedProperty()
{
    // Scale rcNormalPosition from current DPI to 96 DPI for storage
    WINDOWPLACEMENT normalizedWp = m_value;
    auto& rect = normalizedWp.rcNormalPosition;
    rect.left = UnscaleForScreenDpi(rect.left);
    rect.top = UnscaleForScreenDpi(rect.top);
    rect.right = UnscaleForScreenDpi(rect.right);
    rect.bottom = UnscaleForScreenDpi(rect.bottom);
    GetPersistedSettingStorage().WriteBinary(m_section, m_entry,
        std::as_bytes(std::span{ &normalizedWp, 1 }));
}

// Setting<std::vector<std::wstring>> Processing

template <> void Setting<std::vector<std::wstring>>::ReadPersistedProperty()
{
    m_value = SplitString(GetPersistedSettingStorage().ReadString(m_section, m_entry), wds::chrPipe, false);
}

template <> void Setting<std::vector<std::wstring>>::WritePersistedProperty()
{
    GetPersistedSettingStorage().WriteString(m_section, m_entry, JoinString(m_value));
}

// Setting<std::vector<int>> Processing

template <> void Setting<std::vector<int>>::ReadPersistedProperty()
{
    m_value.clear();
    const bool widths = m_entry == L"ColumnWidths";
    const auto tokens = SplitString(GetPersistedSettingStorage().ReadString(m_section, m_entry), L',');
    m_value.reserve(tokens.size());
    for (const auto& token : tokens)
    {
        // Reject malformed lists so the control can restore its default layout.
        wchar_t* end = nullptr;
        errno = 0;
        const int value = wcstol(token.c_str(), &end, 10);
        if (end == token.c_str() || *end != L'\0' || errno == ERANGE)
        {
            m_value.clear();
            return;
        }

        // Only widths are persisted in 96 DPI units.
        m_value.push_back(widths ? ScaleForDpi(value) : value);
    }
}

template <> void Setting<std::vector<int>>::WritePersistedProperty()
{
    const bool widths = m_entry == L"ColumnWidths";
    std::wstring result;
    for (const int value : m_value)
    {
        if (!result.empty()) result += L',';
        result += std::to_wstring(widths ? UnscaleForDpi(value) : value);
    }

    GetPersistedSettingStorage().WriteString(m_section, m_entry, result);
}

// Setting<COLORREF> Processing

template <> void Setting<COLORREF>::ReadPersistedProperty()
{
    GetPersistedSettingStorage().ReadBinary(m_section, m_entry, std::as_writable_bytes(std::span{ &m_value, 1 }));
}

template <> void Setting<COLORREF>::WritePersistedProperty()
{
    GetPersistedSettingStorage().WriteBinary(m_section, m_entry, std::as_bytes(std::span{ &m_value, 1 }));
}

// Setting<double> Processing

template <> void Setting<double>::ReadPersistedProperty()
{
    const double def = m_value;
    GetPersistedSettingStorage().ReadBinary(m_section, m_entry, std::as_writable_bytes(std::span{ &m_value, 1 }));
    if (m_value != def && m_min != m_max) m_value = std::clamp(m_value, m_min, m_max);
}

template <> void Setting<double>::WritePersistedProperty()
{
    GetPersistedSettingStorage().WriteBinary(m_section, m_entry, std::as_bytes(std::span{ &m_value, 1 }));
}

// Setting<RECT> Processing

template <> void Setting<RECT>::ReadPersistedProperty()
{
    if (GetPersistedSettingStorage().ReadBinary(m_section, m_entry, std::as_writable_bytes(std::span{ &m_value, 1 })))
    {
        const RECT stored = m_value;
        m_value.left = ScaleForScreenDpi(stored.left);
        m_value.top = ScaleForScreenDpi(stored.top);
        m_value.right = m_value.left + ScaleForDpi(stored.right - stored.left);
        m_value.bottom = m_value.top + ScaleForDpi(stored.bottom - stored.top);
    }
}

template <> void Setting<RECT>::WritePersistedProperty()
{
    // Positions use screen DPI. Dialog dimensions also respect the configured text scale.
    RECT normalizedRect;
    normalizedRect.left = UnscaleForScreenDpi(m_value.left);
    normalizedRect.top = UnscaleForScreenDpi(m_value.top);
    normalizedRect.right = normalizedRect.left + UnscaleForDpi(m_value.right - m_value.left);
    normalizedRect.bottom = normalizedRect.top + UnscaleForDpi(m_value.bottom - m_value.top);
    GetPersistedSettingStorage().WriteBinary(m_section, m_entry,
        std::as_bytes(std::span{ &normalizedRect, 1 }));
}
