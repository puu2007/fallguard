# FallGuard: Camera-free Fall Detection with Wi-Fi Sensing

An ESP32 prototype that detects falls by elderly people living alone. It uses **Wi-Fi Channel State Information (CSI)** from an ordinary home router, so it needs no camera and nothing to wear. When it suspects a fall, it alerts family members through a web app and an Android app.

- **Award:** 1st Place, Sriracha Hackathon 2026
- **Team:** 3 members
- **My role:** lead designer and developer

> **Status: research prototype.** The firmware runs on real ESP32 hardware. All detection thresholds were tuned on synthetic signals, and validation on real-world falls is still in progress. See [Limitations](#limitations).

## How it works

```
Router ──ping 100 Hz──▶ ESP32 reads CSI from each reply packet      (csi_source.cpp)
                              │
                              ▼
            |H(f)|² on 8 subcarriers → motion energy e, in σ units    (motion.cpp)
                              │
              ┌───────────────┴───────────────┐
              ▼                               ▼
   e > 6σ → event window             e < 1.5σ for long enough → "rest"
   extract P, τ, κ, S                learn rest-zone fingerprints      (habitmap.cpp)
              └──────────► fallScore() ◄──────┘   η = spatial novelty
                              │
                              ▼
              score > 3.0 → challenge → long-lie risk clock → alert
```

The hardest problem is separating a fall from simply lying down, since both are "body goes down, then stays still". The firmware scores each event on five features:

| Feature | Meaning | Fall | Lying down |
|---|---|---|---|
| `P` | Peak motion energy | High | Can also be high (used only as a trigger) |
| `τ` | Event duration (FWHM above baseline) | **Short** | **Long** |
| `κ` | Kurtosis (how sharp the peak is) | High | Low |
| `S` | Stillness after the event | Low | Low (cannot separate the two) |
| `η` | Spatial novelty: is this a place where the person usually rests? | **High** | **Low** |

## Three ideas that set it apart

1. **Active challenge** (`challenge.cpp`): when a fall is suspected, the device asks the person to wave a *random* number of times. It then counts the waves with the Goertzel algorithm. The random count acts as a one-time code, so a fan or a swinging curtain cannot fake a response.
2. **Personal habit map** (`habitmap.cpp`): the device learns where this particular person rests by clustering CSI fingerprints with unsupervised leader-follower clustering and cosine distance. Because it learns each home on site, it avoids the cross-domain generalization problem of CSI models trained elsewhere.
3. **Long-lie risk clock** (`FallGuard.ino`): instead of a yes/no "fall" alarm, the system reports how long the person has stayed still. Alerts escalate at 2, 5, 20, 45 and 60 minutes, so family members see how urgent the situation is.

## Repository layout

| Path | Contents |
|---|---|
| `firmware/FallGuard/` | ESP32 firmware (C++, Arduino IDE / esp32 core 3.x) |
| `firmware/test/` | Algorithm unit tests and subcarrier ablation |
| `firmware/sim/` | System simulator that runs the real firmware logic on a PC |
| `app/` | Family alert server (Python stdlib, Server-Sent Events) and web app (HTML/CSS/JS) |
| `mobile/` | Android app (Kotlin), a foreground service that keeps alerts ringing with the screen off |
| `tools/roomview/` | 3D viewer (Three.js) of what the sensor perceives, for debugging placement |
| `docs/` | Technical report and test guide (Thai, PDF) and design notes |

## Verification

| Check | Result |
|---|---|
| Algorithm unit tests | 16/16 pass |
| System simulator (13 scenarios) | 28/28 pass |
| Silent-mode simulator for a bare ESP32-S3 | 9/9 pass |
| Build for ESP32-S3 N16R8 | Pass (Flash 34%, RAM 31%) |
| Build for classic ESP32 | Pass (Flash 81%, RAM 22%) |
| Memory budget | 24.3 KB, about 7.6% of ESP32 DRAM |

Subcarrier ablation showed that 8 subcarriers separate rest zones from new locations much better than 4 (η 0.91–0.96 vs 0.76), while 16 adds RAM without a meaningful gain.

Run the tests yourself:

```bash
g++ -std=c++17 -O2 -I firmware/test -I firmware/FallGuard firmware/test/test_algorithms.cpp -o test_alg && ./test_alg
g++ -std=c++17 -O2 -I firmware/sim  -I firmware/FallGuard firmware/sim/sim_main.cpp        -o sim      && ./sim
```

## Quick start

1. **Firmware:** open `firmware/FallGuard/FallGuard.ino` in Arduino IDE 2.x with esp32 core 3.x. Set your Wi-Fi name, password and alert URL in `config.h`, then flash. Board settings are listed in `firmware/README.md`.
2. **Alert server:** run `python app/server.py`, then open `http://<your-pc-ip>:8080` on a phone in the same network. A `config.json` with a fresh token is created on the first run.
3. **Try it without a board:** run `python app/sim_alerts.py --scenario fall --speed 6` in a second terminal.
4. **Android app:** open `mobile/` in Android Studio and build. See `mobile/README.md`.

## Limitations

- All thresholds (`TH_*`, `W_*`) and simulator results come from **synthetic signals**, not measured falls. They should not be read as real-world accuracy.
- No public simulator models Wi-Fi CSI at the physical layer. Real-world behaviour can only be confirmed on hardware, and that testing is ongoing.
- The system supports one person per home.
- There is no neural network yet, by design. A more complex model should only be added once real data shows it helps.
- The alert app has no TLS or user accounts and is meant for a home network.

## Tech stack

C++ (ESP32, CSI API) · Signal processing (Goertzel, kurtosis, FWHM) · Unsupervised clustering · Python · JavaScript · Kotlin (Android) · Three.js
