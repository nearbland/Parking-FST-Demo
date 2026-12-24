# 🚗 Smart Parking — FST Settat (IoT & Industrie 4.0)

[🇫🇷 Version Française](#-version-française) | [🇬🇧 English Version](#-english-version)

---

## 🇫🇷 Version Française

### 📋 Contexte du Projet
Système cyber-physique de gestion de parking intelligent conçu dans le cadre du module **IoT & Industrie 4.0 (EEA63)** — Licence Sciences et Techniques en Électronique, Électrotechnique et Automatique (**EEA**), **FST de Settat** (Département Physique Appliquée).

- **Encadrant :** Pr. A. Assir
- **Équipe :** Oussama Douay, Rihab Lakcher, Hind Yabou

---

### 🏗️ Architecture IoT (Modèle à 5 Couches)

| Couche | Composants & Technologies | Rôle |
| :--- | :--- | :--- |
| **1. Objets** *(Perception & Action)* | **ESP32 DevKit V1**, 5× capteurs IR FC-51 (3 places + entrée/sortie), photorésistance **LDR** (CAN 12 bits), lecteur **RFID MFRC522**, servomoteur **SG90**, LEDs d'état Rouge/Vert, LEDs d'éclairage, écran **LCD 16×2 I2C** | Acquisition locale, filtrage anti-rebond (1500 ms), hystérésis d'éclairage, contrôle d'accès RFID, pilotage de la barrière et affichage local avec mise en veille (10 s). |
| **2. Abstraction Objet** *(Réseau & Transport)* | **Wi-Fi (WPA2)** + **MQTT sur TLS (port 8883)** | Transport léger, chiffré et découplé entre l'ESP32 et la passerelle Edge (synchronisation NTP pour la validation du certificat CA). |
| **3. Management de Service** *(Edge & Continuité)* | **Raspberry Pi** : Broker **Mosquitto** (TLS + ACL), **Node-RED**, base **SQLite** (`parking.db` + `ts_queue`) | Routage sécurisé, règles Edge, historisation locale et file d'attente *store-and-forward* en cas de coupure Internet. |
| **4. Application** *(Supervision & Alertes)* | Tableau de bord **Node-RED**, **ThingSpeak** (Cloud), **Bot Telegram** | Supervision temps réel, courbes cloud horodatées, alertes automatiques (`parking_plein`) et contrôle à distance de la barrière. |
| **5. Business** *(Décision & KPIs)* | Estimation de saturation (*« plein dans X min »*), KPI d'énergie éclairage 24 h | Aide à la décision pour la gestion du parc et le suivi énergétique. |

---

### 🔌 Brochage Matériel (ESP32 DevKit V1)

| Composant | Broche ESP32 (GPIO) | Remarque |
| :--- | :--- | :--- |
| **Capteurs IR Places 1 / 2 / 3** (FC-51) | `34`, `35`, `32` | Actif à l'état bas (`LOW` = véhicule détecté), anti-rebond `1500 ms` |
| **Capteurs IR Entrée / Sortie** (FC-51) | `36` (VP), `39` (VN) | Machine à états directionnelle de la barrière |
| **LEDs d'état Places 1 / 2 / 3** | `23`, `22`, `21` | Push-Pull : `LOW` = Rouge (occupé), `HIGH` = Vert (libre) |
| **Photorésistance (LDR)** | `33` (ADC1) | ADC1 obligatoire (compatible avec le Wi-Fi actif) |
| **Éclairage du Hall (LEDs)** | `25` | Hystérésis : ON `≤ 20 %`, OFF `≥ 30 %` |
| **Servomoteur Barrière (SG90)** | `18` | `0°` fermée / `90°` ouverte — alimenté sur rail `5 V / 2 A` dédié |
| **Écran LCD 16×2 (I2C)** | SDA `16`, SCL `17` | Adresse `0x27` (`0x3F` selon module), veille rétroéclairage après `10 s` |
| **Lecteur RFID-RC522 (SPI)** | SCK `14`, MISO `27`, MOSI `13`, SS `26`, RST `5` | Contrôle d'accès par UID autorisé |

---

### 📡 Plan MQTT (Topics, QoS, Retained & LWT)

| Topic | QoS | Retained | Payload / Rôle | Justification |
| :--- | :---: | :---: | :--- | :--- |
| `fst/parking/etat` | `1` | Oui | `en_ligne` / `hors_ligne` (**LWT**) | Supervise la disponibilité de l'ESP32 en temps réel. |
| `fst/parking/places/{1..3}/etat` | `1` | Oui | `libre` / `occupe` | Changement d'état critique devant être reçu au moins une fois et connu dès connexion. |
| `fst/parking/libres` | `1` | Oui | `0` à `3` | Compteur global synchronisé immédiatement sur le tableau de bord. |
| `fst/parking/luminosite` | `0` | Non | `0` à `100` (%) | Télémétrie périodique (toutes les 5 s) : une perte ponctuelle est acceptable. |
| `fst/parking/eclairage/etat` | `1` | Oui | `on` / `off` | État de l'actionneur d'éclairage conservé par le broker. |
| `fst/parking/barriere/etat` | `1` | Oui | `ouverte` / `fermee` | Suivi fiable de la position physique de la barrière. |
| `fst/parking/barriere/mode` | `1` | Oui | `auto` / `manuel` | Indique si la barrière est en mode automatique ou forcée à distance. |
| `fst/parking/barriere/cmd` | `1` | Non | `ouvrir` / `fermer` / `auto` | Commande distante depuis Node-RED ou Telegram (garantie de livraison). |
| `fst/parking/alarmes` | `1` | Non | `parking_plein` | Événement ponctuel déclenchant une alerte Telegram. |

---

### 🔐 Sécurité & Continuité de Service
- **Chiffrement & Authentification :** Mosquitto configuré sur le port **TLS 8883** avec `allow_anonymous false`, authentification par mot de passe et contrôle d'accès par **ACL** (moindres privilèges entre `esp32`, `dashboard` et `admin`).
- **Protection des secrets :** Aucun mot de passe, clé API ThingSpeak, jeton Telegram ou certificat privé n'est versionné (isolation via `secrets.h` et `.gitignore`).
- **Autonomie locale :** En cas de perte Wi-Fi ou broker, l'ESP32 continue de gérer localement le RFID, la barrière, les capteurs IR, l'éclairage et le LCD, tout en tentant une reconnexion non bloquante en arrière-plan.
- **Reprise sur coupure Internet (*Store-and-Forward*) :** Node-RED enregistre un instantané toutes les `30 s` dans la table SQLite `ts_queue` lorsque ThingSpeak est injoignable, puis un worker rejoue automatiquement la file toutes les `20 s` dès le retour de la connexion.

---

### 🤖 Commandes Telegram & Contrôle Distant
Le bot Telegram et le tableau de bord Node-RED permettent de superviser et piloter la barrière à distance :
- `ouvrir` : force l'ouverture de la barrière (mode manuel).
- `fermer` : verrouille la barrière en position fermée (mode manuel).
- `auto` : rend la main à la logique locale (RFID + capteurs IR).
- `etat` ou `/etat` : renvoie l'état actuel du parking (places libres, éclairage, barrière).

---

### 📁 Structure du Dépôt

```text
├── firmware/
│   ├── smart_parking.ino       # Code ESP32 commenté (capteurs, logique Edge, MQTT TLS)
│   └── secrets.h.example       # Modèle de configuration des identifiants et du certificat CA
├── node-red/
│   └── flows.json              # Flux Node-RED (dashboard, SQLite, ThingSpeak, Telegram) — nettoyé
├── mosquitto/
│   ├── mosquitto.conf          # Configuration principale Mosquitto
│   ├── parking.conf            # Configuration TLS (port 8883), auth et ACL
│   └── aclfile                 # Règles ACL moindres privilèges
├── database/
│   └── schema.sql              # Schéma SQLite (historique et file tampon ts_queue)
├── docs/                       # Schéma de câblage et journal de tests
├── .gitignore
└── README.md
```

---

## 🇬🇧 English Version

### 📋 Project Overview
Cyber-physical smart parking management system designed for the **IoT & Industry 4.0 (EEA63)** module — Bachelor of Science and Technology in Electronics, Electrotechnics, and Automation (**EEA**), **FST Settat** (Department of Applied Physics).

- **Supervisor:** Pr. A. Assir
- **Team:** Oussama Douay, Rihab Lakcher, Hind Yabou

---

### 🏗️ IoT Architecture (5-Layer Model)

| Layer | Components & Technologies | Role |
| :--- | :--- | :--- |
| **1. Objects** *(Perception & Actuation)* | **ESP32 DevKit V1**, 5× FC-51 IR sensors (3 spots + entry/exit), **LDR** photoresistor (12-bit ADC), **MFRC522 RFID** reader, **SG90** servo motor, Red/Green status LEDs, lighting LEDs, **16×2 I2C LCD** | Local acquisition, debounce filtering (1500 ms), lighting hysteresis, RFID access control, barrier actuation, and local display with backlight sleep (10 s). |
| **2. Object Abstraction** *(Network & Transport)* | **Wi-Fi (WPA2)** + **MQTT over TLS (port 8883)** | Lightweight, encrypted, and decoupled transport between the ESP32 and the Edge gateway (NTP sync for CA certificate validation). |
| **3. Service Management** *(Edge & Continuity)* | **Raspberry Pi**: **Mosquitto** broker (TLS + ACL), **Node-RED**, **SQLite** database (`parking.db` + `ts_queue`) | Secure routing, Edge rules, local history logging, and *store-and-forward* queue during Internet outages. |
| **4. Application** *(Supervision & Alerts)* | **Node-RED** dashboard, **ThingSpeak** (Cloud), **Telegram Bot** | Real-time supervision, timestamped cloud charts, automatic alerts (`parking_plein`), and remote barrier control. |
| **5. Business** *(Decision & KPIs)* | Saturation estimation (*"full in X min"*), 24h lighting energy KPI | Decision support for parking management and energy tracking. |

---

### 🔌 Hardware Pinout (ESP32 DevKit V1)

| Component | ESP32 Pin (GPIO) | Notes |
| :--- | :--- | :--- |
| **IR Sensors Spots 1 / 2 / 3** (FC-51) | `34`, `35`, `32` | Active-low (`LOW` = vehicle detected), `1500 ms` debounce |
| **IR Sensors Entry / Exit** (FC-51) | `36` (VP), `39` (VN) | Directional barrier state machine |
| **Status LEDs Spots 1 / 2 / 3** | `23`, `22`, `21` | Push-Pull: `LOW` = Red (occupied), `HIGH` = Green (free) |
| **Photoresistor (LDR)** | `33` (ADC1) | ADC1 required (compatible with active Wi-Fi) |
| **Hall Lighting (LEDs)** | `25` | Hysteresis: ON `≤ 20 %`, OFF `≥ 30 %` |
| **Barrier Servo Motor (SG90)** | `18` | `0°` closed / `90°` open — powered by dedicated `5 V / 2 A` rail |
| **16×2 LCD Display (I2C)** | SDA `16`, SCL `17` | Address `0x27` (`0x3F` depending on module), backlight sleep after `10 s` |
| **RFID-RC522 Reader (SPI)** | SCK `14`, MISO `27`, MOSI `13`, SS `26`, RST `5` | Authorized UID access control |

---

### 📡 MQTT Plan (Topics, QoS, Retained & LWT)

| Topic | QoS | Retained | Payload / Role | Rationale |
| :--- | :---: | :---: | :--- | :--- |
| `fst/parking/etat` | `1` | Yes | `en_ligne` / `hors_ligne` (**LWT**) | Monitors ESP32 availability in real time. |
| `fst/parking/places/{1..3}/etat` | `1` | Yes | `libre` / `occupe` | Critical state change that must be received at least once and known on connect. |
| `fst/parking/libres` | `1` | Yes | `0` to `3` | Global counter synced immediately to the dashboard. |
| `fst/parking/luminosite` | `0` | No | `0` to `100` (%) | Periodic telemetry (every 5 s): occasional loss is acceptable. |
| `fst/parking/eclairage/etat` | `1` | Yes | `on` / `off` | Lighting actuator state retained by the broker. |
| `fst/parking/barriere/etat` | `1` | Yes | `ouverte` / `fermee` | Reliable tracking of the barrier's physical position. |
| `fst/parking/barriere/mode` | `1` | Yes | `auto` / `manuel` | Indicates whether the barrier is in automatic mode or remotely forced. |
| `fst/parking/barriere/cmd` | `1` | No | `ouvrir` / `fermer` / `auto` | Remote command from Node-RED or Telegram (guaranteed delivery). |
| `fst/parking/alarmes` | `1` | No | `parking_plein` | One-off event triggering a Telegram alert. |

---

### 🔐 Security & Service Continuity
- **Encryption & Authentication:** Mosquitto configured on **TLS port 8883** with `allow_anonymous false`, password authentication, and **ACL** access control (least privilege between `esp32`, `dashboard`, and `admin`).
- **Secret Protection:** No passwords, ThingSpeak API keys, Telegram tokens, or private certificates are committed (isolated via `secrets.h` and `.gitignore`).
- **Local Autonomy:** If Wi-Fi or the broker drops, the ESP32 continues managing RFID, the barrier, IR sensors, lighting, and the LCD locally while attempting non-blocking background reconnection.
- **Internet Outage Recovery (*Store-and-Forward*):** Node-RED saves a snapshot every `30 s` in the SQLite `ts_queue` table when ThingSpeak is unreachable, and a worker automatically replays the queue every `20 s` once connectivity returns.

---

### 🤖 Telegram Commands & Remote Control
The Telegram bot and Node-RED dashboard allow remote monitoring and barrier control:
- `ouvrir`: forces the barrier open (manual mode).
- `fermer`: locks the barrier closed (manual mode).
- `auto`: hands control back to local logic (RFID + IR sensors).
- `etat` or `/etat`: returns the current parking status (free spots, lighting, barrier).

---

### 📁 Repository Structure

```text
├── firmware/
│   ├── smart_parking.ino       # Commented ESP32 code (sensors, Edge logic, MQTT TLS)
│   └── secrets.h.example       # Template for credentials and CA certificate
├── node-red/
│   └── flows.json              # Node-RED flow (dashboard, SQLite, ThingSpeak, Telegram) — sanitized
├── mosquitto/
│   ├── mosquitto.conf          # Main Mosquitto configuration
│   ├── parking.conf            # TLS configuration (port 8883), auth, and ACL
│   └── aclfile                 # Least-privilege ACL rules
├── database/
│   └── schema.sql              # SQLite schema (history and ts_queue buffer table)
├── docs/                       # Wiring diagram and test log
├── .gitignore
└── README.md
```
