#pragma once

#include <string>
#include <utility>
#include <vector>

namespace nismara::core::security {

/**
 * @brief Returns the compiled-in backend API base URL (never read from user-editable .dat files).
 *        In production Release builds, decodes the obfuscated endpoint at runtime.
 */
std::string GetCompiledApiBaseUrl();

/**
 * @brief Masks a driver token for safe display in UI or logs (never exposes the raw secret).
 */
std::string MaskTokenPreview(const std::string& token);

/**
 * @brief Encrypts a plaintext driver token using Windows DPAPI (bound to current Windows user)
 *        and encodes it as an ASCII "NSMDPAPI1:<base64>" container.
 */
bool ProtectTokenDPAPI(const std::string& plaintext_token, std::string& out_sealed);

/**
 * @brief Decrypts an "NSMDPAPI1:<base64>" DPAPI container back into the plaintext token.
 */
bool UnprotectTokenDPAPI(const std::string& sealed, std::string& out_plaintext_token);

/**
 * @brief Returns a stable privacy-safe 24-char SHA-256 device hash derived from MachineGuid.
 */
std::string GetDeviceIdHash();

/**
 * @brief Returns the sanitized Windows computer name (e.g., "PC-Lemper").
 */
std::string GetDeviceName();

/**
 * @brief Builds WinHTTP request headers including Content-Type, Authorization Bearer token,
 *        plugin version, device identity, optional active game, and cryptographic anti-tamper headers:
 *        X-Nismara-Client, X-Nismara-Timestamp, X-Nismara-Nonce, X-Nismara-Signature.
 */
std::wstring BuildSignedHeadersW(
    const std::string& method,
    const std::string& endpoint_path,
    const std::string& body,
    const std::string& token,
    const std::string& plugin_version,
    const std::vector<std::pair<std::string, std::string>>& extra_headers = {},
    const std::string& active_game = "");

/**
 * @brief Computes lowercase SHA-256 hex digest of UTF-8 input string.
 */
std::string ComputeSha256Hex(const std::string& input);

/**
 * @brief Computes lowercase HMAC-SHA256 hex digest using the shared compiled client HMAC key.
 */
std::string ComputeClientHmacHex(const std::string& message);

/**
 * @brief Generates a random RFC 4122 UUID v4 string (lowercase).
 */
std::string GenerateUuidV4();

/**
 * @brief Encrypts and authenticates a UTF-8 JSON payload into a cross-OS `NSMJOB1:<base64>`
 *        container using SHA-256 CTR + Encrypt-then-MAC (HMAC-SHA256) derived from
 *        `(compiled_hmac_key, driver_token)`.
 */
bool SealJobVaultBlob(
    const std::string& plaintext_utf8,
    const std::string& driver_token,
    std::string& out_sealed);

/**
 * @brief Verifies MAC (constant-time) and decrypts an `NSMJOB1:<base64>` vault container.
 */
bool UnsealJobVaultBlob(
    const std::string& sealed,
    const std::string& driver_token,
    std::string& out_plaintext_utf8);

} // namespace nismara::core::security
