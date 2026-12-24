# Journal de Tests / Test Log

Extrait des journaux réels récupérés depuis la passerelle Raspberry Pi (`mosquitto_log.txt` et `events_log.csv`).

## Fichiers bruts
- [docs/logs/mosquitto_log.txt](logs/mosquitto_log.txt) — connexions MQTT TLS (port `8883`), authentification et reconnexions de `esp32-parking`.
- [docs/logs/events_log.csv](logs/events_log.csv) — derniers événements MQTT enregistrés dans SQLite (`events`).

> *Remarque :* la colonne `time` dans `events_log.csv` est vide car la colonne `ts` a été convertie avec `unixepoch` lors de l'export. Les événements sont toutefois listés dans l'ordre antéchronologique (du plus récent au plus ancien).

## Résumé des tests vérifiés

| Catégorie | Preuve observée dans les logs | Résultat |
| :--- | :--- | :---: |
| **Connexion MQTT TLS & Auth** | `mosquitto_log.txt` : `New connection from 10.61.30.37 on port 8883` / `New client connected ... as esp32-parking (..., u'esp32')`. | OK |
| **Disponibilité & LWT / Reconnexion** | `Client esp32-parking has exceeded timeout, disconnecting` suivi d'une reconnexion immédiate ; transitions `fst/parking/etat` : `hors_ligne` → `en_ligne`. | OK |
| **Détection des places & compteur** | `fst/parking/places/{1..3}/etat` (`libre` ↔ `occupe`) et `fst/parking/libres` (`3 → 2 → 1 → 0 → 1 → 2 → 3`). | OK |
| **Alarme parking plein** | `fst/parking/alarmes` : `parking_plein` émis lorsque `fst/parking/libres` atteint `0`. | OK |
| **Éclairage avec hystérésis (LDR)** | `luminosite` entre `8 %` et `11 %` → `eclairage/etat` : `on` ; remontée à `38 %–64 %` → `eclairage/etat` : `off`. | OK |
| **Pilotage de la barrière** | Transitions `fst/parking/barriere/etat` : `fermee` ↔ `ouverte` avec `fst/parking/barriere/mode` : `auto`. | OK |
