#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace movieblast::subtitles {

enum class SubtitleEncoding : std::uint8_t {
    Auto = 0,
    Utf8,
    Cp1253,    // Windows-1253 (Greek)
    Iso8859_7, // ISO-8859-7 (Greek)
    Cp1251,    // Windows-1251 (Cyrillic)
    Cp1250,    // Windows-1250 (Central European)
    Cp1252,    // Windows-1252 (Western European)
    Cp1254,    // Windows-1254 (Turkish)
    Cp1255,    // Windows-1255 (Hebrew)
    Cp1256,    // Windows-1256 (Arabic)
    Cp1257,    // Windows-1257 (Baltic)
    Utf16Le,
    Utf16Be,
    Count
};

struct EncodingDescriptor {
    SubtitleEncoding encoding;
    const char* key;
    const char* displayName;
};

const std::vector<EncodingDescriptor>& supportedEncodings();
const char* encodingKey(SubtitleEncoding enc) noexcept;
const char* encodingDisplayName(SubtitleEncoding enc) noexcept;
SubtitleEncoding encodingFromKey(std::string_view key) noexcept;

// Returns true if `bytes` is strictly valid UTF-8 (after optional UTF-8 BOM).
bool isValidUtf8(std::span<const std::uint8_t> bytes) noexcept;

// Detects the most likely encoding using BOM, strict UTF-8 validation, optional filename locale
// tag (e.g. ".el.", ".gr.", ".gre.", ".ru.", ".pl.", ".tr."), and high-byte distribution.
SubtitleEncoding detectSubtitleEncoding(
    std::span<const std::uint8_t> bytes,
    std::string_view filenameHint = {},
    SubtitleEncoding fallbackLegacy = SubtitleEncoding::Cp1253
) noexcept;

// Converts raw subtitle bytes in `encoding` (or auto-detected when Auto) into clean UTF-8
// (with BOM stripped and line endings normalized to '\n').
// Writes the actually resolved encoding to `resolvedOut` if non-null.
std::string decodeToUtf8(
    std::span<const std::uint8_t> bytes,
    SubtitleEncoding encoding,
    std::string_view filenameHint = {},
    SubtitleEncoding fallbackLegacy = SubtitleEncoding::Cp1253,
    SubtitleEncoding* resolvedOut = nullptr
);

} // namespace movieblast::subtitles
