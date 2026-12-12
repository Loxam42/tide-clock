# Horloge Marées & Météo — La Baule (Seeed Studio reTerminal E1001)

Horloge de marées, astronomie et météo conçue pour fonctionner **100 % hors-ligne** et sans maintenance sur un **Seeed Studio reTerminal E1001** (`47.286° N, -2.392° W`, La Baule-Escoublac).

---

## Architecture & Philosophie
- **Cœur 100 % hors-ligne :** Les marées (pleines/basses mers, hauteurs d'eau, courbe du jour, coefficients français 20–120 via `perpective2410/Tides`), les heures de lever/coucher du soleil (`SolarCalculator`), la température intérieure (`SHT40`) et la sélection des meilleurs créneaux de **pêche aux coques** (départ `BM - 30 min`, hors `12h–14h`, plein jour) sont calculés localement sur l'ESP32-S3 à partir de l'horloge matérielle `PCF8563` (`CET-1CEST,M3.5.0,M10.5.0/3`).
- **Station SHOM locale :** Utilise les harmoniques de **Le Pouliguen** (extrémité ouest de la baie de La Baule) avec décalage au Zéro Hydrographique SHOM (`+3.31 m`), tout en compilant également **Pornichet** et **Saint-Nazaire** dans `include/StationConfig.h`.
- **Dégradation gracieuse du Wi-Fi (toutes les 6 h en journée) :** Entre `06h00` et `22h59`, l'horloge tente une brève synchronisation NTP → `PCF8563`, prévisions météo horaires & pluie 48 h (**Open-Meteo**), température de l'eau & houle (**Open-Meteo Marine**), et statut sanitaire ARS (`ars-data/coques_alert.json`). En cas d'absence de Wi-Fi, le graphique bascule proprement sur la tendance des coefficients à venir.
- **Autonomie multi-mois & signal sonore :** Deep sleep entre chaque mise à jour (réveil toutes les 30 min aligné sur `:00` / `:30`, plus un réveil calé sur le départ du meilleur créneau coques de la semaine pour jouer une mélodie joyeuse sur le buzzer `GPIO45`).

---

## Brochage Vérifié (reTerminal E1001 — ESP32-S3R8)

| Périphérique | Signal | GPIO / Adresse |
| :--- | :--- | :--- |
| **ePaper 7.5" UC8179 (HSPI)** | SCK / MOSI / CS / DC / RST / BUSY | `7` / `9` / `10` / `11` / `12` / `13` |
| **Bus I²C interne (400 kHz)** | SDA / SCL | `19` / `20` |
| **Horloge RTC `PCF8563`** | I²C (stockage UTC) | `0x51` |
| **Capteur `SHT40`** | I²C (T° / Humidité) | `0x44` |
| **Batterie LiPo 2000 mAh** | ADC (`GPIO1`), Enable P-MOSFET | `1` / `21` |
| **Boutons physiques (EXT1)** | `KEY0` / `KEY1` / `KEY2` (actifs à l'état bas) | `3` / `4` / `5` |
| **LED / Buzzer / UART USB-C** | LED (active bas) / Buzzer / TX / RX | `6` / `45` / `43` / `44` |

---

## Guide des Boutons (pour les utilisateurs)
1. **Bouton 1 (`KEY0` / GPIO3 — Vert) :** Force une synchronisation immédiate Wi-Fi (heure NTP + météo Open-Meteo).
2. **Bouton 2 (`KEY1` / GPIO4 — Gauche) :** Bascule entre la **Vue Principale** (courbe 72 h, état/hauteur, coefficients, Soleil/Lune, Météo) et la **Vue Marées 5 Jours** (tableau complet Hier → J+3). Permet aussi d'annuler le portail Wi-Fi.
3. **Bouton 3 (`KEY2` / GPIO5 — Droite) :** Ouvre le portail Wi-Fi **`LaBaule-Maree`** pendant 3 minutes pour saisir ou modifier les identifiants de la box depuis un smartphone.

---

## Compilation & Flash (PlatformIO)

```powershell
# Compiler le firmware
pio run

# Flasher via USB-C sur le reTerminal E1001
pio run -t upload

# Ouvrir le moniteur série (115200 bauds)
pio device monitor
```

### Budget Énergétique Estimé (LiPo 2000 mAh)
- **Deep sleep (`~14 µA` ESP32-S3 + `PCF8563` + `SHT40` + ePaper en veille) :** ~`0,34 mAh / jour`.
- **48 réveils hors-ligne / jour (~1,5 s CPU + rafraîchissement ePaper) :** ~`2,5 mAh / jour`.
- **6 synchronisations Wi-Fi / jour (~3,5 s Wi-Fi actif) :** ~`1,2 mAh / jour`.
- **Consommation totale estimée :** ~`4–6 mAh / jour` (soit **4 à 6 mois** sur une batterie de 2000 mAh, avec alerte `"RECHARGER"` sous `3,55 V`).

---

## Mises à jour à distance (OTA via branche `live`)
- **`main` (atelier) :** Vous pouvez développer et pousser librement sur `main` — le cadre ignore totalement cette branche.
- **`live` (production) :** Tout push sur la branche `live` (ou déclenchement manuel dans GitHub Actions) compile `firmware.bin`, calcule son empreinte SHA-256 et publie `manifest.json` + `firmware.bin` sur l'URL `/releases/latest/download/`.
- **Sécurité anti-panne (Rollback automatique) :**
  - Le cadre vérifie `manifest.json` une fois toutes les 24 h (ou immédiatement sur pression du **Bouton 1 / `KEY0`**), uniquement si la batterie dépasse `3,70 V`.
  - L'image est vérifiée par SHA-256 puis flashée sur la partition inactive (`ota_0` / `ota_1`).
  - Au redémarrage, le nouveau firmware n'est confirmé (`esp_ota_mark_app_valid_cancel_rollback()`) qu'après avoir lu les capteurs et rafraîchi l'écran sans erreur. En cas de plantage, le bootloader ESP32-S3 revient automatiquement à la version précédente et la version défectueuse est ignorée.
  - Vous pouvez même pousser une application complètement différente sur `live`, tant qu'elle conserve un vérificateur OTA pointant vers ce dépôt pour pouvoir revenir en arrière plus tard.

```powershell
# Quand vos tests sur main sont prêts pour le cadre :
git checkout -B live main
git push -u origin live
```
