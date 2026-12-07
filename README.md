# BBC6 Music + moOde Audio control - ESP32-S3 1.54" e-Paper (N&B)

Afficheur « en ce moment » pour BBC 6 Music sur e-paper 1,54" (200x200, noir et blanc), avec telecommande tactile pour un lecteur [moOde Audio](https://moodeaudio.org).

## Fonctions

- Titre et artiste en cours (API BBC), taille de texte adaptee automatiquement aux titres longs, sans debordement.
- 50 petites scenes pixel-art tirees au hasard sans repetition a chaque nouveau morceau.
- Appui sur l'ecran : lecteur (lecture/pause, volume +/- par pas de 3, retour automatique apres 10 s).
- Appui sur la zone des scenes : historique des trois derniers titres.
- Boutons : BOOT (rafraichir / retour), PWR (lecture/pause).
- Reconnexion Wi-Fi automatique, redemarrage preventif, diagnostic memoire sur le port serie.

## Materiel

- Carte ESP32-S3 avec e-paper 1,54" noir et blanc (pilote `GxEPD2_154_D67`) et tactile FT (adresse I2C 0x38). Les broches sont definies en haut de `BBC/BBC.ino`.
- Un serveur moOde sur le reseau local. Voir [docs/MOODE.md](docs/MOODE.md).

## Installation (Arduino IDE)

1. Installer le paquet de cartes **esp32** (Espressif). Carte : `ESP32S3 Dev Module`, option `USB CDC On Boot` = `Enabled`.
2. Installer les bibliotheques : **GxEPD2**, **Adafruit GFX Library**, **ArduinoJson** (version 7).
3. Copier `BBC/secrets.example.h` en `BBC/secrets.h`, puis renseigner le Wi-Fi (2,4 GHz) et l'adresse IP de moOde.
4. Preparer moOde (activer *Metadata file*) : voir [docs/MOODE.md](docs/MOODE.md).
5. Ouvrir `BBC/BBC.ino`, compiler, televerser.

`secrets.h` est ignore par Git : vos identifiants ne sont jamais publies.

## Structure

- `BBC/BBC.ino` : programme principal.
- `BBC/scenes.h` : les 50 scenes (96x20 px, compressees puis en base64).
- `BBC/secrets.example.h` : modele de configuration privee.
- `docs/MOODE.md` : configuration de moOde et test de la telecommande.

## Moniteur serie (115200 bauds)

`p` pause, `l` lecture, `t` bascule, `s` etat moOde, `r` redessiner, `o` lecteur, `h` historique, `i` scene suivante, `m` memoire.

## Notes

- Les donnees BBC viennent d'un point d'acces utilise par le site de la BBC, sans garantie de stabilite : il peut changer.
- Le tactile peut etre inverse selon la carte : voir `TOUCH_SWAP_XY`, `TOUCH_FLIP_X`, `TOUCH_FLIP_Y` dans `BBC.ino`.

## Licence

MIT, voir `LICENSE`.
