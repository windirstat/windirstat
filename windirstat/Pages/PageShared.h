// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

// -----------------------------------------------------------------------------
// CSettingsPage - Base class for staged, validated settings pages
// -----------------------------------------------------------------------------
class CSettingsPage : public MessageTarget<CSettingsPage, CDialog>
{
public:
    struct ValidationError { HWND control; std::wstring message; };
    static std::span<const RouteEntry> Routes();

protected:
    template<std::ranges::range Bindings, typename... Owner>
    void LoadBinds(const Bindings& bindings, Owner&... owner)
    {
        for (const auto& target : bindings)
        {
            const auto& setting = ResolveBind(target, owner...);
            const auto& binding = setting.Bind();
            const auto& value = setting.Obj();
            using T = std::remove_cvref_t<decltype(value)>;
            static_assert(std::same_as<T, bool> || std::same_as<T, std::wstring> || std::same_as<T, int>);
            if constexpr (std::same_as<T, bool>) SetChecked(binding.controlId, value);
            else if constexpr (std::same_as<T, std::wstring>) SetText(binding.controlId, value);
            else if (binding.selectionOffset) SetComboSelection(binding.controlId, value - *binding.selectionOffset);
            else SetText(binding.controlId, value);
        }
    }

    template<typename Target, size_t Count, typename... Owner>
    auto ReadBinds(const std::array<Target, Count>& settings, Owner&... owner) const
    {
        auto drafts = std::apply([&](const auto&... setting)
        {
            return std::array{ SettingEdit{ ResolveBind(setting, owner...) }... };
        }, settings);
        using Result = std::expected<decltype(drafts), ValidationError>;
        for (auto& [setting, value] : drafts)
        {
            const auto& binding = setting.Bind();
            assert(binding.controlId != 0);
            using T = std::remove_cvref_t<decltype(value)>;
            static_assert(std::same_as<T, bool> || std::same_as<T, std::wstring> || std::same_as<T, int>);
            if constexpr (std::same_as<T, bool>) value = IsChecked(binding.controlId);
            else if constexpr (std::same_as<T, std::wstring>) value = GetText(binding.controlId);
            else
            {
                // Stored values may start above zero even though combo indices start at zero.
                const int offset = binding.selectionOffset.value_or(0);
                auto error = binding.selectionOffset
                    ? ReadSelection(binding.controlId, value, setting.Min() - offset, setting.Max() - offset)
                    : ReadInteger(binding.controlId, value, setting.Min(), setting.Max());
                if (error) return Result{ std::unexpected(std::move(*error)) };
                value += offset;
            }
        }
        return Result{ std::move(drafts) };
    }

    template<std::ranges::range Bindings>
    void StageBinds(const Bindings& bindings)
    {
        for (const auto& [setting, value] : bindings) Stage(setting, value);
    }

    template<std::ranges::range Bindings, typename T>
    static bool BindsChanged(const Bindings& bindings, std::initializer_list<Setting<T>*> settings)
    {
        return std::ranges::any_of(bindings, [&](const auto& binding)
        {
            return std::ranges::contains(settings, &binding.setting) && binding.Changed();
        });
    }

    explicit CSettingsPage(const UINT templateId) : MessageTarget(templateId) {}

    bool IsInitialized() const { return m_initialized; }
    void SetModified();
    std::optional<ValidationError> ReadInteger(UINT control, int& value, int minimum, int maximum) const;
    std::optional<ValidationError> ReadSelection(UINT control, int& value, int minimum, int maximum) const;
    std::optional<ValidationError> ValidateRegex(UINT control, const std::wstring& pattern) const;

    template<typename T>
    void Stage(Setting<T>& setting, T value)
    {
        Stage([&setting, value = std::move(value)] mutable { setting.Obj() = std::move(value); });
    }
    void Stage(std::move_only_function<void()> commit) { m_pending.push_back(std::move(commit)); }
    void StageEffect(std::move_only_function<void()> effect) { m_effects.push_back(std::move(effect)); }
    virtual std::optional<ValidationError> PrepareSettings() = 0;
    virtual void BeforeApply() {}
    virtual void InitializePage() = 0;
    virtual void AdjustControls();
    virtual void RefreshControls() {}

    void OnSettingChanged() { SetModified(); }

private:
    friend class CSettingsSheet;
    void InitializeLayout() final;
    bool OnInitDialog() final;
    void OnOK() final {} // The sheet owns confirmation and cancellation.
    void OnCancel() final {}
    bool OnEraseBkgnd(CDC* pDC);
    std::optional<ValidationError> PrepareApply();
    void CommitApply();
    void AfterApply();

    bool m_initialized = false;
    std::vector<std::move_only_function<void()>> m_pending;
    std::vector<std::move_only_function<void()>> m_effects;
};

inline std::span<const RouteEntry> CSettingsPage::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}

class CSettingsSheet final : public MessageTarget<CSettingsSheet, CDialog>
{
public:
    static bool ShowSettings(int initialPage = -1, bool refreshOnFilteringChange = true);
    static std::span<const RouteEntry> Routes();

    void RequestRescan() { m_rescan = true; }
    void SetRestartRequired(const int darkMode, const int language)
    {
        m_restartRequest = darkMode != m_initialDarkMode || language != m_initialLanguage;
    }

private:
    CSettingsSheet(int initialPage, bool refreshOnFilteringChange);
    bool OnInitDialog() override;
    bool PreprocessMessage(MSG* pMsg) override;
    void OnOK() override { ApplyPages(IDOK); }
    void OnCancel() override { if (!m_applying) CDialog::OnCancel(); }
    bool OnEraseBkgnd(CDC* pDC) const;
    LRESULT OnRequestedPageChanged(WPARAM wParam, LPARAM lParam);

    bool EnsurePageCreated(int index);
    bool SelectPage(int active);
    void ApplyPages(UINT command);

    struct Page
    {
        std::wstring_view title;
        std::move_only_function<std::unique_ptr<CSettingsPage>()> create;
        std::unique_ptr<CSettingsPage> dialog;
    };
    static constexpr int PageCount = 9;
    std::array<Page, PageCount> m_pages;
    CTabControl m_tab;
    CRect m_pageRect;
    const int m_initialPage;
    int m_currentPage = -1;
    const int m_initialDarkMode = COptions::DarkMode;
    const int m_initialLanguage = COptions::LanguageId;
    bool m_applying = false;
    bool m_rescan = false;
    bool m_restartApplication = false;
    bool m_restartRequest = false;
    bool m_alreadyAsked = false;
};
