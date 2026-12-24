# film-grain

Grain de film par-dessus l'image de la scène. Module livré avec le moteur, et exemple complet d'addon : shader, texture, composant, rappel.

```bash
orosmo addon add film-grain     # le grain apparaît à la construction suivante
```

- **Réglages** : composant `film_grain.FilmGrain` (`intensity`, `size`) sur une entité ; sans lui, 0,2 et 1,5 pixel. À 0, aucune passe.
- **Place** : après le tonemapping, en une passe plein écran qui écrit par mélange, sans copie de l'image.
- **Déterminisme** : le grain ne dépend que du numéro de l'image. Même jeu, mêmes images.
- **Dépend de** `app` et `renderer` ; aucun autre module.
- `res/grain.png` (128 × 128, bruit uniforme) est écrit par `python3 tools/film_grain_texture.py`.
