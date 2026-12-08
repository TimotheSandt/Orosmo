---
title: "Calcul sur le GPU : compute shaders"
description: "Lancer des compute shaders depuis l'API simple : tampons et images du GPU, ping-pong, paramètres par nom, lecture asynchrone, résultat affiché sans repasser par le CPU, effets sur l'image. Exemple : une érosion de terrain."
sidebar:
  order: 2
---

L'API simple lance des **compute shaders** sans passer par le RHI : un programme (`compute`), des tampons (`gpuBuffer<T>`) et
des images (`gpuImage`) du GPU, des paramètres donnés par leur nom, une lecture vers le CPU qui n'attend pas, et le résultat
affiché directement (texture d'une forme, plan de hauteurs, effet sur l'image). Les programmes s'écrivent en GLSL 450, comme
les autres [shaders](/guides/avance/shaders/), et tournent sur Vulkan et OpenGL.

```cpp
Compute vagues = compute("shaders/vagues.comp");
GpuBuffer hauteurs = gpuBuffer<float>(256 * 256);
vagues.bind(0, hauteurs).set("temps", temps).run(16, 16); // temps : un membre, temps += dt dans update
hauteurs.read([](std::span<const float> h) { /* trois images plus tard, sur le fil principal */ });
addEffect("shaders/contour.comp");
```

## Exemple : l'érosion d'un terrain

Une grille de 256 × 256 cellules : le sol, l'eau posée dessus et le sédiment qu'elle transporte. À chaque image, huit pas
d'érosion vont et viennent entre deux tampons (ping-pong), un dernier programme écrit les hauteurs et les couleurs dans deux
images, et un plan de hauteurs les affiche, sans retour au CPU. La touche R fait pleuvoir ; toutes les deux secondes, la
quantité d'eau est lue sur le CPU.

```cpp title="src/main.cpp"
#include <orosmo/orosmo.hpp>

#include <cmath>
#include <cstdio>
#include <vector>

using namespace oro;

// Une cellule de la grille, même disposition que `Cell` dans les shaders (std430 : 16 octets).
struct Cell
{
    float height = 0.0f;   // le sol
    float water = 0.0f;    // l'eau posée dessus
    float sediment = 0.0f; // ce que l'eau transporte
    float unused = 0.0f;
};

struct Erosion : Scene
{
    static constexpr std::uint32_t kSize = 256;
    Compute step;    // un pas d'érosion : `cells` -> `next`
    Compute terrain; // les hauteurs et les couleurs, dans deux images
    GpuBuffer cells, next;
    GpuImage heights, colors;
    int frames = 0;

    void start() override
    {
        step = compute("shaders/erosion.comp");
        terrain = compute("shaders/terrain.comp");
        cells = gpuBuffer<Cell>(kSize * kSize);
        next = gpuBuffer<Cell>(kSize * kSize);
        heights = gpuImage(kSize, kSize, GpuFormat::R32F);
        colors = gpuImage(kSize, kSize, GpuFormat::RGBA8);

        // Le premier sol vient du CPU : une colline et des vallons.
        std::vector<Cell> ground(kSize * kSize);
        for (std::uint32_t y = 0; y < kSize; ++y)
            for (std::uint32_t x = 0; x < kSize; ++x)
            {
                const float u = static_cast<float>(x) / kSize - 0.5f;
                const float v = static_cast<float>(y) / kSize - 0.5f;
                ground[y * kSize + x].height = 0.6f * std::exp(-12.0f * (u * u + v * v)) + 0.05f * std::sin(23.0f * u) * std::cos(19.0f * v);
            }
        cells.write(ground);

        step.set("size", kSize).set("flow", 0.2f).set("capacity", 0.8f).set("erosion", 0.3f).set("deposit", 0.3f).set("evaporation", 0.01f);
        terrain.set("size", kSize);
        heightPlane(heights, {.size = {20.0f, 4.0f, 20.0f}, .colors = colors});
        sunLight({-0.4f, -1.0f, -0.3f});
        ambientLight(0.3f);
        placeCamera({0.0f, 14.0f, 22.0f}, {0.0f, 0.0f, 0.0f});
    }

    void update(float) override
    {
        step.set("rain", keyDown(Key::R) ? 0.0005f : 0.0f); // changé à la volée
        for (int i = 0; i < 8; ++i)
        {
            step.bind(0, cells).bind(1, next).runOver(kSize, kSize);
            swap(cells, next); // le plus récent est toujours `cells`
        }
        terrain.bind(0, cells).bind(1, heights).bind(2, colors).runOver(kSize, kSize);

        if (++frames % 120 == 0) // de temps en temps, sur le CPU, sans attendre
            cells.read([](std::span<const Cell> grid) {
                double water = 0.0;
                for (const Cell &cell : grid)
                    water += cell.water;
                std::printf("eau : %.2f\n", water);
            });
        if (keyPressed(Key::Escape))
            quit();
    }
};

int main(int argc, char **argv)
{
    Game game("Erosion", argc, argv);
    game.addScene<Erosion>("erosion");
    return game.run("erosion");
}
```

Le pas d'érosion. Chaque cellule lit ses voisines et n'écrit qu'elle-même : deux fils n'écrivent jamais la même cellule, pas
besoin d'opérations atomiques, et le résultat ne dépend pas de l'ordre des fils.

```glsl title="assets/shaders/erosion.comp"
#version 450
layout(local_size_x = 8, local_size_y = 8) in;

struct Cell
{
    float height;
    float water;
    float sediment;
    float unused;
};
layout(set = 0, binding = 0, std430) readonly buffer Now { Cell cells[]; } now;
layout(set = 0, binding = 1, std430) writeonly buffer Next { Cell cells[]; } next;

layout(push_constant) uniform Params
{
    uint size;         // cellules par côté
    float rain;        // eau ajoutée à chaque cellule, par pas
    float flow;        // 0 à 0.25 : part d'une différence de niveau qui s'écoule en un pas
    float capacity;    // sédiment que porte une unité d'eau qui bouge
    float erosion;     // 0 à 1 : vitesse à laquelle l'eau prend du sol
    float deposit;     // 0 à 1 : vitesse à laquelle elle pose ce qu'elle ne peut plus porter
    float evaporation; // 0 à 1 : eau perdue à chaque pas
} p;

const ivec2 kDirections[4] = ivec2[4](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));

bool inside(ivec2 c)
{
    return all(greaterThanEqual(c, ivec2(0))) && all(lessThan(c, ivec2(int(p.size))));
}

Cell at(ivec2 c)
{
    return now.cells[uint(c.y) * p.size + uint(c.x)];
}

// L'eau que la cellule `c` envoie à sa voisine de direction `d` : elle descend la pente, partagée pour ne jamais envoyer plus
// que ce que la cellule a.
float outflow(ivec2 c, int d)
{
    const Cell self = at(c);
    const float level = self.height + self.water;
    float drops[4];
    float total = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const ivec2 n = c + kDirections[i];
        drops[i] = 0.0;
        if (inside(n))
        {
            const Cell other = at(n);
            drops[i] = max(level - (other.height + other.water), 0.0) * p.flow;
        }
        total += drops[i];
    }
    return total > 0.0 ? drops[d] * min(1.0, self.water / total) : 0.0;
}

void main()
{
    const ivec2 c = ivec2(gl_GlobalInvocationID.xy);
    if (!inside(c))
        return;
    Cell cell = at(c);
    float sent = 0.0;
    float received = 0.0;
    float sedimentIn = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        sent += outflow(c, i);
        const ivec2 n = c + kDirections[i];
        if (!inside(n))
            continue;
        const float came = outflow(n, i ^ 1); // ce que la voisine envoie vers `c` (direction opposée)
        const Cell other = at(n);
        received += came;
        sedimentIn += other.water > 0.0 ? other.sediment * came / other.water : 0.0;
    }
    const float sedimentOut = cell.water > 0.0 ? cell.sediment * sent / cell.water : 0.0;
    cell.water += received - sent + p.rain;
    cell.sediment += sedimentIn - sedimentOut;

    // L'eau qui bouge prend du sol jusqu'à sa capacité, ou pose ce qu'elle ne peut plus porter.
    const float carried = p.capacity * (received + sent);
    if (cell.sediment < carried)
    {
        const float taken = p.erosion * (carried - cell.sediment);
        cell.height -= taken;
        cell.sediment += taken;
    }
    else
    {
        const float laid = p.deposit * (cell.sediment - carried);
        cell.height += laid;
        cell.sediment -= laid;
    }
    cell.water *= 1.0 - p.evaporation;
    next.cells[uint(c.y) * p.size + uint(c.x)] = cell;
}
```

L'affichage : la hauteur du sol et de l'eau dans une image `R32F` (le plan de hauteurs lit son canal rouge), une couleur dans
une image `RGBA8` (bleu là où il y a de l'eau).

```glsl title="assets/shaders/terrain.comp"
#version 450
layout(local_size_x = 8, local_size_y = 8) in;

struct Cell
{
    float height;
    float water;
    float sediment;
    float unused;
};
layout(set = 0, binding = 0, std430) readonly buffer Cells { Cell cells[]; } grid;
layout(set = 0, binding = 1, r32f) writeonly uniform image2D heights;
layout(set = 0, binding = 2, rgba8) writeonly uniform image2D colors;

layout(push_constant) uniform Params
{
    uint size;
} p;

void main()
{
    const ivec2 c = ivec2(gl_GlobalInvocationID.xy);
    if (c.x >= int(p.size) || c.y >= int(p.size))
        return;
    const Cell cell = grid.cells[uint(c.y) * p.size + uint(c.x)];
    imageStore(heights, c, vec4(cell.height + cell.water));
    const float wet = clamp(cell.water * 40.0, 0.0, 1.0);
    imageStore(colors, c, vec4(mix(vec3(0.48, 0.36, 0.22), vec3(0.15, 0.35, 0.80), wet), 1.0));
}
```

Ces deux shaders sont ceux qu'exécute le test `API-42 the erosion of the guide` (`tests/app/simple_compute_tests.cpp`), lus
dans cette page, et comparés à la même érosion calculée sur le CPU.

## Quand les calculs tournent

Les appels d'une image (`write`, `run`, `runOver`, `read`, de toutes les scènes et de tous les moniteurs) sont **gardés dans
l'ordre des appels**, puis enregistrés sur la liste de commandes de l'image, **après** `update` et les autres calculs du
moteur (squelettes), **avant** le dessin de la scène. La scène de la même image voit donc leurs résultats. Les barrières sont
posées par le moteur : un `run` voit ce qu'a écrit le `run` d'avant. Rien ne tourne au moment de l'appel : un `run` dans
`start` tourne à la première image.

Un paramètre est lu **au moment du `run`** : `set("rain", 1).run(...)`, puis `set("rain", 0).run(...)` font deux passes
différentes. Les liaisons (`bind`) aussi.

Une fenêtre réduite ne dessine pas d'image : ce qui était demandé tourne alors au début de l'image suivante.

## Tampons et images

| Appel | Rôle |
|---|---|
| `gpuBuffer<T>(n)` | `n` éléments de type `T` (copiable bit à bit), à zéro. `write(span)` / `write(vector)`, `write(valeurs, premier)` pour une partie. |
| `gpuImage(l, h, format)` | Une image 2D de stockage (`image2D` dans le shader), à zéro. `write(span)` pour toute l'image. |
| `swap(a, b)` | Échange ce que contiennent deux tampons (ou deux images) de même taille et de même format. |

Formats d'image (`GpuFormat`) et leur qualificatif dans le shader :

| Format | Contenu | GLSL | Pour |
|---|---|---|---|
| `R32F` | un float | `r32f` | hauteurs, champs |
| `RG32F` | deux floats | `rg32f` | vitesses |
| `RGBA16F` | quatre demi-floats | `rgba16f` | couleurs de lumière |
| `RGBA8` (défaut) | quatre octets 0 à 1 | `rgba8` | couleurs |
| `R32UI` | un entier non signé | `r32ui` (`uimage2D`) | entiers, atomiques, résultat identique partout |

`write` copie les données tout de suite : le `std::vector` peut disparaître après l'appel.

**Ping-pong** : `swap(a, b)` échange les ressources du GPU, pas les poignées : chaque copie de `a` suit le nom `a`. Le
schéma est toujours le même : lire `a`, écrire `b`, `swap(a, b)`. Une forme ou un plan qui montre une image la suit à travers
un `swap`.

## Paramètres

Par nom, lus dans le bloc `push_constant` du shader : `set("rain", 0.01f)`, `set("size", 256)`, `set("vent", Vec2{1, 0})`.
Le nombre est converti dans le type du membre (`float`, `int`, `uint`, `bool`, vecteurs de 2 à 4). Un nom absent, ou un
nombre de composantes qui ne va pas, est dit une fois dans le journal. Les valeurs restent d'un `run` à l'autre.

Pour une matrice, un tableau ou tout le bloc d'un coup : `params(const T &)`, une structure à la même disposition que le bloc
(std430). Les noms donnés par `set` s'écrivent par-dessus. Taille du bloc : 128 octets au plus (garanti partout).

Liaisons : `bind(slot, tampon)` et `bind(slot, image)`, `layout(set = 0, binding = slot)`, slots 0 à 7. Un tampon peut être
`buffer` ou `uniform` ; une image, `image2D` (stockage) ou `sampler2D` (lue avec filtre pour `RGBA8` et `RGBA16F`, texel par
texel pour les autres).

`run(gx, gy, gz)` lance `gx × gy × gz` groupes ; `runOver(largeur, hauteur)` calcule les groupes depuis le
`local_size` du shader (arrondi au-dessus : testez la taille dans le shader, comme dans l'exemple).

## Lire sur le CPU

```cpp
hauteurs.read([](std::span<const float> h) { /* ... */ });
```

La lecture **n'attend pas** : la copie se fait à sa place dans l'ordre des appels, et le rappel est appelé **une fois**, sur
le fil principal, au début de l'image `F + framesInFlight + 1` (`F` : l'image où la copie a tourné ; trois images plus tard
par défaut), avant `update`. Il n'est jamais appelé pendant `read`. Une image est lue ligne par ligne, la première ligne en
premier, sans espace entre les lignes. Le rappel est oublié si sa scène est quittée ou au rechargement du code (comme
[`after`](/guides/application/api-simple/#attendre-dans-le-jeu)).

## Montrer le résultat sans le CPU

- **Texture d'une forme** : `cube({.image = couleurs})`, `plane({...})`, `sphere({...})`. L'image (`RGBA8`, `RGBA16F`, `R32F`,
  `RG32F`) est la couleur de la forme, teintée par `color`, éclairée comme les autres formes.
- **Plan de hauteurs** : `heightPlane(hauteurs, {.size = {20, 4, 20}, .colors = couleurs})` dessine une grille dont chaque
  sommet est monté de `canal rouge × size.y`, avec des normales recalculées sur le GPU. `resolution` : sommets par côté (2
  à 1024 ; par défaut la largeur de l'image). Éclairé par la lumière ambiante, les soleils et les lumières ponctuelles, sans
  ombre. Il rend une `Entity` : `setPosition`, `destroy` marchent.

## Effets sur l'image

```cpp
Effect contour = addEffect("shaders/contour.comp");
contour.set("force", 0.5f);
contour.remove(); // plus tard
```

Un effet lit l'image de la scène et l'écrit à nouveau, avant l'interface. Les effets passent dans l'ordre de leurs
`addEffect`. Le shader suit ce contrat :

```glsl
#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D scene;                                  // l'image de la scène
layout(set = 0, binding = 1, OROSMO_EFFECT_FORMAT) writeonly uniform image2D result;   // ce qu'il en fait
layout(push_constant) uniform Params { float force; } p;

void main()
{
    const ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(at, imageSize(result))))
        return;
    const vec3 c = texelFetch(scene, at, 0).rgb;
    imageStore(result, at, vec4(mix(c, vec3(dot(c, vec3(0.299, 0.587, 0.114))), p.force), 1.0));
}
```

`OROSMO_EFFECT_FORMAT` est donné par le moteur (`rgba8` ou `rgba16f`, selon l'image de la scène). Les slots 2 à 7 sont à
vous (`bind`). Un effet est retiré quand sa scène est quittée.

## Chargement, erreurs, rechargement

- **Chemin** : relatif au dossier `assets/` du projet (`assets/shaders/erosion.comp`), ou absolu. `#include` cherche à côté du
  fichier, puis dans `assets/`. Des macros : `compute("x.comp", {{"TAILLE", "64"}})`.
- **Erreur de compilation** : le message dit `fichier:ligne` dans le journal, `compute` rend un `Compute` vide (`ok()` faux,
  `error()` dit pourquoi), ses `run` ne font rien (un message, une fois), et le jeu continue.
- **Rechargement à chaud** (debug et dev) : modifiez le fichier pendant que le jeu tourne, le programme est recompilé et
  remplacé à l'image suivante, le même `Compute`. S'il ne compile plus, l'ancien reste. Un programme qui n'avait pas compilé
  est recompilé quand son fichier change.
- **Version finale** (`make release`, `orosmo build --release`) : `orosmo-assets` copie les sources des shaders dans
  `bin/release/assets/` ; le jeu les compile à leur premier chargement, puis les lit du cache de shaders de l'utilisateur.

## Matériel

Les calculs demandent `compute` et des tampons de stockage (`Capabilities`) : Vulkan et OpenGL 4.3 les ont.
`computeAvailable()` le dit ; sinon `compute`, `gpuBuffer`, `gpuImage` et `addEffect` refusent avec un message et rendent des
poignées vides. Un nombre de groupes au-delà de ce que permet la carte est refusé aussi.

## Durée de vie

Tout ce qu'une scène crée (programmes, tampons, images, effets, plans) est **libéré quand on la quitte** ; ce qu'un `Monitor`
crée vit avec lui. Une poignée gardée après devient vide (`if (tampon)` est faux, un appel ne fait rien et le dit une fois).
Au rechargement du code d'une scène : `keep` garde tout (la scène ne change pas) ; un redémarrage libère et `start` recrée.

## Déterminisme

Un calcul en float sur le GPU **ne donne pas le même résultat, au bit près, sur deux cartes ou deux pilotes** (ordre des
opérations, `fma`, précision des fonctions). Pour un résultat identique partout (rejeu, réseau) : calculez en **entiers** ou
en virgule fixe (`int`, `uint`, `R32UI`), évitez les atomiques sur des float. Le moteur ne met ni hasard ni horloge dans vos
calculs : le temps ou une graine se passent par `set`, explicitement.

## Voir aussi

- [L'API simple](/guides/application/api-simple/)
- [Écrire et recharger des shaders](/guides/avance/shaders/)
- [Plugin de rendu](/guides/avance/plugin-de-rendu/) : un calcul dans le graphe de rendu, avec le RHI
