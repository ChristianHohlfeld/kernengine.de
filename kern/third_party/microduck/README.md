# Micro Duck: Modell und Policies (Pollen Robotics)

Quellen für Kerns Micro Duck (`src/game/walker.cpp`, Doku: `docs/walker.md`).

| Datei | Herkunft | Lizenz |
|---|---|---|
| `velstand.onnx` | huggingface.co/pollen-robotics/microduck-policies @ `236d1835b03ac7b45d962efbf2fe3a6940206112` (Tag v9 = v7 unverändert, Training-Run `pollen-robotics/mjlab_microduck/j4i6yoq2`, Checkpoint 1250; v8 hat Pollen auf dem Roboter zurückgenommen), SHA-256 `ce894d30b3343036d499bfac1102bdaa58d59a21c1b58401ecb70fb6a2f63e0a` | Apache-2.0 |
| `alpha_walking.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `e36332d383997d51401897734cd3e79cf5038406feddb18b4d57ecfb141daa6c` | Apache-2.0 |
| `alpha_stand.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `1569268713e40deea795dd2922dba50d3621e15a872855408b6b1b125b1c094b` | Apache-2.0 |
| `alpha_sitstand.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `a6f102d9fd655782ba85bfffe18175c34621da719cffcdd673be7982a06fc254` | Apache-2.0 |
| `alpha_ground_pick.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `ffbf5109982ff999b0ba53afe86b9ae731bbec679d67fb7f8ab4c52152c88872` | Apache-2.0 |
| `roller.onnx` | huggingface.co/pollen-robotics/microduck-policies, Satz v10 (`236d1835`), SHA-256 `7b581097a9bc4782a695fd7654edb0c565649ad593ae439563ddf4b2b2e8a8c7`: Pollens Schlittschuh-Netz „Swizzle“ (`microduck_rl` Aufgabe `Mjlab-Velocity-Swizzle-MicroDuck`, Lauf 598l1d3r, Schritt 6000, exportiert aus `bae39f590`); bis Satz v9 `BEST_roller.onnx` (SHA-256 `cf05651d…`) | Apache-2.0 |
| `roller_crouch.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `a1a084be240469c76ac9d3fa44d4792f16d4b1da60398b3ecd3cfc5e2244d990` | Apache-2.0 |
| `roulade.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `3d60da08fc13f29c1b57f41977aa898132c0d60042100149d8e775affcbca32b` | Apache-2.0 |
| `ball_kick_left.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `d6928284dccd3dd61e08bf2f760effa74309fbefd97b2b31afb2a60f526d196a` | Apache-2.0 |
| `ball_kick_right.onnx` | huggingface.co/pollen-robotics/microduck-policies, Branch `main`, SHA-256 `147a32c388c6b19111b3ac3b550a9a6dc8b8bf267118af4d8c3712522eedb5af` | Apache-2.0 |
| `pickup_detector.onnx` | github.com/pollen-robotics/microduck @ `942e58e`, `duck-control/models/` (v2, robotds Pick-up-Erkennung), SHA-256 `d93a33878e028c79deadf3f50fef4602a6b601acb700f81b5a4c0a06cc6c1b75`; als Bytes eingebaut in `pickup_detector.inc` | Apache-2.0 |
| `manifest.json` | dasselbe Repository @ `236d1835`: die Liste aller zehn Netze mit Kommando-Kodierung, Phasen und `action_scale` (Kern liest sie zur Laufzeit) | Apache-2.0 |
| `robot_allcollisions_backlash.xml` | github.com/pollen-robotics/microduck_rl @ `b02fdea`, `src/mjlab_microduck/robot/microduck/`: das MJCF, auf dem die Policy trainiert wurde | Apache-2.0 (`LICENSE`) |
| `robot_groundcontact_rollers_backlash.xml` | dieselbe Quelle: das Rollen-Modell (Kufen und vier freie Räder), auf dem `roller.onnx` und `roller_crouch.onnx` trainiert wurden | Apache-2.0 (`LICENSE`) |
| `mujoco_constants.json` | Was nur der Simulator über die beiden Modelle weiß (MuJoCo 3.10.0 mit BAM, festgenagelt in `tools/referenz/quelle.json`): die konvexen Hüllen der Sohlen und Reifen mit ihrem Kantengraphen (`mjModel.mesh_graph`), `body_invweight0`, `dof_invweight0`, `solref`/`solimp` der Kontakte, der Gelenkreibung und der Radlager. Geschrieben von `tools/referenz/simulatorwerte.py` aus dem SOLL; der Workflow „Pollen-Referenz" prüft die Datei in jedem Lauf gegen den Simulator. Enthält Punkte von Pollens Netzen (Sohle, Reifen) | wie die Netze: CC BY-NC-SA 4.0 |
| `micro_duck_meshes.inc` | die STL-Meshes aus microduck_rl (`src/mjlab_microduck/robot/microduck/assets/*.stl`), von `tools/micro_duck_import.py` vereinfacht, pro Glied zusammengeführt, in die Home-Pose gestellt, Normalen neu berechnet und quantisiert | **CC BY-NC-SA 4.0** (`LICENSE-MODELS.md` von microduck_rl) |

Copyright Pollen Robotics. Die Meshes und ihre Bearbeitung in `micro_duck_meshes.inc` stehen unter
der Creative-Commons-Lizenz CC BY-NC-SA 4.0 (https://creativecommons.org/licenses/by-nc-sa/4.0/).
Das heißt: nicht kommerziell nutzen, Pollen Robotics nennen und Bearbeitungen unter derselben Lizenz
weitergeben. Geändert wurde die Auflösung (Vertex-Clustering mit Quadrik-Repräsentanten, etwa 8 %
der Dreiecke), die Teile sind pro Glied zusammengeführt und die Farben aus den MJCF-Materialien
übernommen. Alles andere hier steht unter Apache-2.0.

**Was das für Kern heißt:** Kerns Code steht unter der Apache License 2.0, die Meshes nicht. Wer Kern
kommerziell nutzt (oder ein Spiel mit der Micro Duck verkauft), muss die Meshes ersetzen oder die
Micro Duck weglassen; `kern/src/game/builtin_meshes.cpp` ist die einzige Stelle, die sie einbindet.
Kern ist mit Pollen Robotics nicht verbunden und wird von ihnen nicht unterstützt.

Die Netze holt der Workflow „Pollen-Netze“ (`.github/workflows/pollen-netze.yml`) vom Hub, mit Revision
und SHA-256 jeder Datei. `micro_duck_manifest.inc` ist `manifest.json` als C++-String.

Neu erzeugen (aus dem Repository-Root, mit einem Checkout von microduck_rl @ `b02fdea` für die STL-Maße):

```
python3 tools/micro_duck_import.py kern/third_party/microduck/robot_allcollisions_backlash.xml \
    <microduck_rl>/src/mjlab_microduck/robot/microduck/assets kern/third_party/microduck/velstand.onnx kern/src/game \
    kern/third_party/microduck/micro_duck_meshes.inc
```

Ergebnis: `src/game/micro_duck_model.inc`, `src/game/micro_duck_velstand.inc` und
`third_party/microduck/micro_duck_meshes.inc`. Für die Meshes braucht das Werkzeug numpy
(`tools/mesh_simplify.py`).

**Jedes Netz gibt es einmal.** Pollens Satz liegt nur hier, Kerns eigene Netze nur in `kern/policies/`.
Die Website, der Installer des Roboters und der Lehrer kopieren beim Bauen von hier; eingebaut sind
`velstand.onnx` (`src/game/micro_duck_velstand.inc`, von `tools/micro_duck_import.py`), das Manifest
und der Hand-Detektor; nur in `kern_robotd` zusätzlich Kerns `velocity_hd1910-chris.onnx`,
`standup_hd1910.onnx` und `velstand_hd1910.onnx` aus `kern/policies/` (dort statt Pollens `velstand.onnx`) (`tools/kern_robotd_networks.S` liest die Dateien beim Bauen, ohne Kopie). `tools/microduck_netze.py --check` (in der CI) prüft, dass jede Datei mit
ihrer SHA-256 in dieser Tabelle steht, die eingebauten Kopien gleich sind und nirgends sonst ein
`.onnx` liegt; dass die eingebauten Gewichte von velstand bitgleich sind, prüft der Test
`micro_duck_policy_loader_reads_the_onnx_files`. Das Studio lädt die Netze immer frisch vom Server
(Service Worker: Netz zuerst, die gespeicherte Kopie nur offline), nie die Kopie eines alten Stands.
