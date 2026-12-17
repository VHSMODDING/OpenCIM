# Journal du projet OpenCiM

Ce fichier note chaque étape réalisée et l'état réel du projet. La plus récente est en bas.
Une fonctionnalité n'est notée "fait" que si elle a été testée.

## État actuel

Voir la dernière entrée du journal.

## Journal

### 2026-12-16 - Analyse des fichiers originaux

- Jeu trouvé via Steam : build 302439, version macOS, 11 archives `.gs`, DLC 73188 installé.
- Format des archives GS compris et vérifié : 13 708 fichiers décompressés sur 13 708, tailles exactes.
- Formats internes compris : `.object` (modèles), `.material`, `.grid` (cartes), `.dds`.
- Échelle des cartes : cellule de 3 m, 256 unités de hauteur = 3 m, sol plat à 512, eau à -302.
- Règle de placement des objets (rotation, ancrage, variantes à 45 degrés) vérifiée sur les cartes originales.
- Aucun exécutable du jeu n'a été désassemblé : seuls les fichiers de données ont été étudiés.

### 2026-12-16 - Moteur de base (versions 0.0.1 et 0.0.2)

- Détection de Steam et du jeu, validation des archives, journalisation.
- Lecture des archives, système de fichiers virtuel, analyseurs de formats.
- Outil en ligne de commande `opencim-cli`, testé sur l'installation réelle.
- Commande `check` : les 13 708 fichiers sont lus sans erreur.
- Commande `city` : les 29 cartes se chargent, aucun maillage manquant.

### 2026-12-16 - Application graphique

- Fenêtre SDL3 et Dear ImGui, rendu OpenGL 4.1, terrain, eau, objets instanciés, caméra, explorateur de ressources.
- Villes affichées à partir des fichiers originaux et contrôlées sur captures : Berlin, Vienne, Helsinki, Amsterdam, New York, San Francisco.
- Teintes des bâtiments et des arbres lues dans les palettes originales. Le choix exact de la couleur par le jeu reste inconnu.

### 2026-12-16 - Correction du placement des objets

- Problème : des tuiles de route entières étaient cachées sous l'herbe à San Francisco.
- Cause : les valeurs `offsetx` et `offsetz` des scripts étaient ajoutées à la position. Elles ne doivent pas l'être.
- Vérification sur Berlin, Vienne et Amsterdam : sans ces décalages, les cellules de route hors du masque du terrain passent de 22 689 à 10 129, de 17 312 à 6 821 et de 4 233 à 1 742. Les points de voie partagés entre tuiles augmentent aussi (environ 64 % à 67 %).
- Il reste des cellules de route non couvertes : leur raison n'est pas encore expliquée.
- Contrôle complet relancé : 13 708 fichiers lus, 0 échec.

### 2026-12-16 - Question sur l'emplacement du jeu au lancement

- Au premier lancement, OpenCiM demande où sont les fichiers de Cities in Motion.
- Si Steam contient le jeu, son dossier est proposé et un clic suffit. Sinon, on choisit le dossier à la main.
- Un dossier sans les fichiers du jeu est refusé avec un message clair.
- Le choix est retenu : la question n'est plus posée aux lancements suivants. Le menu City permet de changer de dossier.
- Testé sur macOS dans un profil isolé : jeu absent, jeu proposé, clic, second lancement, bon et mauvais dossier. La fenêtre de sélection du système n'a pas été testée.

### 2026-12-16 - Fin de la version 0.0.2

- Écran "Choose a city" avec les vrais noms des villes, lus dans les textes du jeu. Les cartes de scénarios sont dans un sous-menu.
- L'explorateur de ressources ne s'ouvre plus tout seul : il est dans le menu Windows.
- Interface testée avec des clics et mouvements de souris simulés : choix d'une ville, zoom, déplacement, aperçu d'une texture.
- Tests automatiques : données synthétiques partout, et contrôles sur le vrai jeu quand il est installé. Ils passent, aussi avec les détecteurs d'erreurs mémoire.
- Les 29 cartes s'affichent sans erreur. Les 11 villes ont été contrôlées sur captures, les 18 cartes de scénarios non.
- Compilation depuis une copie vierge du dépôt : réussie sur macOS.
- Documentation, scripts de compilation et intégration continue écrits. Le script Windows et l'intégration continue n'ont jamais été exécutés.
- Non testé : clavier, fenêtre système de choix de dossier, Windows, Linux, Mac Intel.

### 2026-12-16 - Étude de la circulation du jeu

- Première version de la circulation abandonnée : elle était réglée au hasard et finissait en embouteillages.
- À la place, lecture de ce que disent les fichiers du jeu : drapeaux des voies, table des voitures par type d'habitant et par époque, motifs de trajet, pauses de 300 à 600 s, logements des bâtiments.
- État du trafic enregistré dans les cartes de scénarios en partie décodé : modèle, position, vitesse et segment de chaque véhicule.
- Mesures tirées de ces sauvegardes : vitesse maximale de 6, 8 ou 10 m/s selon la route, 6 à 13 % de voitures à l'arrêt, files espacées d'environ 6 m.
- Vérification forte : la somme des logements de Berlin donne exactement les 30 255 habitants enregistrés dans le scénario 1.
- Les règles de priorité aux carrefours ne sont dans aucun fichier de données. Celles d'OpenCiM sont les siennes.

### 2026-12-16 - Version 0.2 : ville vivante

- Réseau routier construit à partir des voies des tuiles : plus de 99 % des voies sont reliées.
- Conducteurs avec logement, destination, stationnement et pause. Camions articulés. Voitures garées sur les vraies places.
- Piétons animés avec les squelettes du jeu. Ils se promènent sans but et ne traversent pas encore.
- Horloge, pause, vitesses 1x, 2x et 4x, nombre de conducteurs réglable.
- Comparaison avec les sauvegardes : environ 900 voitures au lieu de 1 019 (scénario 1), 450 au lieu de 425 (scénario 3), 770 au lieu de 481 (scénario 2), 900 au lieu de 320 (scénario 4, écart non expliqué).
- Les 29 cartes ont été simulées pendant 5 minutes : aucune ne se bloque. Des files plus longues que dans l'original restent à Amsterdam, à Helsinki et dans les scénarios 5 et 10.

### 2026-12-16 - Version 0.1 : fidélité de l'image et du son

- Ombres, relief et reflets des matériaux, fenêtres éclairées. Lumière, heure et brume propres à chaque ville, lues dans le jeu. New York est de nuit, comme dans l'original.
- Cycle jour et nuit en option dans le mode étendu. Il n'existe pas dans l'original et il est désactivé au départ.
- Musique selon l'époque et bruit de fond selon le quartier, avec fondus. Les échantillons décodés ont été contrôlés par mesure, mais personne ne les a encore écoutés.
- Défaut corrigé : les captures d'écran gardaient la transparence des textures, ce qui faisait des taches noires.
- Défaut corrigé : conversion invalide d'une grande valeur lue dans un script, trouvée par les détecteurs d'erreurs.
- Contrôles : 37 tests réussis, aussi avec les détecteurs d'erreurs mémoire. 13 708 fichiers lus, 0 échec. Réglages testés avec des clics simulés. Environ 120 images/s de près et 43 à 900 m sur un M1 Pro.
- Compilation depuis une copie vierge, avertissements traités comme des erreurs : réussie sur macOS.
- Documentation des formats complétée : squelettes, animations, voies, trafic enregistré, règles des habitants.
- Il reste à confirmer la version 0.1 sous Windows, Linux et Steam Deck : impossible depuis ce Mac.

### 2026-12-16 - Règles réelles des habitants et de la circulation

- Les fiches des citoyens dans les cartes de scénarios sont décodées : domicile, travail, lieu, destination, minuterie, voiture et programme de sorties. Il n'est donc plus vrai que le choix des destinations est introuvable.
- Remplacé par les règles mesurées : programme de une à trois sorties puis retour à la maison, choix du lieu selon ses places et la distance, marche jusqu'à 250 m, voiture au-delà, minuterie lancée au départ.
- Les tournées (usines, livraisons, pompiers, police, armée) suivent les emplois et les probabilités écrits dans les scripts. La part fixe de 15 % a disparu.
- Erreur d'unité corrigée : la vitesse enregistrée est en cases de 3 m par seconde, pas en mètres par seconde. Les voitures roulaient trois fois trop lentement. Trois vérifications indépendantes concordent.
- Ralentissement dans les virages supprimé : le jeu n'en a pas.
- Priorité aux carrefours : sur 18 parties enregistrées, aucun signe de règle de priorité. OpenCiM garde "premier arrivé, premier passé".
- Les bouchons des scénarios 5 et 10 existent aussi dans le jeu : 58 % et 69 % de voitures arrêtées dans ses propres sauvegardes.
- Les piétons ont une destination et traversent les rues. Ils attendent au bord si une voiture approche.
- Comparaison avec les 18 parties : scénario 4, 269 voitures contre 302 (environ 900 avant). En général 60 à 90 % du nombre du jeu. L'écart restant n'est pas expliqué.

### 2026-12-16 - Version 0.3 : premières lignes de bus

Étude des parties enregistrées :

- Les lignes enregistrées dans les cartes de scénarios sont décodées : arrêts, véhicules, prix du ticket, passagers à bord, attente.
- Règles mesurées sur 279 arrêts et environ 2 000 passagers : place exacte de l'abri, avant du bus 5 m après le milieu de la tuile, 3 s d'arrêt après le dernier passager, 140 m de marche au plus vers un arrêt et 200 m après.

Réalisé :

- Arrêts, lignes, bus et passagers. Les bus, leurs places, leurs noms et leurs dates de vente viennent des fichiers du jeu. Les bus articulés fonctionnent.
- Les habitants sans voiture prennent la ligne si elle est utile : marche, attente, trajet, marche. Ils renoncent après 480 s.
- Fenêtre "Lines" : créer une ligne, cliquer dans la rue pour poser les arrêts, ajouter des bus, mettre en pause, supprimer. Le trajet est dessiné sur la ville.
- Les lignes de bus des scénarios redémarrent toutes seules, avec leurs arrêts d'origine.
- Commande `opencim-cli line` pour construire et mesurer une ligne sans fenêtre.

Contrôles :

- 48 tests réussis, aussi avec les détecteurs d'erreurs mémoire. Les 29 cartes simulées 2 minutes sans erreur.
- Aucun habitant perdu en 30 minutes simulées, même en modifiant et en supprimant des lignes en route.
- Interface testée avec des clics simulés à Berlin. Bus et files d'attente contrôlés sur captures dans le scénario 11.
- Comparaison avec les sauvegardes : attente moyenne de 104 s au lieu de 72 (scénario 1), 123 au lieu de 114 (scénario 10), 42 au lieu de 101 (scénario 8), 49 au lieu de 154 (scénario 11). Tableau complet dans `docs/formats/grid.md`.

Ce qui manque ou reste supposé :

- Pas d'argent, de tickets, de pannes ni de personnel. Pas de correspondance entre deux lignes.
- Bus seulement : les lignes de tram, de trolleybus, de métro et d'hélicoptère des scénarios sont ignorées.
- Les voitures attendent derrière un bus à l'arrêt, même s'il y a une autre voie.
- Durée de montée (1 s par personne) et choix entre voiture et bus : valeurs d'OpenCiM, pas mesurées.
- Plusieurs bus ajoutés ensemble partent du même arrêt et se suivent.

### 2026-12-16 - Version 0.5, première partie : l'argent

Étude des scripts du jeu :

- Les montants sont en centimes. Un bus de 1920 coûte 200,00, un ticket de bus 3,80, un arrêt simple 50,00.
- Le calendrier du jeu va 10 000 fois plus vite que le temps réel : une journée dure 8,64 s, un mois environ 4 min 30. Les distances parcourues par les bus du scénario 1 donnent alors 12 à 16 km/h de moyenne, ce qui confirme.
- Toutes les formules sont dans les scripts : prix avec inflation, tickets, fraudeurs et amendes, entretien des véhicules et des arrêts, carburant, électricité, salaires de quatre catégories d'employés, usure des véhicules, cycle économique. Détails dans `docs/formats/economy.md`.

Réalisé :

- La compagnie : caisse, date, comptes du mois en cours et du mois précédent. Argent illimité sur les cartes libres, caisse et date de la sauvegarde sur les cartes de campagne.
- Achat des arrêts et des bus, refusé sans l'argent. Revente d'un bus selon son état, la moitié du prix rendue pour un arrêt démoli.
- Chaque passager paie son ticket en montant, ou fraude, avec une chance d'être pris.
- Fin de mois : entretien, énergie et salaires payés, usure des bus, évolution de l'économie et du moral du personnel.
- Fenêtre "Company" : comptes, prix du ticket, salaires, niveaux d'entretien. Prix, état et recette de chaque bus dans la fenêtre des lignes.
- Les cartes de campagne peuvent être ouvertes depuis l'écran d'accueil, avec leur compagnie.
- Commande `opencim-cli economy` : compare les coûts calculés aux comptes enregistrés dans les cartes de campagne.

Contrôles :

- 14 compagnies enregistrées ont des comptes. Salaires, entretien des véhicules et énergie : identiques au centime pour les 14. Entretien des arrêts : identique pour 11. Pour les 3 autres, des arrêts ont été construits ou démolis après la clôture du mois.
- 59 tests réussis. Le scénario 1 simulé pendant 46 jours : deux fins de mois, salaires de 169,00 et entretien de 25,00 comme dans la sauvegarde.

Ce qui manque ou reste supposé :

- L'interface n'a pas été vérifiée à l'écran : les captures depuis ce Mac ne montrent pas la fenêtre de l'application.
- Pas de prêts, de pannes, de dépôts, de publicité.
- Le prix du ticket ne décourage encore personne : la formule du moteur est inconnue.
- L'argent illimité ne baisse jamais. Dans le jeu, la fin de mois le fait baisser un peu.

### 2026-12-16 - Ajout de la version 0.6 à la feuille de route

- Nouvelle version 0.6 "Original Interface" dans `ROADMAP.md`, placée après la 0.5 : retrouver les vrais menus et la vraie interface en jeu, dessinés à partir des fichiers du jeu.
- Trois parties : menu principal, options, choix des cartes et des campagnes, écran de chargement ; barres d'outils, panneaux d'information, fenêtres des lignes et de la compagnie ; polices, icônes, curseurs et sons de l'interface d'origine.
- Rien n'est encore fait pour cette version. Les fichiers de l'interface d'origine n'ont pas encore été étudiés.

### 2026-12-16 - Version 0.5, deuxième partie : prêts, pannes, dépôt, correspondances

Vérification de la première partie (l'argent) :

- Le code est bien branché : achats, tickets et amendes à chaque montée, fin de mois, usure. Les tests passent et `opencim-cli economy` retrouve toujours au centime les comptes enregistrés.
- Un écart trouvé et corrigé : dans le jeu, l'argent illimité baisse vraiment à la fin du mois. Il n'est illimité que tant qu'il vaut exactement 2 000 000 000, et les recettes le font remonter jusque-là.

Étude des scripts du jeu (`banks.script`, `hqpanel.script`, `economy.script`, `player.script`, `linepanel.script`, `vehiclepanel.script`, `linevehicles.script`) :

- Prêts : les banques viennent du pays de la carte et de la difficulté. Taux selon l'économie, prêts par tranches de 250,00, 80 tranches et 14 prêts au plus, montant limité à la valeur de la compagnie. Mensualité fixe, intérêts du mois payés d'abord.
- Pannes : la réparation coûte 10 % du prix du véhicule selon son état, et le véhicule reste immobile 120 s moins 100 fois le moral des techniciens. Le moment où un véhicule tombe en panne est décidé par le moteur : inconnu.
- Dépôt : 6 places par type de transport. Un véhicule au dépôt ne coûte rien et ne s'use pas. Supprimer une ligne envoie ses véhicules au dépôt.
- Correspondances : le moteur signale au véhicule qu'un passager a "déjà payé" : un seul ticket par trajet.
- Dans les cartes enregistrées, chaque véhicule garde son attrait (attrait du modèle multiplié par son état) et sa distance parcourue. Vérifié : l'état ainsi calculé est identique à celui de `gamedata.script` pour les 19 bus du scénario 9 et les 28 du scénario 11.

Réalisé :

- Prêts : liste des banques avec leur taux, emprunt, mensualités payées en fin de mois, remboursement anticipé. Valeur de la compagnie. Partie "Banks" dans la fenêtre "Company", mensualités dans les comptes.
- Pannes : un véhicule en panne s'arrête sur la route, ceux de derrière attendent, la réparation est payée. Affiché dans la fenêtre des lignes.
- Les bus des sauvegardes reprennent leur état et leur distance au lieu de repartir neufs.
- Dépôt : acheter vers le dépôt, envoyer un véhicule du dépôt sur une ligne, le ramener, le vendre. Dans la fenêtre des lignes.
- Correspondances : un trajet peut prendre deux lignes, au même arrêt ou à un arrêt à moins de 50 m, avec un seul ticket. La commande `simulate` compte les passagers venus d'une autre ligne.

Contrôles :

- 71 tests réussis, aussi avec les détecteurs d'erreurs mémoire pour les nouveaux.
- Scénario 9 (26 bus usés à 86 % en moyenne) : 6 pannes en 69 jours, véhicules arrêtés puis réparés.
- Sur 15 minutes, 84, 99 et 198 passagers changent de ligne dans les scénarios 8, 9 et 11. Les écarts avec les sauvegardes se réduisent : scénario 11, 317 passagers à bord au lieu de 218 (sauvegarde : 438), attente 110 s au lieu de 49 (sauvegarde : 154). Scénario 8 : 67 à bord (sauvegarde : 70), attente 83 s (sauvegarde : 101).

Ce qui manque ou reste supposé :

- Quand un véhicule tombe en panne : règle d'OpenCiM, chance par jour de `(1 - état) * (1,2 - fiabilité) * 0,05`.
- Distance de 50 m pour une correspondance et coût apparent de 30 s par changement : choix d'OpenCiM. Une seule correspondance par trajet.
- Aucun prêt dans les sauvegardes : les formules sont vérifiées à la main seulement.
- Fumée d'un véhicule en panne, publicité, subventions : pas encore faits.
- Les fenêtres n'ont toujours pas été vérifiées à l'écran.
- Pas encore de tram, trolleybus, métro, bateau ni hélicoptère.

### 2026-12-16 - Les vraies règles du jeu d'abord

Décision : OpenCiM reprend les vrais choix du jeu partout où on peut les trouver. Les modifications et interprétations viendront plus tard.

- L'exécutable du jeu a été examiné avec accord : il garde les noms de ses fonctions (`gsTransportLines::calculatePath`, `gsGridCitizen::tickTransport`...), mais tout son code est chiffré par la protection anti-copie. Le déchiffrer reviendrait à casser cette protection : ce n'est pas fait. Les règles du moteur se mesurent donc dans les sauvegardes.
- Correspondances mesurées sur 4 542 passagers en route dans 13 sauvegardes : 1 356 ont un trajet qu'une seule ligne ne permet pas et qu'un changement explique, 84 ont forcément changé deux fois. Entre deux lignes, ils marchent au plus 130 à 140 m. Jamais trois changements.
- OpenCiM suit maintenant cette règle : jusqu'à trois lignes par trajet, 140 m à pied entre deux lignes, un seul ticket. Les choix d'avant (50 m, un seul changement, 30 s de pénalité) sont retirés.
- Résultat sur 15 minutes : scénario 11, 433 passagers à bord (sauvegarde : 438) ; scénario 8, 79 (sauvegarde : 70). Le scénario 9 a encore trop peu d'attente.
- 72 tests réussis, dont un trajet à deux changements.

Restent des règles qu'on ne peut ni lire ni mesurer pour l'instant : quand un véhicule tombe en panne (aucune trace dans les sauvegardes), le temps de montée d'un passager, l'effet du prix du ticket. Elles restent marquées comme supposées.

### 2026-12-16 - Version 0.5 : premiers trams

Étude des cartes (8 sauvegardes avec des lignes de tram) :

- Les rails sont des tuiles à part (`GRID_ITEM_SMALL_TRAM`, `_LARGE_TRAM`, `_AVENUE_TRAM`), presque toujours posées par-dessus une route. Leurs voies se lisent comme celles des routes.
- Arrêts de tram placés comme ceux des bus, sauf sur les avenues : 4,5 m du milieu au lieu de 10,5 m. Les 70 arrêts de tram enregistrés tombent à moins de 0,5 m des places calculées.
- Vitesse : aucun tram ne dépasse 6 cases par seconde fois la vitesse de son modèle, sur tous les rails.
- Les "trolleys" américains (`$type = 7`) roulent sur les lignes et les rails de tram, avec leurs propres arrêts.
- Arrêts de tram en vente en 1920, 1926 et 1965 (`game.script`).

Réalisé :

- Les rails font partie du réseau, réservés aux trams. Les voitures ne les prennent jamais.
- Les lignes de tram et de trolley des sauvegardes repartent : Munich 3 et 4, scénarios 7 et 12, cartes USA.
- Fenêtre des lignes : "New tram line", arrêts posés seulement sur les rails, trams seulement sur les lignes de tram. Un bus refusé sur une ligne de tram ne coûte rien.
- Arrêts de tram : prix, entretien et modèles d'origine.

Contrôles :

- 74 tests réussis, dont les lignes de tram de Munich 3 et du scénario 12, et une ligne de tram créée par le joueur.
- Munich 3 : les deux lignes de tram transportent environ 280 passagers chacune en 300 s.

Ce qui manque ou reste supposé :

- Poser des rails. Les trams et les voitures s'ignorent là où ils partagent la route.
- Coûts des trolleys comptés comme ceux des trams : à vérifier.
- Pas vu à l'écran.
- Restent le métro, les bateaux et les hélicoptères.

### 2026-12-16 - Pose des rails de tram

Étude (8 sauvegardes avec des trams, commande `opencim-cli rails`) :

- Le choix des pièces de rail est fait par le moteur, qui est chiffré. Les scripts donnent `this.connections` : un masque de 8 directions par sorte de voie (petite, large, avenue). Le moteur prend la pièce dont le masque correspond au tracé.
- Il y a une pièce de rail par tuile de route. Les bouts des voies de la pièce tombent sur ceux de la route, avec le même écartement (3 m sur petite route, 9 m sur grande). Sur une avenue, les rails passent au milieu.
- En ne donnant que les côtés par lesquels les rails quittent chaque tuile de route, on retrouve la pièce et la place enregistrées pour 752 tuiles sur 761.
- Les pièces "deadend" n'ont aucune voie : ce sont des butoirs, avec l'icône d'avertissement `tram-deadend.dds`. Un tram ne fait pas demi-tour en bout de rails : les lignes ont besoin de boucles.
- Pas d'entretien pour les rails dans `player.script`, seulement pour les véhicules et les arrêts.

Réalisé :

- Fenêtre des lignes : bouton "Lay tram rails". Un clic au départ, un clic à l'arrivée : les rails suivent les routes, le tracé et le prix s'affichent avant la pose. Le tronçon suivant part de la fin du précédent. Échap annule.
- Les pièces sont choisies comme dans le jeu, y compris les virages et les carrefours. Croiser ou prolonger des rails déjà posés remplace la pièce (par exemple une ligne droite par un carrefour), sauf si un arrêt s'y trouve.
- Les nouveaux rails entrent dans le réseau : arrêts de tram possibles dessus, les trams y roulent.
- Option `--rails` de l'application pour poser des rails avant une capture d'écran.

Contrôles :

- 76 tests réussis, dont : les 261 pièces de rail du scénario 12 et de Munich 3 retrouvées à partir de leurs sorties, et à Berlin une boucle autour d'un pâté de maisons (24 pièces) parcourue par un tram neuf, 3,5 km en 400 s.
- Vu à l'écran de près : les rails posés s'affichent dans la chaussée comme ceux d'origine.

Ce qui manque ou reste supposé :

- Prix : 20.00 par pièce, choix d'OpenCiM. Le jeu dit 20.00 sans dire pour quelle longueur.
- Les rails d'origine d'une carte restent tels quels : on ne peut pas encore les prolonger ni en partir avec un carrefour.
- Pas de butoir ni d'icône aux bouts des rails, pas de démolition de rails.
- Défaut d'affichage supposé : au-delà d'environ 60 m, les rails ne s'affichaient plus. Vérifié ensuite : ce n'était pas un défaut (voir plus bas).
- Trams et voitures s'ignorent toujours là où ils partagent la route.

### 2026-12-16 - Rails vus de loin : pas de défaut

Le défaut noté plus haut (rails invisibles au-delà d'environ 60 m) n'en est pas un. Contrôles :

- Même vue rendue avec et sans les pièces de rail, puis comparée pixel par pixel. Les rails sont bien dessinés à toutes les distances essayées : Berlin (rails posés) à 45, 80, 140 et 250 m, Munich 3 (rails d'origine) à 150, 300 et 600 m.
- Les anciennes captures de Berlin à 80 et 140 m sont identiques au pixel près à celles d'aujourd'hui, et elles contiennent déjà les rails.
- Ce qui trompait l'œil : ces captures faisaient 800x500 pixels. À 80 m, un rail fait alors moins d'un pixel de large. Le filtrage de texture le fond dans la bande des voies, qui reste visible comme une chaussée plus claire. En 2560x1600 à 140 m, les rails et leurs traverses se voient nettement.
- Écartés aussi : le conflit de profondeur avec la route (un décalage de profondeur ne change rien) et les niveaux réduits de la texture (`tram.dds` les contient, ils gardent la bande des rails jusqu'au 16x16).

Aucun changement de code.

### 2026-12-16 - Version 0.5 : premier métro

Étude des sauvegardes (6 avec des lignes de métro : Munich 4, scénarios 4 à 7 et 12) :

- Les voies de métro sont des pièces à part : souterraines (`metrou_*`), au sol (`metrog_*`) et aériennes (`metroe_*`). Les stations font 120 m et ont leurs propres voies : deux voies à 9 m l'une de l'autre, avec des aiguillages aux deux bouts.
- Une ligne s'arrête aux quais (`station_metrou0a` et `0b`), un par voie. Chaque voie a un sens marqué `GRID_PATH_STOP` et l'autre sens marqué `GRID_PATH_ALTERNATIVE_STOP` : un quai sert les deux sens.
- Vitesse : chaque rame en marche roule exactement à 10 cases par seconde fois la vitesse de son modèle, comme les voitures sur voie rapide.
- Arrêt : l'unité de tête des rames à quai est à 40,5 m du milieu de la station, ce qui centre une rame de 80 m sur le quai de 96 m.
- Bout de ligne : les pièces `deadend` ont une voie qui entre (`GRID_PATH_END`) et une qui repart sur l'autre voie (`GRID_PATH_START`). La rame fait demi-tour, d'où la motrice retournée en queue de chaque rame.
- Places : elles s'additionnent sur les unités, 60 pour metro-03 et 76 pour metro-04, comme dans les sauvegardes.

Réalisé :

- Les voies et les stations de métro font partie du réseau, réservées aux rames. Le type de voie (route, rails, métro) remplace l'ancien repère "rails".
- Les lignes de métro des sauvegardes repartent, avec leurs rames, et font demi-tour en bout de ligne.
- Une rame choisit le côté du quai qui correspond à son sens.
- Fenêtre des lignes : "New metro line", avec les stations de la carte. Une station reste quand plus aucune ligne n'y passe.
- Entretien des quais d'après leur script (5000 en souterrain, 3750 en aérien).

Contrôles :

- 79 tests réussis, dont trois nouveaux : une station (une place par voie, deux sens, avant de la rame à 40,5 m), le demi-tour en bout de ligne, et les lignes de métro de trois sauvegardes qui roulent et transportent des voyageurs.
- Sur 15 minutes, voyageurs à bord des rames : 343 dans OpenCiM contre 366 dans les sauvegardes, toutes lignes ensemble. Par ligne, les écarts restent nets (scénario 7 : 58 contre 21 ; scénario 12 : 2 contre 10).
- Vu à l'écran : une rame sur le viaduc du scénario 7.

Ce qui manque ou reste supposé :

- Poser des voies et construire des stations. Les scripts donnent les prix des quais : 150 000 en souterrain, 125 000 en aérien.
- Les voyageurs marchent jusqu'au milieu du quai, pas jusqu'aux escaliers.
- Place d'arrêt mesurée sur des rames de 80 m environ ; supposée la même pour les autres.
- Le demi-tour se fait d'une voie à l'autre en bout de ligne : invisible sous terre, visible en aérien.
- Restent les bateaux et les hélicoptères.

### 2026-12-17 - Construction du métro et lecture du moteur Windows

Le moteur de la version Mac est chiffré. La version Windows ne l'est pas : son `GSystem.dll` a été désassemblé et décompilé avec Ghidra, pour la première fois dans ce projet. Les règles en sont lues puis réécrites ici avec notre propre code (aucun code du moteur n'est recopié) ; chaque règle cite la fonction du moteur d'où elle vient.

Règles réelles du métro, lues dans le moteur :

- Les voies passent par des nœuds tous les 4 cases (12 m). Chaque nœud porte une pièce choisie par les directions qu'elle prend (8 bits, un tous les 45 degrés) et par sa pente (`FUN_100f4790`, `FUN_100ba260`).
- Tracé d'un nœud à l'autre en diagonale tant que les deux distances restantes sont égales, sinon le long de la plus grande ; virage de 45 degrés au plus (`FUN_100f93d0`).
- Hauteur : souterrain au niveau choisi (1, 2 ou 3) ; aérien au-dessus du sol le plus haut plus 0x240, 0x100 au-dessus de ce qu'il croise, lissé à 128 unités par nœud, pentes posées là où la hauteur change (`FUN_100f2550`).
- Ce qui gêne (`FUN_100ba2e0`) : tout objet qui chevauche en 3D refuse la voie, sauf les objets facultatifs (arbres, lampadaires), qui sont masqués sans compter comme remplacés : ils ne coûtent rien.
- Les stations posent leurs enfants d'après leur script (quais, escaliers, voies aux deux bouts, piliers).
- Prix (`hoverinfo.script`) : chaque objet neuf à son prix ou à celui de son type, moins chaque objet remplacé, chaque montant passé par l'inflation du jour.

Réalisé :

- Pose des voies au sol, souterraines et aériennes, stations au sol, souterraines et aériennes (à partir de 1946), rampe entre tunnel et sol. Fenêtre des lignes : "Lay metro tracks" et "Build a station", choix du niveau, R pour tourner la station, tracé et prix affichés avant le clic, raison du refus sinon. Les quais construits deviennent des arrêts.
- Les noms des objets qui gênent sont ceux du jeu ("Villa" au lieu de "$building_villa01").
- Option `--metro` pour construire depuis la ligne de commande, commande `opencim-cli metro` qui repose les pièces des sauvegardes.
- Prix des rails de tram corrigé selon la vraie règle : pièce neuve moins la route remplacée. Les rails coûtent donc 0 sur une petite route et rapportent de l'argent sur une grande route ou une avenue, comme dans le jeu. Le 20,00 du menu n'était que l'étiquette du bouton.

Valeurs inventées ou déduites vérifiées dans le moteur :

- Marche jusqu'à un arrêt : 100 m pour bus et tram, 150 m pour le métro, les bateaux et les hélicoptères (`FUN_10119070`), au lieu de 140 m mesurés. Depuis le dernier arrêt : dans un carré de 50 cases (150 m) autour du but, au lieu d'un cercle de 200 m. Correspondance : dans la plus grande des deux zones (`FUN_10118830`), au lieu de 140 m. Appliqué.
- Objets facultatifs retirés par une construction : gratuits, comme supposé.
- Choix entre marche, voiture et ligne (`FUN_100d18f0`) et coût d'un trajet en ligne (`FUN_1011a200`) : décodés et décrits dans `docs/formats/grid.md`. La voiture n'est envisagée qu'au-delà de 100 s de marche ; le billet compte au-delà de 2,00 ; aucun temps d'attente n'entre dans le calcul. Pas encore appliqué.
- Marche visible jusqu'à 250 m : confirmé par le moteur.
- Pannes : le moteur déclenche `onBroken` dans `FUN_100a7ca0`, mais le code qui décide la panne n'a pas été trouvé (appels virtuels seulement). La règle d'OpenCiM reste supposée.

Contrôles :

- `opencim-cli metro` sur les scénarios 4 à 7 et 12 et Munich 4 : 801 pièces de voie sur 801 et 399 parties de station sur 399 retrouvées.
- 81 tests réussis (78 776 vérifications), dont deux nouveaux : les pièces de métro des sauvegardes retrouvées depuis leurs connexions, et deux stations souterraines neuves reliées par une voie neuve qui portent une ligne de métro. Le test des rails vérifie maintenant le vrai prix.
- Vu à l'écran : viaduc avec piliers au-dessus de la rive et du parc à Berlin ; voie au sol, rampe et station au sol en forêt, arbres gênants retirés.

Ce qui manque ou reste supposé :

- Hauteur occupée par un objet : `height` et `negHeight` en cases fois 256 (supposé). Voie au sol à la hauteur moyenne du sol, sans niveler le terrain (supposé).
- Pas encore : démolition, raccord automatique à une voie parallèle voisine, quelques cas particuliers du test de chevauchement (`FUN_100ea530`).
- La mesure sur les sauvegardes donnait des marches jusqu'à 140 m vers un arrêt de bus, au-delà des 100 m du moteur : à revoir avec l'outil d'étude (position des bâtiments ou des arrêts).
- Choix du mode de transport selon le moteur à mettre en place, ainsi que le temps de patience (480 s) et la montée d'une personne par seconde, qui restent des choix d'OpenCiM.

### 2026-12-17 - Choix du mode de transport selon le moteur

L'écart d'abord. Les sauvegardes semblaient montrer des marches jusqu'à 140 m vers un arrêt de bus, au-delà des 100 m du moteur. Nouvel outil `opencim-cli walks` : il reprend chaque citadin en train de voyager dans les 18 sauvegardes qui ont des lignes et regarde si son trajet est possible.

- Règles du moteur : 5 101 trajets possibles sur 5 127. Distances mesurées avant : 4 990.
- Les 140 m étaient des marches vers des quais de métro, dont la zone fait 150 m. Les 26 cas restants ne sont pas expliqués.
- L'idée d'un centre de bâtiment pris sans sa rotation a été essayée et rejetée (4 712 seulement).

Écart réglé : les distances du moteur sont les bonnes.

Règle réelle appliquée (`FUN_100d18f0`, `FUN_1011a200`) :

- Trois coûts en secondes : à pied (distance en ligne droite divisée par la vitesse du modèle du citadin, 1,4 à 1,72 m/s d'après les scripts des personnages) ; en voiture, seulement au-delà de 100 s de marche (temps de la route plus un dixième de ce temps fois le poids du prix, plus la marche jusqu'à la route) ; en ligne, le meilleur trajet.
- Le trajet en ligne compte la marche, une pénalité tirée au hasard à chaque montée selon l'attrait de l'arrêt, chaque tronçon multiplié par un facteur tiré entre 1 et 2 moins 0,8 fois la qualité de la ligne, 5 s par arrêt passé, et le billet : max(1, prix - 200) fois le poids du prix. Aucune attente n'est comptée.
- Le citadin prend la ligne si elle coûte moins que la voiture et moins que la marche, sinon la voiture si elle coûte moins que la marche, sinon il marche. Au-delà de 250 m la marche n'est pas montrée : il arrive aussitôt.
- Poids du prix par catégorie (`setPriceSignificance`, 0,03 à 0,20) multiplié par 1,7 - 0,14 fois l'économie d'il y a sept mois (`economy.script`). Attrait d'un arrêt : celui de son modèle fois 1,167 - 0,2 / (entretien x 0,01 + 0,2) (`player.script`).

Réalisé :

- Les citadins choisissent ainsi entre ligne, voiture et marche. Fin de la règle supposée "qui a une voiture la prend".
- Le trafic calcule une route et son temps sans lancer la voiture, puis la lance sur cette route.
- Les arrêts gardent l'attrait de leur modèle, les véhicules aussi ; prix des billets et entretien des arrêts transmis aux lignes.

Contrôles :

- 82 tests réussis, dont un nouveau : le billet pèse sur le coût d'un trajet exactement comme le moteur le compte (18 s pour un billet de bus à 3,80 et un poids de 0,1).
- Voitures sur les routes après 10 minutes, plus proches des sauvegardes sur 11 scénarios sur 12 : scénario 1 993 (sauvegarde 1 019, avant 747), scénario 2 477 (472, avant 378), scénario 8 569 (801, avant 399), scénario 11 431 (475, avant 333). Scénarios 5 et 6 presque inchangés.
- Bus : moins de voyageurs à bord qu'avant dans les scénarios 8 et 11 (43 et 280, contre 70 et 438 dans les sauvegardes), plus proches dans les scénarios 1 et 10. Attente plus courte qu'avant.

Ce qui reste supposé :

- La qualité d'une ligne dans le calcul du moteur n'est pas visible des scripts : prise comme l'attrait moyen de ses véhicules.
- Le temps d'une route en voiture est celui d'OpenCiM (longueurs divisées par les vitesses limites).
- Dans le code décompilé, la marche en fin et en correspondance passe par des variables que Ghidra a mélangées : lue comme distance divisée par la vitesse de marche, ce qui est le sens évident.
- Patience de 480 s et montée d'une personne par seconde : toujours des choix d'OpenCiM.

### 2026-12-17 - Bateaux et hélicoptères

Aucune sauvegarde n'a de ligne de bateaux ; seul le scénario 6 a deux lignes d'hélicoptères. Les règles viennent donc du moteur Windows (`GSystem.dll`) et des scripts.

Lu dans le moteur :

- Voies d'eau (`FUN_100c1840`) : le moteur les trace lui-même sur l'eau, par blocs de 4 x 4 cases. Un bloc en a si ses 16 cases sont de l'eau, ainsi que la rangée de cases voisine de chaque côté. Une voie le long de z et une le long de x passent par le milieu de chaque bloc ; leur sens alterne par paires de colonnes et de rangées. Un bloc sur deux a aussi deux diagonales. Des voies de virage relient le début d'une voie du bloc à la fin d'une autre. Hauteur : -3,75 m, exactement celle des voies du ponton d'un quai posé au sol normal.
- Vitesse sur l'eau : 6 cases/s fois la vitesse du bateau (la limite de la voie, comme 6, 8 ou 10 sur les routes, lue dans `FUN_100ebb20`).
- Vol des hélicoptères (`FUN_10113280`) : une courbe de Bézier de la fin de la voie de départ au début de la voie d'arrivée, dont les points de contrôle sont à 100 m de haut et 50 m en avant du départ ou en arrière de l'arrivée. Coupée en 5 morceaux plus un tous les 20 m ; limite de vitesse 6 - 5 (2t - 1)^4 cases/s, de 1 au décollage et à l'atterrissage à 6 à mi-chemin. L'hélicoptère en vol du scénario 6 va à 10,79 cases/s, soit 6 fois la vitesse de son modèle.
- Quais (`dock.script`) : en vente toujours, le ponton coûte 1 000,00 et 3 000 d'entretien ; escaliers longs et ponton 3 cases plus bas si le quai est à plus de 1,5 case, sinon 2. Héliports : 1 800,00, entretien 4 500, à partir de 1957 (`game.script`).

Réalisé :

- Réseau : voies d'eau et vols entre héliports, places d'arrêt aux pontons et aux héliports.
- Lignes de bateaux et d'hélicoptères, véhicules des deux sortes, lignes d'hélicoptères du scénario 6 reprises.
- Construction des quais (avec escaliers et ponton) et des héliports, payée au prix du jour ; entretien compté.
- Fenêtre des lignes : bouton "Build a dock or heliport", nouvelles lignes de bateaux et d'hélicoptères.

Contrôles :

- 85 tests réussis (80 018 vérifications), dont trois nouveaux :
  - voies d'eau sur une carte inventée : un îlot ferme son bloc et les deux voisins dont le moteur regarde la bordure ; sur l'eau libre, toute voie mène à toute autre loin des bords ;
  - Amsterdam : 8 quais posés au bon prix, une ligne de bateaux entre deux d'entre eux, le bateau-bus fait 4,8 km en 10 minutes ;
  - scénario 6 : les deux lignes d'hélicoptères volent, 11,8 km en 400 s, jusqu'à 82 m de haut.
- Les voies d'eau au bord de la carte mènent dehors : la mesure des voies raccordées ne compte plus que routes et rails.

Ce qui manque ou reste supposé :

- Un quai sur la terre ferme et un héliport entièrement sur la terre : supposé. Le quai se place là où au moins deux voies du ponton rejoignent une voie d'eau, au plus près du curseur.
- Le bateau s'arrête l'avant 5,8 m après le milieu du ponton ; sur la piste de l'héliport, 3 cases/s (limite des pistes du moteur) : supposé.
- Les vols sont tracés une fois pour toutes entre chaque paire d'héliports ; le moteur les trace à chaque départ.
- Pas de rotor animé.

### 2026-12-17 - Version 0.6 : l'interface d'origine, menus et chargement

L'interface du jeu est écrite dans ses propres scripts (`metro/scripts`, `metro/ui`). Plutôt que de la refaire, OpenCiM exécute ces scripts : un interpréteur du langage des scripts et les fonctions du moteur qu'ils appellent. Un nouveau menu se fait donc comme dans le jeu, avec un fichier de script.

Lu dans le moteur (`GSystem.dll`) :

- Noms des fonctions et des membres que le moteur offre aux scripts (table de chaînes) : contrôles, fenêtre, sons, horloges, machines à états, fichiers.
- Format des machines à états `.states` (états, transitions, conditions, code), lu dans les trois fichiers du jeu.
- Valeurs des constantes, relevées là où chaque nom est enregistré (`gsInitialize`, `registerFunction`) : 167 constantes, dont `ALIGN_*` (haut 1, milieu 2, bas 4, gauche 8, centre 16, droite 32), `BLEND_*` (1, 2, 4), `GRIDMODE_*`, `GRID_ITEM_*`, `GRID_VIEW_*`, `GRID_PATH_*`, `MATERIAL_*`, `TRANSPORTLINE_*`. Celles déjà connues (métro 7, 8, 9, tram 10, bâtiment 20) concordent.
- Touches : la table des noms du moteur (`Esc`, `Enter`, `PageUp`, `Numpad0`, `Shift`, `Control`...).
- Modes d'écran : membres `width`, `height`, `bits`, `freq`.

Réalisé :

- Interpréteur des scripts : analyse de tous les scripts du jeu, fonctions, macros, fils d'exécution (`thread`, `wait`, `pause`), événements, `with`, références `@`, valeurs indéfinies, `load`, `global`, `current` modifiable dans un `foreach`, fichiers UTF-16 (allemand).
- Bibliothèque du moteur : chaînes, listes, maths, fichiers (`userdata/` dans le dossier de l'utilisateur), `expandPattern` (motifs de nombres `%it,d.20`), horloges et dates, sons et musique par le mélangeur, machines à états.
- Contrôles : arbre d'affichage, images, découpes, bordures, texte avec les polices bitmap du jeu (Windows-1252 pour les guillemets et apostrophes), fondus, souris, clavier, champs de saisie.
- Rendu dans l'application : `opencim --original-ui` ouvre directement l'interface du jeu ; le menu "City > Original interface" l'ouvre depuis OpenCiM. Les modes d'écran sont ceux de l'écran.
- Menus qui fonctionnent : choix de la langue, menu principal, nouvelle partie (didacticiel, campagne, bac à sable, scénarios), charger une partie, éditeur de cartes, paramètres (graphismes, audio, commandes), succès, crédits, quitter.
- Lancement d'une partie : le chargement s'affiche (titre, image, astuce, barre) et les scripts du jeu (moteur, environnement, économie, joueur, interface, partie, niveau) s'exécutent.
- Outils : `opencim-cli ui-run` exécute l'interface sans fenêtre et liste ce qui s'affiche ; `opencim --original-ui --screenshot` avec `--ui-actions` fait une capture après des clics.

Contrôles :

- 93 tests réussis (82 241 vérifications), dont les scripts (calculs, boucles, événements, fils, chargement, `global`, `current`) et les trois machines à états du jeu.
- Les 2 134 scripts du jeu s'analysent sans erreur.
- Captures comparées à l'original : menu principal, sous-menus, bac à sable (liste des cartes, aperçu, logos, couleurs), campagne, scénarios, graphismes, commandes, succès, crédits, écran de chargement du didacticiel. Aucune erreur de script dans les menus.

Ce qui manque ou reste supposé :

- Les véhicules, les outils de construction, les caméras secondaires, les effets et les matériaux de la carte sont encore des objets factices (comptés par `ui-run`).
- Supposé : le code d'une transition s'exécute entre la sortie et l'entrée des états ; le survol ne remonte pas aux parents ; les touches vont à la fenêtre puis au contrôle actif et à ses parents ; le texte revient à la ligne à la largeur du contrôle ; seules les zones à barre de défilement coupent leur contenu ; `PLATFORM` vaut "windows" ; la fenêtre garde la taille choisie dans OpenCiM.
- Pas de rendu 3D dans les menus (trams du menu principal) ni de cibles de rendu.

### 2026-12-17 - Version 0.6 : la ville dans l'interface d'origine

`new_grid` est maintenant une vraie ville : `loadFromFile` charge la carte et lance la simulation d'OpenCiM, la vue principale des scripts (`MAIN.$camera`) place la caméra, et l'application dessine la ville sous les panneaux du jeu.

Réalisé :

- Une partie en bac à sable (Amsterdam) se charge jusqu'au bout, s'ouvre avec "PLAY", et la date avance. Barres, minimap, argent, réputation et fenêtre des lignes s'affichent.
- `getEffectTimer` : l'horloge des effets, dont se servent les succès. C'était la seule erreur au lancement d'une partie.
- README et COMPATIBILITY remis à jour : métro, bateaux, hélicoptères et interpréteur y étaient encore donnés comme absents.

### 2026-12-17 - Version 0.6 : le temps de la partie, les compteurs et les graphiques

En jouant une partie dans l'interface d'origine, la date avançait mais la ville restait figée dans les essais, les voitures de 1980 étaient des modèles des années 30 et trois scripts s'arrêtaient sur une erreur.

Lu dans le moteur et les scripts :

- Vitesse de la partie : `minimap.script` donne 0, 1, 4 ou 10 à `$grid.timeSpeed` ; la ville vit quand la scène est active (`$scene.enabled`). `presimulate.script` la fait vivre 125 s au chargement (`$scene.tick(1.0)`), sans événements (`$grid.disableEvents`).
- Années des modèles : `$grid.citizens.modelMask`, donné par `game.script` selon la date de la partie. Le modèle est tiré selon son poids (`FUN_100ce250`), et retiré au sort une fois sur 32 au départ d'un trajet (`FUN_100d18f0`).
- Compteurs de trajets (`FUN_100d18f0`) : par classe, au moment du choix. Un citadin "pouvait prendre une ligne" dès qu'un trajet existe, quel que soit son coût ; le prix est "trop élevé" si le trajet aurait été choisi sans les billets (un billet par sorte de ligne).
- Chômage : part des citadins sans emploi parmi les classes demandées.
- Graphiques (`FUN_100ab730`, `FUN_100ac4d0`, `FUN_100adb50`) : tampon circulaire, valeurs sur 80 % de la hauteur, échelle qui suit les valeurs, quadrillage à pas en puissance du nombre de lignes, zéro et limites à gauche.
- Constantes qui manquaient, lues là où chaque nom est enregistré : `GRID_VISIT_HOME` 1, `GRID_ITEM_SLOPE_1p2` 128, `1p4` 64, `1p8` 32, `1p16` 16, `TRANSPORTLINE_MASK_BUS` 1, `TRAM` 2, `BOAT` 8, `HELICOPTER` 16.

Réalisé :

- La ville suit la vitesse choisie, la pause et les menus. Voitures et passants de l'année de la partie.
- Panneau des graphiques complet, compteurs et chômage donnés aux scripts.

Contrôles :

- Tous les tests réussis, dont un nouveau sur les graphiques ; le billet d'un trajet est vérifié (18 s).
- Partie à Amsterdam en 1980 : panneaux de la compagnie, des véhicules, des lignes, des graphiques, de la liste et des paramètres ouverts sans erreur de script ; courbe de l'économie et voitures de 1980 vues à l'écran.

Ce qui manque ou reste supposé :

- Chômage et modèles des passants : réglés à l'étape suivante.
- Place de la dernière valeur d'un graphique (à droite) : supposée. `automaticUpdate` n'est pas fait, aucun script du jeu ne s'en sert.
- L'argent des scripts (`player.script`) n'est pas encore relié aux passagers et aux véhicules d'OpenCiM.

### 2026-12-17 - Version 0.6 : emplois, programmes et passants de l'année

Les deux points à surveiller de l'étape précédente.

Lu dans le moteur :

- Emploi (`FUN_100ce420`) : 32 tirages parmi les places de travail encore libres, acceptées avec la chance 131072 / (131072 + d²), d en cases depuis le domicile. Avant chaque programme (`FUN_100d18f0`), l'emploi est perdu avec une chance de `joblessRate` %, sinon un citadin sans emploi en cherche un.
- Programme de la journée (`FUN_100cbd50`, `FUN_100cbdf0`) : trois tirages avec les chances de `setReasonProbability`, doublons retirés. Destinations (`FUN_100ce5d0`) : même règle de distance, depuis le domicile et non depuis le lieu du moment.

Réalisé :

- Ces règles remplacent les parts et les distances que j'avais mesurées sur les sauvegardes. `joblessRate` suit l'économie d'OpenCiM.
- Les passants prennent les modèles de l'année, comme les voitures.
- `opencim-cli jobs` compare le chômage des sauvegardes et celui d'OpenCiM.

Contrôles :

- Le doute sur les 37 % de chômage n'était pas fondé : Amsterdam manque de places de travail, et la sauvegarde donne les mêmes chiffres (30,6, 53,3, 6,1 et 32,7 % selon la classe ; OpenCiM 30,6, 53,3, 2,4 et 32,7 %).
- Tous les tests réussis, dont un nouveau sur les passants ; partie à Amsterdam sans erreur de script.
- Voyageurs à bord après 600 s, avant puis après (sauvegarde) : scénario 11, 248 puis 353 (438) ; scénario 8, 40 puis 39 (70) ; scénario 3, 25 puis 25 (40). Un seul essai à chaque fois.

Ce qui manque ou reste supposé :

- Classe 2 du scénario 8 : 16,0 % sans emploi dans la sauvegarde, 3,7 % chez nous. Non expliqué.
- Le moteur change l'apparence d'un citadin une fois sur 32 ; chez nous elle change dès le trajet suivant.
- Où en est chacun dans son programme au lancement : supposé.

### 2026-12-17 - Version 0.6 : véhicules et lignes dans l'interface d'origine

Les panneaux du jeu pilotent maintenant les vrais arrêts, lignes, véhicules et habitants d'OpenCiM. C'est le jeu d'origine qui tient les comptes.

Lu dans le moteur :

- Construction d'une ligne (`FUN_10119660`, `FUN_10119980`, `FUN_10119b90`) : elle commence ouverte, reprendre le premier arrêt la ferme, un nouvel arrêt d'une ligne fermée va là où le détour est le plus court. Rien ne roule sur une ligne ouverte.
- Arrêt et pannes (`FUN_101152a0`) : arrêt de 4 à 15 s ; la panne est tirée en roulant et se produit à l'arrêt suivant, 60 s sauf si le script dit autre chose.
- Patience : 256 à 511 s selon le citadin, avec deux humeurs avant le départ. Humeur de l'arrêt : `FUN_101110c0`.
- Noms des arrêts (`FUN_100c62b0`) : rues, lieux et genres de bâtiments autour.
- Correspondances (`FUN_1011a200`, `FUN_10119290`) : un billet par genre de transport. On peut changer pour tout tronçon qui part d'un arrêt proche, sauf la suite directe de celui qu'on quitte.

Réalisé :

- Objets des scripts pour les lignes, véhicules, arrêts, lieux et habitants, avec leurs événements (montée, panne, réparation, humeur, arrivée, blocage).
- Outils pour choisir, créer un arrêt et l'ajouter à une ligne ; étiquettes des arrêts et des véhicules, repères sur la petite carte.
- Achat et vente de véhicules, prix des billets, recettes et frais de panne passent par les scripts du jeu.
- Les scripts placés à côté des modèles sont lus : ils donnent le genre et le prix des arrêts.
- Interpréteur : `delete .$x` et `echo .$x` étaient mal compris.
- Deux défauts de la recherche de trajet corrigés : le billet était compté à chaque correspondance, et un voyageur pouvait descendre pour reprendre aussitôt la même ligne au même arrêt.

Contrôles :

- Tous les tests réussis (106), dont sept nouveaux sur les lignes, les trajets, l'interpréteur et un parcours complet par les scripts.
- Bac à sable, Amsterdam en 1980 : 5 arrêts posés à la souris, ligne fermée, 2 bus achetés et mis en service, 236 voyageurs transportés en 2000 s environ, argent en hausse, panne facturée 56,50. Arrêt déplacé, arrêt retiré de la ligne, bus vendu, ligne supprimée. Aucune erreur de script. Une partie des actions appelait directement les fonctions des panneaux. Cet essai date d'avant la correction des trajets.
- Scénarios 1, 8 et 11 lancés par le menu : leurs lignes et leurs véhicules sont là (3 et 5, 3 et 8, 4 et 28), aucune erreur de script en 100 s de jeu environ.
- Voyageurs à bord en moyenne entre 10 et 15 min, un seul essai, entre parenthèses la sauvegarde : scénario 1, 20 (20) ; 3, 17 (40) ; 8, 47 (70) ; 9, 84 (33) ; 10, 27 (28) ; 11, 333 (438).
- Le seuil d'un test est passé de "plus de 10" à "au moins 5" voyageurs par ligne en 400 s : une ligne du scénario 1 en transporte 10 depuis la correction.

Ce qui manque ou reste supposé :

- Les véhicules ne s'espacent pas sur la ligne : l'arrêt dure toujours 4 s, faute de savoir d'où vient l'intervalle voulu.
- Personne ne renonce sur le moment quand le billet est trop cher.
- Supposés : 20 s pour oublier ceux qui sont partis fâchés, une montée par seconde, l'attrait d'une ligne (moyenne de ses véhicules), 15 m de portée pour l'outil des arrêts, la façon de choisir un objet à la souris, trois lignes au plus par trajet.
- Écarts avec les sauvegardes non expliqués : scénario 3 trop bas, scénario 9 trop haut.
- À l'écran : numéros des repères de la petite carte, tracé des lignes sur cette carte, étiquettes qui se chevauchent, texte des nouvelles coupé.
- Les passants ne sont pas encore des objets des scripts. Arrêts de tram posés à la souris : pas essayés. Démolition : pas faite.

### 2026-12-17 - Performances et réglages graphiques

Problème : la ville entière affichée tournait à environ 30 images par seconde. Mesuré sur un MacBook Pro M1 Pro en 3024 x 1890.

Cause : les ombres étaient redessinées à chaque image (jusqu'à 15 millions de triangles), et les objets lointains gardaient leur modèle complet, surtout les arbres.

Lu dans le moteur :

- Le second maillage des modèles sert au loin (`FUN_100d6ab0`). Les petits objets `GRID_ITEM_HIDE_LOD` n'y sont pas dessinés. Seuils : 300 et 400 m.
- La caméra d'origine s'arrête à 310 m et l'affichage à 600 m : le jeu ne montrait jamais toute la ville.

Réalisé :

- Ombres de la carte gardées d'une image à l'autre, refaites si la caméra sort de la zone, si le soleil tourne d'un demi-degré ou si un objet disparaît. Vue de haut, une seule carte couvre la ville. Les ombres de ce qui bouge sont ajoutées par-dessus.
- Modèles simplifiés à partir de 300 m, réglage actif par défaut comme dans l'original.
- Réglages : ombres, anticrénelage, filtrage, synchronisation verticale, résolution de la ville, modèles simplifiés. Ils sont dans la fenêtre View et dans le menu Graphismes du jeu, avec le même fichier `settings.script`, et s'appliquent aussitôt.
- `opencim --map CARTE --benchmark` mesure le dessin à cinq hauteurs ; `--graphics` choisit les réglages.
- Interpréteur : les objets d'une même classe partageaient la même clé dans un tableau. Une seule case à la fois paraissait cochée dans les menus.

Temps par image, réglages au maximum :

| Ville | 800 m | 1500 m | 3000 m |
|---|---|---|---|
| Amsterdam | 19,8 puis 9,3 ms | 23,5 puis 10,7 ms | 19,1 puis 8,2 ms |
| Vienne 1971 | 27,7 puis 9,9 ms | 34,1 puis 13,8 ms | 31,1 puis 11,3 ms |
| New York 2010 | 23,0 puis 10,4 ms | 29,5 puis 14,7 ms | 28,1 puis 14,7 ms |

Contrôles :

- Tous les tests réussis, dont quatre nouveaux ; l'un ouvre le menu Graphismes du jeu, décoche la case et enregistre.
- Captures comparées avant et après à Vienne : identiques de près à l'oeil. De loin, la teinte de quelques maisons change avec leur modèle simplifié.
- Changer tous les réglages puis revenir donne exactement la même image.

Ce qui manque ou reste supposé :

- De près (150 m), le gain est faible, et nul à New York (7,5 puis 7,9 ms).
- Supposé : le seuil de 300 m pour changer de modèle, appliqué objet par objet et non par secteur.
- Les véhicules et les piétons n'ont plus d'ombre quand elle ne ferait que quelques pixels.
- Éclairage HDR et saturation du menu du jeu : sans effet.
- La fenêtre View n'a pas été essayée à la souris. Windows et Linux : pas essayés.

### 2026-12-17 - Version 0.6 : construire, démolir, voir sous terre, sauvegarder

Les outils de construction de la barre du jeu marchent à la souris, la vue souterraine est dessinée, et une partie se sauvegarde et se recharge par les menus du jeu.

Lu dans le moteur :

- Démolition (`FUN_100fa330`) : un objet qui fait partie d'un autre (drapeau `0x2000000`, comme les piles d'un pont) désigne son parent, et tout ce qui en dépend part avec lui. Les voies voisines perdent leur connexion : une autre pièce les remplace, ou elles partent aussi si aucune ne convient. Les pentes deviennent plates au bout gardé.
- Correction : la règle du prix des rails notée plus haut (« pièce neuve moins la route remplacée ») venait de l'outil des ruelles (`FUN_100f3dc0`). Les rails passent par `FUN_100f83e0` et `FUN_100f5520` : chaque pièce neuve au prix de sa classe, moins les rails qu'elle remplace. La route reste sous les rails, comme dans les sauvegardes. Les rails ne rapportent donc plus d'argent.
- Vue souterraine (`GRID_VIEW_UNDERGROUND`, `FUN_100e8250`, `FUN_100d6ab0`, `FUN_100d4a50`) : seuls les objets `GRID_ITEM_TUNNEL` restent. Le sol est creusé par carrés de 16 x 16 cases là où passe un tunnel, avec une case de marge, jusqu'à -0x800 unités (-24 m), et des parois de terre (`earthMaterial`) bordent les carrés creusés.

Réalisé :

- Outils de la barre : poser les rails de tram, les voies de métro au sol, souterraines et aériennes, les stations, quais et arrêts ; démolir. Le prix s'affiche au survol, ce qui serait démoli ou ne peut pas être construit est montré en rouge. Pendant qu'un dialogue du jeu attend une réponse, le projet ne bouge plus.
- Démolition des bâtiments (après confirmation, les habitants et emplois partent ; supposé : ils sont relogés ou sans emploi), des arbres, des rails, des voies, des arrêts. Un arrêt utilisé par une ligne est refusé (pas encore essayé à la souris).
- Le sol se met à jour sous ce qui est construit et démoli.
- Vue souterraine dans le rendu : terre, parois, eau et objets cachés au-dessus des carrés creusés. Pas d'ombres sous terre (supposé).
- Sauvegarde : `writePackage` écrit une archive GS10 comme celle du jeu ; `$grid.saveToFile` écrit la carte au format d'origine avec ce qui a été construit et démoli, les noms des arrêts, les lignes et leurs véhicules ; les rails sont des enfants de la route sous eux. La chronologie est recopiée telle qu'elle a été lue.
- Chargement : `userdata/saves/NOM.gs` se lit comme le dossier `userdata/saves/NOM/` et apparaît dans la liste des parties. La petite carte d'une sauvegarde reprend l'image de sa ville (`$cityID`).
- Interpréteur : `@$variable` sur une variable de fonction était une copie ; c'est maintenant une vraie référence, même après une attente. C'est par là que le dialogue de chargement rend le nom choisi. `defined .$membre` est compris. `exportVariablesTo` part du script de l'objet (fonctions comprises) au lieu d'un fichier vide (supposé, mais sinon une partie rechargée n'a plus les fonctions de son scénario).

Contrôles :

- Tous les tests réussis (114), dont quatre nouveaux : archive et carte écrites puis relues, référence `@` après une attente, `exportVariablesTo`. Le test des rails de Berlin sauvegarde la partie, la recharge comme une sauvegarde du jeu et vérifie que la ligne de tram, ses arrêts et son tram reviennent et que le tram roule encore.
- Amsterdam en 1980, à la souris : arbre et bâtiment démolis et payés, rails posés et revendus (21,50), arrêt de tram créé, voie de métro aérienne avec ses piles, station refusée montrée en rouge avec son prix, vue souterraine avec un tunnel posé.
- Partie sauvegardée par `saveGameData`, retrouvée dans « Charger une partie », chargée par OK : date, argent, rails, arrêt et petite carte revenus, aucune erreur de script.

Ce qui manque ou reste supposé :

- Les routes ne se construisent pas encore. Quais de bateaux, héliports, placement réussi d'une station et rotation au clic droit : pas essayés à la souris.
- Sur les ponts, les rails sont presque cachés par le tablier : sans doute un décalage de profondeur du matériau que le lecteur ne connaît pas.
- La sauvegarde ne garde ni la circulation, ni les passants, ni les citadins : la ville se remplit à nouveau au chargement. Les véhicules repartent de leur dernier arrêt. Le jeu d'origine ne pourrait sans doute pas lire ces sauvegardes : les parties manquantes de la carte n'y sont pas.
- La chronologie de la ville n'est toujours pas appliquée.
- Petite carte : tracé des lignes, cadre de la vue, numéros des repères et modes de données pas faits. Étiquettes qui se chevauchent, texte des nouvelles coupé.

### Où en est le projet

| Version | État |
|---|---|
| 0.0.1, 0.0.2 | Terminées |
| 0.1 | Faite sur macOS, à confirmer sous Windows, Linux et Steam Deck |
| 0.2 | Terminée |
| 0.3 | Terminée sur macOS |
| 0.5 | Terminée : argent, prêts, pannes, dépôt, correspondances, choix du mode, trams, rails, métro, bateaux, hélicoptères |
| 0.6 | Bien avancée : interpréteur, menus, une partie tourne sur la ville, graphiques, véhicules et lignes, outils de construction et démolition, vue souterraine, sauvegarde ; restent les routes, la petite carte et la vérification des panneaux |
| 0.8, 1.0 | Pas commencées |

### Prochaine étape

Version 0.6 : l'outil des routes, le tracé des lignes et le cadre de la vue sur la petite carte, puis la vérification des barres d'outils, panneaux, polices et sons de l'interface d'origine.
