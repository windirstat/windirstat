// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "StorageSource.h"
#include "RemoteStorage.h"
#include <wincred.h>

#ifdef NDEBUG
#pragma optimize("s", on)
#endif

_Use_decl_annotations_
void RemoteCheck(const bool success, const DWORD error)
{
    if (!success) throw RemoteFailure{ TranslateError(error),
        error == ERROR_WINHTTP_TIMEOUT || error == ERROR_WINHTTP_CONNECTION_ERROR };
}

std::string RemoteUtf8(const std::wstring_view value)
{
    if (value.empty()) return {};
    const int length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length,
        nullptr, 0, nullptr, nullptr);
    RemoteCheck(size > 0);
    std::string result;
    result.resize_and_overwrite(size, [&](char* buffer, size_t) noexcept
    {
        return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, buffer, size, nullptr, nullptr);
    });
    RemoteCheck(!result.empty());
    return result;
}

std::wstring RemoteWide(const std::string_view value)
{
    if (value.empty()) return {};
    auto result = Localization::ConvertToWideString(value);
    RemoteCheck(!result.empty());
    return result;
}

std::string RemoteEncode(const std::wstring_view value)
{
    constexpr char hex[] = "0123456789ABCDEF";
    const auto bytes = RemoteUtf8(value);
    std::string result;
    result.reserve(bytes.size());
    for (const unsigned char c : bytes)
    {
        const bool unreserved = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) result += c;
        else result.append({ '%', hex[c >> 4], hex[c & 0x0F] });
    }
    return result;
}

std::wstring RemoteDecode(const std::wstring_view value)
{
    const auto hex = [](const char c) -> int
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    // An escape consumes three bytes and emits one, so the write cursor never overtakes the read cursor.
    std::string bytes = RemoteUtf8(value);
    size_t written = 0;
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        if (bytes[i] != '%') { bytes[written++] = bytes[i]; continue; }
        RemoteCheck(i + 2 < bytes.size());
        const int high = hex(bytes[i + 1]), low = hex(bytes[i + 2]);
        RemoteCheck(high >= 0 && low >= 0);
        bytes[written++] = static_cast<char>((high << 4) | low);
        i += 2;
    }
    return RemoteWide({ bytes.data(), written });
}

URL_COMPONENTS RemoteEndpoint(const std::wstring& endpoint, const bool allowPath)
{
    // Request slices of the caller's endpoint buffer.
    URL_COMPONENTS url{ .dwStructSize = sizeof(URL_COMPONENTS) };
    url.dwHostNameLength = url.dwUrlPathLength = url.dwExtraInfoLength =
        url.dwUserNameLength = url.dwPasswordLength = static_cast<DWORD>(-1);
    RemoteCheck(WinHttpCrackUrl(endpoint.c_str(), 0, 0, &url) && url.dwHostNameLength != 0 &&
        (url.nScheme == INTERNET_SCHEME_HTTPS || url.nScheme == INTERNET_SCHEME_HTTP) &&
        url.dwUserNameLength == 0 && url.dwPasswordLength == 0 && url.dwExtraInfoLength == 0 &&
        (allowPath || url.dwUrlPathLength == 0 || std::wstring_view(url.lpszUrlPath, url.dwUrlPathLength) == L"/"));
    return url;
}

std::wstring StorageSource::EscapeName(const std::wstring_view value, const bool keepSlash)
{
    // Keep Unicode readable while escaping characters with path, report, or display semantics.
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    constexpr std::wstring_view reserved = L"%\\|?&#\"";
    std::wstring result;
    result.reserve(value.size());
    for (const wchar_t c : value)
    {
        if (c <= 32 || c == 127 || reserved.contains(c) || (c == L'/' && !keepSlash))
        {
            result.append({ L'%', hex[c >> 4], hex[c & 0x0F] });
        }
        else result += c;
    }
    return result;
}

std::wstring StorageSource::DisplayName(const std::wstring_view value)
{
    try
    {
        std::wstring result = RemoteDecode(value);
        for (auto& c : result) if (c < 32 || c == 127) c = L'\uFFFD';
        return result;
    }
    catch (const RemoteFailure&) { return std::wstring(value); }
}

std::wstring RemoteTarget::ToString() const
{
    if (protocol == RemoteProtocol::WebDav) return endpoint + L"/" + StorageSource::EscapeName(prefix, true);
    std::wstring result = (protocol == RemoteProtocol::Azure ? L"azure://" + account + L"/" : L"s3://") +
        bucket + L"/" + StorageSource::EscapeName(prefix, true);
    wchar_t separator = L'?';
    for (const auto [name, value] : { std::pair{L"region", std::wstring_view(region)}, {L"endpoint", endpoint} })
    {
        if (value.empty()) continue;
        result += std::exchange(separator, L'&');
        result.append(name).append(L"=").append_range(RemoteEncode(value));
    }
    return result;
}

bool RemoteTarget::SameConnection(const RemoteTarget& other) const
{
    return protocol == other.protocol && bucket == other.bucket && account == other.account &&
        region == other.region && endpoint == other.endpoint;
}

std::optional<RemoteTarget> StorageSource::Parse(const std::wstring_view path)
{
    if (!IsPath(path)) return {};
    try
    {
        RemoteTarget target;
        if (path.starts_with(L"http://") || path.starts_with(L"https://"))
        {
            // Keep server names canonical while preserving case and escaped characters in resource paths.
            const std::wstring address(path);
            const auto url = RemoteEndpoint(address, true);
            const auto offset = url.dwUrlPathLength ?
                static_cast<size_t>(url.lpszUrlPath - address.data()) : path.size();
            target.protocol = RemoteProtocol::WebDav;
            const bool secure = url.nScheme == INTERNET_SCHEME_HTTPS;
            target.endpoint = secure ? L"https://" : L"http://";
            target.endpoint += MakeLower(std::wstring(url.lpszHostName, url.dwHostNameLength));
            if (url.nPort != (secure ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT))
                target.endpoint += L":" + std::to_wstring(url.nPort);
            target.prefix = url.dwUrlPathLength ? RemoteDecode(std::wstring_view(url.lpszUrlPath + 1,
                url.dwUrlPathLength - 1)) : std::wstring{};
            if (std::ranges::any_of(target.prefix,
            [](wchar_t c) { return c < 32 || c == 127 || c == L'\\'; })) return {};
            for (const auto part : std::views::split(target.prefix, L'/'))
            {
                const std::wstring_view component(part);
                if (component == L"." || component == L"..") return {};
            }

            // An encoded slash is not a directory boundary in a WebDAV resource name.
            if (path.find(L"%2f", offset) != path.npos || path.find(L"%2F", offset) != path.npos) return {};
            return target;
        }
        const auto isLowerOrDigit = [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'); };
        const bool azure = path.starts_with(L"azure://");
        const auto scheme = azure ? std::wstring_view(L"azure://") : std::wstring_view(L"s3://");
        if (azure) target.protocol = RemoteProtocol::Azure;
        const auto [location, options] = SplitOptions(path);
        if (options.empty()) return {};
        auto address = location.substr(scheme.size());
        if (azure)
        {
            const auto slash = address.find(L'/');
            if (slash == address.npos) return {};
            target.account = address.substr(0, slash);
            if (target.account.size() < 3 || target.account.size() > 24 ||
                !std::ranges::all_of(target.account, isLowerOrDigit)) return {};
            address.remove_prefix(slash + 1);
        }
        const size_t slash = address.find(L'/');
        target.bucket = address.substr(0, slash);
        const bool reserved = azure && (target.bucket == L"$root" || target.bucket == L"$web");
        if (!reserved && (target.bucket.empty() || target.bucket.size() > (azure ? 63u : 255u) ||
            !std::ranges::all_of(target.bucket,
            [&](wchar_t c) { return isLowerOrDigit(c) || c == L'-' || (!azure && c == L'.'); }))) return {};
        if (slash != address.npos) target.prefix = RemoteDecode(address.substr(slash + 1));
        // S3 counts UTF-8 bytes. Azure checks the wide name length.
        const size_t prefixLength = azure ? target.prefix.size() : RemoteUtf8(target.prefix).size();
        if (prefixLength > 1024) return {};
        for (const auto& part : std::views::split(options.substr(1), L'&'))
        {
            const std::wstring_view field(part);
            const auto equal = field.find(L'=');
            if (equal == field.npos) return {};
            const auto name = field.substr(0, equal);
            auto* value = name == L"endpoint" ? &target.endpoint :
                !azure && name == L"region" ? &target.region : nullptr;
            if (value == nullptr || !value->empty()) return {};
            *value = RemoteDecode(field.substr(equal + 1));
            if (value->empty() || std::ranges::any_of(*value, [](wchar_t c) { return c < 32 || c == 127; })) return {};
        }
        if (target.endpoint.empty() || (!azure && target.region.empty())) return {};
        RemoteEndpoint(target.endpoint, azure);
        if (!std::ranges::all_of(target.region, [&](wchar_t c) { return isLowerOrDigit(c) || c == L'-'; })) return {};
        return target;
    }
    catch (const RemoteFailure&) { return {}; }
}

std::optional<RemoteTarget> StorageSource::Parse(const RemoteTarget& target)
{
    // Treat incomplete Unicode input as invalid settings.
    try { return Parse(target.ToString()); }
    catch (const RemoteFailure&) { return {}; }
}

std::wstring StorageSource::ItemPath(const CItem* item)
{
    const CItem* root = item->GetEnumRoot();
    const auto [address, options] = SplitOptions(root->GetNameView());
    std::wstring result(address);
    std::vector<const CItem*> parts;
    for (; item != root; item = item->GetParent()) parts.push_back(item);
    for (const auto* part : parts | std::views::reverse)
    {
        result += part->GetNameView();
        // Each stored component is already escaped. Only directory boundaries need a literal slash.
        if (part->IsTypeOrFlag(IT_DIRECTORY)) result += L'/';
    }
    result.append(options);
    return result;
}

static std::mutex remoteCredentialsMutex;
static std::unordered_map<std::wstring, RemoteCredentials> remoteCredentials;

static std::wstring RemoteCredentialName(RemoteTarget target)
{
    // WebDAV credentials cover a collection. Object stores share them across a bucket or container.
    if (target.protocol != RemoteProtocol::WebDav) target.prefix.clear();
    target.EndCollection();
    return L"WinDirStat/" + target.ToString();
}

RemoteCredentials StorageSource::GetCredentials(const RemoteTarget& target)
{
    // Credentials are scoped to a connection and never form part of an item URI.
    const auto name = RemoteCredentialName(target);
    std::lock_guard guard(remoteCredentialsMutex);
    if (const auto found = remoteCredentials.find(name); found != remoteCredentials.end()) return found->second;
    SmartPointer credential(CredFree, PCREDENTIALW{});
    if (!CredRead(name.c_str(), CRED_TYPE_GENERIC, 0, &credential)) return {};
    RemoteCredentials result{ credential->UserName ? credential->UserName : L"" };
    try
    {
        result.secret = RemoteWide({ reinterpret_cast<const char*>(credential->CredentialBlob),
            credential->CredentialBlobSize });
    }
    catch (const RemoteFailure&) { return {}; }
    if (target.protocol == RemoteProtocol::S3)
    {
        // Separate the optional S3 session token from the secret key within the stored credential.
        if (const auto separator = result.secret.find(L'\n'); separator != result.secret.npos)
        {
            result.token = result.secret.substr(separator + 1);
            result.secret.resize(separator);
        }
    }
    return result;
}

DWORD StorageSource::SetCredentials(const RemoteTarget& target, const RemoteCredentials& credentials,
    const bool remember)
{
    // Persist only when requested; other credentials remain within this process.
    auto name = RemoteCredentialName(target);
    if (remember)
    {
        // UTF-8 keeps long session tokens within the credential blob limit.
        std::string secret;
        try
        {
            if (target.protocol == RemoteProtocol::S3 && !credentials.token.empty())
                secret = RemoteUtf8(credentials.secret + L"\n" + credentials.token);
            else secret = RemoteUtf8(credentials.secret);
        }
        catch (const RemoteFailure&) { return ERROR_NO_UNICODE_TRANSLATION; }
        CREDENTIAL credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = name.data();
        credential.UserName = const_cast<wchar_t*>(credentials.user.c_str());
        credential.CredentialBlob = reinterpret_cast<BYTE*>(secret.data());
        credential.CredentialBlobSize = static_cast<DWORD>(secret.size());
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        if (!CredWrite(&credential, 0)) return GetLastError();
    }
    std::lock_guard guard(remoteCredentialsMutex);
    remoteCredentials.insert_or_assign(std::move(name), credentials);
    return ERROR_SUCCESS;
}

void StorageSource::ForgetCredentials(const RemoteTarget& target, const std::span<const std::wstring> retained)
{
    // Connections sharing a credential scope keep it until the last one is removed.
    const auto name = RemoteCredentialName(target);
    for (const auto& path : retained)
        if (auto other = Parse(path); other && RemoteCredentialName(std::move(*other)) == name) return;
    CredDelete(name.c_str(), CRED_TYPE_GENERIC, 0);
    std::lock_guard guard(remoteCredentialsMutex);
    remoteCredentials.erase(name);
}

StorageSource::~StorageSource()
{
    SecureZeroMemory(credentials.secret.data(), credentials.secret.size() * sizeof(wchar_t));
    SecureZeroMemory(credentials.token.data(), credentials.token.size() * sizeof(wchar_t));
}

std::shared_ptr<StorageSource> StorageSource::Open(const std::wstring_view path)
{
    // Each scan or cleanup owns its credentials and transport for the duration of the operation.
    auto target = Parse(path);
    if (!target) return {};
    auto source = std::make_shared<StorageSource>();
    source->target = std::move(*target);
    source->credentials = GetCredentials(source->target);
    const bool objectStorage = source->target.protocol != RemoteProtocol::WebDav;
    source->capabilities = { .flatListing = objectStorage, .batchDelete = objectStorage };
    source->transport = OpenRemoteTransport();
    return source;
}
