# Camra Software

Logiciel de macros pour Windows : répète n'importe quelle touche du clavier, bouton de souris ou cran de molette, jusqu'à **1000 fois par seconde**, déclenché par la touche de ton choix. Interface façon macOS 27 (Liquid Glass).

**Télécharger** : **[Camra-Software-Setup.exe](https://github.com/camraa/macro/releases/latest/download/Camra-Software-Setup.exe)** · **[Camra-Software.exe](https://github.com/camraa/macro/releases/latest/download/Camra-Software.exe)** (installateur, ou l'exe seul, sans installation).

## Fonctions

- **Déclencheur** : n'importe quelle touche, clic (gauche, droit, molette, souris 4/5) ou cran de molette. Option pour que le jeu ne reçoive pas la touche déclencheur.
- **3 modes** : *Maintenir* (tant que la touche est enfoncée), *Basculer* (1er appui = ON, 2e appui = OFF), *Rafale* (un appui = joue la durée choisie).
- **Action répétée** : touche, bouton de souris ou molette (haut, bas, gauche, droite), ou **séquence** de 2 à 8 étapes (ex. touche d'édition, clic, touche d'édition) : chaque répétition envoie l'étape suivante.
- **Cadence** de 1 à 1000 par seconde, **durée** limitée (ms) et/ou **nombre** de répétitions, durée d'appui réglable.
- **Filtre par programme** : une macro peut ne marcher que dans certains programmes (scan des programmes ouverts, ou nom de `.exe` tapé à la main). Elle s'arrête toute seule si tu changes de fenêtre.
- **Touche On/Off globale** (F8 par défaut) et bouton Stop.
- **Envoi des touches** : mode standard (code de touche + scancode, comme AutoHotkey) ou scancode seul. Le scancode physique est mémorisé au moment du choix de la touche (bon fonctionnement en AZERTY).
- **Zone de notification** (icône près de la flèche ^), la croix réduit au lieu de quitter, **lancement au démarrage** de Windows en silence.
- **Export / import** (Réglages > Mes macros) : un fichier `.cfmacros` pour garder une copie, changer de PC ou partager ; l'import ajoute les macros à ta liste.
- Réglages sauvegardés automatiquement dans `%APPDATA%\Camra Software\macros.ini` (reprend automatiquement les réglages de l'ancienne version « MacroForge »).

## Installation (utilisateurs)

Lance `Camra Software Setup.exe` : installation dans Program Files, raccourcis, désinstallation depuis « Applications installées ».
Si un jeu tourne en administrateur, lance aussi Camra Software en administrateur.

## Compiler

L'exe est autonome (lié en statique) : aucune DLL à fournir.

**Sous Windows** (MinGW-w64) : double-clique sur `BUILD.bat`. S'il manque g++ ou git, il les installe tout seul avec winget (quelques minutes la première fois). Pour le faire à la main :
```
winget install BrechtSanders.WinLibs.POSIX.UCRT
winget install Git.Git
winget install NSIS.NSIS        (seulement pour l'installateur)
BUILD.bat                       -> out\Camra Software.exe
BUILD.bat installer             -> + out\Camra Software Setup.exe
```

**Sous Linux / WSL** :
```
sudo apt install g++-mingw-w64-x86-64-posix git nsis wine64
./build.sh all                  -> exe + tests + installateur
```

Dear ImGui est téléchargé automatiquement à une version figée (`third_party/`, ignoré par git).

## Structure

| Fichier | Rôle |
|---|---|
| `src/main.cpp` | Hooks clavier/souris, moteur de cadence (timer haute précision), interface, sauvegarde |
| `src/macui.h` | Habillage macOS 27 : fenêtre sans cadre, pastilles, verre, interrupteurs |
| `src/app.rc`, `app.manifest`, `*.ico` | Icônes (actif / désactivé), manifeste DPI, infos de version |
| `test/engine_test.cpp` | Tests du moteur : cadence, modes, durée, filtre par programme, sauvegarde |
| `installer/CamraSoftware.nsi` | Installateur NSIS (64 bits, français) |

## Tests

`./build.sh test` (sous Wine, `NO_WINE=1` pour s'en passer) ou `out\engine_test.exe` sous Windows : vérifie la cadence réelle (150/s, 1000/s), les modes, les limites de durée et de nombre, la touche On/Off, les méthodes d'envoi, le filtre par programme, les séquences, le calibrage du minuteur, l'export / import et la sauvegarde.

**Automatiquement sur GitHub** (`.github/workflows/build.yml`) : à chaque envoi, l'exe et l'installateur sont compilés sous Linux et les tests du moteur tournent sur un vrai Windows. L'exe et l'installateur sont téléchargeables dans l'onglet *Actions* (artefact `camra-software`).

## Économie de processeur

Au démarrage, le moteur mesure la précision du minuteur du PC (affichée dans les Réglages) : il dort jusqu'à juste avant chaque envoi et n'attend activement que cette marge (0,2 à 0,6 ms au lieu de 1 ms), sans perdre en ponctualité.

## À savoir

- L'exe et l'installateur ne sont pas signés : Windows SmartScreen affiche un avertissement (« Informations complémentaires » → « Exécuter quand même »). Il faut un certificat de signature de code pour le supprimer.
- Certains antivirus peuvent signaler l'app (elle lit le clavier et simule des clics) : faux positif.
- Les macros sont interdites dans certains jeux en compétition (ex. tournois Fortnite).
