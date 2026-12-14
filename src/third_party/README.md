# third_party

Pas de code tiers copié ici. `stb_image.cpp` instancie l'implémentation de `stb_image` (`STB_IMAGE_IMPLEMENTATION`) pour que l'en-tête `stb_image.h`, fourni par le paquet `libstb-dev` (apt) ou vcpkg, soit lié une seule fois.

Les dépendances sont gérées par apt/vcpkg : voir [README.md](../../README.md) et `vcpkg.json`. Aucun dossier `third_party/` à la racine n'est nécessaire tant qu'aucune bibliothèque n'est copiée dans le dépôt.

xatlas (UV2 des lightmaps, M10 L7c-1, A138) vient aussi de vcpkg, par un overlay port du dépôt (`tools/vcpkg-ports/xatlas`, déclaré dans `vcpkg-configuration.json`) : un portfile qui télécharge un commit figé de jpcy/xatlas et vérifie son SHA512. Aucun code de xatlas n'est copié ici ; `src/assets/lightmap_uv.cpp` inclut `<xatlas.h>` et le moteur lie `-lxatlas`.

`cgltf.cpp` fait de même pour `cgltf.h` et `cgltf_write.h` (lecture et écriture glTF, vcpkg `cgltf`, M6 lot B, A70).
