// API-19 : conteneur binaire à sections (fichier `.asset`). Petit-boutiste fixe, écrit octet par octet (jamais de copie de
// structure), déterministe : mêmes sections dans le même ordre, mêmes octets, sans horodatage ni chemin. Détecte la corruption
// (CRC-32 de l'en-tête, de la table et de chaque section) et la troncature (taille du fichier dans l'en-tête).
//
// Disposition (offsets en octets) :
//   en-tête, 64 octets : 0 magic[8] ; 8 formatVersion u32 ; 12 minReader u32 ; 16 kind u8, 17..19 zéros ; 20 flags u32 (0 : un bit
//   inconnu => kUnsupported) ; 24 sectionCount u32 ; 28 tableCrc u32 ; 32 tableOffset u64 (= 64) ; 40 tableSize u64 ;
//   48 fileSize u64 ; 56 headerCrc u32 (CRC-32 des 56 premiers octets) ; 60 zéros.
//   table, 32 octets par section : tag u32 ; flags u32 (bit 0 : optionnelle) ; offset u64 ; size u64 ; crc u32 ; zéros u32.
//   sections : alignées sur 16, remplissage à zéro, dans l'ordre d'ajout.
// `minReader` : plus petite version du lecteur capable de lire le fichier ; un lecteur plus ancien répond kVersionMismatch.
#pragma once

#include "orosmo/core/error.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace orosmo::core
{

// CRC-32 (IEEE 802.3, polynôme réfléchi 0xEDB88320), le même que zlib : crc32("123456789") == 0xCBF43926.
std::uint32_t crc32(std::span<const std::byte> bytes) noexcept;

// Étiquette de section : quatre caractères, première lettre dans l'octet de poids faible (« META » -> 0x4154454D).
constexpr std::uint32_t fourcc(const char (&s)[5]) noexcept
{
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[0])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[3])) << 24);
}

inline constexpr std::size_t kContainerHeaderSize = 64;
inline constexpr std::uint32_t kSectionOptional = 1u; // un lecteur qui ne connaît pas l'étiquette peut l'ignorer

struct ContainerInfo
{
    char magic[8] = {'O', 'R', 'O', 'A', 'S', 'S', 'E', 'T'};
    std::uint32_t formatVersion = 1;
    std::uint32_t minReader = 1;
    std::uint8_t kind = 0;
};

struct SectionView
{
    std::uint32_t tag = 0;
    std::uint32_t flags = 0;
    std::span<const std::byte> data;
};

class ContainerWriter
{
  public:
    explicit ContainerWriter(const ContainerInfo &info) : info_(info) {}
    // Copie les octets ; plusieurs sections peuvent porter la même étiquette (lues dans l'ordre d'ajout).
    void add(std::uint32_t tag, std::span<const std::byte> data, std::uint32_t flags = 0);
    // kInvalidArgument si une taille ne tient pas dans le format (plus de 2^32-1 sections).
    Result<std::vector<std::byte>> finish() const;

  private:
    struct Entry
    {
        std::uint32_t tag;
        std::uint32_t flags;
        std::vector<std::byte> data;
    };
    ContainerInfo info_;
    std::vector<Entry> entries_;
};

struct ContainerReadOptions
{
    char magic[8] = {'O', 'R', 'O', 'A', 'S', 'S', 'E', 'T'};
    std::uint32_t readerVersion = 1; // version du format que ce lecteur sait lire
};

class ContainerReader
{
  public:
    // Valide tout avant le moindre accès : magic (kParse), taille, CRC d'en-tête (kParse), version (kVersionMismatch avec le message
    // « recompilez les assets avec orosmo build-assets »), bits inconnus (kUnsupported), table, bornes et CRC de chaque section
    // (kParse). `name` sert aux messages. Les octets doivent rester valides tant que le lecteur est utilisé.
    static Result<ContainerReader> open(std::span<const std::byte> bytes, const ContainerReadOptions &options, std::string_view name);

    std::uint32_t formatVersion() const noexcept { return formatVersion_; }
    std::uint8_t kind() const noexcept { return kind_; }
    std::span<const SectionView> sections() const noexcept { return sections_; }
    // Première section d'étiquette `tag`, ou nullptr.
    const SectionView *find(std::uint32_t tag) const noexcept;
    // Toutes les sections d'étiquette `tag`, dans l'ordre du fichier.
    std::vector<const SectionView *> findAll(std::uint32_t tag) const;

  private:
    std::uint32_t formatVersion_ = 0;
    std::uint8_t kind_ = 0;
    std::vector<SectionView> sections_;
};

} // namespace orosmo::core
