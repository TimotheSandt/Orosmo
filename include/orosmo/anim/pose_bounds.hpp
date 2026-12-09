// M10 L8 (G621) : boîte englobante d'un modèle POSÉ, sans relire les sommets déformés (le skinning GPU les écrit sur le GPU).
// Chaque os reçoit, une fois, la boîte des sommets qu'il influence dans son repère au repos (inverseBind × sommet) ; un nœud non
// skinné qui porte un maillage, la boîte de ses primitives. Pour une pose, chaque boîte est posée par la matrice monde de son nœud :
// la réunion contient tout sommet déformé (un sommet mélangé entre plusieurs os est dans l'enveloppe de ses positions par os).
// Sert à cadrer l'ombre dédiée d'un modèle animé (app::SceneRenderSystem). Déterministe (règle 9).
#pragma once

#include "orosmo/assets/model.hpp"
#include "orosmo/core/math.hpp"
#include "orosmo/renderer/culling.hpp"

#include <span>
#include <vector>

namespace orosmo::anim
{

struct PoseBoundsPart
{
    int node = -1;       // nœud dont la matrice monde pose la boîte (os, ou nœud non skinné)
    renderer::Aabb box;  // repère de ce nœud au repos
};

// Parties de `model` (une par os qui influence au moins un sommet, une par nœud non skinné qui porte un maillage).
std::vector<PoseBoundsPart> poseBoundsParts(const assets::Model &model);
// Boîte (repère du modèle) des parties posées par `world` (matrices monde de la pose, `worldMatrices`) ; vide (Aabb::empty) sans
// partie. Une partie dont le nœud est hors de `world` est ignorée.
renderer::Aabb poseBounds(std::span<const PoseBoundsPart> parts, std::span<const core::Mat4> world);

} // namespace orosmo::anim
