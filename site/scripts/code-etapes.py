#!/usr/bin/env python3
"""Génère site/src/data/code-etapes.html : 9 étapes courtes, code coloré, renvois.
Usage (depuis site/) : python3 scripts/code-etapes.py > src/data/code-etapes.html && npm run check-extraits
Marqueurs dans le code : ⟦k⟧ en fin de ligne = renvoi k (pastille + ligne éclairée) ; ⟦·k⟧ = ligne éclairée seule."""
import html, re, sys

KW = {'struct', 'void', 'override', 'static', 'using', 'namespace', 'auto', 'int', 'char', 'float', 'const', 'if',
      'else', 'return', 'for', 'true', 'false', 'import', 'view', 'var', '@Mutable', 'this'}
TYPES = {'oro', 'std', 'cui'}
TOK = re.compile(r'(?P<cm>//.*$)|(?P<st>"(?:\\.|[^"\\])*")|(?P<el>…)|(?P<pp>#\w+)|(?P<nu>\b\d+(?:\.\d+)?f?\b)'
                 r'|(?P<id>@?[A-Za-z_][A-Za-z0-9_]*)|(?P<ot>.)')


def colour(line: str, lang: str) -> str:
    out = []
    for m in TOK.finditer(line):
        k, t = m.lastgroup, m.group()
        e = html.escape(t, quote=False)
        rest = line[m.end():]
        if k == 'cm':
            out.append(f'<span class="tok-cm">{e}</span>')
        elif k == 'st':
            cls = 'tok-ty' if lang == 'json' and re.match(r'\s*:', rest) else 'tok-st'
            out.append(f'<span class="{cls}">{e}</span>')
        elif k == 'el':
            out.append('<span class="tok-el" title="code omis">…</span>')
        elif k == 'pp':
            out.append(f'<span class="tok-pp">{e}</span>')
        elif k == 'nu':
            out.append(f'<span class="tok-nu">{e}</span>')
        elif k == 'id':
            if t in KW:
                out.append(f'<span class="tok-kw">{e}</span>')
            elif re.fullmatch(r'[A-Z][A-Z0-9_]+', t) and '_' in t and rest.startswith('('):
                out.append(f'<span class="tok-fn">{e}</span>')
            elif t[0].isupper() or t in TYPES:
                out.append(f'<span class="tok-ty">{e}</span>')
            elif lang != 'json' and re.match(r'(?:<[A-Za-z:]+>)?\(', rest):
                out.append(f'<span class="tok-fn">{e}</span>')
            else:
                out.append(e)
        else:
            out.append(e)
    return ''.join(out)


STEPS = [
    dict(tab='Le jeu', title='Le jeu : réglages et première scène', blocks=[
        ('src/main.cpp', 'c-s1', 'cpp', '''\
#include <orosmo/orosmo.hpp> // le seul en-tête du moteur⟦1⟧
// …
using namespace oro;

int main(int argc, char **argv)
{
    auto reglages = Game::simpleSettings("Exemple Orosmo");
    reglages.theme = "themes/argile.json";⟦2⟧
    Game game(std::move(reglages), argc, argv);⟦3⟧
    game.setPhysicsRate(60);⟦4⟧
    // …
    game.addScenes(projectScenes());⟦5⟧
    // …
    return game.run("menu");⟦6⟧
}''')], renvois=[
        ('c-s1', 1, 'Un seul en-tête : toute l’API simple tient dans <code>&lt;orosmo/orosmo.hpp&gt;</code>.'),
        ('c-s1', 2, 'Le thème de l’interface : <code>argile</code>, celui de ce site.'),
        ('c-s1', 3, 'Le jeu ouvre la fenêtre ; <code>argc</code> et <code>argv</code> donnent <code>--help</code>, <code>--api opengl</code>, <code>--headless</code>.'),
        ('c-s1', 4, 'Le rythme de <code>fixedUpdate</code> : 60 pas par seconde, quel que soit l’affichage. <a href="/guides/application/api-simple/#horloge">Voir l’horloge</a>.'),
        ('c-s1', 5, 'Les scènes sont listées dans <code>src/game/scenes.cpp</code> (étape 9) : en debug, elles sont rechargées sans fermer le jeu.'),
        ('c-s1', 6, 'La première scène lancée.'),
    ]),
    dict(tab='Une scène', title='Une scène : <code>start</code>, <code>fixedUpdate</code>, <code>update</code>', blocks=[
        ('src/scenes/balle.hpp', 'c-s2', 'cpp', '''\
struct Balle : oro::Scene
{
    void start() override⟦1⟧
    {
        using namespace oro;
        setPhysicsRate(240);⟦2⟧
        balles.push_back(
            sphere({…})
            .setShadow(Shadow::Dynamic | Shadow::Receive)⟦3⟧
        );
    }

    void fixedUpdate(float dt) override⟦4⟧
    {
        parallelFor(balles.size(), [&](std::size_t i) {
            vitesseY[i] -= 9.81f * dt;⟦·4⟧
            // …
        });
    }

    void update(float) override⟦5⟧
    {
        if (started("sauter"))⟦·5⟧
            std::fill(…);
    }
};''')], renvois=[
        ('c-s2', 1, '<code>start()</code> : une fois, à l’entrée dans la scène. On y crée les objets, pas dans le constructeur.'),
        ('c-s2', 2, 'Cette scène fait sa physique 240 fois par seconde.'),
        ('c-s2', 3, 'Les réglages se chaînent sur l’objet : ici, son ombre.'),
        ('c-s2', 4, 'Le pas fixe. Orosmo n’a <strong>pas de moteur physique</strong> : la gravité s’écrit ici, et <code>parallelFor</code> répartit les balles entre plusieurs fils.'),
        ('c-s2', 5, '<code>update()</code> : une fois par image. <code>started</code> ne voit qu’une fois chaque appui sur l’action « sauter » (Espace ou A, déclarée dans <code>actions()</code>).'),
    ]),
    dict(tab='Changer de scène', title='Changer de scène depuis un menu', blocks=[
        ('src/scenes/menu.hpp', 'c-s3', 'cpp', '''\
void start() override
{
    using namespace oro;
    prepareScene("balle");⟦1⟧
    // …
    etat.record = "Record : " + std::to_string(data<Sauvegarde>().record);⟦2⟧
    // …
    showMenu(cui::MenuView{.state = &etat});⟦3⟧
}

void update(float dt) override
{
    // …
    if (etat.demande == "quitter" || started("retour"))
        quit();
    else if (!etat.demande.empty())
        changeScene(etat.demande);⟦4⟧
    // …
}''')], renvois=[
        ('c-s3', 1, 'La scène de la balle se prépare dès l’ouverture du menu, pendant qu’il tourne (étape 4).'),
        ('c-s3', 2, 'Ce qui doit survivre au changement de scène (score, record, réglages) va dans <code>data&lt;T&gt;()</code>.'),
        ('c-s3', 3, 'Un bouton de la vue ne fait que noter la demande dans <code>etat</code> ; la scène la traite dans <code>update</code>.'),
        ('c-s3', 4, '<code>changeScene</code> prend effet à l’image suivante ; la scène quittée est détruite avec ses objets.'),
    ]),
    dict(tab='Préparer à l’avance', title='Préparer une scène sans figer le jeu', blocks=[
        ('src/scenes/balle.hpp', 'c-s4a', 'cpp', '''\
static void preload(oro::Preload &p)⟦1⟧
{
    p.group("rochers");
    p.object("props/rocher");
}'''),
        ('src/scenes/chargement.hpp', 'c-s4b', 'cpp', '''\
void update(float dt) override⟦2⟧
{
    // …
    const SceneProgress attendue = sceneProgress(loadingTarget());⟦·2⟧
    // …
}'''),
        ('src/scenes/collecte.hpp', 'c-s4c', 'cpp', '''\
prepareScene("menu");
// …
changeSceneWhenReady("menu");⟦3⟧''')], renvois=[
        ('c-s4a', 1, 'Ce que la scène utilisera. <code>prepareScene("balle")</code> le lit sur un autre fil et le fait peu à peu, quelques millisecondes par image.'),
        ('c-s4b', 2, 'L’écran de chargement est une scène ordinaire : <code>loadingTarget()</code> est la scène attendue, <code>sceneProgress</code> dit où en est sa préparation.'),
        ('c-s4c', 3, 'En fin de partie, le menu se prépare pendant l’animation de fin, et la scène part dès qu’il est prêt.'),
    ]),
    dict(tab='Sons et musique', title='Des sons déclarés, une musique', blocks=[
        ('src/scenes/balle.hpp', 'c-s5a', 'cpp', '''\
static void sounds(oro::Sounds &s)⟦1⟧
{
    s.add("rebond", "sons/rebond.ogg", {.volume = 0.6f, .cooldown = 0.05f, …});⟦2⟧
}
// … dans update :
playSoundAt("rebond", positionOf(balles[i]));⟦3⟧'''),
        ('src/scenes/menu.hpp', 'c-s5b', 'cpp', '''\
playMusic("sons/menu.ogg");⟦4⟧''')], renvois=[
        ('c-s5a', 1, 'Les sons se déclarent par leur nom. Ils sont lus au démarrage de la scène : un fichier absent arrête le jeu tout de suite, pas au premier rebond.'),
        ('c-s5a', 2, 'Contre la répétition : au même endroit, trois au plus en 50 ms, huit au plus à la fois.'),
        ('c-s5a', 3, 'Joué à l’endroit de la balle ; <code>playSound("rebond")</code> le joue sans position.'),
        ('c-s5b', 4, 'En boucle, arrêtée au changement de scène. Les deux sons sont CC0.'),
    ], note='Sons testés sans carte son ; pas encore écoutés en fenêtre (<code>docs/STATUS.md</code>).'),
    dict(tab='Détail et ombres', title='Niveaux de détail : maillage et ombre', blocks=[
        ('src/scenes/balle.hpp', 'c-s6', 'cpp', '''\
Group decor = group("decor");⟦1⟧
decor.setShadow(Shadow::Static).setShadowMaxDistance(60.0f);⟦2⟧
// …
Group bornes = group("bornes");
bornes.setLod({{mesh(sphereModel(Color::red, 8, 12)), 12.0f}, …})⟦3⟧
      .setShadowLod({…});⟦4⟧
// …
sunLight({-0.5f, -0.8f, -0.4f})
    .setShadow(Shadow::Cached)…;⟦5⟧''')], renvois=[
        ('c-s6', 1, 'Un groupe : ses réglages valent pour tous ses objets.'),
        ('c-s6', 2, 'Décor fixe : son ombre est dessinée une fois et gardée.'),
        ('c-s6', 3, 'Niveaux de détail du maillage : au-delà de 12 m, une sphère moyenne ; plus loin, une grossière.'),
        ('c-s6', 4, 'L’ombre a ses propres niveaux, plus simples encore.'),
        ('c-s6', 5, 'Ombres en cache : seules celles des objets qui bougent sont redessinées.'),
    ]),
    dict(tab='Objets en fichiers', title='Objets et groupes décrits en JSON', blocks=[
        ('assets/props/rocher.object.json', 'c-s7a', 'json', '''\
{
  // …
  "mesh": "rocher.glb",⟦1⟧
  "material": { "texture": "pierre.png", … },⟦·1⟧
  "lod": [ { "mesh": "rocher_loin.glb", "distance": 25 } ],⟦2⟧
  // …
  "shadow": { … }⟦3⟧
}'''),
        ('src/scenes/balle.hpp', 'c-s7b', 'cpp', '''\
Group rochers = loadGroup("rochers");⟦4⟧
// …
object("props/rocher", {…}).setName("gros rocher");''')], renvois=[
        ('c-s7a', 1, 'Un maillage glTF et sa texture.'),
        ('c-s7a', 2, 'Un niveau de détail en fichier, au-delà de 25 m (un autre peut être fabriqué par simplification).'),
        ('c-s7a', 3, 'L’ombre a son propre maillage, simplifié.'),
        ('c-s7b', 4, 'Un appel suffit pour un groupe décrit en JSON (<code>assets/rochers.group.json</code>). En debug, le jeu lit ces JSON tels quels ; <code>make release</code> les compile en <code>.asset</code>.'),
    ]),
    dict(tab='L’interface', title='L’interface : une vue <code>.cui</code>', blocks=[
        ('src/MenuView.cui', 'c-s8', 'cui', '''\
import "menu_state.hpp"⟦1⟧

view MenuView {
    @Mutable var state: MenuState

    Overlay {
        Panel {
            Label("Exemple Orosmo").variant("title")⟦2⟧
            Button("La balle (physique)").onClick(state.jouerBalle)…⟦3⟧
            Slider(state.avancement, min: 0, max: 1)…⟦4⟧
            // …
        }
        // …
    }
}''')], renvois=[
        ('c-s8', 1, 'La vue décrit, le C++ décide : les actions sont des fonctions de <code>MenuState</code>.'),
        ('c-s8', 2, 'Une variante de texte ; son apparence vient du thème JSON, jamais de la vue.'),
        ('c-s8', 3, 'Chaque bouton nomme une fonction C++ ; souris, clavier et manette le déclenchent.'),
        ('c-s8', 4, 'La barre de préparation de la balle : un curseur qui ne fait qu’afficher.'),
    ]),
    dict(tab='En direct, F12', title='Modifier une scène en direct, regarder dedans', blocks=[
        ('src/game/scenes.cpp', 'c-s9a', 'cpp', '''\
OROSMO_SCENES(scenes)⟦1⟧
{
    scenes.addScene<Menu>("menu");
    scenes.addScene<Balle>("balle");
    // …
    scenes.addMonitor<Compteur>();⟦2⟧
}'''),
        ('src/scenes/balle.hpp', 'c-s9b', 'cpp', '''\
OROSMO_KEEP(hud, balles, vitesseY, choc, rebonds, secondes)⟦3⟧
// …
void reloaded() override { every(1.0f, [this] { ++secondes; }); }⟦4⟧''')], renvois=[
        ('c-s9a', 1, 'En debug, ce fichier va dans la bibliothèque de jeu : on modifie une scène, on appuie sur <kbd>F5</kbd>, elle est recompilée et rechargée sans fermer la fenêtre.'),
        ('c-s9a', 2, 'Un <code>Monitor</code> tourne par-dessus toutes les scènes : ici le compteur d’images.'),
        ('c-s9b', 3, '<code>OROSMO_KEEP</code> nomme ce qui survit au rechargement : la balle garde sa place et sa vitesse.'),
        ('c-s9b', 4, 'Après un rechargement, les fils de la scène ont été arrêtés : on relance celui-ci.'),
    ], note='<kbd>F12</kbd> ouvre les outils de debug (en debug seulement) : console, arbre de l’interface, entités, profileur. Mesuré sous Linux (Intel Arc) sur l’exemple : 8 s de compilation, 0,1 ms de remplacement.'),
]

MARK = re.compile(r'⟦(·?)(\d+)⟧')


def block_html(path, pid, lang, code):
    lines, marks = [], {}
    for i, raw in enumerate(code.split('\n'), 1):
        pastilles = []
        for dot, k in MARK.findall(raw):
            marks.setdefault(int(k), []).append(i)
            if not dot:
                pastilles.append(k)
        text = MARK.sub('', raw)
        lines.append(colour(text, lang) + ''.join(f'<span class="rv" aria-hidden="true">{k}</span>' for k in pastilles))
    pre = (f'<div class="code"><div class="code__bar"><span class="file">{path}</span><button class="copy" type="button" '
           f'data-copy="{pid}"><span>Copier</span></button></div>\n<pre id="{pid}" tabindex="0" data-assemble><code>'
           + '\n'.join(lines) + '</code></pre></div>')
    return pre, marks


out = ['''<!-- L’exemple complet en neuf étapes courtes (accueil). Généré par scripts/code-etapes.py : ne pas modifier à la main. Chaque ligne affichée est
     vérifiée contre tools/engine-sdk/examples/complet/ par `npm run check-extraits` : « // … » marque des lignes omises,
     « … » (span.tok-el) du code omis dans une ligne, et le commentaire de fin d’une ligne peut être retiré.
     Les renvois (data-pre, data-lines) désignent des lignes de leur bloc, numérotées à partir de 1. -->
      <div class="code-steps reveal">''']
out.append('<div class="tabs__list step-list" role="tablist" aria-label="Le parcours de l’exemple complet, en 9 étapes">')
for n, s in enumerate(STEPS, 1):
    sel = 'true' if n == 1 else 'false'
    tab = '' if n == 1 else ' tabindex="-1"'
    out.append(f'<button role="tab" id="t-s{n}" aria-controls="p-s{n}" aria-selected="{sel}"{tab} data-step="{n}">'
               f'<span class="step-n" aria-hidden="true">{n}</span>{s["tab"]}</button>')
out.append('</div>')
for n, s in enumerate(STEPS, 1):
    hidden = '' if n == 1 else ' hidden'
    out.append(f'<div class="tabs__panel step-panel" id="p-s{n}" role="tabpanel" aria-labelledby="t-s{n}" '
               f'data-label="{n} · {s["tab"]}"{hidden}>')
    out.append(f'<h3 class="step-title"><span class="step-n" aria-hidden="true">{n}</span>{s["title"]}</h3>')
    blocs, marks = [], {}
    for b in s['blocks']:
        h, m = block_html(*b)
        blocs.append(h)
        marks[b[1]] = m
    lis = []
    for pid, k, txt in s['renvois']:
        ls = marks[pid].get(k)
        if not ls:
            sys.exit(f'étape {n} : renvoi {k} sans marque dans {pid}')
        lis.append(f'<li data-pre="{pid}" data-lines="{",".join(map(str, ls))}"><span class="rv" aria-hidden="true">{k}</span>'
                   f'<p><span class="visually-hidden">Renvoi {k} : </span>{txt}</p></li>')
    note = f'<p class="renvois-note">{s["note"]}</p>' if s.get('note') else ''
    out.append('<div class="code-grid"><div class="code-stack">' + '\n'.join(blocs) + '</div>\n'
               '<div class="renvois-col"><p class="renvois-title">Renvois</p><ol class="renvois" role="list">'
               + ''.join(lis) + '</ol>' + note + '</div></div>')
    prev = f'<button class="btn btn--ghost btn--small" type="button" data-step-go="{n - 1}">← Étape {n - 1}</button>' if n > 1 else '<span></span>'
    nxt = f'<button class="btn btn--ghost btn--small" type="button" data-step-go="{n + 1}">Étape {n + 1} →</button>' if n < len(STEPS) else ''
    out.append(f'<div class="step-nav">{prev}{nxt}</div>')
    out.append('</div>')
out.append('<p class="code-legend">Extraits tels quels de l’exemple complet, raccourcis (<code>// …</code> : lignes omises ; '
           '<span class="tok-el">…</span> : code omis), compilé et lancé par <code>make e2e-init</code>. '
           '<span class="code-legend__large">Survolez un renvoi : sa ligne s’éclaire.</span>'
           '<span class="code-legend__etroit">Touchez un numéro du code pour lire son renvoi.</span> '
           '<a class="link-arrow" href="https://github.com/TimotheSandt/Orosmo/tree/dev/tools/engine-sdk/examples/complet">Voir l’exemple complet</a></p>')
out.append('</div>')
sys.stdout.write('\n'.join(out) + '\n')
