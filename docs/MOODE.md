# moOde Audio : preparation et controle a distance

Le croquis pilote moOde par son API HTTP : de simples requetes GET vers `/command/`. Il n'y a rien a installer sur moOde, mais une option doit etre activee pour lire le morceau et l'etat de lecture.

## 1. Principe de l'API

- Point d'entree : `http://ADRESSE_MOODE/command/?cmd=COMMANDE`. Les reponses sont en JSON.
- Commandes utilisees ici : `get_currentsong` (etat et morceau), `play`, `pause`, `toggle_play_pause`, `set_volume` (avec `-up` / `-dn` et un pas), `get_volume`.
- Aucune authentification n'est prevue par defaut : toute machine du reseau local peut piloter le lecteur.

## 2. Activer l'option « Metadata file » (indispensable)

`get_currentsong` lit le fichier `/var/local/www/currentsong.txt`, genere seulement si l'option **Metadata file** est activee. Sinon, la reponse est vide : `{}`.

1. Ouvrir l'interface web de moOde (`http://ADRESSE_MOODE`).
2. Menu **Configure**, puis la page **System** (ou **Audio** selon la version de moOde) : chercher **Metadata file** et l'activer.
3. Enregistrer (moOde peut demander un redemarrage).
4. Lancer une lecture, puis tester (voir plus bas).

`{}` veut aussi dire « rien n'est en lecture ». Testez donc toujours pendant la lecture.

## 3. Reseau

- Donnez une **adresse IP fixe** a moOde (reservation DHCP sur le routeur, ou IP statique) et reportez-la dans `BBC/secrets.h`.
- L'ESP32 et moOde doivent etre sur le meme reseau local. L'ESP32 ne gere que le Wi-Fi 2,4 GHz.
- Le serveur web de moOde ecoute sur le port 80. MPD ecoute sur le port 6600, mais ce croquis n'en a pas besoin.
- N'exposez jamais moOde sur Internet (redirection de port) : l'API n'est pas protegee.

## 4. Tester depuis un ordinateur

```bash
curl -s "http://ADRESSE_MOODE/command/?cmd=get_currentsong"
curl -s "http://ADRESSE_MOODE/command/?cmd=get_volume"
curl -s "http://ADRESSE_MOODE/command/?cmd=pause"
curl -s "http://ADRESSE_MOODE/command/?cmd=play"
curl -s "http://ADRESSE_MOODE/command/?cmd=set_volume%2050"
```

Pendant une lecture, `get_currentsong` doit renvoyer un JSON contenant un champ `state` (par exemple `play`). Si cela fonctionne avec `curl`, cela fonctionnera depuis l'ESP32.

## 5. Depannage

| Symptome | Cause probable | Action |
|---|---|---|
| `{}` pendant la lecture | Option Metadata file desactivee | L'activer (section 2) |
| `{}` a l'arret | Rien en lecture | Normal |
| Pas de reponse | Mauvaise IP ou autre reseau | Verifier `MOODE_IP` et le `ping` |
| HTTP 200 mais le volume ne bouge pas | Type de volume de moOde (par exemple volume fixe) | Verifier le reglage de volume dans moOde, tester `set_volume` avec `curl` |
| Lecture/pause sans effet | Commande refusee | Tester `play` et `pause` avec `curl`, suivre le moniteur serie (`s`, `p`, `l`, `t`) |

Le moniteur serie (115200 bauds) affiche chaque requete : `moOde <commande> -> HTTP <code>, etat <n>` (etat 1 = lecture, 0 = pause/arret, -1 = reponse non reconnue).
