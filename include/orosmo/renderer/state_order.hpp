// Dessins rangés par état (pipeline, groupe, tampons), dans l'ordre de première apparition : ceux d'un même état se suivent, rien n'est
// relié entre eux (captures de sondes G1481, vues d'ombre G1482). Coût linéaire.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <unordered_map>
#include <utility>
#include <vector>

namespace orosmo::renderer
{

inline std::size_t hashHandles(std::initializer_list<std::uint32_t> indices) noexcept
{
    std::uint64_t h = 0;
    for (const std::uint32_t v : indices)
    {
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    return static_cast<std::size_t>(h);
}

// `State` : comparable, avec `std::size_t hash() const`.
template <typename State> class StateOrder
{
  public:
    void clear() noexcept
    {
        states_.clear();
        counts_.clear();
        index_.clear();
    }
    // Numéro de l'état, compté comme un dessin de plus.
    std::uint32_t add(const State &state)
    {
        // Les primitives d'un modèle se suivent, puis recommencent pour la copie suivante : l'état est souvent parmi les derniers.
        const std::size_t recent = std::min<std::size_t>(states_.size(), 4);
        for (std::size_t k = 1; k <= recent; ++k)
        {
            if (const std::size_t i = states_.size() - k; states_[i] == state)
            {
                ++counts_[i];
                return static_cast<std::uint32_t>(i);
            }
        }
        const auto [it, added] = index_.try_emplace(state, static_cast<std::uint32_t>(states_.size()));
        if (added)
        {
            states_.push_back(state);
            counts_.push_back(0);
        }
        ++counts_[it->second];
        return it->second;
    }
    // Range `items` (un par `add`, dans le même ordre, `items[i].state` : le numéro rendu) dans `out`.
    template <typename Item> void arrange(const std::vector<Item> &items, std::vector<Item> &out) const
    {
        std::vector<std::uint32_t> places = counts_;
        std::uint32_t first = 0;
        for (std::uint32_t &place : places)
        {
            first += std::exchange(place, first);
        }
        out.resize(items.size());
        for (const Item &item : items)
        {
            out[places[item.state]++] = item;
        }
    }
    const State &operator[](std::size_t i) const noexcept { return states_[i]; }
    std::size_t size() const noexcept { return states_.size(); }

  private:
    struct Hash
    {
        std::size_t operator()(const State &s) const noexcept { return s.hash(); }
    };
    std::vector<State> states_;
    std::vector<std::uint32_t> counts_;
    std::unordered_map<State, std::uint32_t, Hash> index_;
};

} // namespace orosmo::renderer
