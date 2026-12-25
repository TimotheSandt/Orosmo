# Mentions de licences tierces

Orosmo est distribué sous licence Apache 2.0 (`LICENSE`). Les dépendances installées par apt ou vcpkg gardent leurs propres
licences (voir `vcpkg.json` et `src/third_party/README.md`) ; ce fichier liste le code tiers **porté dans le dépôt**, avec la mention
que sa licence demande de conserver.

## AMD FidelityFX Super Resolution 1 (FSR1)

- Origine : `ffx_fsr1.h` et `ffx_a.h`, version 1.20210629, dépôt GPUOpen-Effects/FidelityFX-FSR d'AMD.
- Portage (M10 bis L4b, REN-20b, A139 Q5) : version 32 bits (`*F`) d'EASU (`FsrEasuTapF`, `FsrEasuSetF`, `FsrEasuF`) et de RCAS
  (`FsrRcasF`), et les fonctions de `ffx_a.h` qu'elles appellent, réécrites en GLSL 450 :
  `shaders/rhi/post/fsr1_common.glsl`, `shaders/rhi/post/fsr1_easu.frag`, `shaders/rhi/post/fsr1_rcas.frag`. Chaque fichier garde
  l'en-tête de licence d'AMD. Les formules de `FsrEasuCon` et `FsrRcasCon` sont reprises en C++ dans `src/renderer/fsr1.cpp`.
  Écarts du port : voir l'en-tête de chaque shader.

```
Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files(the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions :
The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

Les approximations de flottants de `ffx_a.h` (`APrxLoRcpF1`, `APrxMedRcpF1`, `APrxLoRsqF1`, dans `fsr1_common.glsl`) portent en
plus la mention suivante :

```
MIT LICENSE
Copyright (c) 2014 Michal Drobot (for concepts used in "FLOAT APPROXIMATIONS").
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```
