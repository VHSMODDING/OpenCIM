# Économie d’OpenCiM 1.0.6

Audit du moteur et des scripts de l’installation Steam locale, avec les modifications en cours. Les montants sont exprimés en unités monétaires du jeu. Le moteur travaille en centimes. La première partie décrit la version avant corrections. Les sections finales détaillent les changements et les essais.

## Difficulté

| Paramètre | Facile | Normal | Difficile |
|---|---:|---:|---:|
| Capital du bac à sable | 15 000 | 12 500 | 10 000 |
| Niveau maximal des banques accessibles | 4 | 3 | 2 |
| Multiplicateur du taux avant arrondi | × 0,5 | × 1 | × 1,3 |
| Récompense en argent passée par getReward | × 1,5 | × 1 | × 0,75 |
| Récupération sur démolition d’une structure du joueur éligible | 90 % | 50 % | 20 % |
| Réglage des voitures privées | 60 % | 80 % | 100 % |
| Offres de subvention de 3 000 | 2 au maximum | 1 au maximum | Aucune |

En facile, la première aide peut être proposée dès que le solde devient négatif, la seconde à −2 000 ou moins. En normal, le seuil est −2 000 inclus. Le compteur avance à l’offre. Il faut accepter pour encaisser. Le script d’événements détermine le moment de la proposition.

Les campagnes reprennent les réglages de banque, démolition et circulation. Le scénario fixe le capital ou reprend les comptes d’une compagnie existante. Les banques déjà enregistrées peuvent être conservées. En personnalisé, le capital va de 1 000 à 100 000 par pas de 500, les banques de 1 à 4, la récupération de 5 à 90 % et les voitures de 20 à 100 %. Le niveau bancaire pilote aussi les récompenses et les aides. Le niveau 1 applique les mêmes multiplicateurs que le 2.

Exemple à conjoncture neutre, pour une marge bancaire de 6 %, une mission de 1 000 et une structure éligible évaluée à 1 000. Le taux annuel arrondi au quart de point inférieur vaut 3 %, 6 % ou 7,75 %. La mission rapporte 1 500, 1 000 ou 750. La démolition restitue 900, 500 ou 200. La revente des véhicules suit une autre formule, fondée sur 90 % de leur valeur selon l’état et les prix en vigueur.

## Ce que paie une ligne

- Le premier embarquement facturable par mode et par trajet rapporte par défaut 3,80 en bus, 4,20 en tram, 5,20 en métro, 6,50 en bateau ou 12,50 en hélicoptère. Une correspondance déjà payée dans le même mode ne rapporte rien. La fraude dépend du profil et de la conjoncture. La probabilité de contrôle d’un fraudeur est le moral des contrôleurs divisé par dix. L’amende vaut 15 billets.
- Le voyageur compare les itinéraires. Dans Transit::plan, la pénalité tarifaire de base en secondes vaut le maximum entre 1 et le prix en centimes moins 200, multiplié par la sensibilité du profil corrigée de la conjoncture. À indice neutre, une hausse de 1 au-dessus de 2 ajoute 5,1 secondes pour un voyageur d’affaires et 34 pour un chômeur. Le temps, l’accès et l’attractivité comptent aussi.
- À la clôture, chaque véhicule affecté coûte 2,5 % de son prix de base en entretien au réglage 50, plus une consommation forfaitaire par modèle et les salaires. Les kilomètres affectent l’usure. Les places et les kilomètres ne sont pas facturés séparément. Un véhicule au dépôt évite ces charges. Les arrêts permanents restent à payer.
- Pour N véhicules affectés, métro compté double, le salaire de base total vaut 16 × N + 17 × plafond(N/5) + 17 × plafond(N/3) + 19 × plafond(N/4). Un seul bus coûte donc 69 en personnel. Cinq coûtent 169. L’entretien d’un arrêt de bus vaut 4, 7,50 ou 12,50 au niveau 50.
- Les pannes coûtent environ 10 % du prix ajusté selon l’état. Le moral des techniciens ramène l’immobilisation de 120 à 20 secondes entre ses deux extrêmes. Les salaires influencent aussi la réputation. La publicité agit sur la satisfaction et coûte dès la commande le tarif mensuel lié à la population et à la conjoncture multiplié par la durée plus deux mois.
- Les emprunts arrivent dans les ventes et sont remboursés par mensualités avec intérêts. La capacité dépend de la valeur de la compagnie et de l’encours auprès de la banque, par tranches de 250 et avec 14 prêts simultanés maximum. La valeur comprend trésorerie, base, véhicules dépréciés, publicité résiduelle et dettes déduites. Les arrêts en sont exclus.
- La conjoncture évolue chaque mois. L’indice récent agit sur prix catalogue, énergie, chômage et nouveaux crédits. Les salaires de référence utilisent la quatrième valeur en remontant l’historique, la sensibilité aux tarifs, la fraude et les achats des habitants la septième. Les préréglages ne multiplient pas directement les tarifs, les salaires ou l’entretien.

## Points de vigilance

1. **Historique décalé dans les scripts.** Dans metro/scripts/player.script, updateMonthlyProfit lit les billets et amendes du mois précédent (lignes 295 à 300). La clôture appelle ce calcul ligne 323, transfère les recettes courantes lignes 362 à 366, puis archive le total déjà calculé ligne 369. Le budget peut recalculer le total ensuite. Le paiement a bien lieu à la montée. Vérifier les objectifs basés sur le bénéfice avec deux mois très différents avant de modifier cette logique héritée.
2. **Résultat et exploitation.** Une vente, une prime ou un emprunt augmente le résultat affiché. Les achats et remboursements anticipés le réduisent. Pour juger la ligne, isoler billets et amendes puis retirer charges récurrentes et réparations. Présenter le remboursement des prêts à part.
3. **Temps réaliste et usure.** En bac à sable, le jour dure 24 minutes à vitesse normale. Les comptes se ferment toutes les 263 secondes environ, soit 5,48 clôtures par jour affiché. Les prêts et l’entretien suivent ces clôtures. L’âge utilisé par VehicleWear.cpp dépend de la date affichée. La baisse de l’efficacité des réparations avec l’âge intervient donc beaucoup plus lentement. Vérifier aussi la reprise de partie, les compteurs de clôture de Clock.cpp étant internes à l’horloge.
4. **Argent illimité.** À 20 000 000 exactement, les achats ordinaires ne diminuent pas le solde. Les charges mensuelles et les pannes peuvent le faire passer sous ce seuil et réactiver les débits.

## Mesure sur le réseau de Berlin en 1920

Simulation autonome de metro/maps/scenario01/map.grid avec les cinq bus et les 19 arrêts existants. Même graine 1, présimulation active, 950 appels à Simulation::update(1). On exclut mars commencé le 18 et on cumule avril, mai et juin. Le nombre de conducteurs est fixé après chargement avec CitizenRules::carMultiplier et Simulation::driverShare. Les variantes utilisent RealisticCapacity::apply, RealisticCity::apply avec populationScale et les options allDoors et realisticCity. Usure classique, pas de construction ni d’emprunt. Résultats de Company::lastMonth, indépendants du décalage d’historique des scripts.

| Réglage | Conducteurs | Billets vendus | Billetterie | Amendes | Dépenses | Solde sur 3 mois |
|---|---:|---:|---:|---:|---:|---:|
| Voitures 60 % | 2 203 | 210 | 798,00 | 0 | 997,20 | −199,20 |
| Voitures 80 % | 2 937 | 199 | 756,20 | 57 | 997,65 | −184,45 |
| Voitures 100 % | 3 671 | 193 | 733,40 | 57 | 995,40 | −205,00 |
| 80 % et capacités réalistes | 2 937 | 202 | 767,60 | 0 | 991,35 | −223,75 |
| 80 % et toutes les portes | 2 937 | 183 | 695,40 | 171 | 997,65 | −131,25 |
| 80 %, capacités et portes | 2 937 | 191 | 725,80 | 57 | 989,55 | −206,75 |
| 80 % et ville réaliste | 8 528 | 122 | 463,60 | 0 | 989,55 | −525,95 |
| 80 %, ville, capacités et portes | 8 528 | 233 | 885,40 | 171 | 1 001,70 | +54,70 |

Les trois premières lignes isolent la composante automobile de la difficulté. Le capital, les aides et les récompenses ne sont pas simulés ici. Une seule graine sur un réseau court ne permet pas de classer les niveaux par rentabilité. Les événements aléatoires divergent dès que les trajets changent.

- Pour couvrir les 997,65 de charges du réseau normal sans amendes, il faut 263 billets à 3,80 sur le trimestre, soit 64 de plus que les 199 observés. Avec trois options actives, les amendes représentent 171 et transforment un déficit de 116,30 en excédent de 54,70.
- La ville réaliste passe de 30 255 à 50 284 habitants ici. Elle augmente logements et emplois et supprime la réduction des conducteurs liée à la taille de la ville. Les 80 % portent sur les propriétaires de voiture. Le nombre de conducteurs n’est pas le nombre de voitures présentes simultanément. La publicité devient aussi plus chère.
- Les capacités augmentent sans hausse mécanique du prix et des coûts mensuels. Les tests de Berlin donnent 20 à 63 places pour bus07 et 34 à 205 pour tram-06. Les portes permettent des montées simultanées. Le gain dépend des files d’attente, de la fréquence et de la congestion.
- L’usure réaliste répare chaque mois une fraction de l’usure accumulée, 6 % pour un véhicule neuf au niveau 50, 3 % à 15 ans. Au niveau 100, le risque à état identique est divisé par deux par rapport au niveau 50. Le dénominateur est plafonné vers le bas à 0,35. Cette option ne modifie pas le barème d’entretien.
- Les services d’urgence et les modifications locales de raccordement des rails peuvent affecter la circulation. Les animations d’attente, les vitres et les textures ne changent aucun montant dans les modifications examinées. Aucun effet financier chiffré attribué à ces changements.

## Contrôle des comptes sauvegardés

La commande `build/opencim-cli economy` compare 32 cartes. Onze ont les quatre postes enregistrés à zéro. Parmi les 21 exploitables, salaires, énergie et entretien des véhicules concordent dans 21 cas, l’entretien des arrêts dans 17. Les quatre écarts portent sur les charges suivantes en valeur absolue.

| Carte | Enregistré | Recalculé |
|---|---:|---:|
| Tokyo 04 | 120 | 128 |
| USA 02 | 80 | 88 |
| USA 03 | 48 | 104 |
| Scénario 01 | 92 | 76 |

Les quatre sauvegardes ont des achats ou ventes depuis la clôture. C’est compatible avec un réseau modifié, sans prouver quelle transaction explique chaque écart. Le test de comparaison ne valide ni les recettes ni tous les affichages du siège.

## Sources locales

- Scripts du jeu consultables avec `build/opencim-cli cat` dans metro/ui/menus (sandbox, campaign, difficulty), metro/scripts (main, economy, player, environment), metro/scenarios/default.scenario, metro/ui/linepanel, metro/ui/hoverinfo et metro/ui/hqpanel.
- [Comptabilité autonome](../src/sim/Company.cpp), [choix et embarquement](../src/sim/Transit.cpp), [circulation](../src/sim/Simulation.cpp), [interface](../src/ui/Grid.cpp), [horloge](../src/ui/Clock.cpp), [usure](../src/ui/VehicleWear.cpp).
- [Tests économiques](../tests/test_company.cpp), [installation](../tests/test_installation.cpp) et [objectifs de campagne](../tests/test_campaign.cpp). Les notes historiques dans [economy.md](formats/economy.md) portent sur un échantillon plus ancien et décrivent aussi des limites du calcul autonome qui ne s’appliquent pas toutes aux scripts de l’interface.

## Ajout après l’audit — Économie réaliste

L’option **Paramètres > Général > Économie réaliste** s’applique au prochain chargement de ville. Elle est désactivée par défaut. Les observations précédentes décrivent le jeu avant les corrections.

- Les recettes et les amendes du mois sont transférées avant la clôture. L’énergie du véhicule est calculée avant son résultat annuel.
- Avec les capacités réalistes, doubler les places ajoute 5 % à l’entretien et à l’énergie. Le calcul est proportionnel et plafonné à 25 %. Les remorques comptent dans la capacité totale. Ainsi, passer de 20 à 63 places donne +10,75 %. Le tram de 34 à 205 places atteint le plafond. Prix d’achat, personnel et arrêts restent inchangés.
- Avec la ville réaliste, le nombre de conducteurs se situe à mi-chemin entre le calcul classique et la ville réaliste sans correction. Les coefficients de difficulté restent proportionnels.
- Avec l’usure réaliste, chaque clôture ajoute un mois d’âge aux véhicules, y compris au dépôt. La première clôture utilise la date d’achat, avec un minimum d’un mois. Ce compteur est sauvegardé. Le calendrier du bac à sable conserve son rythme.

Nouvelle mesure sur le même trimestre berlinois, avec ville réaliste, capacités réalistes, toutes les portes et économie réaliste. Seule la composante automobile varie entre les essais.

| Voitures | Conducteurs | Billets | Billetterie | Amendes | Dépenses | Solde |
|---|---:|---:|---:|---:|---:|---:|
| 60 % | 4 587 | 294 | 1 117,20 | 114 | 1 037,65 | +193,55 |
| 80 % | 6 116 | 264 | 1 003,20 | 0 | 1 028,90 | −25,70 |
| 100 % | 7 645 | 194 | 737,20 | 57 | 1 030,95 | −236,75 |

Ces coefficients constituent un premier réglage de jeu. Cet essai ne valide pas l’équilibre de toutes les villes ni de toutes les époques.

## Vérifications complémentaires et corrections communes aux deux modes

- L’argent illimité reste au plafond après une panne et une clôture mensuelle. Les dépenses restent visibles. Les sauvegardes déjà sous le plafond gardent leur solde, car rien ne permet de distinguer avec certitude une ancienne partie illimitée d’une partie ordinaire.
- En temps réaliste, la sauvegarde conserve la progression du mois et de l’exercice financier. À Helsinki, la valeur de 31 234 567 890 millisecondes a été retrouvée à l’identique dans une nouvelle instance après rechargement du fichier .gs. Les anciennes sauvegardes sans compteur commencent un nouvel exercice financier.
- Le test d’interface compare le montant et le texte du total d’entretien au siège, des frais dans la liste des véhicules et des frais dans la fiche du même véhicule. Il contrôle également le débit d’une réparation et de la fin de mois en argent illimité.
- Les objectifs de bénéfice s09_task01 à Vienne et s12_task01 à Berlin ont été atteints avec économie, usure, capacités et ville réalistes, toutes les portes et les secours activés. Les scénarios conservent le calendrier original même lorsque le temps réaliste est coché.

### Deux ans sur trois réseaux existants

Pour chaque carte, deux simulations autonomes ont conservé le réseau hérité et les tarifs de départ, avec ville, capacités et usure réalistes, toutes les portes, voitures à 80 % et graine 1. Seule l’économie réaliste change entre les deux essais. Simulation par pas de cinq secondes, première clôture partielle exclue, puis 24 mois complets. Les soldes incluent les amendes.

| Réseau et année de départ | Solde cumulé sans option économique | Solde cumulé avec option | Mois bénéficiaires avec option |
|---|---:|---:|---:|
| Vienne 1926 | −2 304,88 | −3 986,47 | 5 sur 24 |
| Helsinki 1945 | +1 967,12 | +1 841,66 | 16 sur 24 |
| Amsterdam 1996 | −5 188,76 | −6 153,84 | 0 sur 24 |

Amsterdam est déficitaire dans les deux essais. À Vienne et Helsinki, les recettes sont identiques entre les deux variantes. Le supplément d’entretien et d’énergie explique la baisse de résultat. À Amsterdam, le nombre de conducteurs passe de 3 540 à 3 008 et les recettes baissent de 102,60 sur deux ans. Les résultats mesurent les réseaux hérités sans intervention du joueur. Ils ne permettent pas de prévoir la rentabilité d’une nouvelle ligne ni de toutes les cartes.
