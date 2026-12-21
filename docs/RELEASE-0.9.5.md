# Validation 0.9.5

État : **version 0.9.5 avec une limitation connue du débit des
tramways**, signalée dans les notes de version. Ce défaut n'est pas résolu.
Les résultats ci-dessous distinguent les contrôles réussis et les limites
encore présentes.

## Tramways

Le test de Berlin conserve douze lignes, vingt-quatre trams et 1 200 secondes
simulées. Les contrôles de collision, de fluidité automobile et les 2 500 m
exigés pour chaque tram sont inchangés.

La reproduction initiale relève zéro contact et une vitesse automobile moyenne
de 12,79 m/s, avec 2,80 % des observations bloquées depuis plus de 30 secondes.
Quatre trams des lignes 6 et 12 ne parcourent que 2 032,68 m, 2 047,02 m,
1 455,99 m et 1 604,12 m. Les essais de correction n'ont pas fermé ce défaut ;
les modifications expérimentales ont été retirées. Les relevés temporaires ne
font pas partie des tests conservés. Le test affiche désormais aussi les
distances minimale et maximale pour faciliter la reproduction.

## Vérifications

- Compilation macOS Apple Silicon et Intel avec `OPENCIM_WERROR=ON` : réussie.
- Tests unitaires Apple Silicon du 22 décembre : 173 cas, 158 119 assertions, sans échec.
- Dernière préparation Intel sous Rosetta : 165 cas, 133 274 assertions, sans échec ; la nouvelle révision est à valider par le workflow.
- Tests ciblés avec les fichiers installés : disponibilité du TTS au
  1er janvier 1980 et exécution dans l’interface, 2 cas et 93 assertions réussis.
  La suite complète d’installation ne passe pas encore : le test de débit
  des tramways conserve les deux échecs décrits ci-dessous.
- Paquets macOS extraits : signature ad hoc vérifiée, CLI et rendu de Berlin
  testés sur Apple Silicon et Intel sous Rosetta ; contenu chargé depuis les
  ressources du paquet, avec les fichiers originaux de l’installation Steam.
- Windows x64 : application, CLI et tests compilés avec MinGW ; exécution sur
  Windows non vérifiée. Le paquet local lie les runtimes GCC statiquement.
- Linux et Steam Deck : construction et essais d'exécution non effectués dans
  cet environnement macOS ; le workflow de publication est préparé.

La validation d'installation utilise `--test-suite=installation --order-by=file
--duration`, avec les plages `--first=1 --last=25`, `26–50`, `51–75` et
`76–99`. Les noms exécutés sont comparés à la liste complète pour vérifier
l'absence d'omissions et de doublons. Les compteurs de cas affichés par doctest
incluent aussi les cas hors plage ; le bilan global utilise les noms des tests
réellement exécutés.

## Paquets locaux

`bash scripts/package-macos.sh build` prépare l'archive Apple Silicon.
`bash scripts/package-macos.sh build-intel build/packages` prépare l'archive
Intel. Les paquets macOS utilisent une signature ad hoc, vérifiée localement,
sans notarisation. Les quatre licences de dépendances, le README, la licence
OpenCiM et la matrice de compatibilité sont inclus.

Les paquets officiels macOS, Windows et Linux sont produits par
`.github/workflows/release.yml`, qui inclut également la matrice de
compatibilité. Le workflow est déclenché par le tag publié pour la release.

## Contrôles restant à terminer

- Corriger le débit des vingt-quatre trams sans diminuer les seuils existants.
  La reproduction du 21 décembre confirme encore deux trams sous 2 500 m
  (2 028,49 m et 2 109,44 m), zéro contact et 13,37 m/s de moyenne automobile.
- Passer la suite complète sur le même état du code que les exécutables.
- Vérifier les archives finales et les installations sur les plateformes
  annoncées ; signer et notariser les paquets macOS officiels.
- Compléter ce relevé avec les résultats des plateformes de publication.
