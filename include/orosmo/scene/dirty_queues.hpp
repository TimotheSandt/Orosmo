// File des transformations à recalculer, une par fil (API-05) : `World::editTransform` peut être appelé par plusieurs fils sur
// des entités DIFFÉRENTES (boucle parallèle que l'image attend) sans verrou à chaque appel ni liste partagée.
//
// `push` : n'importe quel fil. Tout le reste (`drainInto`, `clear`, `size`, copie) : un seul fil, aucun `push` en cours.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace orosmo::scene
{

class DirtyQueues
{
  public:
    DirtyQueues();
    // Copie et déplacement : contenu repris, identité neuve (les files mémorisées par les fils ne la visent jamais).
    DirtyQueues(const DirtyQueues &other);
    DirtyQueues &operator=(const DirtyQueues &other);
    DirtyQueues(DirtyQueues &&other) noexcept;
    DirtyQueues &operator=(DirtyQueues &&other) noexcept;
    ~DirtyQueues() = default;

    void push(std::uint32_t index);
    // Place pour un ajout du fil appelant : le `push` suivant n'alloue pas.
    void reserveOne();
    // Ajoute le contenu de toutes les files à `out`, puis les vide.
    void drainInto(std::vector<std::uint32_t> &out);
    void clear() noexcept;
    std::size_t size() const noexcept;

  private:
    struct Queue
    {
        std::thread::id owner;
        std::vector<std::uint32_t> items;
    };
    Queue &mine();

    mutable std::mutex mutex_; // protège la liste des files (pas leur contenu, propre à leur fil)
    std::vector<std::unique_ptr<Queue>> queues_;
    std::uint64_t id_;
};

} // namespace orosmo::scene
