# Keyframe-Lehrer: eine neue Micro-Duck-Bewegung lernen

Der Lehrer kann Bewegungen **ohne LLM und ohne neuen C++-Task pro Bewegung** aus einer echten
3D-Posenfolge lernen. Er ist ein Arbeitsbereich von Kern Studio (`docs/studio.md`, „Der Lehrer“):
Die Ente steht im Viewport des Studios, das Panel des Lehrers liegt daneben, und was die Ente lernt,
gehört zum Level.

## Bedienung

Das Panel hat drei Schritte, auf dem Handy wie am Rechner dieselben.

**1 · Posieren.** Im Studio **Lehrer** in der Werkzeugleiste anklicken (oder Fenster > Lehrer, oder
die Adresse `…/editor/?train=1`). Die Micro Duck schwebt auf einer eigenen Bühne in der GameWorld
des Studios, mit **Box3D-Schwerkraft 0**:

- **Ein Glied:** mit der Maus oder dem Finger ziehen und loslassen, es bleibt stehen (der echte
  `physics::MouseGrab`; die 14 Servos sind dabei aus und halten danach die Pose; Box3Ds
  Gelenkgrenzen gelten).
- **Die ganze Ente:** am Körper anfassen und ziehen – hoch und runter hebt sie, vor und zurück neigt
  sie – oder mit den Reglern **Höhe** (−8 bis +20 cm über dem Stand) und **Neigung** (±68°, Nase
  nach unten positiv): eine Hand unter dem schwerelosen Roboter. Er
  schwebt als ein Stück dorthin. **Wieder hinstellen** setzt beides zurück.
- **+ Keyframe** (unten in der Leiste) nimmt die Pose zur angegebenen Zeit auf. War die Ente dabei
  angehoben oder geneigt, hält der Keyframe auch das fest: wo der Körper dann sein soll. Tief in der
  Hocke, dann gestreckt in der Luft, dann wieder im Stand – das ist ein Sprung.
- Der erste Keyframe liegt bei 0 s, der letzte am Ende der Bewegung. Ein Klick auf einen Keyframe
  zeigt ihn: Die Servos fahren die Ente dorthin, der Körper schwebt mit.

**2 · Trainieren.** **Wo** wählen – *Auf diesem Gerät* (läuft im Browser, der Tab bleibt offen) oder
*Auf mag* (der eigene Server, `docs/lehrer-mag.md`) – und **Start**. Der Lehrer ahmt erst die Posen
nach und übt dann mit PPO auf dem variierten Roboter (`docs/lehrer.md`). Die Servoziele der Keyframes
sind die Vorlage; die Körperlage muss der Roboter selbst erreichen – beim Lernen ist keine Hand unter
ihm – und wird belohnt. Trainiert, vorgeführt und gespielt wird auf derselben Ente: der gebauten
(`game::kBuiltDuck`, `docs/walker.md`, „Eine Ente, überall“); auf mag lässt sich ein anderer Roboter wählen. Alle 25 Iterationen geht das neueste Netz in den Level. Checkpoints und die
Größe des Laufs stehen unter **Mehr**.

**Ein Training auf mag fortsetzen.** Ein Training, das auf mag angehalten oder unterbrochen wurde
(Stopp, Neustart des Dienstes), geht mit **Dieses Training auf mag fortsetzen** dort weiter, ab seinem
letzten Checkpoint. Der Knopf erscheint unter Start, wenn mag ein solches Training hat. mag setzt es
fort, wenn sein Trainer noch der des Trainings ist (`docs/lehrer-mag.md`); hat sich seither die
Physik oder der Trainer geändert, sagt das Studio das, und die Bewegung wird neu gelehrt.

**Die Bewegung eines Trainings zurückholen.** Ein Training kennt seine Bewegung: Name, Länge und
Keyframes stecken in seinem Auftrag. Findet das Studio ein Training (auf mag oder in einem
Checkpoint), dessen Bewegung dieses Level nicht oder anders hat – eine neu geladene Seite, ein
anderes Level, seither geänderte Keyframes –, holt **Die Bewegung dieses Trainings ins Level holen**
sie zurück: die Keyframes, das neueste Netz und alles, was das Training von da an lernt. Hat das
Level genau diese Bewegung (gleicher Name, gleiche Länge, gleiche Keyframes), gehören die Netze des
Trainings von selbst wieder ihr.

**3 · Bewegungen dieses Levels.** Was gelernt ist, gehört zum Level und heißt wie die Bewegung; der
Blueprint-Knoten *Robot Move* spielt sie. **Netz an der Ente testen** zeigt sie auf der Testbühne,
mit Schwerkraft.

Nicht mehr im Panel: die Aufgabenauswahl (Sprung, Stehen) und das freie Szenario. Die Engine kann sie
weiter (`kern_lehrer --task …`); ein Sprung wird im Studio jetzt als Bewegung mit angehobenen
Keyframes gezeigt.

## Daten und Grenzen

Die Aufgabe, die der Lehrer bekommt (`motion:` + JSON):

```json
{
  "name": "kopfnicken",
  "duration": 1.2,
  "frames": [
    {"time": 0, "joints": [0,0,0,0,0,0,0,0,0,0,0,0,0,0]},
    {"time": 0.6, "joints": [0,0,0,0,0,0,0.35,0,0,0,0,0,0,0]},
    {"time": 1.2, "joints": [0,0,0,0,0,0,0,0,0,0,0,0,0,0]}
  ]
}
```

Die Bewegung im Level (`.klevel`, Feld `motions`; fehlt, wenn dem Level nichts beigebracht wurde):

```json
"motions": [
  {"name": "kopfnicken", "duration": 1.2,
   "keys": [{"time": 0, "joints": [0,0,0,0,0,0,0,0,0,0,0,0,0,0]},
            {"time": 0.6, "joints": [0,0,0,0,0,0,0.35,0,0,0,0,0,0,0]},
            {"time": 1.2, "joints": [0,0,0,0,0,0,0,0,0,0,0,0,0,0]}],
   "onnx": "<die ONNX-Datei, Base64>"}
]
```

- `name`: a–z, 0–9, `_` und `-`, höchstens 38 Zeichen; so heißt die Bewegung in Blueprints.
  `duration`: Sekunden in Roboterzeit. `keys`: die Keyframes in Zeitreihenfolge (leer bei einem
  Netz, das nicht aus Keyframes kommt). `onnx`: das trainierte Netz; fehlt, solange die Bewegung
  noch nicht beigebracht wurde.
- Beim Start einer Welt (`GameWorld::start`: Spielen, Simulieren, ein verpacktes Spiel, der native
  Export) werden die Bewegungen des Levels zu Bewegungen seiner Micro Ducks
  (`GameWorld::learn_motions`); `walker_skill(ente, name)` startet sie. Ein Netz, das der Roboter
  nicht ausführen kann (nicht 61→14), wird als Warnung gemeldet und ausgelassen. Eine Bewegung des
  Levels mit dem Namen einer eigenen Bewegung des Roboters ersetzt diese in diesem Level: Trainiert
  der Lehrer den **Sprung**, ist das Ergebnis der eigene `jump` des Levels.
- Die Eingabe des Lehrers wird geprüft: Dauer 0,3–15 s, zwei bis 32 streng aufsteigende
  Keyframes, Beginn bei 0, Ende bei Dauer, exakt 14 endliche Winkel innerhalb ±2,5 rad.
- Ein Pose-Screenshot oder eine beliebige Animation allein trainiert kein Netz; erforderlich
  sind Referenzaktionen mit korrekter Servo-Kinematik und ein eindeutiges Phasenkommando.
- Die Imitation ist **zeit-/phasenabhängig**. Sie ist keine ereignisgesteuerte Aufgabe.
  Sockengreifen erfordert zusätzlich Wahrnehmung, Greif-/Kontaktmessung und die bestehende
  `play.onnx`-Task, nicht einfach ein Keyframe-Netz.
- Das Level ist die Quelle: Speichern, Öffnen, „Spiel verpacken“ und der native Export
  (`tools/export_game.sh`) tragen die Bewegungen mit. Ein Netz ist rund 0,8 MB groß (als Base64
  rund 1,1 MB); die Kopie für „Wiederherstellen“ im Browser-Speicher (einige MB) fasst deshalb
  nur Levels mit wenigen Bewegungen – solche Levels als Datei speichern.
- **Keine automatische Übertragung an reale Hardware.** Für echten Betrieb braucht das Gerät eine
  passende Laufzeit, Servo-Profil, Phasensteuerung und einen Sicherheits-/Grenztest. Das Netz
  einer Bewegung lässt sich aus der Liste „Bewegungen dieses Levels“ als `.onnx` herunterladen.
- Die Qualität wird über die mittlere physikalisch gemessene Winkelabweichung (Grad) und
  Stürze in sauberen Simulationsläufen überprüft. ONNX-Export garantiert keinen Erfolg.
- Sprung, Stehen und die freien Wegpunkt-Szenarien (`docs/szenarien.md`) trainiert das Studio
  nicht mehr; das macht `kern_lehrer` auf der Kommandozeile. Findet das Studio einen solchen Lauf
  auf MAG oder in einem Checkpoint, zeigt es ihn an, hält ihn an und lädt sein Netz als `.onnx`.

Ein Keyframe kann zusätzlich `"lift"` und `"pitch"` tragen (beide freiwillig): wo der Körper dann
ist, in Metern (echte Größe) über dem Stand (−0,08 bis 0,20) und in Radiant Nase nach unten (±1,2).
Die Aufgabe belohnt Höhe und Lage des Rumpfs dort, wo beide Keyframes um einen Zeitpunkt sie nennen;
sonst bleibt der Körper den Beinen überlassen.

## Von der früheren Lehrer-Seite

Bis zu diesem Stand war der Lehrer eine eigene Seite (`/lehrer/`), die ihre Netze im Browser des
Geräts ablegte (IndexedDB `kern-lehrer`, die Namen in `localStorage` unter
`kern-lehrer.motion-skills.v1`). Die Adressen `/lehrer/` und `/train/` leiten jetzt in den
Arbeitsbereich. Findet das Studio solche Netze auf dem Gerät, bietet es einmal an, sie in das
offene Level zu importieren; im Panel des Lehrers bleibt das Angebot für Levels, die sie noch nicht
haben. Die Bewegungen behalten ihre Namen (`motion_…`), damit Blueprints sie weiter finden. Der
Browser-Speicher wird danach nicht mehr gelesen: Was die Enten können, steht im Level.

## Code

- `physics::MouseGrab`, `GameWorld::set_walker_pose_edit`, `GameWorld::set_walker_pose`
- `kern/src/studio/trainer.cpp`: die Bühne (Posieren, Testen), Keyframes, die Bewegungen des
  Levels; Befehle `trainer`, `trainerCapture`, `trainerKey`, `trainerShow`, `trainerMotion`,
  `trainerTask`, `trainerLearned`, `trainerTest`, `trainerPlay`, `trainerNet`, `trainerImport`, …
- `kern/web/studio/trainer.mjs`: das Panel, der Trainingslauf in Web Workern
- `kern/include/kern/game/level.h` (`MotionAsset`), `kern/src/game/level.cpp`: die Bewegungen in
  der Level-Datei; `kern/src/game/walker.cpp` (`GameWorld::learn_motions`): die Bewegungen einer Welt
- `kern/src/lehrer/motion.cpp`: validierte Referenz, Phasenkommando und Pose-Reward
- `kern/src/lehrer/recipe.cpp`: Behavior-Cloning-Warmstart; danach normales PPO
- `kern/tests/test_main.cpp` (`studio_lehrer_*`, `game_level_keeps_learned_motions`,
  `micro_duck_plays_the_motions_its_level_taught`), `kern/tests/lehrer_wasm_test.mjs`,
  `kern/tests/e2e/studio_e2e.mjs`: Regression
