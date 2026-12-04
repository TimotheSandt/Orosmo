"""Allège un WebP animé pour la vitrine (M15) : redimensionne, garde une image sur `pas`, ré-encode avec Pillow.

Usage : python3 scripts/reduire-webp-anime.py ENTREE.webp SORTIE.webp [largeur=800] [pas=2] [qualite=55]
La durée de chaque image est multipliée par `pas` : l'animation garde sa durée (2 s pour la foule qui danse).
Commande et tailles obtenues : site/README.md, « Images ».
"""
import sys

from PIL import Image, ImageSequence


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    entree, sortie = sys.argv[1], sys.argv[2]
    largeur = int(sys.argv[3]) if len(sys.argv) > 3 else 800
    pas = int(sys.argv[4]) if len(sys.argv) > 4 else 2
    qualite = int(sys.argv[5]) if len(sys.argv) > 5 else 55
    source = Image.open(entree)
    hauteur = round(source.height * largeur / source.width)
    images, durees = [], []
    for i, image in enumerate(ImageSequence.Iterator(source)):
        if i % pas:
            continue
        images.append(image.convert('RGB').resize((largeur, hauteur), Image.LANCZOS))
        durees.append(image.info.get('duration', 33) * pas)
    images[0].save(sortie, save_all=True, append_images=images[1:], duration=durees, loop=0,
                   quality=qualite, method=6)
    print(f'{sortie} : {len(images)} images {largeur}x{hauteur}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
