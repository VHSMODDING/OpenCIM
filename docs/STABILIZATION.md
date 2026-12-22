# Stabilisation avant la version 1.0

Ce suivi regroupe le travail autorisé pour terminer les chantiers de ROADMAP.md.
Une case ne sera cochée qu'après validation ; un rendu sans erreur ne constitue
pas à lui seul une validation visuelle.

- [ ] Rendu : comparer fenêtres, vitraux, cabines et phares de jour et de nuit,
  à plusieurs distances, sur les bâtiments et véhicules du jeu et des extensions.
- [ ] Circulation : éliminer les chevauchements des trains de Londres, conserver
  le seuil du test existant et vérifier aussi les autres véhicules.
- [ ] Scénarios : atteindre les objectifs par les actions du joueur, vérifier
  échec, récompenses, sauvegarde/reprise et passage au scénario suivant.
- [ ] Sauvegardes : restaurer citoyens, véhicules en déplacement et passagers ;
  vérifier la continuité des trajets et les allers-retours de sauvegarde.
- [ ] Plateformes : exécuter les vérifications sur Windows, Linux, Steam Deck,
  macOS Intel et Apple Silicon. La CI de compilation ne remplace pas les essais
  graphiques avec les fichiers du jeu.
- [ ] Version 1.0 : suite complète sans échec, compatibilité/documentation à jour,
  contrat de modding défini et testé, paquets de distribution vérifiés.

Les routes libres, courbes et ronds-points restent le chantier ultérieur indiqué
par ROADMAP.md ; ils ne sont pas nécessaires à la stabilisation de l'existant.

## Point de départ

Le test d'installation `vehicles do not run through each other` reproduit quatre
chevauchements ferroviaires à Londres (deux autorisés), contre zéro à Amsterdam
et dans le scénario 1. Le seuil reste inchangé pendant la correction.

## Première correction validée

Les collisions des véhicules urbains utilisent désormais les voitures rigides
et leurs poses de bogies, comme leur affichage, plutôt que seulement les points
de la courbe des rails. Le test existant passe sans modification de son seuil :
zéro chevauchement ferroviaire à Londres, Amsterdam et dans le scénario 1.
Les trois cartes sont simulées pendant 600 secondes. La suite unitaire passe.
Cela ferme ce défaut reproduit, pas la validation complète de la circulation.

## Sauvegarde : historique des véhicules

Une extension versionnée conserve maintenant condition, kilométrage en double
précision, usure réaliste, niveau de maintenance, kilométrage de début de mois,
recettes courantes et du mois précédent, passagers transportés et nombre de pannes.
Les fichiers anciens sans extension gardent leur comportement de chargement.

Validation : aller-retour du format, valeurs supérieures à la précision d'un
flottant simple, recettes négatives, puis sauvegarde/rechargement d'une vraie
ligne de tram et poursuite de sa circulation (75 assertions réussies).
Ce correctif ne restaure pas encore les positions des véhicules, les voyageurs
à bord, les files d'attente ou l'état des citoyens ; la case sauvegardes reste ouverte.

## Sauvegarde : mouvement des véhicules de ligne

L'extension de mouvement conserve désormais les voies sous les éléments du
véhicule, la route restante, la position, la vitesse, l'inversion des cabines et
les temporisations à l'arrêt. Les voies sont retrouvées par leur géométrie,
même si leur numéro interne a changé. Les notifications d'arrivée encore en
attente sont recréées pour que le véhicule ne reste pas bloqué à son arrêt.

Validation : tram sauvegardé en mouvement sur des rails construits puis rechargé
avec ses éléments à moins d'un millimètre de leur position précédente, vitesse
identique et circulation poursuivie. Tests synthétiques : poursuite identique,
renumérotation des voies, notification d'arrivée et rejet d'indices invalides.
Cela concerne les sauvegardes OpenCiM. Passagers, files d'attente, citoyens et
reprise des états de déplacement du jeu original restent ouverts.

## Sauvegarde : identités des citoyens

Une extension OpenCiM conserve désormais la population et, pour chaque identifiant,
la catégorie du citoyen, son domicile, son travail et son activité professionnelle.
Les références aux bâtiments passent par les objets sauvegardés et sont remappées
au chargement. Les places de travail libres sont recalculées depuis ces affectations.

Validation : aller-retour du format et rejet des catégories/références invalides ;
sauvegarde/rechargement réel avec comparaison des 30 255 citoyens de Berlin
(catégorie et positions des domiciles/travaux), puis poursuite du tram.
Les emplois du temps, les déplacements, les voitures privées, les passagers et
les files d'attente ne sont pas encore restaurés : ils restent à traiter.

## Sauvegarde : voyageurs à bord et files d'attente

L'extension OpenCiM conserve maintenant les voyageurs à bord et les personnes
dans les files, leurs identifiants de citoyens, destination, correspondances,
tickets déjà payés, temps d'attente et suite du programme de déplacement.
Les lignes et arrêts sont remappés à partir des indices de lignes sauvegardées
et des objets d'arrêt. La restauration vérifie le citoyen et le trajet avant
d'ajouter la personne à un véhicule ou une file ; les références impossibles
sont signalées sans laisser un citoyen bloqué dans l'état voyageur.

Validation réelle : un voyageur attend depuis 137,25 s et un autre est à bord
avec une correspondance ; après rechargement, leurs états sont inchangés et
tous deux terminent leur trajet à leur destination. Le test conserve aussi
les contrôles des 30 255 identités et de la position du tram. Tests unitaires
pour temps d'attente, tickets, correspondances et rejet des doublons/références
invalides réussis.

Restent ouverts : personnes à pied, voitures privées, transitions de montée ou
de descente et notifications d'arrivée en attente, puis états du jeu original.
La validation globale des sauvegardes reste donc ouverte.

## Sauvegarde : portes et arrivées en attente

La version 2 de l'extension voyageurs conserve maintenant les arrivées prêtes
à être traitées, les descentes différées avec leur délai restant et leur point
de sortie, ainsi que les petites animations de déplacement aux portes et dans
les escaliers de sortie. Les points, la progression, la vitesse et le délai
avant l'animation sont repris. Les acteurs restent rattachés à leur unique
identifiant de voyageur ; l'arrivée n'est pas rejouée après consommation.

Validation : sauvegarde prise pendant de vraies animations aux portes d'un bus
avec les fichiers du scénario 1, rechargement et comparaison des chemins et de
leur progression ; test unitaire du délai de 2,5 s et de la consommation unique,
y compris une retenue expirée à 0 s ; test tram avec quatre états de voyageurs
qui atteignent tous leur destination. Lecture de la version 1 conservée.

Restent ouverts : déplacements à pied ordinaires et accès aux arrêts,
voitures privées et leurs trajets, puis compatibilité des états du jeu original.

## Sauvegarde : trajets à pied des citoyens

L'extension `0x4f435703` conserve les marches ordinaires, vers les arrêts et
après une descente : position, modèle, animation, chemin restant, attente au
bord de la chaussée, état logique, programme restant, correspondance et tickets.
Les recherches de chemin en attente et les arrivées déjà prêtes sont des phases
distinctes. La sauvegarde termine les recherches sans consommer leurs résultats
ni faire avancer la simulation. Les passants décoratifs sont encore régénérés.

Validation : comparaison de progression à chaque pas, en tests synthétiques,
pour une marche active et un chemin en attente ; consommation unique de l'arrivée.
Aller-retour réel de Berlin avec comparaison des positions, animations et chemins.
Un autre rechargement vérifie 356 marches ordinaires, 23 accès aux arrêts et une
marche après descente, avec conservation des correspondances et tickets.
Les tests unitaires et ces deux tests d'installation passent.

Restent ouverts : voitures privées et leurs trajets, plans des citoyens inactifs,
états globaux nécessaires à une reprise complète et formats de sauvegarde natifs.

## Sauvegarde : trajets des conducteurs

Les trajets automobiles des citoyens conservent leur conducteur, véhicule,
modèle possédé, couleur, position, vitesse, chemin et destination. Les arrivées
déjà enregistrées par la circulation sont restaurées séparément. Les
réservations aux carrefours sont recalculées pendant la reprise.

Validation sur Berlin : 674 véhicules sur la route après rechargement, tram
compris. Comparaison des conducteurs, modèles, chemins, vitesse et couleur.
Le test synthétique vérifie la livraison unique de l'arrivée du conducteur.
Tests unitaires et test réel (140 099 assertions) réussis.

Restent ouverts : stationnement et propriété des voitures des citoyens hors
trajet automobile, plans inactifs, véhicules ambiants et services autonomes,
états globaux et sauvegardes natives.

## Sauvegarde : programmes des citoyens et stationnement

La table versionnée conserve pour chaque citoyen le lieu actuel, la destination
prévue, le délai, le programme restant, le véhicule possédé et utilisé, le choix
individuel de conduire et les coordonnées de sa place de stationnement. Les
places sont réattribuées sans doublon, puis le nombre de conducteurs et la
proportion de propriétaires qui conduisent sont restaurés. Le remplissage
initial de la circulation est évité pour les sauvegardes contenant cette table.

Validation réelle sur Berlin : les 30 255 citoyens, 2 897 conducteurs et 622
véhicules stationnés conservent leurs états comparés après rechargement.
Le test couvre également les trajets actifs et les programmes des personnes
inactives, soit 435 657 assertions réussies. Tests unitaires réussis.
Les véhicules autonomes, passants décoratifs, états globaux de simulation et
formats natifs demeurent ouverts.

## Sauvegarde des véhicules autonomes et passants

Les trains de la ville, avions et bateaux conservent leur composition, leur
identifiant, trajet, vitesse, arrêts, temporisations et phase de vol. Les
compositions autorisées, l'activation, le prochain identifiant et le générateur
aléatoire du trafic autonome sont restaurés. Les passants décoratifs reprennent
leur modèle, position, animation et direction, avec le générateur des piétons.
L'interface reprend aussi les paramètres des véhicules sauvegardés.

Validation sur Londres après 600 secondes de simulation. Jusqu'à 23 trains,
2 avions et 3 bateaux observés. Comparaison après rechargement des compositions,
routes, états, positions et passants, puis reprise du trafic. Le test réel
réussit avec 5 799 assertions, et la suite unitaire passe.

Restent les véhicules de service et d'urgence, les incendies et états globaux
de simulation, la compatibilité des états natifs et les autres chantiers.

## Sauvegarde des services et des statistiques de ligne

Les véhicules de service et d'urgence, les interventions, les incendies en
cours, les camions de retour et leurs temporisations sont sauvegardés. Les
routes sont résolues sur le réseau reconstruit. Le format conserve aussi
l'heure, les générateurs aléatoires, le mode horaire des citoyens et le cumul
des statistiques de ligne (tarif explicite, passagers, correspondances,
attente et utilisation de chaque arrêt).

Validation : Berlin, sauvegarde pendant une intervention de pompiers et
reprise jusqu'à l'extinction ; ligne de tram avec un tarif spécifique,
statistiques, positions et citoyens comparés. Les deux tests passent
(436 170 assertions). La lecture des extensions précédentes a été testée.
La compatibilité des enregistrements de déplacement du jeu original et
la reprise du ticker d'un incendie déjà en cours restent à vérifier.

## Rendu et distribution locale

Les vitraux ont maintenant des médaillons et des bordures colorées, avec un
filtrage des détails à distance. Le cycle nocturne reçoit un peu plus de
lumière ambiante. Comparaison visuelle OpenGL de Londres à midi et 23 h,
de la grande église, de Buckingham Palace et du tram 11 du pack 04 sur
Apple Silicon. Les contrôles de la géométrie des fenêtres, des phares et
du pare-brise sont effectués sur ces captures. Une validation exhaustive
de tous les modèles reste ouverte.

Le paquet macOS arm64 (cible minimum macOS 15) a été assemblé selon le
workflow de distribution, signé localement, vérifié, puis archivé. Les deux
exécutables démarrent en mode terminal ; l'archive passe son test d'intégrité.
Le contrat de contenu actuellement pris en charge est décrit dans
[MODDING.md](MODDING.md). Les autres plateformes et la validation complète de
leurs paquets demandent encore des environnements correspondants.

La seconde suite complète réussit en 436,77 s : 149 tests unitaires et 72 tests
d'installation, 608 575 assertions au total. Les scénarios démarrent 194 tâches
et vérifient 173 objectifs sans erreur de script ; leur réalisation par le
joueur reste à valider. Les derniers ajustements visuels ont été recompilés,
la suite unitaire relancée et les 16 modèles de tram inspectés. Les lentilles
des trams 12 et 13 ont été corrigées à partir de leurs textures et contrôlées
sur de nouvelles captures. Le paquet local a ensuite été reconstruit et vérifié.

## Lecture des sauvegardes originales

Les 32 cartes de scénario installées fournissent 902 639 enregistrements de
citoyens, 48 508 véhicules et 33 795 positions de personnes à pied. Les
identifiants, catégories et références de bâtiments ont été vérifiés dans les
données originales. Les identifiants de citoyens sont désormais conservés par
la version 2 de l'extension OpenCiM, notamment pour la recherche de citoyens
par les scripts.

En reprise directe, les véhicules dont les segments courant et suivant sont
résolus et connectés sont replacés avec leur vitesse et leur historique
contigu. Le chemin restant est recherché sur le réseau OpenCiM. Berlin reprend
865 des 1 035 conducteurs admissibles et Londres 1 198 des 1 459. Les scripts
originaux de préparation d'une nouvelle campagne appellent une réinitialisation
du trafic ; elle est maintenant honorée indépendamment de la reprise d'une partie.

Les enregistrements des voyageurs indiquent le véhicule de ligne, l'arrêt
d'attente, l'itinéraire et sa progression. À Berlin, les 20 voyageurs à bord
et 14 en file sont rétablis ; sept arrivées sont reprises et 20 marches
associées au transport sont réinitialisées depuis leur position enregistrée.
À Londres, neuf passagers à bord et deux en file reprennent. Les coordonnées
des piétons et leur orientation sont lues, puis la marche est reconstruite.
L'intégration vérifie les identifiants et les vitesses des voitures importées.
Les mouvements dont les références ne sont pas résolues, les véhicules
stationnés, les compositions privées et certains états de marche vers les
voitures restent à traiter.

## Validation des scénarios, du rendu et des plateformes

Le test de Berlin accepte la pétition originale `s01_task02`, construit deux
arrêts, ouvre une ligne, achète un véhicule et met la ligne en service. Le
script original valide l'objectif et verse sa récompense. La sauvegarde GS
créée par le jeu est rechargée par son menu ; la ligne active, les arrêts, le
véhicule et la progression sont vérifiés (42 assertions). La reprise a permis
de corriger deux références incorrectes des scripts d'interface, dans le
panneau des lignes et le panneau de scénario.

Les 49 cartes installées ont été rendues à midi et à 23 h (98 captures).
L'audit des textures de fenêtres traite 965 atlas sans échec, dont 414 avec
la méthode de repli. Les captures couvrent des points de vue représentatifs
et la vérification de chaque fenêtre de chaque modèle reste ouverte.

La compilation macOS x86-64, la suite unitaire et des tests d'intégration
avec les données du jeu ont réussi sous Rosetta. Une capture OpenGL de
Londres a été contrôlée. Windows x86-64 a été compilé avec MinGW, application,
CLI et tests. La CI prévoit désormais macOS Intel et Linux x86-64, avec des
paquets de publication associés. Les essais sur un Mac Intel physique,
Windows, Linux et Steam Deck restent à effectuer.

La suite complète a réussi en 447,20 s : 149 tests unitaires, 74 tests
d'installation, 1 316 335 assertions. Le test de campagne a ensuite été
étendu au rechargement depuis le menu et a réussi après la correction du
panneau de scénario, sur Apple Silicon et sous Rosetta. La vérification
des 194 tâches et 173 conditions d’objectif des douze scénarios a également
été relancée avec succès après la correction (97 assertions). Deux archives locales macOS (arm64 et x86-64) ont été
créées et vérifiées : architecture, cible macOS 15.0, signature ad hoc et
intégrité ZIP. Elles ne sont pas publiées.

## Reprise des voitures natives et objectifs supplémentaires

La lecture des 32 sauvegardes d'origine identifie 92 958 propriétaires de
véhicules et 809 681 citoyens sans voiture. Le choix est un index dans la
liste des modèles des scripts, toutes époques confondues. Les 16 411
références de stationnement se répartissent entre les places simples, les
places diagonales et les garages. Les 840 voitures stationnées de Berlin
et les 1 391 de Londres ont été rétablies. Les motos utilisent le modèle
stationné sans conducteur. Les 5 518 références d'unités suivantes ont
été contrôlées sans cycle ; les compositions privées sont conservées.
Les trajets à pied vers et depuis la voiture sont repris, avec des chemins
recalculés, et les temps d'attente des passagers en file sont lus.

Quatre objectifs de Berlin ont été satisfaits par les actions du joueur
(les lignes reliées, la pétition des scouts, la modernisation et la flotte).
Dans le scénario 4, le changement de salaire et la vente du véhicule
désigné ont également réussi via les fonctions originales des panneaux.
Des sauvegardes natives complètes ont été chargées depuis le menu de jeu
en utilisant leurs fichiers installés, conservés tels quels dans un paquet
GS temporaire. Les trajectoires des trains autonomes, les avions et les
bateaux natifs restent partiellement ou non résolus.

Les conditions originales de desserte composées uniquement de tests de
trajet sont maintenant exercées sur les douze scénarios : 45 objectifs ont
été validés avec de nouvelles lignes en service (385 assertions, dont les
actions de vente et de salaire). Les autres types de transport ont été
recherchés sur les réseaux existants, mais aucun objectif supplémentaire
admissible n'a pu être satisfait sans construction d'infrastructure.
Les objectifs avec comptages de passagers, délais et conditions financières
supplémentaires restent à valider.

Une suite complète intermédiaire a réussi en 466,02 s (223 tests,
1 428 208 assertions). Les changements ultérieurs de résolution de voies,
modèles et temps d'attente ont passé les quatre tests ciblés de reprise
native, circulation, collision et réalisation des objectifs berlinois
(1 098 707 assertions). Les tests n'affirment pas que les mouvements natifs
non résolus ont été reproduits à l'identique.

### Sens des voies et géométrie native du monde

La comparaison des références de trajets et des destinations a montré que
la liste suivant le segment courant va vers la destination, et que le
segment adjacent du bloc de tête est vers l'arrière. Le moteur résout
désormais ces références dans le sens du déplacement. Les tests directs
reprennent 1 019 conducteurs sur 1 035 à Berlin et 1 435 sur 1 459 à Londres.
La comparaison de 417 véhicules articulés sur un même segment confirme
que la distance augmente dans le sens du déplacement.

Les 11 000 paires de références d'eau des 32 cartes correspondent au
réseau généré dans l'ordre inverse. Berlin reprend ses sept bateaux et
Londres ses trois. Les 11 201 segments dynamiques des avions, stockés dans
les chunks `0x07030200`, fournissent les positions, orientations, longueurs
et vitesses limites de la trajectoire. Ils sont repris et conservés dans
les sauvegardes OpenCiM (extension du monde version 2). Le test direct
reprend 12 des 14 trains et un des deux avions de Berlin, 18 des 29 trains
et l'avion de Londres. Certains états de déplacement restent non résolus.
Les 32 paquets de sauvegarde native avaient réussi le chargement par le
menu après la correction du sens des voies ; la nouvelle validation des
paquets comprend les trajectoires d'eau et d'avion.

### Résultats finaux de cette campagne de validation

Les 32 sauvegardes natives installées ont été ouvertes depuis le menu,
avec leurs scripts, cartes et états originaux empaquetés dans des archives
GS temporaires. Un test enregistre ensuite les parties de Berlin et Londres
et contrôle les identifiants, les horaires et les lignes. La reprise directe
avec réenregistrement des avions autonomes conserve leur position et vitesse.
Le test d'intégration final des 32 paquets et des états de Berlin/Londres
passe 1 121 405 assertions, y compris les références d'eau.

| État natif | Repris | Enregistré |
|---|---:|---:|
| Conducteurs en déplacement | 24 678 | 25 661 |
| Véhicules stationnés | 16 411 | 16 411 |
| Trains autonomes | 314 | 407 |
| Bateaux autonomes | 293 | 301 |
| Avions autonomes | 37 | 51 |

Ces nombres proviennent du dernier chargement des 32 paquets. La recherche de la voie de queue par rapport à la locomotive et à la longueur du convoi, puis la prise en compte des distances négatives des voitures encore hors de la voie au départ, ont permis de reprendre 99 trains supplémentaires. Londres reprend 24 trains sur 29 et Paris 1920 en reprend 11 sur 21. Berlin
reprend ses deux avions, Londres son avion, après prise en compte du
progrès cumulé des trajectoires propres aux avions. Les itinéraires qui ne peuvent être
reliés de manière fiable sont encore partiellement repris.

Le test de scénarios passe sur les douze campagnes : 45 objectifs de
desserte et sept instances d'objectifs de nombre de lignes validés par
construction et mise en service, et les dix objectifs de trésorerie atteints par les fonds de la société ou les prêts des banques sélectionnés dans le panneau d’origine (438 assertions), ainsi que les objectifs
de flotte, de modernisation, de salaires et de vente déjà testés. Les 149
tests unitaires et les cinq tests ciblés de circulation, collisions, reprise
et scénarios réussissent également. La validation des autres objectifs
avec réalisation effective, des mouvements natifs restants et de la
lecture des sauvegardes OpenCiM par le moteur propriétaire reste ouverte.

### Reprise des hélicoptères et objectif final de Berlin

Les deux hélicoptères du scénario 6 sont repris à la vitesse d'origine sur
les trajectoires des héliports, à 0,015 m et 0,123 m des positions natives
calculées. La sauvegarde OpenCiM et son rechargement conservent la vitesse
et la position à moins d'un millimètre. Le test vérifie aussi la poursuite
du vol (11 594 m parcourus en 400 secondes de simulation).

L'objectif final de Berlin, `s01_task15`, est accepté par le script d'origine.
Les lignes en service transportent au moins 120 voyageurs jusqu'à leur
destination et la trésorerie dépasse 15 000. Le compteur est alimenté par
l'événement d'arrivée réel, le script valide l'objectif et cette réussite
reste enregistrée après rechargement. Le test de la campagne complète a compté 125 arrivées et 25 922,00 en trésorerie. Après sauvegarde et rechargement, la pétition de fin originale est acceptée et le scénario 2 démarre effectivement (92 assertions réussies).

### Reprise des sauvegardes vers la version 1.0

Le test de non-régression du chargement direct des 32 cartes natives installées
donne les résultats suivants.

| État natif | Repris | Enregistré |
|---|---:|---:|
| Conducteurs en déplacement | 25 631 | 25 631 |
| Conducteurs garés en fin de trajet | 30 | 30 |
| Véhicules stationnés | 16 411 | 16 411 |
| Trains autonomes | 407 | 407 |
| Bateaux autonomes | 301 | 301 |
| Avions autonomes | 51 | 51 |

Les conducteurs dont l'accès routier à destination ne peut être calculé
reprennent leur itinéraire natif lorsque toutes ses références sont résolues.
La reconstruction ferroviaire compare les voies possibles à la géométrie du
convoi et les avions suivent les bifurcations de l'itinéraire enregistré,
y compris les segments de vol individuels et la fin de trajet au terminal.
Les trains et bateaux déjà en circulation peuvent être repris à une distance
inférieure à celle exigée pour une nouvelle apparition, sous réserve de la
séparation physique des véhicules.

Trois objectifs d'achat de modèles précis ont été réalisés par les menus
d'origine après l'arrivée commerciale des véhicules (Vienne, Helsinki et
Amsterdam), ainsi qu'une instance supplémentaire d'objectif de nombre de
lignes. Les logements introduits par la chronologie avant le début d'un
scénario reçoivent leur part de la population existante, notamment les
résidences étudiantes de Vienne. L’objectif `s03_task06` a été validé par
10 arrivées réelles d’étudiants après construction des arrêts, achat des bus
et ouverture des lignes. Les parties reprises conservent leurs habitants
et leurs adresses enregistrées.

Le test des douze scénarios passe les 552 assertions, avec 194 tâches
démarrées, 173 conditions contrôlées, 45 objectifs de desserte, huit objectifs
de nombre de lignes et dix objectifs de trésorerie réalisés. Le test de
reprise et de réenregistrement de Berlin et Londres passe 1 099 068 assertions.
Les 32 paquets natifs s’ouvrent également par le menu, avec appariement des
51 avions à leurs trajectoires d’origine. Le groupe de quatre tests (menu,
identités natives, hélicoptères, fin de campagne Berlin) passe 1 122 038 assertions.

Les 149 tests unitaires passent (131 895 assertions). Les cinq tests de
circulation passent également (5 834 assertions), sans chevauchement des
trains et avions dans les trois villes contrôlées. La réalisation des autres objectifs et l’interopérabilité complète avec le
moteur d’origine restent à valider.

### Reprise complète des bateaux autonomes

Les six bateaux encore absents se trouvaient dans les scénarios 5 et 10
d’Helsinki. Le repère natif est la poupe de chaque unité : sur 53 paires
remorqueur-barge, 52 ont un espacement enregistré égal à la longueur de
la barge à moins d’un centimètre, et un trajet courbe diffère de 1,053 m.
La conversion vers la proue rétablit le positionnement des convois. Les
navires dont les itinéraires natifs sont intégralement résolus conservent
leurs positions à la reprise, même lorsqu’ils sont déjà très proches.
Les 301 bateaux des 32 cartes sont appariés à leurs itinéraires d’origine.
Les deux scénarios d’Helsinki ont également été enregistrés puis rechargés :
les 110 bateaux gardent leurs positions, vitesses et compositions. Après
60 secondes de navigation, aucun chevauchement n’est relevé aux contrôles
toutes les 30 secondes, et l’ensemble des voyages se termine dans les
240 secondes de simulation. Les deux tests passent 2 588 assertions.

### Reprise complète des conducteurs

Les 25 661 enregistrements de trajets en voiture des 32 cartes sont repris :
25 631 véhicules en mouvement, et 30 véhicules déjà garés avec une dernière
marche à effectuer. Les 16 411 véhicules stationnés sont tous conservés.
Les accès mesh `e-*` et `s-*`, les 84 segments de circulation des garages,
les voies routières de gare et de Lombard Street sont intégrés au réseau
des parties chargées. Les entrées et sorties de garage sont raccordées
aux routes adjacentes. Les rares distances enregistrées au-delà du segment
courant sont reportées le long des références connectées du trajet.
Le modèle et la vitesse de chaque conducteur sont vérifiés, ainsi que
l'identité des arrivées déjà stationnées. Enregistrer et recharger Berlin
et Londres conserve les chemins, la progression et les vitesses de tous
leurs conducteurs (1 121 469 assertions). Le test agrégé et celui des
identités passent ensemble 1 306 176 assertions. Le contrôle final des positions et de la progression
des 25 631 véhicules passe 284 033 assertions. Les 32 paquets s’ouvrent
par le menu (22 845 assertions), les deux tests de circulation passent
(1 174 assertions) et les 149 tests unitaires passent également.

### Reprise complète des trains et zoom de proximité

Les 407 trains autonomes sont restaurés dans les 32 cartes d’origine.
Les aiguillages sont résolus par la voie précédente enregistrée et par
les itinéraires conservés dans les wagons. Les convois à l’entrée des voies
peuvent retrouver leur progression même si une partie du dernier wagon
se trouve encore au-delà de la carte. Les 407 itinéraires correspondent à
toutes leurs références enregistrées. Trois sorties de gare nécessitent
un ou deux segments physiques intermédiaires du réseau pour rejoindre
la référence suivante, puis reprennent la suite complète du trajet.
Les 51 avions et 301 bateaux restent intégralement repris.

Les blocages circulaires aux aiguillages sont résolus par une progression
lente ou une manœuvre de recul avec attente, en vérifiant la géométrie des
convois. Après réenregistrement et rechargement de cinq cartes encombrées
(Londres, Paris, Tokyo, Berlin et Vienne), tous leurs trains terminent
leurs trajets en moins de 600 secondes et les contrôles après 180 secondes
ne détectent plus de chevauchement. Le test de reprise et celui de
circulation passent ensemble 285 451 assertions.

La caméra peut s’approcher à 12 m, contre 75 m auparavant. Les raccourcis
et la molette utilisent cette limite, avec une correction de hauteur
au niveau du terrain.

### Validation du métro

Les voies adjacentes se raccordent lorsque les directions et hauteurs sont
compatibles. Les tunnels quittent les stations aux angles autorisés et
changent de profondeur par pentes. Une ligne souterraine construite à Berlin
parcourt plus de 8 km en 600 secondes, transporte des voyageurs, puis conserve
les positions, la vitesse et la cabine active de sa rame après réenregistrement.
Elle poursuit ensuite ses trajets avec de nouveaux changements de cabine.

L'audit des 49 cartes installées retrouve les 2 256 pièces de voie enregistrées
et les 685 éléments de station enregistrés. La repose avec contrôle
anticollision réussit pour 65 des 66 stations et rampes. Dans CiMcity, une
courbe et une voie droite recouvrent déjà le même nœud (588, 516). La rampe
peut être reposée après suppression de la courbe surnuméraire, sans modifier
les connexions de la voie droite et des voies voisines. Le bulldozer conserve
ces connexions lors de cette suppression. Les voies remplacées par une station
ou une rampe sont maintenant comptabilisées une seule fois pour le retrait
et le calcul du prix.

La compilation macOS, la suite unitaire et les neuf tests finaux du métro
passent. Une vérification plus large relève encore une régression de
sauvegarde des passants décoratifs à Londres (762 sur 1 233 rétablis).
Ce défaut de reprise globale reste ouvert.

### Terrain aux abords de Paris

Les trous blancs ont été reproduits après l'application de la chronologie
jusqu'en 1980. Le sol conservait les masques des objets disparus. Le masque
est recalculé depuis les véritables empreintes des objets sur les 49 cartes,
et les superpositions restent comptabilisées individuellement. Les petites
lacunes restantes autour de certaines routes sont comblées au rendu seulement
lorsque la profondeur est encore celle du ciel, en préservant les ouvertures
souterraines. Les captures de la périphérie parisienne ont été comparées
avant et après. La suite unitaire et sept tests d'installation passent.

### Reprise du réseau routier et des passants de Londres

Un réseau créé sans voies d'accès aux garages les ajoutait au rechargement
dès qu'un conducteur était enregistré. La géométrie des trottoirs changeait
et seuls 762 des 1 233 passants décoratifs étaient restaurés. Les sauvegardes
conservent maintenant le mode de construction du réseau (`0x4f435709`).
Les anciennes sauvegardes sans cette information restent lisibles avec la
règle précédente.

Le test londonien conserve le même nombre de segments du réseau et les
1 233 passants, avec leur modèle, leur position, leur numéro et leur phase
d'animation. Les deux tests ciblés passent (5 814 assertions), de même que
les 153 tests unitaires. L'objectif final de Berlin a également été rejoué
avec 135 arrivées effectives et 25 935,40 en trésorerie, puis repris jusqu'au
scénario suivant (319 assertions).

La reprise des états natifs de Berlin et Londres conserve également le nombre
de segments du réseau (1 121 496 assertions). Un second passage du scénario
final de Berlin réussit après correction, avec 130 arrivées de voyageurs.

### Objectifs de politique tarifaire et salariale

Trois objectifs supplémentaires sont réalisés par les fonctions du panneau
de politique de la société : baisse des cinq tarifs de Vienne (`s09_task08`),
baisse des quatre tarifs de Berlin (`s12_task19`) et augmentation des salaires
des quatre catégories d'employés (`s12_task22`). Les tarifs et salaires sont
contrôlés avant de vérifier l'acceptation des objectifs par les scripts.
Le test des douze scénarios passe 601 assertions : 194 tâches démarrées,
173 conditions contrôlées, 45 objectifs de desserte, huit de nombre de lignes,
dix de trésorerie et trois achats de modèles précis, en plus des autres
objectifs déjà validés. Cinq objectifs de nouvelles lignes à Helsinki et
Amsterdam nécessitent encore la construction de leurs infrastructures.

### Licences des paquets binaires

Les textes de licence de SDL, Dear ImGui, miniaudio et zlib sont rassemblés
à la configuration CMake et inclus dans les paquets macOS, Windows et Linux.
Le texte zlib est celui de la bibliothèque téléchargée ou de l'en-tête
du système. L'installation CMake locale et l'ajout des quatre textes à une
archive ZIP macOS ont été vérifiés. Les paquets signés et les installations
sur les autres plateformes restent à valider.

### Circulation et reprise des 32 cartes natives

La première relance de la suite intégrale passe 87 des 89 tests d'installation.
Le test de reprise directe parcourait aussi une sauvegarde OpenCiM montée
par le test de Berlin précédent. Il se limite désormais aux cartes installées.
Exécutés dans cet ordre, les deux tests passent 285 194 assertions, avec
25 631 conducteurs, 30 arrivées garées, 16 411 véhicules stationnés, 407 trains,
301 bateaux et 51 avions repris sur les 32 cartes natives.

À Vienne, sept conducteurs restaient immobilisés, notamment derrière une
voiture effectuant un changement de voie et un camion de pompiers à l'arrêt.
Les conducteurs ordinaires peuvent maintenant rechercher un détour lorsque
la file reste bloquée entre deux carrefours. Deux voitures restent immobilisées
sur 280 dans le test existant, contre sept sur 318 avant correction. Les tests
de densité et de chevauchement passent avec leurs seuils précédents, dont
zéro chevauchement ferroviaire ou aérien sur les trois villes contrôlées.

La seconde validation par lots retrouve les 32 paquets natifs par le menu.
Le changement de circulation a nécessité un second bus sur chaque
desserte universitaire de Vienne : avec deux bus par ligne, les dix arrivées
sont de nouveau atteintes dans le temps de simulation initial. Le test des
douze scénarios passe 617 assertions. Les cinq tests ciblés de reprise et de
circulation passent 1 128 497 assertions, et les 153 tests unitaires passent
132 243 assertions. Des travaux parallèles sur les arrêts en pente ont modifié
la suite pendant ces validations ; leurs deux nouveaux tests passent 304
assertions. Une relance intégrale sur l'ensemble des travaux réunis reste à
effectuer.


### Bateaux : réservations communes et circulation au quai

Les navires autonomes et les bateaux de ligne partagent désormais une table de
réservation des chemins d'eau, identifiés par leur géométrie entre les deux
réseaux. Les chemins sous la coque restent occupés jusqu'au passage de l'arrière ;
les demandes en avant tiennent compte de la longueur logique et du freinage.
L'entrée dans un carrefour attend une sortie disponible. Les réservations sont
reconstruites au chargement, même si la partie est en pause.

Les contrôles suivent les coques rigides affichées, y compris leur arrière dans
les virages. Avant d'entrer dans un virage, un bateau vérifie qu'il pourra le
terminer. Deux bateaux parallèles déjà proches peuvent avancer sans réduire
leur écart. Les bateaux arrêtés rendent les réservations inutilisées et la
recherche d'itinéraire prend en compte les chemins occupés et leurs conflits.

À Amsterdam, le test intensif conserve ses exigences : douze bateaux, trois
lignes partageant un quai, navires urbains actifs, 600 secondes simulées. Il
passe : aucun contact relevé entre lignes ou avec les navires urbains ; chaque
bateau dépasse 1 000 m (minimum mesuré lors de la première validation :
1 562 m). Après sauvegarde et rechargement, les positions et vitesses sont
conservées ; 600 secondes supplémentaires passent encore les contrôles de
contact et la même exigence de 1 000 m pour chacun des douze bateaux.

Validation : compilation de l'application et des tests ; 165 tests unitaires
(133 274 assertions), trois régressions d'installation des bateaux (599
assertions) et le test intensif avec sauvegarde/reprise (131 assertions) passent.

La zone expérimentale de 80 m reste supprimée. Le mécanisme de réservation et
ses calculs ont été vérifiés dans le moteur ; les largeurs de coque, marges de
sécurité, priorités d'attente et coûts d'itinéraire restent des choix OpenCiM.
Cela ne prouve pas une équivalence exacte avec vanilla. Détails et fonctions :
`docs/formats/grid.md`, section « Water traffic reservations ».


### Préparation de la version 0.9.5

Le [relevé de validation](RELEASE-0.9.5.md) distingue les paquets locaux des
paquets officiels. La version, le README et les notes sont synchronisés sur
0.9.5 en préparation. La compilation stricte et les tests unitaires passent
sur Apple Silicon et sur Intel sous Rosetta. Le workflow inclut désormais
`COMPATIBILITY.md` dans les trois familles de paquets.

Le défaut de débit du test intensif à vingt-quatre trams reste ouvert. Les
seuils ne sont pas abaissés et aucun correctif expérimental de circulation
n'est conservé. La préparation des archives ne vaut pas validation d'une
publication ; les résultats de la suite complète sont consignés dans le relevé.

### Tramways aux terminus de Berlin

Après la 0.9.5, le tram annonce le changement de voie en fonction de sa
distance de freinage. Il s'arrête en retrait si une voiture occupe encore
le passage. Après trois secondes d'attente, il cesse de renouveler sa demande
de priorité pour laisser sortir la file. Le contrôle de place reste actif.
Le calcul des points occupés après changement de cabine est partagé entre
les contrôles des véhicules voisins.

Test d'installation à Berlin, 12 lignes et 24 trams pendant 1 200 secondes
simulées, avec les fichiers du jeu et les seuils d'origine :

| Mesure | Avant | Après | Critère |
| --- | ---: | ---: | ---: |
| Distance minimale par tram | 2 028,49 m | 2 831,14 m | > 2 500 m |
| Secondes avec chevauchement détecté | 0 | 0 | 0 |
| Vitesse moyenne des voitures | 13,37 m/s | 13,15 m/s | > 10 m/s |
| Observations de voitures arrêtées depuis plus de 30 s | 2,08 % | 1,35 % | < 5 % |

Le test échantillonne les positions chaque seconde. Un test unitaire distinct
vérifie qu'une voiture arrêtée au-delà de la future cabine empêche le départ,
puis que le tram rejoint son arrêt lorsque la voie se dégage.

### Débordement des wagons à Londres

À la seconde 595 du contrôle de Londres, deux unités de trains de marchandises
se trouvaient à 1,44 m sur une courbe. Le calcul du dégagement vérifie aussi
les wagons au pas suivant devant une rame immobilisée. Il laisse les rames
déjà trop proches dans une sauvegarde se dégager.

Sur les 600 secondes du test, aucun chevauchement relevé dans les groupes
trains et avions ou bateaux à Berlin (scénario 1), Amsterdam et Londres.
Les mesures routières restent non nulles (18 sur 66 282, 15 sur 50 372 et
27 sur 133 232 respectivement), sous la limite de 1 pour 1 000. Le test
de reprise des trains sur cinq sauvegardes passe ses 570 assertions.

### Validation locale du 22 décembre 2026 après les corrections de navigation

Le code reste en développement après la 0.9.5. Le relevé historique de la
0.9.5 décrit une révision antérieure. Aucune publication 1.0 n'a été effectuée.

- Sur Apple Silicon, la suite stricte avec `OPENCIM_REQUIRE_INSTALLATION=ON`
  passe 182 tests unitaires (204 691 assertions) et 124 tests d'installation
  (2 340 732 assertions) en 2 532 s. Aucun message de prérequis manquant.
  Les filtres de chaque suite excluent les cas de l'autre suite.
- Les 32 paquets de campagne se chargent par le menu. Le test de reprise
  directe retrouve 25 631 conducteurs, 30 arrivées garées, 16 411 véhicules
  stationnés, 407 trains, 301 bateaux et 51 avions. Les 407 trains conservent
  les segments enregistrés devant eux. La couverture se limite à ces fichiers.
- À Amsterdam, les douze bateaux dépassent chacun 1 000 m pendant chacun des
  deux intervalles de 600 s avant et après sauvegarde. Aucun contact mesuré.
  Les détours tiennent compte des réservations du bateau d'identifiant zéro.
- Une sortie peut être connectée mais inaccessible à la coque. La reprise
  essaie les sorties proches et conserve un itinéraire enregistré complet
  lorsque la position actuelle est valide. Le moteur vérifie l'espace occupé
  pendant le déplacement et peut chercher un détour. À Helsinki, les 55 bateaux
  de chacune des deux sauvegardes sortent en 240 s, sans chevauchement aux
  instants contrôlés. Le bateau de tête finit de sortir pendant que le suivant
  laisse la poupe dégager le passage.
- Après un changement de hauteur du terrain, les objets optionnels sont de
  nouveau contrôlés contre leurs voisins. Les cinq conflits d'arbres avec
  tunnels ou rampes ont disparu. Aucune paire en conflit impliquant un objet
  ajouté en 1980 sur les quatre cartes testées.
- Les 182 tests unitaires passent aussi avec le binaire Intel sous Rosetta.
  Les deux archives macOS locales ont été extraites, leurs signatures ad hoc
  vérifiées et leur contenu comparé au dossier source. Le rendu de Berlin
  à midi et 23 h a été examiné sur ces deux versions à 110 m. Une vue à 320 m
  a aussi été examinée sur Apple Silicon pendant la préparation. La compilation
  croisée Windows x64 réussit avec des avertissements.
- Le [contrat v1](MODDING.md) couvre les chemins, la priorité des fichiers,
  les correctifs conditionnels et la découverte des scripts. Les paquets
  intègrent le guide et la documentation des formats. Le contrôle de
  l'installation CMake est décrit dans [CONTRIBUTING.md](../CONTRIBUTING.md).

Restent ouverts la validation en jeu de tous les objectifs, des échecs et
récompenses, les autres sauvegardes, les vérifications visuelles des véhicules,
vitraux et extensions, les essais sur les systèmes cibles réels, la couverture
des fonctions de script et la validation des paquets officiels.

### Moteur 1.0.0 du 22 décembre 2026

La version locale passe directement de 0.9.5 à 1.0.0. La suite stricte du
binaire 1.0.0 passe 182 tests unitaires et 124 tests d'installation sur
Apple Silicon, soit 2 545 543 assertions en 2 433 secondes. Les 182 tests
unitaires passent sous Rosetta. Le contrôle des accidents qui avait échoué
sur une révision intermédiaire passe dans cette suite. Les contrôles ouverts
en tête de ce document restent suivis séparément du numéro de version.
Voir le [relevé de validation](RELEASE-1.0.0.md).

## Contrôle local du 22 décembre 2026 après les ajouts audio et véhicules

Les 184 tests unitaires et 127 tests sur installation passent sur Apple Silicon
en 1 352 secondes. Les 184 tests unitaires passent aussi sous Rosetta.

- Les huit modèles d’hélicoptères passent les contrôles géométriques. Les
  captures montrent les pales en mouvement sur deux configurations.
- Les captures à midi et à 23 h couvrent les phares d’une berline, les
  lanternes et les vitres de cabine d’une locomotive à vapeur.
- Berlin conserve ses 14 sources sonores de bâtiments après sauvegarde.
  Quatre fichiers distincts sont décodés. Les boucles audio des scripts
  reprennent même si la lecture se termine exactement en fin de tampon.
- Deux cartes de campagne conservent les passagers, leurs correspondances
  et leurs temps d’attente après import, sauvegarde et reprise.
- La campagne de Berlin atteint 128 arrivées et passe à la ville suivante.
  Deux objectifs de test vérifient séparément les effets de l’échec et
  de la réussite sur la trésorerie. La validation de tous les objectifs
  en conditions de jeu reste ouverte.
