#include "core/client_security.hpp"

#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

namespace nismara::core::security {

namespace {

constexpr const char* kDpapiPrefix = "NSMDPAPI1:";
constexpr const char* kDpapiEntropy = "NismaraTracker::TokenVault::v1";

std::wstring Utf8ToWideLocal(const std::string& str) {
    if (str.empty()) {
        return {};
    }
    const int size_needed = MultiByteToWideChar(
        CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    if (size_needed <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(size_needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, str.data(), static_cast<int>(str.size()), result.data(), size_needed);
    return result;
}

std::string BytesToHexLower(const uint8_t* data, size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = kHex[(data[i] >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[data[i] & 0x0F];
    }
    return out;
}

std::string Base64Encode(const uint8_t* data, DWORD len) {
    if (!data || len == 0) {
        return {};
    }
    DWORD chars_needed = 0;
    if (!CryptBinaryToStringA(
            data, len, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &chars_needed) ||
        chars_needed == 0) {
        return {};
    }
    std::string out(chars_needed, '\0');
    if (!CryptBinaryToStringA(
            data, len, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data(), &chars_needed)) {
        return {};
    }
    while (!out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

bool Base64Decode(const std::string& b64, std::vector<uint8_t>& out) {
    out.clear();
    if (b64.empty()) {
        return false;
    }
    DWORD bytes_needed = 0;
    if (!CryptStringToBinaryA(
            b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, nullptr, &bytes_needed, nullptr, nullptr) ||
        bytes_needed == 0) {
        return false;
    }
    out.resize(bytes_needed);
    if (!CryptStringToBinaryA(
            b64.c_str(), static_cast<DWORD>(b64.size()), CRYPT_STRING_BASE64, out.data(), &bytes_needed, nullptr, nullptr)) {
        out.clear();
        return false;
    }
    out.resize(bytes_needed);
    return true;
}

bool ComputeSha256Raw(const uint8_t* data, size_t len, std::array<uint8_t, 32>& out_hash) {
    BCRYPT_ALG_HANDLE h_alg = nullptr;
    BCRYPT_HASH_HANDLE h_hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&h_alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        return false;
    }

    DWORD hash_obj_size = 0;
    DWORD cb_data = 0;
    if (!BCRYPT_SUCCESS(BCryptGetProperty(
            h_alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hash_obj_size), sizeof(DWORD), &cb_data, 0))) {
        BCryptCloseAlgorithmProvider(h_alg, 0);
        return false;
    }

    std::vector<uint8_t> hash_obj(hash_obj_size, 0);
    bool ok = BCRYPT_SUCCESS(BCryptCreateHash(
        h_alg, &h_hash, hash_obj.data(), hash_obj_size, nullptr, 0, 0));
    if (ok && len > 0 && data != nullptr) {
        ok = BCRYPT_SUCCESS(BCryptHashData(h_hash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0));
    }
    if (ok) {
        ok = BCRYPT_SUCCESS(BCryptFinishHash(h_hash, out_hash.data(), static_cast<ULONG>(out_hash.size()), 0));
    }

    if (h_hash) {
        BCryptDestroyHash(h_hash);
    }
    BCryptCloseAlgorithmProvider(h_alg, 0);
    return ok;
}

bool ComputeHmacSha256Raw(
    const uint8_t* key,
    size_t key_len,
    const uint8_t* msg,
    size_t msg_len,
    std::array<uint8_t, 32>& out_mac) {
    BCRYPT_ALG_HANDLE h_alg = nullptr;
    BCRYPT_HASH_HANDLE h_hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &h_alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG))) {
        return false;
    }

    DWORD hash_obj_size = 0;
    DWORD cb_data = 0;
    if (!BCRYPT_SUCCESS(BCryptGetProperty(
            h_alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hash_obj_size), sizeof(DWORD), &cb_data, 0))) {
        BCryptCloseAlgorithmProvider(h_alg, 0);
        return false;
    }

    std::vector<uint8_t> hash_obj(hash_obj_size, 0);
    bool ok = BCRYPT_SUCCESS(BCryptCreateHash(
        h_alg, &h_hash, hash_obj.data(), hash_obj_size, const_cast<PUCHAR>(key), static_cast<ULONG>(key_len), 0));
    if (ok && msg_len > 0 && msg != nullptr) {
        ok = BCRYPT_SUCCESS(BCryptHashData(h_hash, const_cast<PUCHAR>(msg), static_cast<ULONG>(msg_len), 0));
    }
    if (ok) {
        ok = BCRYPT_SUCCESS(BCryptFinishHash(h_hash, out_mac.data(), static_cast<ULONG>(out_mac.size()), 0));
    }

    if (h_hash) {
        BCryptDestroyHash(h_hash);
    }
    BCryptCloseAlgorithmProvider(h_alg, 0);
    return ok;
}

std::string GenerateNonceHex(size_t num_bytes = 16) {
    std::vector<uint8_t> buf(num_bytes, 0);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(
            nullptr, buf.data(), static_cast<ULONG>(buf.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        // Emergency deterministic-free fallback mixing QPC + GetTickCount64
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        const uint64_t t = GetTickCount64() ^ static_cast<uint64_t>(qpc.QuadPart);
        for (size_t i = 0; i < num_bytes; ++i) {
            buf[i] = static_cast<uint8_t>((t >> ((i % 8) * 8)) ^ (i * 73));
        }
    }
    return BytesToHexLower(buf.data(), buf.size());
}

void UnmaskHmacKey(std::array<uint8_t, 32>& out_key) {
    static constexpr std::array<uint8_t, 32> kObfKey = {
        0x13, 0xd1, 0x5b, 0xed, 0x8a, 0x26, 0x48, 0x02,
        0x90, 0x00, 0x90, 0xbb, 0x13, 0xd0, 0x8d, 0x63,
        0xf5, 0x2e, 0xb2, 0x4b, 0x9e, 0x16, 0xfa, 0x6a,
        0x67, 0xab, 0xc5, 0xef, 0x31, 0x30, 0xf7, 0x2b
    };
    for (size_t i = 0; i < kObfKey.size(); ++i) {
        const uint8_t mask = static_cast<uint8_t>(0x5A ^ ((i * 19 + 7) & 0xFF));
        out_key[i] = static_cast<uint8_t>(kObfKey[i] ^ mask);
    }
}

std::string SanitizeHeaderValue(const std::string& raw, size_t max_len = 64) {
    std::string out;
    out.reserve(std::min(raw.size(), max_len));
    for (unsigned char c : raw) {
        if (c >= 0x20 && c <= 0x7E) {
            out.push_back(static_cast<char>(c));
            if (out.size() >= max_len) {
                break;
            }
        }
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string WideToUtf8Local(const std::wstring& wstr) {
    if (wstr.empty()) return {};
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wstr.data(), static_cast<int>(wstr.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string ReadWindowsMachineGuid() {
    HKEY h_key = nullptr;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Cryptography",
            0,
            KEY_READ | KEY_WOW64_64KEY,
            &h_key) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[256] = {0};
    DWORD buf_bytes = sizeof(buf);
    DWORD type = 0;
    std::string result;
    if (RegQueryValueExW(
            h_key,
            L"MachineGuid",
            nullptr,
            &type,
            reinterpret_cast<LPBYTE>(buf),
            &buf_bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        result = WideToUtf8Local(std::wstring(buf));
    }
    RegCloseKey(h_key);
    result = SanitizeHeaderValue(result, 128);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return result;
}

} // namespace

std::string GetDeviceName() {
    static const std::string cached = []() {
        wchar_t buf[MAX_COMPUTERNAME_LENGTH + 64] = {0};
        DWORD len = static_cast<DWORD>(std::size(buf));
        std::string name;
        if (GetComputerNameExW(ComputerNameDnsHostname, buf, &len) && len > 0) {
            name = SanitizeHeaderValue(WideToUtf8Local(std::wstring(buf, len)), 64);
        }
        if (name.empty()) {
            wchar_t env_buf[128] = {0};
            if (GetEnvironmentVariableW(L"COMPUTERNAME", env_buf, 128) > 0) {
                name = SanitizeHeaderValue(WideToUtf8Local(std::wstring(env_buf)), 64);
            }
        }
        return name.empty() ? std::string("Windows-PC") : name;
    }();
    return cached;
}

std::string GetDeviceIdHash() {
    static const std::string cached = []() {
        std::string seed = ReadWindowsMachineGuid();
        if (seed.empty()) {
            seed = GetDeviceName();
            std::transform(seed.begin(), seed.end(), seed.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
        }
        const std::string material = seed + ":nismara-device:v1";
        std::array<uint8_t, 32> digest{};
        ComputeSha256Raw(
            reinterpret_cast<const uint8_t*>(material.data()),
            material.size(),
            digest);
        const std::string full_hex = BytesToHexLower(digest.data(), digest.size());
        return full_hex.substr(0, 24);
    }();
    return cached;
}

std::string GetCompiledApiBaseUrl() {
#ifdef NISMARA_DEV_API_URL
    return std::string(NISMARA_DEV_API_URL);
#else
    static constexpr std::array<uint8_t, 32> kObfUrl = {
        0xc0, 0xff, 0x92, 0xb1, 0xaf, 0x05, 0x35, 0x5a,
        0x33, 0xdc, 0xe3, 0x99, 0xa5, 0x49, 0x6b, 0x72,
        0x16, 0x75, 0xd8, 0xf8, 0x9f, 0xa2, 0x4b, 0x77,
        0x01, 0x6d, 0x29, 0xdc, 0xf6, 0xd9, 0xbb, 0x49
    };
    std::string decoded(kObfUrl.size(), '\0');
    for (size_t i = 0; i < kObfUrl.size(); ++i) {
        const uint8_t mask = static_cast<uint8_t>(0xA3 ^ ((i * 29 + 11) & 0xFF));
        decoded[i] = static_cast<char>(kObfUrl[i] ^ mask);
    }
    return decoded;
#endif
}

std::string MaskTokenPreview(const std::string& token) {
    if (token.empty()) {
        return {};
    }
    if (token.size() <= 8) {
        return "NSM-••••••••";
    }
    return token.substr(0, 8) + "••••••••••••";
}

bool ProtectTokenDPAPI(const std::string& plaintext_token, std::string& out_sealed) {
    out_sealed.clear();
    if (plaintext_token.empty()) {
        return true;
    }

    DATA_BLOB in_blob{};
    in_blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext_token.data()));
    in_blob.cbData = static_cast<DWORD>(plaintext_token.size());

    DATA_BLOB entropy_blob{};
    entropy_blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kDpapiEntropy));
    entropy_blob.cbData = static_cast<DWORD>(std::strlen(kDpapiEntropy));

    DATA_BLOB out_blob{};
    if (!CryptProtectData(
            &in_blob,
            L"NismaraDriverSession",
            &entropy_blob,
            nullptr,
            nullptr,
            CRYPTPROTECT_UI_FORBIDDEN,
            &out_blob)) {
        return false;
    }

    const std::string b64 = Base64Encode(out_blob.pbData, out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);

    if (b64.empty()) {
        return false;
    }

    out_sealed = std::string(kDpapiPrefix) + b64;
    return true;
}

bool UnprotectTokenDPAPI(const std::string& sealed, std::string& out_plaintext_token) {
    out_plaintext_token.clear();
    const size_t prefix_len = std::strlen(kDpapiPrefix);
    if (sealed.size() <= prefix_len || sealed.compare(0, prefix_len, kDpapiPrefix) != 0) {
        return false;
    }

    std::vector<uint8_t> encrypted;
    if (!Base64Decode(sealed.substr(prefix_len), encrypted) || encrypted.empty()) {
        return false;
    }

    DATA_BLOB in_blob{};
    in_blob.pbData = encrypted.data();
    in_blob.cbData = static_cast<DWORD>(encrypted.size());

    DATA_BLOB entropy_blob{};
    entropy_blob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kDpapiEntropy));
    entropy_blob.cbData = static_cast<DWORD>(std::strlen(kDpapiEntropy));

    DATA_BLOB out_blob{};
    if (!CryptUnprotectData(
            &in_blob,
            nullptr,
            &entropy_blob,
            nullptr,
            nullptr,
            CRYPTPROTECT_UI_FORBIDDEN,
            &out_blob)) {
        return false;
    }

    out_plaintext_token.assign(reinterpret_cast<const char*>(out_blob.pbData), out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return !out_plaintext_token.empty();
}

std::wstring BuildSignedHeadersW(
    const std::string& method,
    const std::string& endpoint_path,
    const std::string& body,
    const std::string& token,
    const std::string& plugin_version,
    const std::vector<std::pair<std::string, std::string>>& extra_headers,
    const std::string& active_game) {
    std::string canonical_path = endpoint_path;
    const auto qpos = canonical_path.find('?');
    if (qpos != std::string::npos) {
        canonical_path = canonical_path.substr(0, qpos);
    }

    const auto now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    const std::string ts_str = std::to_string(now_sec);
    const std::string nonce = GenerateNonceHex(16);

    std::array<uint8_t, 32> body_hash{};
    ComputeSha256Raw(
        reinterpret_cast<const uint8_t*>(body.data()),
        body.size(),
        body_hash);
    const std::string body_sha_hex = BytesToHexLower(body_hash.data(), body_hash.size());

    std::string canonical = method + "\n" + canonical_path + "\n" + ts_str + "\n" + nonce + "\n" + body_sha_hex + "\n" + token;

    std::array<uint8_t, 32> key{};
    UnmaskHmacKey(key);
    std::array<uint8_t, 32> sig{};
    ComputeHmacSha256Raw(
        key.data(),
        key.size(),
        reinterpret_cast<const uint8_t*>(canonical.data()),
        canonical.size(),
        sig);
    SecureZeroMemory(key.data(), key.size());
    SecureZeroMemory(canonical.data(), canonical.size());

    const std::string sig_hex = BytesToHexLower(sig.data(), sig.size());
    const std::string client_tag = "nismara-plugin/" + plugin_version;
    const std::string clean_game = SanitizeHeaderValue(active_game, 64);

    std::wstring headers = L"Content-Type: application/json\r\n";
    headers += L"Authorization: Bearer " + Utf8ToWideLocal(token) + L"\r\n";
    headers += L"X-Plugin-Version: " + Utf8ToWideLocal(plugin_version) + L"\r\n";
    headers += L"X-Nismara-Client: " + Utf8ToWideLocal(client_tag) + L"\r\n";
    headers += L"X-Nismara-Device-Id: " + Utf8ToWideLocal(GetDeviceIdHash()) + L"\r\n";
    headers += L"X-Nismara-Device-Name: " + Utf8ToWideLocal(GetDeviceName()) + L"\r\n";
    headers += L"X-Nismara-Device-Os: Windows\r\n";
    if (!clean_game.empty()) {
        headers += L"X-Nismara-Game: " + Utf8ToWideLocal(clean_game) + L"\r\n";
    }
    headers += L"X-Nismara-Timestamp: " + Utf8ToWideLocal(ts_str) + L"\r\n";
    headers += L"X-Nismara-Nonce: " + Utf8ToWideLocal(nonce) + L"\r\n";
    headers += L"X-Nismara-Signature: " + Utf8ToWideLocal(sig_hex) + L"\r\n";

    for (const auto& [k, v] : extra_headers) {
        if (!k.empty() && !v.empty()) {
            headers += Utf8ToWideLocal(k) + L": " + Utf8ToWideLocal(v) + L"\r\n";
        }
    }

    return headers;
}

namespace {

constexpr const char* kJobVaultPrefix = "NSMJOB1:";
constexpr const char* kJobVaultDomain = "nismara:job-vault:v1|";
constexpr const char* kJobVaultMacPrefix = "NSMJOB1|";

bool DeriveJobVaultKey(const std::string& driver_token, std::array<uint8_t, 32>& out_key) {
    std::array<uint8_t, 32> base_key{};
    UnmaskHmacKey(base_key);
    const std::string domain_msg = std::string(kJobVaultDomain) + driver_token;
    const bool ok = ComputeHmacSha256Raw(
        base_key.data(),
        base_key.size(),
        reinterpret_cast<const uint8_t*>(domain_msg.data()),
        domain_msg.size(),
        out_key);
    SecureZeroMemory(base_key.data(), base_key.size());
    return ok;
}

void ApplySha256CtrXor(
    const std::array<uint8_t, 32>& vault_key,
    const uint8_t nonce[16],
    const uint8_t* input,
    size_t len,
    uint8_t* output) {
    std::array<uint8_t, 52> ctr_buf{};
    std::memcpy(ctr_buf.data(), vault_key.data(), 32);
    std::memcpy(ctr_buf.data() + 32, nonce, 16);

    uint32_t counter = 0;
    size_t offset = 0;
    while (offset < len) {
        ctr_buf[48] = static_cast<uint8_t>((counter >> 24) & 0xFF);
        ctr_buf[49] = static_cast<uint8_t>((counter >> 16) & 0xFF);
        ctr_buf[50] = static_cast<uint8_t>((counter >> 8) & 0xFF);
        ctr_buf[51] = static_cast<uint8_t>(counter & 0xFF);

        std::array<uint8_t, 32> keystream{};
        ComputeSha256Raw(ctr_buf.data(), ctr_buf.size(), keystream);

        const size_t chunk = std::min<size_t>(32, len - offset);
        for (size_t i = 0; i < chunk; ++i) {
            output[offset + i] = static_cast<uint8_t>(input[offset + i] ^ keystream[i]);
        }
        offset += chunk;
        ++counter;
    }
    SecureZeroMemory(ctr_buf.data(), ctr_buf.size());
}

} // namespace

std::string ComputeSha256Hex(const std::string& input) {
    std::array<uint8_t, 32> digest{};
    ComputeSha256Raw(
        reinterpret_cast<const uint8_t*>(input.data()),
        input.size(),
        digest);
    return BytesToHexLower(digest.data(), digest.size());
}

std::string ComputeClientHmacHex(const std::string& message) {
    std::array<uint8_t, 32> key{};
    UnmaskHmacKey(key);
    std::array<uint8_t, 32> mac{};
    ComputeHmacSha256Raw(
        key.data(),
        key.size(),
        reinterpret_cast<const uint8_t*>(message.data()),
        message.size(),
        mac);
    SecureZeroMemory(key.data(), key.size());
    return BytesToHexLower(mac.data(), mac.size());
}

std::string GenerateUuidV4() {
    std::array<uint8_t, 16> bytes{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(
            nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        const uint64_t t = GetTickCount64() ^ static_cast<uint64_t>(qpc.QuadPart);
        for (size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = static_cast<uint8_t>((t >> ((i % 8) * 8)) ^ (i * 97 + 13));
        }
    }
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0F) | 0x40); // Version 4
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3F) | 0x80); // Variant RFC 4122

    char buf[40] = {0};
    std::snprintf(
        buf,
        sizeof(buf),
        "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        bytes[0], bytes[1], bytes[2], bytes[3],
        bytes[4], bytes[5],
        bytes[6], bytes[7],
        bytes[8], bytes[9],
        bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
    return std::string(buf);
}

bool SealJobVaultBlob(
    const std::string& plaintext_utf8,
    const std::string& driver_token,
    std::string& out_sealed) {
    out_sealed.clear();
    if (driver_token.empty()) {
        return false;
    }

    std::array<uint8_t, 32> vault_key{};
    if (!DeriveJobVaultKey(driver_token, vault_key)) {
        return false;
    }

    std::array<uint8_t, 16> nonce{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(
            nullptr, nonce.data(), static_cast<ULONG>(nonce.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        LARGE_INTEGER qpc{};
        QueryPerformanceCounter(&qpc);
        const uint64_t t = GetTickCount64() ^ static_cast<uint64_t>(qpc.QuadPart);
        for (size_t i = 0; i < nonce.size(); ++i) {
            nonce[i] = static_cast<uint8_t>((t >> ((i % 8) * 8)) ^ (i * 53 + 17));
        }
    }

    std::vector<uint8_t> ciphertext(plaintext_utf8.size(), 0);
    if (!plaintext_utf8.empty()) {
        ApplySha256CtrXor(
            vault_key,
            nonce.data(),
            reinterpret_cast<const uint8_t*>(plaintext_utf8.data()),
            plaintext_utf8.size(),
            ciphertext.data());
    }

    // Encrypt-then-MAC: HMAC(vault_key, "NSMJOB1|" || nonce || ciphertext)
    const size_t mac_prefix_len = std::strlen(kJobVaultMacPrefix);
    std::vector<uint8_t> mac_input;
    mac_input.reserve(mac_prefix_len + nonce.size() + ciphertext.size());
    mac_input.insert(mac_input.end(), kJobVaultMacPrefix, kJobVaultMacPrefix + mac_prefix_len);
    mac_input.insert(mac_input.end(), nonce.begin(), nonce.end());
    mac_input.insert(mac_input.end(), ciphertext.begin(), ciphertext.end());

    std::array<uint8_t, 32> mac{};
    const bool mac_ok = ComputeHmacSha256Raw(
        vault_key.data(),
        vault_key.size(),
        mac_input.data(),
        mac_input.size(),
        mac);
    SecureZeroMemory(vault_key.data(), vault_key.size());
    if (!mac_ok) {
        return false;
    }

    std::vector<uint8_t> blob;
    blob.reserve(nonce.size() + ciphertext.size() + mac.size());
    blob.insert(blob.end(), nonce.begin(), nonce.end());
    blob.insert(blob.end(), ciphertext.begin(), ciphertext.end());
    blob.insert(blob.end(), mac.begin(), mac.end());

    const std::string b64 = Base64Encode(blob.data(), static_cast<DWORD>(blob.size()));
    if (b64.empty()) {
        return false;
    }

    out_sealed = std::string(kJobVaultPrefix) + b64;
    return true;
}

bool UnsealJobVaultBlob(
    const std::string& sealed,
    const std::string& driver_token,
    std::string& out_plaintext_utf8) {
    out_plaintext_utf8.clear();
    if (driver_token.empty()) {
        return false;
    }
    const size_t prefix_len = std::strlen(kJobVaultPrefix);
    if (sealed.size() <= prefix_len || sealed.compare(0, prefix_len, kJobVaultPrefix) != 0) {
        return false;
    }

    std::vector<uint8_t> blob;
    if (!Base64Decode(sealed.substr(prefix_len), blob) || blob.size() < 48) {
        return false;
    }

    const uint8_t* nonce = blob.data();
    const size_t ct_len = blob.size() - 48;
    const uint8_t* ciphertext = blob.data() + 16;
    const uint8_t* provided_mac = blob.data() + 16 + ct_len;

    std::array<uint8_t, 32> vault_key{};
    if (!DeriveJobVaultKey(driver_token, vault_key)) {
        return false;
    }

    const size_t mac_prefix_len = std::strlen(kJobVaultMacPrefix);
    std::vector<uint8_t> mac_input;
    mac_input.reserve(mac_prefix_len + 16 + ct_len);
    mac_input.insert(mac_input.end(), kJobVaultMacPrefix, kJobVaultMacPrefix + mac_prefix_len);
    mac_input.insert(mac_input.end(), nonce, nonce + 16);
    mac_input.insert(mac_input.end(), ciphertext, ciphertext + ct_len);

    std::array<uint8_t, 32> expected_mac{};
    const bool mac_ok = ComputeHmacSha256Raw(
        vault_key.data(),
        vault_key.size(),
        mac_input.data(),
        mac_input.size(),
        expected_mac);
    if (!mac_ok) {
        SecureZeroMemory(vault_key.data(), vault_key.size());
        return false;
    }

    uint8_t diff = 0;
    for (size_t i = 0; i < 32; ++i) {
        diff |= static_cast<uint8_t>(expected_mac[i] ^ provided_mac[i]);
    }
    if (diff != 0) {
        SecureZeroMemory(vault_key.data(), vault_key.size());
        return false;
    }

    out_plaintext_utf8.resize(ct_len);
    if (ct_len > 0) {
        ApplySha256CtrXor(
            vault_key,
            nonce,
            ciphertext,
            ct_len,
            reinterpret_cast<uint8_t*>(out_plaintext_utf8.data()));
    }
    SecureZeroMemory(vault_key.data(), vault_key.size());
    return true;
}

} // namespace nismara::core::security
