#version 450
// REN-20b (M10 bis L4b) : FSR1, passe 1/2, EASU (Edge Adaptive Spatial Upsampling). Port en GLSL 450 de la version 32 bits non
// empaquetée de `ffx_fsr1.h` (AMD FidelityFX Super Resolution 1, v1.20210629 : FsrEasuTapF, FsrEasuSetF, FsrEasuF), licence MIT
// ci-dessous (voir aussi THIRD_PARTY_NOTICES.md). Les calculs et l'ordre des opérations sont ceux d'AMD ; écarts du port :
//   - les constantes (FsrEasuCon) arrivent en flottants par les push constants (AMD : AU4 réinterprétés en flottants), calculées
//     sur le CPU par `orosmo::renderer::fsr1EasuConstants`, et con3.zw (inutilisé par AMD) porte la taille de sortie ;
//   - shader de fragments (AMD : compute) : la position entière du pixel de sortie vient de `uv` (repère du RHI, A26 : ligne 0 =
//     haut, comme la convention d'AMD) ;
//   - l'alpha n'est pas traité par EASU : il est pris à l'échantillonnage bilinéaire de la source (comme la copie bilinéaire).
//   - G1432 : les texels b, c, n et o par texelFetch, pas par les gathers p0 et p3 (con3.xy ne sert plus).
//
//==============================================================================================================================
// FidelityFX Super Resolution Sample
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//==============================================================================================================================
#include "fsr1_common.glsl"

layout(set = 1, binding = 0) uniform sampler2D source; // image tonemappée (LDR) à la résolution de rendu, bords bornés

layout(push_constant) uniform Push
{
    vec4 con0; // FsrEasuCon : pixel de sortie → pixel de la source (échelle, décalage)
    vec4 con1; // 1 / taille de la source, décalage du premier gather
    vec4 con2; // décalages des gathers 1 et 2 depuis le premier
    vec4 con3; // xy : décalage du gather 3 ; zw : taille de sortie (ajout du port)
} pc;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 FragColor;

// Rappels d'entrée d'AMD (FsrEasuRF/GF/BF) : gather4 d'un canal autour de `p`.
vec3 FsrEasuTexel(ivec2 p) { return texelFetch(source, clamp(p, ivec2(0), textureSize(source, 0) - 1), 0).rgb; }
vec4 FsrEasuRF(vec2 p) { return textureGather(source, p, 0); }
vec4 FsrEasuGF(vec2 p) { return textureGather(source, p, 1); }
vec4 FsrEasuBF(vec2 p) { return textureGather(source, p, 2); }

// Filtering for a given tap for the scalar.
void FsrEasuTapF(inout vec3 aC, // Accumulated color, with negative lobe.
                 inout float aW, // Accumulated weight.
                 vec2 off,       // Pixel offset from resolve position to tap.
                 vec2 dir,       // Gradient direction.
                 vec2 len,       // Length.
                 float lob,      // Negative lobe strength.
                 float clp,      // Clipping point.
                 vec3 c)         // Tap color.
{
    // Rotate offset by direction.
    vec2 v;
    v.x = (off.x * (dir.x)) + (off.y * dir.y);
    v.y = (off.x * (-dir.y)) + (off.y * dir.x);
    // Anisotropy.
    v *= len;
    // Compute distance^2.
    float d2 = v.x * v.x + v.y * v.y;
    // Limit to the window as at corner, 2 taps can easily be outside.
    d2 = min(d2, clp);
    // Approximation of lancos2 without sin() or rcp(), or sqrt() to get x.
    //  (25/16 * (2/5 * x^2 - 1)^2 - (25/16 - 1)) * (1/4 * x^2 - 1)^2
    //  |_______________________________________|   |_______________|
    //                   base                             window
    // The general form of the 'base' is,
    //  (a*(b*x^2-1)^2-(a-1))
    // Where 'a=1/(2*b-b^2)' and 'b' moves around the negative lobe.
    float wB = (2.0 / 5.0) * d2 + (-1.0);
    float wA = lob * d2 + (-1.0);
    wB *= wB;
    wA *= wA;
    wB = (25.0 / 16.0) * wB + (-(25.0 / 16.0 - 1.0));
    float w = wB * wA;
    // Do weighted average.
    aC += c * w;
    aW += w;
}

// Accumulate direction and length.
void FsrEasuSetF(inout vec2 dir, inout float len, vec2 pp, bool biS, bool biT, bool biU, bool biV, float lA, float lB, float lC, float lD,
                 float lE)
{
    // Compute bilinear weight, branches factor out as predicates are compiler time immediates.
    //  s t
    //  u v
    float w = 0.0;
    if (biS) w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT) w = pp.x * (1.0 - pp.y);
    if (biU) w = (1.0 - pp.x) * pp.y;
    if (biV) w = pp.x * pp.y;
    // Direction is the '+' diff.
    //    a
    //  b c d
    //    e
    // Then takes magnitude from abs average of both sides of 'c'.
    // Length converts gradient reversal to 0, smoothly to non-reversal at 1, shaped, then adding horz and vert terms.
    float dc = lD - lC;
    float cb = lC - lB;
    float lenX = max(abs(dc), abs(cb));
    lenX = APrxLoRcpF1(lenX);
    float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = ASatF1(abs(dirX) * lenX);
    lenX *= lenX;
    len += lenX * w;
    // Repeat for the y axis.
    float ec = lE - lC;
    float ca = lC - lA;
    float lenY = max(abs(ec), abs(ca));
    lenY = APrxLoRcpF1(lenY);
    float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = ASatF1(abs(dirY) * lenY);
    lenY *= lenY;
    len += lenY * w;
}

void FsrEasuF(out vec3 pix,
              uvec2 ip, // Integer pixel position in output.
              vec4 con0, // Constants generated by FsrEasuCon().
              vec4 con1, vec4 con2, vec4 con3)
{
    // Get position of 'f'.
    vec2 pp = vec2(ip) * con0.xy + con0.zw;
    vec2 fp = floor(pp);
    pp -= fp;
    // 12-tap kernel.
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    // Gather 4 ordering.
    //  a b
    //  r g
    // For packed FP16, need either {rg} or {ab} so using the following setup for gather in all versions,
    //    a b    <- unused (z)
    //    r g
    //  a b a b
    //  r g r g
    //    a b
    //    r g    <- unused (z)
    // Allowing dead-code removal to remove the 'z's.
    vec2 p0 = fp * con1.xy + con1.zw;
    // These are from p0 to avoid pulling two constants on pre-Navi hardware.
    vec2 p1 = p0 + con2.xy;
    vec2 p2 = p0 + con2.zw;
    // Écart du port (G1432) : b, c, n et o par quatre lectures d'un texel entier au lieu des six gathers p0 et p3, dont la moitié des
    // composantes ne servait pas, mais occupait assez de registres pour interdire le SIMD16 au compilateur d'Intel. Mêmes texels.
    ivec2 texelF = ivec2(fp);
    vec3 tapB = FsrEasuTexel(texelF + ivec2(0, -1));
    vec3 tapC = FsrEasuTexel(texelF + ivec2(1, -1));
    vec3 tapN = FsrEasuTexel(texelF + ivec2(0, 2));
    vec3 tapO = FsrEasuTexel(texelF + ivec2(1, 2));
    vec4 ijfeR = FsrEasuRF(p1);
    vec4 ijfeG = FsrEasuGF(p1);
    vec4 ijfeB = FsrEasuBF(p1);
    vec4 klhgR = FsrEasuRF(p2);
    vec4 klhgG = FsrEasuGF(p2);
    vec4 klhgB = FsrEasuBF(p2);
    // Simplest multi-channel approximate luma possible (luma times 2, in 2 FMA/MAD).
    vec4 ijfeL = ijfeB * vec4(0.5) + (ijfeR * vec4(0.5) + ijfeG);
    vec4 klhgL = klhgB * vec4(0.5) + (klhgR * vec4(0.5) + klhgG);
    // Rename.
    float bL = tapB.b * 0.5 + (tapB.r * 0.5 + tapB.g);
    float cL = tapC.b * 0.5 + (tapC.r * 0.5 + tapC.g);
    float iL = ijfeL.x;
    float jL = ijfeL.y;
    float fL = ijfeL.z;
    float eL = ijfeL.w;
    float kL = klhgL.x;
    float lL = klhgL.y;
    float hL = klhgL.z;
    float gL = klhgL.w;
    float oL = tapO.b * 0.5 + (tapO.r * 0.5 + tapO.g);
    float nL = tapN.b * 0.5 + (tapN.r * 0.5 + tapN.g);
    // Accumulate for bilinear interpolation.
    vec2 dir = vec2(0.0);
    float len = 0.0;
    FsrEasuSetF(dir, len, pp, true, false, false, false, bL, eL, fL, gL, jL);
    FsrEasuSetF(dir, len, pp, false, true, false, false, cL, fL, gL, hL, kL);
    FsrEasuSetF(dir, len, pp, false, false, true, false, fL, iL, jL, kL, nL);
    FsrEasuSetF(dir, len, pp, false, false, false, true, gL, jL, kL, lL, oL);
    // Normalize with approximation, and cleanup close to zero.
    vec2 dir2 = dir * dir;
    float dirR = dir2.x + dir2.y;
    bool zro = dirR < (1.0 / 32768.0);
    dirR = APrxLoRsqF1(dirR);
    dirR = zro ? 1.0 : dirR;
    dir.x = zro ? 1.0 : dir.x;
    dir *= vec2(dirR);
    // Transform from {0 to 2} to {0 to 1} range, and shape with square.
    len = len * 0.5;
    len *= len;
    // Stretch kernel {1.0 vert|horz, to sqrt(2.0) on diagonal}.
    float stretch = (dir.x * dir.x + dir.y * dir.y) * APrxLoRcpF1(max(abs(dir.x), abs(dir.y)));
    // Anisotropic length after rotation,
    //  x := 1.0 lerp to 'stretch' on edges
    //  y := 1.0 lerp to 2x on edges
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 + (-0.5) * len);
    // Based on the amount of 'edge',
    // the window shifts from +/-{sqrt(2.0) to slightly beyond 2.0}.
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    // Set distance^2 clipping point to the end of the adjustable window.
    float clp = APrxLoRcpF1(lob);
    // Accumulation mixed with min/max of 4 nearest.
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    vec3 min4 = min(AMin3F3(vec3(ijfeR.z, ijfeG.z, ijfeB.z), vec3(klhgR.w, klhgG.w, klhgB.w), vec3(ijfeR.y, ijfeG.y, ijfeB.y)),
                    vec3(klhgR.x, klhgG.x, klhgB.x));
    vec3 max4 = max(AMax3F3(vec3(ijfeR.z, ijfeG.z, ijfeB.z), vec3(klhgR.w, klhgG.w, klhgB.w), vec3(ijfeR.y, ijfeG.y, ijfeB.y)),
                    vec3(klhgR.x, klhgG.x, klhgB.x));
    // Accumulation.
    vec3 aC = vec3(0.0);
    float aW = 0.0;
    FsrEasuTapF(aC, aW, vec2(0.0, -1.0) - pp, dir, len2, lob, clp, tapB); // b
    FsrEasuTapF(aC, aW, vec2(1.0, -1.0) - pp, dir, len2, lob, clp, tapC); // c
    FsrEasuTapF(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijfeR.x, ijfeG.x, ijfeB.x)); // i
    FsrEasuTapF(aC, aW, vec2(0.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijfeR.y, ijfeG.y, ijfeB.y));  // j
    FsrEasuTapF(aC, aW, vec2(0.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijfeR.z, ijfeG.z, ijfeB.z));  // f
    FsrEasuTapF(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijfeR.w, ijfeG.w, ijfeB.w)); // e
    FsrEasuTapF(aC, aW, vec2(1.0, 1.0) - pp, dir, len2, lob, clp, vec3(klhgR.x, klhgG.x, klhgB.x));  // k
    FsrEasuTapF(aC, aW, vec2(2.0, 1.0) - pp, dir, len2, lob, clp, vec3(klhgR.y, klhgG.y, klhgB.y));  // l
    FsrEasuTapF(aC, aW, vec2(2.0, 0.0) - pp, dir, len2, lob, clp, vec3(klhgR.z, klhgG.z, klhgB.z));  // h
    FsrEasuTapF(aC, aW, vec2(1.0, 0.0) - pp, dir, len2, lob, clp, vec3(klhgR.w, klhgG.w, klhgB.w));  // g
    FsrEasuTapF(aC, aW, vec2(1.0, 2.0) - pp, dir, len2, lob, clp, tapO);  // o
    FsrEasuTapF(aC, aW, vec2(0.0, 2.0) - pp, dir, len2, lob, clp, tapN);  // n
    // Normalize and dering.
    pix = min(max4, max(min4, aC * vec3(ARcpF1(aW))));
}

void main()
{
    const vec2 outputSize = pc.con3.zw;
    const uvec2 ip = uvec2(clamp(uv * outputSize, vec2(0.0), outputSize - 1.0));
    vec3 color;
    FsrEasuF(color, ip, pc.con0, pc.con1, pc.con2, pc.con3);
    FragColor = vec4(color, texture(source, uv).a);
}
