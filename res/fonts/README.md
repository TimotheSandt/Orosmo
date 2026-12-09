# Polices

- `Roboto-Regular.ttf` : police Roboto (Google). Origine et licence à confirmer par l'auteur : la famille Roboto est publiée sous licence Apache-2.0 ; le texte de la licence n'est pas encore dans le dépôt (voir `docs/GAPS.md`).
- `AtkinsonHyperlegibleNext-Regular.ttf`, `AtkinsonHyperlegibleNext-Bold.ttf`, `Fraunces-SemiBold.ttf` : polices du thème
  `argile` (`res/themes/argile.json`, section `fonts`), les mêmes que la charte du site (`site/CHARTE.md`). Instances
  statiques des polices variables du dépôt `google/fonts` (Atkinson Hyperlegible Next 400 et 700 ; Fraunces 600, `opsz` 24,
  `SOFT` 100, `WONK` 0), contours fusionnés, réduites à ASCII, Latin-1, Latin étendu A et à la ponctuation que l'interface
  affiche : `python3 tools/theme_fonts.py <Fraunces[SOFT,WONK,opsz,wght].ttf> <AtkinsonHyperlegibleNext[wght].ttf> res/fonts`
  (fontTools 4.69 et skia-pathops ; sources et commande dans l'en-tête du script). Licence SIL Open Font License 1.1 :
  `OFL-Atkinson-Hyperlegible-Next.txt`, `OFL-Fraunces.txt`.
