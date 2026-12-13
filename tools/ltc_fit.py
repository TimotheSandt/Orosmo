#!/usr/bin/env python3
"""Génère les tables LTC (Linearly Transformed Cosines) du spéculaire GGX des lumières de surface (REN-42, M10 L2).

    python3 tools/ltc_fit.py [--size N] [--samples S] [--out src/renderer/ltc_table.cpp]

Méthode : E. Heitz, J. Dupuy, S. Hill, D. Neubelt, « Real-Time Polygonal-Light Shading with Linearly Transformed Cosines »
(SIGGRAPH 2016). Réécriture indépendante de l'ajustement décrit dans l'article (aucun code ni aucune donnée copiés) : pour chaque
case (rugosité perceptuelle r, alpha = r², et x = sqrt(1 - cos θ) de la vue), on cherche la matrice M = [X Y Z] · [[m11, 0, m13],
[0, m22, 0], [0, 0, 1]] dont le cosinus transformé approche le mieux BRDF GGX × cos (Fresnel = 1, Smith corrélé), par Nelder-Mead
sur l'erreur L3 estimée par échantillonnage préférentiel mixte (LTC + GGX) sur une grille stratifiée fixe (aucun hasard : même
table à chaque exécution, règle 9). Les cases sont ajustées de la rugosité 1 vers 0 et de la vue normale vers rasante, chacune
partant de la précédente.

Sortie : une source C++ (`orosmo::renderer::kLtcTable`, données sous la licence du dépôt, Apache 2.0) ; par case, deux vec4 :
  [0] inverse de M normalisée par son élément central, (m00, m20, m02, m22) au sens ligne/colonne : la matrice GLSL est
      mat3(vec3(t.x, 0, t.y), vec3(0, 1, 0), vec3(t.z, 0, t.w)) ;
  [1] (norme = ∫ BRDF cos avec F = 1, terme de Fresnel = ∫ BRDF cos (1 - v·h)^5, 0, 0) : spéculaire = intégrale LTC ×
      (F0 × norme + (1 - F0) × fresnel)… écrit dans area_lights.glsl sous la forme F0 × (norme - fresnel) + fresnel.
Case (ligne t de la vue, colonne a de la rugosité) à l'indice t × N + a. Dépend seulement de numpy.
"""
import argparse
import math
import sys

import numpy as np

MIN_ALPHA = 1e-4


def ggx_lambda(alpha, cos_theta):
    c = np.clip(cos_theta, 1e-7, 1.0)
    tan2 = (1.0 - c * c) / (c * c)
    return 0.5 * (-1.0 + np.sqrt(1.0 + alpha * alpha * tan2))


def ggx_eval(v, l, alpha):
    """BRDF GGX × cos(l) (Fresnel = 1, Smith corrélé à la hauteur) et densité de l'échantillonnage de D (vecteurs l : (n, 3))."""
    lz = l[:, 2]
    lam_v = ggx_lambda(alpha, np.full_like(lz, v[2]))
    lam_l = ggx_lambda(alpha, lz)
    g2 = np.where(lz > 0.0, 1.0 / (1.0 + lam_v + lam_l), 0.0)
    h = v[None, :] + l
    hn = np.linalg.norm(h, axis=1)
    hn = np.where(hn > 0.0, hn, 1.0)
    h = h / hn[:, None]
    hz = np.clip(h[:, 2], 1e-7, 1.0)
    slope2 = (h[:, 0] ** 2 + h[:, 1] ** 2) / (hz * hz)
    d = 1.0 / (1.0 + slope2 / (alpha * alpha))
    d = d * d / (math.pi * alpha * alpha * hz ** 4)
    d = np.where(h[:, 2] > 0.0, d, 0.0)
    vdoth = np.abs(h @ v)
    pdf = np.abs(d * hz / 4.0 / np.maximum(vdoth, 1e-7))
    value = d * g2 / 4.0 / v[2]
    return value, pdf, h


def ggx_sample(v, alpha, u1, u2):
    phi = 2.0 * math.pi * u1
    r = alpha * np.sqrt(u2 / (1.0 - u2))
    n = np.stack([r * np.cos(phi), r * np.sin(phi), np.ones_like(r)], axis=1)
    n /= np.linalg.norm(n, axis=1)[:, None]
    return -v[None, :] + 2.0 * n * (n @ v)[:, None]


class Ltc:
    def __init__(self):
        self.m11 = 1.0
        self.m22 = 1.0
        self.m13 = 0.0
        self.x = np.array([1.0, 0.0, 0.0])
        self.y = np.array([0.0, 1.0, 0.0])
        self.z = np.array([0.0, 0.0, 1.0])
        self.amplitude = 1.0
        self.update()

    def update(self):
        basis = np.stack([self.x, self.y, self.z], axis=1)
        local = np.array([[self.m11, 0.0, self.m13], [0.0, self.m22, 0.0], [0.0, 0.0, 1.0]])
        self.m = basis @ local
        self.inv = np.linalg.inv(self.m)
        self.det = abs(np.linalg.det(self.m))

    def eval(self, l):
        lo = l @ self.inv.T
        lo /= np.linalg.norm(lo, axis=1)[:, None]
        back = lo @ self.m.T
        length = np.linalg.norm(back, axis=1)
        jacobian = self.det / length ** 3
        d = np.maximum(lo[:, 2], 0.0) / math.pi
        return self.amplitude * d / jacobian

    def sample(self, u1, u2):
        theta = np.arccos(np.sqrt(u1))
        phi = 2.0 * math.pi * u2
        lo = np.stack([np.sin(theta) * np.cos(phi), np.sin(theta) * np.sin(phi), np.cos(theta)], axis=1)
        l = lo @ self.m.T
        return l / np.linalg.norm(l, axis=1)[:, None]


def grid(samples):
    u = (np.arange(samples) + 0.5) / samples
    u1, u2 = np.meshgrid(u, u, indexing="ij")
    return u1.ravel(), u2.ravel()


def average_terms(v, alpha, u1, u2):
    l = ggx_sample(v, alpha, u1, u2)
    value, pdf, h = ggx_eval(v, l, alpha)
    ok = pdf > 0.0
    weight = np.where(ok, value / np.where(ok, pdf, 1.0), 0.0)
    norm = weight.mean()
    fresnel = (weight * (1.0 - np.maximum(h @ v, 0.0)) ** 5).mean()
    direction = (weight[:, None] * l).mean(axis=0)
    direction[1] = 0.0
    direction /= np.linalg.norm(direction)
    return norm, fresnel, direction


def fit_error(ltc, v, alpha, u1, u2):
    total = 0.0
    for l in (ltc.sample(u1, u2), ggx_sample(v, alpha, u1, u2)):
        brdf, pdf_brdf, _ = ggx_eval(v, l, alpha)
        value = ltc.eval(l)
        pdf_ltc = value / ltc.amplitude
        err = np.abs(brdf - value) ** 3
        denom = pdf_ltc + pdf_brdf
        total += np.where(denom > 0.0, err / np.where(denom > 0.0, denom, 1.0), 0.0).sum()
    return total / len(u1)


def nelder_mead(f, start, delta, tolerance, iterations):
    n = len(start)
    points = [np.array(start, dtype=float)]
    for i in range(n):
        p = np.array(start, dtype=float)
        p[i] += delta
        points.append(p)
    values = [f(p) for p in points]
    for _ in range(iterations):
        order = np.argsort(values)
        points = [points[i] for i in order]
        values = [values[i] for i in order]
        if abs(values[-1] - values[0]) <= tolerance * max(abs(values[0]), 1e-30):
            break
        centroid = np.mean(points[:-1], axis=0)
        reflected = centroid + (centroid - points[-1])
        fr = f(reflected)
        if fr < values[0]:
            expanded = centroid + 2.0 * (centroid - points[-1])
            fe = f(expanded)
            if fe < fr:
                points[-1], values[-1] = expanded, fe
            else:
                points[-1], values[-1] = reflected, fr
        elif fr < values[-2]:
            points[-1], values[-1] = reflected, fr
        else:
            outside = fr < values[-1]
            contracted = centroid + 0.5 * ((reflected if outside else points[-1]) - centroid)
            fc = f(contracted)
            if fc < (fr if outside else values[-1]):
                points[-1], values[-1] = contracted, fc
            else:
                for i in range(1, n + 1):
                    points[i] = points[0] + 0.5 * (points[i] - points[0])
                    values[i] = f(points[i])
    best = int(np.argmin(values))
    return points[best]


def fit_table(size, samples, progress):
    u1, u2 = grid(samples)
    inverse = np.zeros((size, size, 4))
    magnitude = np.zeros((size, size, 2))
    m_table = np.zeros((size, size, 3, 3))
    ltc = Ltc()
    for a in range(size - 1, -1, -1):
        roughness = a / (size - 1)
        alpha = max(roughness * roughness, MIN_ALPHA)
        for t in range(size):
            x = t / (size - 1)
            cos_theta = min(max(1.0 - x * x, 1e-4), 1.0)
            theta = min(math.acos(cos_theta), 1.5707)
            v = np.array([math.sin(theta), 0.0, math.cos(theta)])
            norm, fresnel, direction = average_terms(v, alpha, u1, u2)
            ltc.amplitude = norm
            isotropic = t == 0
            if isotropic:
                ltc.x, ltc.y, ltc.z = np.array([1.0, 0, 0]), np.array([0, 1.0, 0]), np.array([0, 0, 1.0])
                if a == size - 1:
                    ltc.m11, ltc.m22 = 1.0, 1.0
                else:
                    ltc.m11, ltc.m22 = m_table[0, a + 1, 0, 0], m_table[0, a + 1, 1, 1]
                ltc.m13 = 0.0
            else:
                ltc.x = np.array([direction[2], 0.0, -direction[0]])
                ltc.y = np.array([0.0, 1.0, 0.0])
                ltc.z = direction
            ltc.update()

            def apply(p, target=ltc, iso=isotropic):
                m11 = max(p[0], 1e-7)
                m22 = max(p[1], 1e-7)
                target.m11 = m11
                target.m22 = m11 if iso else m22
                target.m13 = 0.0 if iso else p[2]
                target.update()

            def error(p):
                apply(p)
                return fit_error(ltc, v, alpha, u1, u2)

            best = nelder_mead(error, [ltc.m11, ltc.m22, ltc.m13], 0.05, 1e-5, 100)
            apply(best)
            m = ltc.m.copy()
            m[0, 1] = m[1, 0] = m[2, 1] = m[1, 2] = 0.0
            m_table[t, a] = ltc.m
            inv = np.linalg.inv(m)
            inv /= inv[1, 1]
            inverse[t, a] = [inv[0, 0], inv[2, 0], inv[0, 2], inv[2, 2]]
            magnitude[t, a] = [norm, fresnel]
        if progress:
            print(f"ltc_fit: roughness column {size - a}/{size}", file=sys.stderr)
    return inverse, magnitude


def literal(value):
    text = "%.8g" % value
    if "." not in text and "e" not in text and "inf" not in text and "nan" not in text:
        text += ".0"
    elif "." not in text and "e" in text:
        mantissa, exponent = text.split("e")
        text = mantissa + ".0e" + exponent
    return text + "f"


def write_cpp(path, size, samples, inverse, magnitude):
    lines = [
        "// Généré par tools/ltc_fit.py (--size %d --samples %d) : ne pas modifier à la main. REN-42 (M10 L2)." % (size, samples),
        "// Tables LTC du spéculaire GGX (Heitz et al. 2016, ajustement réécrit dans ce dépôt ; licence du dépôt, Apache 2.0).",
        "// Par case (vue t, rugosité a) à l'indice t × kLtcTableSize + a : inverse normalisée (m00, m20, m02, m22), puis",
        "// (norme, Fresnel, 0, 0). Voir include/orosmo/renderer/area_light.hpp.",
        '#include "orosmo/renderer/area_light.hpp"',
        "",
        "namespace orosmo::renderer",
        "{",
        "",
        "// clang-format off",
        "const std::array<float, kLtcTableFloats> kLtcTable = {",
    ]
    for t in range(size):
        for a in range(size):
            i = inverse[t, a]
            m = magnitude[t, a]
            values = ", ".join(literal(value) for value in (i[0], i[1], i[2], i[3], m[0], m[1]))
            lines.append("    %s, 0.0f, 0.0f, // t %d, a %d" % (values, t, a))
    lines += ["};", "// clang-format on", "", "} // namespace orosmo::renderer", ""]
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--size", type=int, default=32)
    parser.add_argument("--samples", type=int, default=32)
    parser.add_argument("--out", default="src/renderer/ltc_table.cpp")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    inverse, magnitude = fit_table(args.size, args.samples, not args.quiet)
    write_cpp(args.out, args.size, args.samples, inverse, magnitude)
    print(f"ltc_fit: {args.out} ({args.size}x{args.size})")


if __name__ == "__main__":
    main()
