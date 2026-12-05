#!/usr/bin/env python3
"""Polices du thème argile (res/themes/argile.json) : instances statiques des polices variables de la charte du site.

Sources (dépôt google/fonts, licence SIL OFL 1.1) :
  https://github.com/google/fonts/raw/main/ofl/fraunces/Fraunces%5BSOFT,WONK,opsz,wght%5D.ttf
  https://github.com/google/fonts/raw/main/ofl/atkinsonhyperlegiblenext/AtkinsonHyperlegibleNext%5Bwght%5D.ttf

Usage (fontTools et skia-pathops, par exemple dans un venv : pip install fonttools skia-pathops) :
  python3 tools/theme_fonts.py <Fraunces[...].ttf> <AtkinsonHyperlegibleNext[wght].ttf> res/fonts

Chaque instance est figée sur les axes de la charte (titres : Fraunces 600, SOFT 100, WONK 0, opsz 24 ; texte : Atkinson
Hyperlegible Next 400 et 700), ses contours superposés sont fusionnés (le texte MSDF les suppose disjoints) et elle est réduite
aux caractères que l'interface sait afficher (ASCII, Latin-1, Latin étendu A, guillemets, tirets, points de suspension, euro).
"""
import os
import sys

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools.varLib.instancer import OverlapMode

UNICODES = (list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) +
            [0x2013, 0x2014, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2022, 0x2026, 0x2039, 0x203A, 0x20AC, 0x2212])


def rename(font, family, style):
    names = font["name"]
    for name_id in (16, 17, 21, 22, 25):
        names.removeNames(nameID=name_id)
    for platform, encoding, language in ((3, 1, 0x409), (1, 0, 0)):
        names.setName(family, 1, platform, encoding, language)
        names.setName(style, 2, platform, encoding, language)
        names.setName(f"{family} {style}", 4, platform, encoding, language)
        names.setName(f"{family.replace(' ', '')}-{style}", 6, platform, encoding, language)
    if "STAT" in font:
        del font["STAT"]


def make(source, axes, output, family, style):
    font = instancer.instantiateVariableFont(TTFont(source), axes, overlap=OverlapMode.REMOVE)
    rename(font, family, style)
    options = subset.Options()
    options.layout_features = ["kern", "liga"]
    options.name_IDs = ["*"]
    options.notdef_outline = True
    options.hinting = False
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=UNICODES)
    subsetter.subset(font)
    if "DSIG" in font:
        del font["DSIG"]
    font.save(output)
    print(f"{output} : {os.path.getsize(output)} octets")


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    fraunces, atkinson, out = sys.argv[1:]
    make(fraunces, {"opsz": 24, "wght": 600, "SOFT": 100, "WONK": 0}, os.path.join(out, "Fraunces-SemiBold.ttf"), "Fraunces", "SemiBold")
    make(atkinson, {"wght": 400}, os.path.join(out, "AtkinsonHyperlegibleNext-Regular.ttf"), "Atkinson Hyperlegible Next", "Regular")
    make(atkinson, {"wght": 700}, os.path.join(out, "AtkinsonHyperlegibleNext-Bold.ttf"), "Atkinson Hyperlegible Next", "Bold")
    return 0


if __name__ == "__main__":
    sys.exit(main())
