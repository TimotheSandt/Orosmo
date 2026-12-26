// Example of a rendering addon (site: "Écrire un addon de rendu"): a landscape of columns that the GPU makes once, keeps in its own
// memory, culls at each frame and draws with one indirect call. The processor never sees a column.
//
// Installing the module is enough: a field with the default settings stands around the origin. To choose them, an entity carries the
// component:
//
//     auto type = app.world().componentType<block_field::Field>(block_field::kComponent);
//     app.world().add(entity, *type, {.side = 512, .seed = 7});
#pragma once

#include <orosmo/core/error.hpp>
#include <orosmo/core/reflection.hpp>

#include <cstdint>
#include <tuple>

namespace orosmo::app
{
class ModuleContext;
}

namespace block_field
{

inline constexpr const char *kComponent = "block_field.Field";

struct Field
{
    std::uint32_t side = 256; // columns along one side, 1 metre apart; 0: no field
    std::uint32_t seed = 1;   // same seed, same landscape
    float height = 24.0f;     // of the highest columns, in metres

    bool operator==(const Field &) const = default;
};

// Entry function of the module (`entry` of module.json).
orosmo::core::Result<> registerModule(orosmo::app::ModuleContext &module);

} // namespace block_field

template <> struct orosmo::core::Reflect<block_field::Field>
{
    static constexpr auto fields()
    {
        using F = block_field::Field;
        return std::make_tuple(field("side", &F::side), field("seed", &F::seed), field("height", &F::height));
    }
};
