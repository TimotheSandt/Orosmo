#include "orosmo/core/container.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <string>

namespace orosmo::core
{

namespace
{

constexpr std::size_t kEntrySize = 32;
constexpr std::size_t kAlign = 16;

std::array<std::uint32_t, 256> makeCrcTable() noexcept
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        table[i] = c;
    }
    return table;
}

void put32(std::vector<std::byte> &out, std::size_t at, std::uint32_t v) noexcept
{
    for (int i = 0; i < 4; ++i)
        out[at + static_cast<std::size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFFu);
}
void put64(std::vector<std::byte> &out, std::size_t at, std::uint64_t v) noexcept
{
    for (int i = 0; i < 8; ++i)
        out[at + static_cast<std::size_t>(i)] = static_cast<std::byte>((v >> (8 * i)) & 0xFFu);
}
std::uint32_t get32(std::span<const std::byte> in, std::size_t at) noexcept
{
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
        v |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(in[at + static_cast<std::size_t>(i)])) << (8 * i);
    return v;
}
std::uint64_t get64(std::span<const std::byte> in, std::size_t at) noexcept
{
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(in[at + static_cast<std::size_t>(i)])) << (8 * i);
    return v;
}
std::size_t alignUp(std::size_t v) noexcept { return (v + kAlign - 1) / kAlign * kAlign; }

} // namespace

std::uint32_t crc32(std::span<const std::byte> bytes) noexcept
{
    static const std::array<std::uint32_t, 256> table = makeCrcTable();
    std::uint32_t c = 0xFFFFFFFFu;
    for (const std::byte b : bytes)
        c = table[(c ^ std::to_integer<std::uint32_t>(b)) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void ContainerWriter::add(std::uint32_t tag, std::span<const std::byte> data, std::uint32_t flags)
{
    entries_.push_back(Entry{tag, flags, std::vector<std::byte>(data.begin(), data.end())});
}

Result<std::vector<std::byte>> ContainerWriter::finish() const
{
    if (entries_.size() > std::numeric_limits<std::uint32_t>::max())
        return makeError(ErrorCode::kInvalidArgument, "container: trop de sections");
    const std::size_t tableSize = entries_.size() * kEntrySize;
    std::size_t cursor = alignUp(kContainerHeaderSize + tableSize);
    std::vector<std::size_t> offsets;
    offsets.reserve(entries_.size());
    for (const Entry &e : entries_)
    {
        offsets.push_back(cursor);
        cursor = alignUp(cursor + e.data.size());
    }
    std::vector<std::byte> out(cursor, std::byte{0});
    std::memcpy(out.data(), info_.magic, 8);
    put32(out, 8, info_.formatVersion);
    put32(out, 12, info_.minReader);
    out[16] = static_cast<std::byte>(info_.kind);
    put32(out, 24, static_cast<std::uint32_t>(entries_.size()));
    put64(out, 32, kContainerHeaderSize);
    put64(out, 40, tableSize);
    put64(out, 48, out.size());
    for (std::size_t i = 0; i < entries_.size(); ++i)
    {
        const Entry &e = entries_[i];
        const std::size_t at = kContainerHeaderSize + i * kEntrySize;
        put32(out, at, e.tag);
        put32(out, at + 4, e.flags);
        put64(out, at + 8, offsets[i]);
        put64(out, at + 16, e.data.size());
        put32(out, at + 24, crc32(e.data));
        if (!e.data.empty())
            std::memcpy(out.data() + offsets[i], e.data.data(), e.data.size());
    }
    put32(out, 28, crc32(std::span<const std::byte>(out).subspan(kContainerHeaderSize, tableSize)));
    put32(out, 56, crc32(std::span<const std::byte>(out).first(56)));
    return out;
}

Result<ContainerReader> ContainerReader::open(std::span<const std::byte> bytes, const ContainerReadOptions &options, std::string_view name)
{
    const std::string who(name);
    auto fail = [&](ErrorCode code, const std::string &what) { return makeError(code, who + ": " + what); };
    if (bytes.size() < kContainerHeaderSize)
        return fail(ErrorCode::kParse, "fichier tronqué (en-tête incomplet)");
    if (std::memcmp(bytes.data(), options.magic, 8) != 0)
        return fail(ErrorCode::kParse, "ce n'est pas un fichier de ce type (identifiant faux)");
    if (crc32(bytes.first(56)) != get32(bytes, 56))
        return fail(ErrorCode::kParse, "en-tête corrompu (CRC)");
    const std::uint32_t formatVersion = get32(bytes, 8);
    const std::uint32_t minReader = get32(bytes, 12);
    if (minReader > options.readerVersion)
        return fail(ErrorCode::kVersionMismatch, "format " + std::to_string(formatVersion) + " trop récent pour ce moteur (lecteur " +
                                                     std::to_string(options.readerVersion) + ", demandé " + std::to_string(minReader) +
                                                     ") : recompilez les assets avec orosmo build-assets");
    if (get32(bytes, 20) != 0)
        return fail(ErrorCode::kUnsupported, "drapeaux d'en-tête inconnus");
    if (get64(bytes, 48) != bytes.size())
        return fail(ErrorCode::kParse, "taille du fichier différente de celle de l'en-tête (tronqué ou complété)");
    const std::uint32_t count = get32(bytes, 24);
    const std::uint64_t tableOffset = get64(bytes, 32);
    const std::uint64_t tableSize = get64(bytes, 40);
    if (tableOffset != kContainerHeaderSize || tableSize != static_cast<std::uint64_t>(count) * kEntrySize ||
        tableSize > bytes.size() - kContainerHeaderSize)
        return fail(ErrorCode::kParse, "table des sections hors du fichier");
    const auto table = bytes.subspan(kContainerHeaderSize, static_cast<std::size_t>(tableSize));
    if (crc32(table) != get32(bytes, 28))
        return fail(ErrorCode::kParse, "table des sections corrompue (CRC)");

    ContainerReader reader;
    reader.formatVersion_ = formatVersion;
    reader.kind_ = static_cast<std::uint8_t>(std::to_integer<std::uint8_t>(bytes[16]));
    reader.sections_.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::size_t at = static_cast<std::size_t>(i) * kEntrySize;
        const std::uint64_t offset = get64(table, at + 8);
        const std::uint64_t size = get64(table, at + 16);
        const std::string tagName = "section " + std::to_string(i);
        if (offset > bytes.size() || size > bytes.size() - offset || offset < kContainerHeaderSize + tableSize)
            return fail(ErrorCode::kParse, tagName + " hors du fichier");
        const auto data = bytes.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(size));
        if (crc32(data) != get32(table, at + 24))
            return fail(ErrorCode::kParse, tagName + " corrompue (CRC)");
        reader.sections_.push_back(SectionView{get32(table, at), get32(table, at + 4), data});
    }
    return reader;
}

const SectionView *ContainerReader::find(std::uint32_t tag) const noexcept
{
    const auto it = std::find_if(sections_.begin(), sections_.end(), [&](const SectionView &s) { return s.tag == tag; });
    return it == sections_.end() ? nullptr : &*it;
}

std::vector<const SectionView *> ContainerReader::findAll(std::uint32_t tag) const
{
    std::vector<const SectionView *> out;
    for (const SectionView &s : sections_)
        if (s.tag == tag)
            out.push_back(&s);
    return out;
}

} // namespace orosmo::core
