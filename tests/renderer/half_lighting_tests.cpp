// G1312 : éclairage à demi-résolution, calculs sans GPU (tailles et rangement des tuiles). Le rendu : gi_tests.cpp (éclairage global).
#include <doctest/doctest.h>

#include <orosmo/renderer/half_lighting.hpp>

namespace rd = orosmo::renderer;

TEST_SUITE("renderer/half-lighting")
{
    TEST_CASE("G1312 tiles: half of the render size rounded up, side by side, as many as the highest one asked for")
    {
        CHECK(rd::halfTileSize({1920, 1080}).width == 960);
        CHECK(rd::halfTileSize({1920, 1080}).height == 540);
        CHECK(rd::halfTileSize({1431, 1683}).width == 716); // le dernier texel vaut pour la dernière colonne
        CHECK(rd::halfTileSize({1431, 1683}).height == 842);
        CHECK(rd::halfTileSize({1, 1}).width == 1);
        CHECK(rd::halfTileSize({0, 0}).height == 1);

        CHECK(rd::halfTileCount(0) == 0);
        CHECK(rd::halfTileCount(rd::halfTileBit(rd::kHalfGiTile)) == 2); // repère + éclairage global
        CHECK(rd::halfTileCount(rd::halfTileBit(rd::kHalfShadowTile)) == 3);
        CHECK(rd::halfTileCount(rd::halfTileBit(rd::kHalfGiTile) | rd::halfTileBit(rd::kHalfShadowTile)) == 3);

        const rd::HalfLightingPush push = rd::halfLightingPush({716, 842}, rd::kHalfGiTile);
        CHECK(push.tileWidth == 716);
        CHECK(push.tileHeight == 842);
        CHECK(push.offsetX == 716);
        CHECK(rd::halfLightingPush({716, 842}, rd::kHalfGuideTile).offsetX == 0);
        // G1380 : la tuile des lumières de surface suit celle des ombres ; demandée seule, les places des trois autres existent aussi.
        CHECK(rd::halfTileCount(rd::halfTileBit(rd::kHalfAreaTile)) == 4);
        // G1471 : les bords de cette tuile sont une seconde rangée, pas une colonne de plus.
        CHECK(rd::halfTileCount(rd::halfTileBit(rd::kHalfAreaTile) | rd::halfTileBit(rd::kHalfEdgeTiles)) == 4);
        CHECK(rd::halfTileRows(rd::halfTileBit(rd::kHalfAreaTile) | rd::halfTileBit(rd::kHalfEdgeTiles)) == 2);
        CHECK(rd::halfTileRows(rd::halfTileBit(rd::kHalfAreaTile)) == 1);
        CHECK(rd::halfTileRows(0) == 0);
        CHECK(rd::halfLightingPush({716, 842}, rd::kHalfAreaTile).offsetX == 3 * 716);
    }
}
