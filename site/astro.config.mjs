// Site vitrine et wiki d'Orosmo (M14, WEB-01 et WEB-02 ; vitrine « Argile » au M15). Site statique : `npm run build`
// écrit dist/, servi par nginx dans l'image Docker (Dockerfile). La vitrine (accueil, fonctionnalités, histoire,
// installation, 404) est faite de pages Astro (src/pages/) ; la documentation reste Starlight, son accueil est /docs/. Hébergement : docs/QUESTIONS.md A74, docs/DEPLOIEMENT_SITE.md.
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

const repo = 'https://github.com/TimotheSandt/Orosmo';
// Adresse publique (A74 : Cloudflare Pages, domaine de l'auteur). SITE_URL au build la remplace (test local, autre domaine).
const site = process.env.SITE_URL || 'https://orosmo.gasshog.fr';

export default defineConfig({
  // Starlight en tire la balise canonique de chaque page et le plan du site.
  site,
  telemetry: false,
  // Anciennes adresses (avant la refonte du wiki).
  redirects: {
    '/utiliser/installation': '/demarrer/installation/',
    '/utiliser/projet': '/demarrer/premier-projet/',
    '/utiliser/build': '/reference/construction/',
    '/utiliser/exemples': '/demarrer/premiere-application/',
    '/utiliser/langage-cui': '/guides/interface/langage-cui/',
    '/utiliser/themes': '/guides/interface/themes/',
    '/architecture/couches': '/interne/couches/',
    '/architecture/rhi': '/interne/rhi/',
    '/architecture/renderer': '/interne/renderer/',
    '/architecture/shaders': '/interne/shaders/',
    '/architecture/ui': '/interne/ui/',
    '/architecture/compilateur-cui': '/interne/compilateur-cui/',
    '/etat': '/projet/etat/',
    // M15 : ces deux pages de la documentation sont devenues des pages de la vitrine.
    '/projet/histoire': '/histoire/',
    '/projet/fonctionnalites': '/fonctionnalites/',
  },
  integrations: [
    starlight({
      title: 'Orosmo',
      description: 'Orosmo : moteur 3D et 2D générique en C++23, RHI Vulkan et OpenGL, interface en langage .cui.',
      defaultLocale: 'root',
      locales: { root: { label: 'Français', lang: 'fr' } },
      favicon: '/favicon.svg',
      head: [
        { tag: 'link', attrs: { rel: 'icon', href: '/favicon-32.png', type: 'image/png', sizes: '32x32' } },
        { tag: 'link', attrs: { rel: 'apple-touch-icon', href: '/apple-touch-icon.png' } },
        { tag: 'meta', attrs: { property: 'og:image', content: `${site}/og-orosmo.png` } },
        { tag: 'meta', attrs: { name: 'twitter:card', content: 'summary_large_image' } },
      ],
      // La 404 est celle de la vitrine (src/pages/404.astro).
      disable404Route: true,
      social: [{ icon: 'github', label: 'GitHub', href: repo }],
      editLink: { baseUrl: `${repo}/edit/dev/site/` },
      customCss: ['./src/styles/fonts-texte.css', './src/styles/custom.css'],
      components: {
        Footer: './src/components/Footer.astro',
        SiteTitle: './src/components/SiteTitle.astro',
        SocialIcons: './src/components/SocialIcons.astro',
      },
      credits: false,
      sidebar: [
        { label: 'Accueil de la documentation', link: '/docs/' },
        { label: 'Démarrer', items: [{ autogenerate: { directory: 'demarrer' } }] },
        {
          label: 'Guides',
          items: [
            { label: 'Application', collapsed: true, items: [{ autogenerate: { directory: 'guides/application' } }] },
            { label: 'Rendu 3D', collapsed: true, items: [{ autogenerate: { directory: 'guides/rendu-3d' } }] },
            { label: 'Rendu 2D', collapsed: true, items: [{ autogenerate: { directory: 'guides/rendu-2d' } }] },
            { label: 'Contenus', collapsed: true, items: [{ autogenerate: { directory: 'guides/contenus' } }] },
            { label: 'Animation', collapsed: true, items: [{ autogenerate: { directory: 'guides/animation' } }] },
            { label: 'Scène et jeu', collapsed: true, items: [{ autogenerate: { directory: 'guides/scene' } }] },
            { label: 'Interface', collapsed: true, items: [{ autogenerate: { directory: 'guides/interface' } }] },
            { label: 'Noyau', collapsed: true, items: [{ autogenerate: { directory: 'guides/noyau' } }] },
            { label: 'Avancé', collapsed: true, items: [{ autogenerate: { directory: 'guides/avance' } }] },
          ],
        },
        { label: 'Référence', items: [{ autogenerate: { directory: 'reference' } }] },
        { label: 'Interne', collapsed: true, items: [{ autogenerate: { directory: 'interne' } }] },
        // Journal de développement : une page par jalon (synthèse) et une par lot, un groupe par jalon, le plus récent en haut
        // (site/README.md, « Journal de développement »).
        {
          label: 'Journal de développement',
          collapsed: true,
          items: [
            { label: 'Présentation', link: '/journal/' },
            { label: 'M10 · Éclairage avancé', items: [{ autogenerate: { directory: 'journal/m10' } }] },
          ],
        },
        {
          label: 'Projet',
          collapsed: true,
          items: [
            { autogenerate: { directory: 'projet' } },
            // Pages de la vitrine (M15), gardées dans la barre latérale.
            { label: 'Fonctionnalités', link: '/fonctionnalites/' },
            { label: 'Histoire et méthode', link: '/histoire/' },
          ],
        },
      ],
    }),
  ],
});
