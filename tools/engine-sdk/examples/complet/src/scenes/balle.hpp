// La physique à rythme fixe : `fixedUpdate` ne dépend pas de la vitesse de l'écran.
// Le moteur n'a pas de moteur physique : gravité et rebonds sont écrits ici.
#pragma once

#include <orosmo/orosmo.hpp>
#include <orosmo/assets/model.hpp>        // pour fabriquer un maillage (niveaux de détail)
#include <orosmo/renderer/mesh_builder.hpp>

#include "HudView.gen.h"
#include "hud_state.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

// Une sphère en `model` : les maillages simplifiés d'un niveau de détail se fabriquent ici, sans fichier à télécharger.
// `rings` bandes de latitude et `segments` tranches : plus ils sont petits, plus la sphère est grossière.
inline orosmo::assets::Model sphereModel(oro::Color color, std::uint32_t rings, std::uint32_t segments)
{
    namespace as = orosmo::assets;
    orosmo::renderer::MeshBuilder builder;
    builder.addSphere(glm::vec3(0.5f), glm::vec4(1.0f), glm::vec3(0.0f), rings, segments); // diamètre 1 m
    as::MeshPrimitive primitive;
    for (const auto &vertex : builder.vertices())
    {
        primitive.positions.push_back(vertex.position);
        primitive.normals.push_back(vertex.normal);
        primitive.uv0.push_back(vertex.uv);
    }
    primitive.indices = builder.indices();
    primitive.material = 0;
    as::Model model;
    model.meshes.push_back({"sphere", {primitive}});
    model.materials.push_back({});
    model.materials.back().baseColorFactor = {color.r, color.g, color.b, color.a};
    model.materials.back().metallicFactor = 0.0f;
    model.nodes.resize(1);
    model.nodes[0].mesh = 0;
    model.scenes.push_back({"scene", {0}});
    model.defaultScene = 0;
    return model;
}

struct Balle : oro::Scene
{
    HudState hud;
    std::vector<oro::Entity> balles{};
    std::vector<float> vitesseY {}; // vitesse verticale de chaque balle
    std::vector<char> choc {}; // 1 : cette balle vient de rebondir (le son se joue dans `update`)
    std::atomic<int> rebonds{0}; // compté par plusieurs fils pendant la physique
    std::atomic<int> secondes{0}; // écrit par un autre fil : atomique
    // Ce qui continue quand le code est rechargé (F5) ; le reste repart de sa valeur ci-dessus.
    OROSMO_KEEP(hud, balles, vitesseY, choc, rebonds, secondes)

    // Les actions de la scène : ce que le joueur veut faire, à part des touches qui le disent.
    static void actions(oro::Actions &a)
    {
        using namespace oro;
        a.add("sauter", {Key::Space, Pad::A});
        a.add("caisse", {Key::C, Pad::X});
        a.add("ajouter", {Key::Enter, Pad::Y});
    }

    // Les sons de la scène, déclarés comme les actions et lus au démarrage de la scène (un fichier absent arrête le jeu tout
    // de suite, pas au premier rebond), puis joués par leur nom : `playSoundAt("rebond", ...)`. Le rebond se joue souvent, et
    // parfois pour beaucoup de balles en même temps : au même endroit (moins d'un mètre), trois au plus sont lancés en 50 ms,
    // les suivants sont ignorés ; huit au plus s'entendent à la fois (le plus ancien est coupé). `soundStats("rebond")` dit
    // combien ont été ignorés, pour régler ces valeurs.
    static void sounds(oro::Sounds &s)
    {
        s.add("rebond", "sons/rebond.ogg", {.volume = 0.6f, .cooldown = 0.05f, .radius = 1.0f, .maxVoices = 8, .maxPerCooldown = 3});
    }

    // Ce que la scène utilisera, lu et fait à l'avance par `prepareScene("balle")` (le menu l'appelle dès son ouverture) : le
    // changement de scène ne lit alors aucun fichier. Les sons déclarés plus haut sont ajoutés tout seuls. Les sphères
    // fabriquées par le programme (`sphereModel`) ne sont pas des fichiers : elles sont faites au démarrage, comme avant.
    static void preload(oro::Preload &p)
    {
        p.group("rochers");       // loadGroup("rochers")
        p.object("props/rocher"); // object("props/rocher", ...)
    }

    void start() override
    {
        using namespace oro;
        setPhysicsRate(240); // cette scène seulement

        // Une balle : `setShadow` rend l'objet, `push_back` le garde. Ce que l'on ne nomme pas ne change pas :
        // une sphère projette et reçoit déjà son ombre, `Shadow::Dynamic | Shadow::Receive` le dit seulement.
        balles.push_back(
            sphere({
                .position = {0.0f, 4.0f, 0.0f},
                .color = Color::orange
            })
            .setShadow(Shadow::Dynamic | Shadow::Receive)
            .setName("balle") // un nom : `objects()`, `find("balle")` et les outils de debug (F12) le montrent
            // Niveau de détail de l'OMBRE d'une forme : au-delà de 20 m, un maillage plus grossier la projette.
            .setShadowLod({{mesh(sphereModel(Color::white, 6, 8)), 20.0f}})
        );
        vitesseY.push_back(0.0f);
        choc.push_back(0);

        // Le décor est un groupe : les réglages du groupe valent pour tous ses objets, sauf ceux qui choisissent autrement.
        // Fixe : son ombre est dessinée une fois et gardée (voir la lumière plus bas). Pas d'ombre au-delà de 60 m.
        Group decor = group("decor");
        decor.setShadow(Shadow::Static).setShadowMaxDistance(60.0f);
        decor.plane({
            .size = {12.0f, 1.0f, 12.0f},
            .color = Color::green
        }); // un sol ne projette pas d'ombre, il la reçoit : `Static` ne change que cela
        decor.plane({
            .position = {0.0f, 0.0f, -21.0f},
            .size = {14.0f, 1.0f, 30.0f},
            .color = Color::green
        }); // le prolongement du sol, sous les bornes
        decor.cube({
            .position = {-3.0f, 0.5f, -2.0f},
            .color = Color::blue
        });
        decor.cube({
            .position = {3.0f, 0.75f, -1.0f},
            .size = {1.0f, 1.5f, 1.0f},
            .color = Color::purple
        }).setShadow(Shadow::Dedicated).setName("tour"); // son choix à lui : une ombre plus nette, malgré le groupe

        // Niveaux de détail du MAILLAGE : seuls les `model` en ont (une forme n'a qu'un maillage, sauf pour son ombre, plus haut).
        // Le groupe donne les mêmes niveaux à toutes les bornes : plus de 12 m, un maillage moyen ; plus de 25 m, un grossier.
        // Leur ombre est projetée par un maillage plus simple encore, dès 10 m.
        Group bornes = group("bornes");
        bornes.setLod({{mesh(sphereModel(Color::red, 8, 12)), 12.0f}, {mesh(sphereModel(Color::red, 4, 6)), 25.0f}})
              .setShadowLod({{mesh(sphereModel(Color::red, 4, 6)), 10.0f}, {mesh(sphereModel(Color::red, 3, 4)), 25.0f}});
        for (int i = 0; i < 4; ++i)
            bornes.model(sphereModel(Color::red, 24, 48), {
                .position = {-5.0f + 3.0f * static_cast<float>(i), 0.5f, -5.0f - 8.0f * static_cast<float>(i)}
            });

        // Objets et groupes décrits par des FICHIERS (dossier assets/ du projet) : un seul appel règle maillage, texture, niveaux
        // de détail et ombres. En debug, le jeu lit les JSON tels quels (on les modifie, on relance) ; en release (`make release`),
        // les fichiers `.asset` compilés, rangés de la même façon à côté du programme (bin/release/assets/).
        //   - rochers.group.json : trois rochers et une borne, placés dans le groupe ; ses `defaults` (pas d'ombre au-delà de 50 m)
        //     deviennent les réglages du `Group` rendu, sauf ce qu'un objet écrit lui-même (la borne : une ombre dédiée) ;
        //   - props/rocher.object.json : un glTF, une texture de secours, un niveau de détail en fichier et un fabriqué
        //     (`autoLod`), un maillage plus simple pour l'ombre.
        Group rochers = loadGroup("rochers"); // à l'emplacement écrit dans le fichier
        rochers.setPosition(rochers.position() + Position{0.0, 0.0, -1.0}); // le code peut le déplacer ensuite
        object("props/rocher", {.position = {4.5f, 0.3f, -3.0f}, .scale = Vec3{0.8f}}).setName("gros rocher"); // un objet seul, hors groupe

        // Ombres en cache : celles du décor fixe sont dessinées une fois et gardées, seules les balles sont redessinées.
        sunLight({-0.5f, -0.8f, -0.4f})
            .setShadow(Shadow::Cached)
            .setShadowResolution(2048);
        ambientLight(0.3f);
        placeCamera({0.0f, 3.5f, 9.0f}, {0.0f, 1.5f, 0.0f});

        hud.titre = "La balle";
        hud.aide = "Espace : relancer  Entrée : balle  C : caisse  Échap : menu";
        // Un fil propre à la scène : répété ici toutes les secondes, arrêté tout seul quand on quitte la scène.
        every(1.0f, [this] { ++secondes; });
        showView(cui::HudView{.state = &hud}); // showView : un affichage, la manette reste au jeu
    }

    // Après un rechargement qui a gardé les valeurs : les fils (`every`) ont été arrêtés, on relance celui-ci.
    void reloaded() override { every(1.0f, [this] { ++secondes; }); }


    // La physique : toujours le même `dt` (ici 1/240 s). `parallelFor` répartit les balles entre plusieurs fils : chacun
    // ne touche qu'à SA balle, rien n'est créé ni détruit pendant ce temps, et le compteur partagé est atomique.
    void fixedUpdate(float dt) override
    {
        parallelFor(balles.size(), [&](std::size_t i) {
            vitesseY[i] -= 9.81f * dt;
            oro::Position &p = position(balles[i]);
            p.y += vitesseY[i] * dt;
            if (p.y < 0.5)
            {
                p.y = 0.5;
                if (vitesseY[i] < -1.0f)
                {
                    ++rebonds;
                    choc[i] = 1; // un son ne se joue pas depuis ce fil : on le note, `update` le jouera
                }
                vitesseY[i] = -vitesseY[i] * 0.8f; // le rebond perd de l'énergie
            }
        });
    }

    // L'affichage et les commandes.
    void update(float) override // `dt` non nommé : il ne sert pas ici
    {
        using namespace oro;
        if (started("sauter")) // started : une seule fois par appui
            std::fill(vitesseY.begin(), vitesseY.end(), 6.0f);
        for (std::size_t i = 0; i < choc.size(); ++i) // le son du rebond, à l'endroit de la balle (res/sons/LICENCES.md)
            if (choc[i])
            {
                choc[i] = 0;
                playSoundAt("rebond", positionOf(balles[i])); // le son déclaré plus haut (son nom), avec ses règles
            }
        if (started("retour")) // action commune, déclarée dans main
            changeSceneWhenReady("menu"); // le menu se prépare, la balle continue de rebondir, puis on y va
        if (started("caisse")) // une caisse de couleur au hasard
            cube({.position = {static_cast<float>(secondes % 7) - 3.0f, 0.5f, 2.0f}, .color = Color::random()}).setName("caisse");
        if (started("ajouter")) { // Ajouter une balle
            balles.push_back(sphere({.position = {0.0f, 4.0f, 0.0f}, .color = Color::random()}).setShadow(Shadow::Dynamic));
            vitesseY.push_back(0.0f);
            choc.push_back(0);
        }
        hud.ligne = "Rebonds : " + std::to_string(rebonds.load()) + 
                "    Temps : " + std::to_string(secondes.load()) + " s"
                "    Balle(s) : " + std::to_string(balles.size()) +
                "    Sons ignorés : " + std::to_string(soundStats("rebond").ignored());
    }
};
