---
title: "L'API simple : un jeu en scènes"
description: "Écrire un jeu avec oro::Game et oro::Scene : formes, lumières, clavier et manette, physique à rythme fixe, changement de scène et données conservées."
sidebar:
  order: 1
---

La façon la plus courte d'écrire un jeu : un seul en-tête, `<orosmo/orosmo.hpp>`, et des **scènes**. Cette couche s'appuie
sur [`app::Application`](/guides/application/facade/), qui reste accessible par `app()` pour les besoins précis.

## Un jeu complet

```cpp
#include <orosmo/orosmo.hpp>
using namespace oro;

struct Level : Scene
{
    Entity ball{};
    float speedY = 0.0f;

    void start() override // une fois, à l'entrée dans la scène
    {
        ball = sphere({.position = {0, 3, 0}, .color = Color::orange});
        plane({.size = {10, 1, 10}, .color = Color::green});
        sunLight({-0.6f, -0.8f, -0.5f});
        ambientLight(0.3f);
        placeCamera({0, 3, 8}, {0, 1, 0});
    }

    void fixedUpdate(float dt) override // la physique : rythme fixe, quel que soit l'affichage
    {
        speedY -= 9.81f * dt;
        position(ball).y += speedY * dt;
        if (position(ball).y < 0.5)
        {
            position(ball).y = 0.5;
            speedY = -speedY * 0.8f;
        }
    }

    void update([[maybe_unused]] float dt) override // une fois par image
    {
        if (keyPressed(Key::Space) || padPressed(Pad::A))
            speedY = 5.0f;
        if (keyPressed(Key::Escape))
            quit();
    }
};

int main(int argc, char **argv)
{
    Game game("Balle", argc, argv);
    game.addScene<Level>("level");
    return game.run("level");
}
```

Le moteur n'a pas de moteur physique : la gravité et les collisions sont les vôtres, comme ci-dessus.

## Une scène

| Fonction | Quand |
| --- | --- |
| `start()` | une fois, à l'entrée : créer les objets (pas dans le constructeur) |
| `fixedUpdate(dt)` | à rythme fixe : mouvements, collisions, règles |
| `update(dt)` | une fois par image : caméra, effets, interface |
| `stop()` | une fois, avant la destruction |

- **Objets** : `cube`, `sphere`, `plane` (`position`, `size`, `color`), `position(e)`, `setRotation`, `setScale`, `destroy`.
  Ne gardez pas la référence rendue par `position(e)` : créer ou détruire un objet la déplace.
- **Lumières et caméra** : `sunLight`, `pointLight`, `ambientLight`, `placeCamera`.
- **Entrées** : `keyDown` / `keyPressed` / `keyReleased`, `mouseDown`, `mousePosition`, `padDown` / `padPressed`,
  `leftStick`, `rightStick`. Un appui lu dans `fixedUpdate` n'est vu que par un seul pas.

## Plusieurs scènes

```cpp
game.addScene<Menu>("menu");
game.addScene<Level>("level");
return game.run("menu");
```

`changeScene("level")` prend effet au début de l'image suivante. La scène quittée est détruite avec ses objets, ses lumières
et sa vue. Ce qui doit survivre (score, inventaire, réglages) va dans `data<T>()` :

```cpp
struct Save { int score = 0; };
data<Save>().score += 10;
```

## Rythme de la physique

60 pas par seconde par défaut. `game.setPhysicsRate(120)` change le rythme de toutes les scènes ; `setPhysicsRate(200)` dans
une scène ne vaut que pour elle. Une partie qui change de rythme ne peut pas être rejouée à l'identique.

## Interface

Avec une vue [`.cui`](/guides/interface/langage-cui/) : `showView(cui::HudView{.state = &state})` pour un affichage en jeu,
`showMenu(...)` pour un menu que la manette parcourt (croix ou stick, A, B). `hideView()` la retire.

## Limites

- Pas de lissage entre deux pas de physique : un écran plus rapide montre de petits à-coups.
- Modèles animés, textures et sauvegarde passent encore par `app()`.
- Modifier le code d'une scène demande de reconstruire et relancer le programme.
