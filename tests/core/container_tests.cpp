// API-19 : conteneur binaire à sections (CRC, version, troncature, corruption, déterminisme). Sans GPU.
#include <doctest/doctest.h>

#include <orosmo/core/container.hpp>

#include "../support/result_support.hpp"

#include <string>
#include <vector>

using namespace orosmo::core;

namespace
{

std::vector<std::byte> bytesOf(const std::string &s)
{
    std::vector<std::byte> out;
    for (const char c : s)
        out.push_back(static_cast<std::byte>(c));
    return out;
}

std::vector<std::byte> sample(std::uint32_t minReader = 1)
{
    ContainerInfo info;
    info.minReader = minReader;
    info.kind = 2;
    ContainerWriter w(info);
    w.add(fourcc("META"), bytesOf("{\"a\":1}"));
    w.add(fourcc("MESH"), bytesOf("0123456789abcdefXYZ"));
    w.add(fourcc("MESH"), {});
    w.add(fourcc("OPTN"), bytesOf("x"), kSectionOptional);
    return tests::valueOf(w.finish());
}

} // namespace

TEST_SUITE("core/container")
{
    TEST_CASE("API-19 crc32 matches the standard check value")
    {
        const auto digits = bytesOf("123456789");
        CHECK(crc32(digits) == 0xCBF43926u);
        CHECK(crc32({}) == 0u);
    }

    TEST_CASE("API-19 fourcc puts the first letter in the low byte")
    {
        CHECK(fourcc("META") == 0x4154454Du);
    }

    TEST_CASE("API-19 a container reads back what was written, section by section")
    {
        const auto file = sample();
        CHECK(file.size() % 16 == 0);
        auto r = tests::valueOf(ContainerReader::open(file, {}, "x.asset"));
        CHECK(r.kind() == 2);
        CHECK(r.formatVersion() == 1);
        REQUIRE(r.sections().size() == 4);
        const SectionView *meta = r.find(fourcc("META"));
        REQUIRE(meta != nullptr);
        CHECK(meta->data.size() == 7);
        CHECK(std::to_integer<char>(meta->data[2]) == 'a');
        const auto meshes = r.findAll(fourcc("MESH"));
        REQUIRE(meshes.size() == 2);
        CHECK(meshes[0]->data.size() == 19);
        CHECK(meshes[1]->data.empty());
        CHECK((r.find(fourcc("OPTN"))->flags & kSectionOptional) != 0);
        CHECK(r.find(fourcc("ZZZZ")) == nullptr);
    }

    TEST_CASE("API-19 two writes of the same sections give the same bytes, and the layout is fixed")
    {
        const auto a = sample();
        const auto b = sample();
        CHECK(a == b);
        // Octets figés : un changement de disposition doit passer par formatVersion.
        CHECK(a.size() == 64 + 4 * 32 + 0 + 16 + 32 + 0 + 16);
        CHECK(crc32(a) == crc32(b));
        CHECK(std::to_integer<char>(a[0]) == 'O');
        CHECK(std::to_integer<int>(a[8]) == 1);
        CHECK(std::to_integer<int>(a[16]) == 2);
        for (std::size_t i = 17; i < 20; ++i)
            CHECK(std::to_integer<int>(a[i]) == 0);
    }

    TEST_CASE("API-19 an empty container is valid")
    {
        ContainerWriter w(ContainerInfo{});
        const auto file = tests::valueOf(w.finish());
        CHECK(file.size() == 64);
        auto r = tests::valueOf(ContainerReader::open(file, {}, "empty"));
        CHECK(r.sections().empty());
    }

    TEST_CASE("API-19 a wrong identifier is refused as kParse")
    {
        auto file = sample();
        file[0] = std::byte{'X'};
        CHECK((tests::errorOf(ContainerReader::open(file, {}, "x")) == ErrorCode::kParse));
        CHECK((tests::errorOf(ContainerReader::open({}, {}, "x")) == ErrorCode::kParse));
    }

    TEST_CASE("API-19 a file from a newer format is kVersionMismatch and the message says how to fix it")
    {
        const auto file = sample(2);
        auto r = ContainerReader::open(file, {}, "new.asset");
        REQUIRE_FALSE(r.has_value());
        CHECK((r.error().code == ErrorCode::kVersionMismatch));
        CHECK(r.error().message.find("orosmo build-assets") != std::string::npos);
        CHECK(r.error().message.find("new.asset") != std::string::npos);
        ContainerReadOptions newer;
        newer.readerVersion = 2;
        CHECK(ContainerReader::open(file, newer, "new.asset").has_value());
    }

    TEST_CASE("API-19 a newer format that an older reader can still read opens")
    {
        ContainerInfo info;
        info.formatVersion = 5; // minReader reste 1 : lisible
        ContainerWriter w(info);
        w.add(fourcc("META"), bytesOf("{}"));
        const auto file = tests::valueOf(w.finish());
        auto r = tests::valueOf(ContainerReader::open(file, {}, "x"));
        CHECK(r.formatVersion() == 5);
    }

    TEST_CASE("API-19 unknown header flags are kUnsupported")
    {
        auto file = sample();
        file[20] = std::byte{1};
        // recalcule le CRC d'en-tête pour que seul le drapeau soit en cause
        const std::uint32_t crc = crc32(std::span<const std::byte>(file).first(56));
        for (int i = 0; i < 4; ++i)
            file[56 + static_cast<std::size_t>(i)] = static_cast<std::byte>((crc >> (8 * i)) & 0xFF);
        CHECK((tests::errorOf(ContainerReader::open(file, {}, "x")) == ErrorCode::kUnsupported));
    }

    TEST_CASE("API-19 every truncation of the file is kParse and never reads outside")
    {
        const auto file = sample();
        for (std::size_t n = 0; n < file.size(); ++n)
        {
            const auto cut = std::span<const std::byte>(file).first(n);
            CAPTURE(n);
            CHECK((tests::errorOf(ContainerReader::open(cut, {}, "x")) == ErrorCode::kParse));
        }
    }

    TEST_CASE("API-19 a file with bytes appended is refused")
    {
        auto file = sample();
        file.push_back(std::byte{0});
        CHECK((tests::errorOf(ContainerReader::open(file, {}, "x")) == ErrorCode::kParse));
    }

    TEST_CASE("API-19 flipping any byte of the header, table or a section is detected")
    {
        const auto file = sample();
        for (std::size_t i = 0; i < file.size(); ++i)
        {
            auto bad = file;
            bad[i] = static_cast<std::byte>(std::to_integer<int>(bad[i]) ^ 0x5A);
            CAPTURE(i);
            auto r = ContainerReader::open(bad, {}, "x");
            // Octets de remplissage (non couverts) : seuls ceux entre les sections et à zéro peuvent passer.
            if (r.has_value())
            {
                CHECK(std::to_integer<int>(file[i]) == 0);
            }
            else
            {
                CHECK((r.error().code == ErrorCode::kParse || r.error().code == ErrorCode::kVersionMismatch ||
                       r.error().code == ErrorCode::kUnsupported));
            }
        }
    }
}
