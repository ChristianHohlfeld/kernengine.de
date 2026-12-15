# Für KI-Agenten: wo wir stehen, was wir machen

Diese Datei liest jeder Agent zuerst, der an diesem Repository arbeitet. Wer einen Schritt fertig
macht, schreibt sie im selben Pull Request fort: was jetzt steht, was läuft, was als Nächstes kommt.
Stand: 15.12.2026 (nachmittags).

Auf `main` laufen zwei Arbeitsstränge, die sich `main`, die CI und die Regeln teilen:

- **Die Ente** (Training, Servo, Roboter): die Abschnitte bis „Als Nächstes“.
- **Blueprints und SpawnCity** (Editor, C++-Teilmenge, Tempo): der Abschnitt „Strang Blueprints und SpawnCity“ weiter unten.

Wer an einem Strang arbeitet, schreibt dessen Abschnitt fort.

## Das Ziel (Ente)

Chris' echte Micro Duck (Pollen Robotics' Entwurf, nachgebaut mit Feetech-HD-1910-Servos, 0,82 kg)
soll laufen und aufstehen, und sie soll weiter trainiert werden können. Kern ist der ganze Stack dafür:
Engine (C++20, Box3D), Simulation der Ente, Trainer (`kern_lehrer`), Roboter-Daemon (`kern_robotd`).
Trainiert wird genau nach Pollens Rezepten (`pollen-robotics/microduck_rl`, mjlab), 1:1.

## Arbeitsweise

- **Nicht raten.** Jede Zahl und jede Ursache kommt aus Pollens Quellen (festgenagelt in
  `tools/referenz/quelle.json`) oder aus einer Messung. Eine Vermutung ist keine Erklärung.
- **Sauber, nicht hacky.** Fertig heißt im Stack integriert, getestet, dokumentiert, CI grün.
- **Jeden Teilschritt einzeln mergen**, sobald er fertig ist. Ein Thema je Commit.
- **Rechenzeit nicht verbrennen.** Jedes Training hat ein Ende, das sich prüfen lässt. Das Ende kommt
  aus dem, was die Quelle ausliefert, nicht aus dem Maximum der Konfiguration. Ein Training, das
  festsitzt, wird abgebrochen und die Ursache gesucht.
- Tests werden nie aufgeweicht. Zahlen werden ehrlich berichtet, Ungeprüftes wird so genannt.

## Feste Regeln

- Box3D wird nur über `kern/third_party/box3d/kern-armature.patch` geändert.
- Kein Force-Push, nie direkt auf `main`. Gemergt wird nur bei grüner CI (Workflows CI, SpawnCity,
  Pollen-Referenz).
- Firmware und die Web-Dateien des Spiels SpawnCity werden nicht angefasst; neu konvertierte
  Artefakte kommen aus dem CI-Workflow `spawncity-konvert.yml`.
- Das Repository ist öffentlich: nichts über Netzwerk, Nutzer oder Schlüssel.

## Wie die Ente lernt (Überblick)

- Rezepte in `kern/src/lehrer/`: `velocity` (Laufen), `standup` (Aufstehen), `velstand` (das eine Netz:
  läuft, steht, fällt geschützt, steht auf; lernt durch Destillation vom Läufer und vom Aufsteher).
  Beschreibung: `kern/docs/lehrer.md`.
- Kollisionen der Ente je Rezept wie in Pollens Modell (`game::DuckCollisions`: `walking`, `standup`,
  `all`; `scene` ist Kerns ganze Ente für Studio und Roboter). `tools/referenz/kollisionen.py` prüft
  jedes Rezept Teil für Teil in der CI (`kern/docs/walker.md`).
- Belohnungen gegen Pollens Simulator und Formeln: `tools/referenz/aufstehen_soll.py`,
  `velstand_soll.py`, `belohnung_soll.py` (`kern/docs/referenzvergleich.md`).
- Trainiert wird auf dem Server mag (GPU). Der Dauerauftrag ist `kern/tools/mag-auftrag.json`, eine
  Folge von Stufen. mag holt jede veröffentlichte Version von `main` selbst, baut den Trainer und
  startet die Stufe. Was mag tut, steht alle zehn Minuten auf dem Zweig `mag/bericht`; geprüfte Netze
  liegen auf `netz/<aufgabe>-<lauf>-<runde>`, bestandene auf `netz/<aufgabe>-<servo>-bestanden`
  (`kern/docs/lehrer-mag.md`).
- Bestanden heißt: `kern_lehrer --eval` sagt `verdict: PASS`. Laufen: steht still, mindestens die
  halbe verlangte Geschwindigkeit (0,3 m/s) und Drehrate (0,8 rad/s), höchstens eine von 16 gestreuten
  Episoden mit Sturz. Aufstehen: aus Bauch-, Rücken-, Sitz-, Seiten- und Standlage und in neun von zehn
  gestreuten Episoden. velstand: beides.

## Stand

| Netz | Stand |
|---|---|
| Laufen, HD-1910 | **bestanden** (Lauf `ede63ecc`). Runde 19 500 ist in `kern_robotd` eingebaut (`kern/policies/velocity_hd1910.onnx`): 0,24 m/s bei 0,3, 0,79 rad/s bei 0,8, 0 von 32 Stürzen. |
| Aufstehen, HD-1910 | **trainiert auf mag** (Lauf `d19e217c`, seit 15.12.2026 auf Pollens Roboter des Rezepts, von null). Bestehen frühestens ab Runde 4000. Der Lauf davor (`402baa6f`) trainierte auf Kerns eigener Ente statt Pollens Modell und saß bei 9 von 64 fest; behoben in PR #143. |
| velstand, HD-1910 | **wartet**: zweite Stufe des Dauerauftrags. Sie startet, sobald der Aufsteher bestanden hat, als der bestandene Läufer, und ahmt Läufer und Aufsteher nach. Bestehen frühestens ab Runde 2500, höchstens 6000 Runden. |

`kern_robotd` fährt die Gangart `alpha`: Kerns HD-1910-Läufer und zum Aufstehen Pollens `alpha_stand`.
Der ist für XL330-Servos trainiert, nicht für die HD-1910. Im Studio und im Spiel wählt Details › Robot
(`components.controller.servos`: `xl330` Pollens Ente, `hd1910` Chris' Nachbau) Servos, Gewicht und die Netze dieses
Roboters auf einmal (`game::walker_policy_of`, Tabelle `kRobotNetworks` in `kern/src/game/walker_policy.cpp`).

## Als Nächstes

1. Sobald `netz/standup-hd1910-bestanden` existiert: das Netz als `kern/policies/standup_hd1910.onnx`
   in `kern_robotd` als `alpha_stand.onnx` der Gangart `alpha` einbauen, an Pollens Stelle
   (`kern/tools/kern_robotd_networks.S`, `tools/microduck_netze.py --check`, `kern/policies/README.md`,
   `kern/docs/roboter.md`), und in `kRobotNetworks` (Rolle `alpha_stand.onnx` für `hd1910`) samt
   `KERN_POLICIES` in `kern/web/studio/game.mjs`, damit Studio und Spiel denselben nehmen.
2. velstand auf mag beobachten. Bleiben die Prüfungen ab Runde 1500 hängen: Ursache messen, nicht bis
   6000 laufen lassen.
3. Hat velstand bestanden: als Gangart `velstand` und Voreinstellung in `kern_robotd`.
4. An der Hardware (Chris): die Ente wiegen (eingestellt 0,82 kg) und die Messfahrt mit einem Servo
   (`kern/docs/kalibrierung.md`); daraus das eigene Servomodell und ein Nachtraining.

## Strang Blueprints und SpawnCity

Zuletzt fortgeschrieben: 2026-12-15 (Teilschritt 2). Was hier steht, ist gemessen oder im Code nachgesehen.

### Was Kern ist und was gilt

- Kern ist eine vollständige Engine (C++20, läuft als WebAssembly und nativ) mit Editor (Kern Studio). `kern/` ist die
  Engine, `kern/games/spawncity/` das Drohnenspiel SpawnCity. SpawnCity ist der Prüfstein: Was die Engine verspricht,
  muss dieses Spiel tragen.
- Ein Blueprint und sein C++-Text sind dasselbe in zwei Schreibweisen (`kern/docs/blueprint_cpp.md`): der Graph im Editor
  und eine Teilmenge von C++, verlustfrei in beide Richtungen, mit bitgenau gleichem Verhalten in jeder Stufe
  (Interpreter, JIT, C++-Klasse). Die Teilmenge bleibt schlank; sie darf wachsen, wenn es nötig ist. Keine Abkürzung,
  kein zweiter Weg daneben.
- Spiellogik muss man im Editor sehen und ändern können wie Blueprints in Unreal, und der C++-Text bleibt dabei gültig.
- Ein aus dem Projekt gebautes Spiel darf nicht langsamer sein als das von Hand geschriebene.
- Eine geänderte Spiellogik darf im Editor nicht langsamer laufen als das Spiel. **Das ist noch nicht erfüllt** – daran
  wird gearbeitet (siehe unten).

### Stand

Veröffentlicht: der Editor unter https://kernengine.de/editor/?project=spawncity, das Spiel unter
https://kernengine.de/kern/games/spawncity/web/index.html.

- SpawnCity ist ein Beispielprojekt des Editors (File › Example Projects): 35 Programm-Blueprints mit 27.699 Knoten,
  im Content Drawer als Graph und als C++ (`kern/games/spawncity/level/spawncity.kproject`).
- Der Editor trägt die Blueprints seiner Beispielprojekte als C++-Klassen in sich (`tools/build_studio.sh`:
  `kern/build.sh --classes-of`). Unverändert läuft SpawnCity im Editor darum so schnell wie das Spiel: Die Stadt steht
  im Viewport, Play spielt das Spiel.

Die Lücke, um die es geht:

- Eine Klasse gilt für genau den Graphen, aus dem sie gebaut wurde, samt seiner Bibliotheken (`logic::blueprint_key`).
  Ein geänderter Blueprint und jeder, der ihn nutzt, läuft danach im JIT oder im Interpreter. In SpawnCity nutzt die App
  (Blueprint „SpawnCity“) alle 34 Bibliotheken: Jede Änderung schickt mindestens die App in den Interpreter.
- Gemessen am 2026-12-09 (nativ, g++ -O2, ein Thread, Testkachel mit 1192 Häusern, `tests/tempo/kachel.mjs … 320`):
  als Klassen Start 14–21 ms, Drohne gesetzt nach 135–179 ms, Stadt gebaut nach 0,48 s; im Interpreter Start 2,1–2,3 s,
  gesetzt nach 112–122 s, danach 87 ms je Frame. Faktor rund 800, etwa 1,6 µs je Knoten.
- Das Profil des Interpreters ist flach (Variablen über den Hash ihres Namens, Kopien von `Value`, Pfade, Parameter als
  Text): Es ist sein Entwurf, kein einzelner Fehler (`kern/src/logic/logic.cpp`, `Runtime::run_from`, `Context`).
- Der JIT (`kern/src/logic/codegen.cpp`) übersetzt Kontrollfluss und Zahlen; alles andere ruft die Funktionen der Knoten.
  Die App von SpawnCity mit ihren Bibliotheken passt nicht hinein (`CodeLayout::kStackMost`).
- Weitere offene Punkte: SpawnCity hat zwei Quellen (`src/*.cpp` und das Projekt; der CI-Job `spawncity-wege` erzwingt,
  dass beide gleich fliegen, `kern/games/spawncity/BLUEPRINTS.md`). „Package Game“ packt das Modul des Editors ein, also
  Interpreter und JIT.
- Die Messlatte (CI-Job `spawncity-tempo`, `kern/games/spawncity/tests/tempo/`, Grenzen in `grenzen.txt`), gemessen
  am 2026-12-15 mit clang 18, -O3, ein Thread, Testkachel mit 4671 Häusern (`kachel.mjs`, Schritt 160), bis die Drohne
  gesetzt ist: Projekt als Klassen 124 ms, Quelle 108 ms (1,15-fach), Interpreter 263.871 ms (2128-fach der Klassen,
  schlechtester Frame 60 s).

### Woran gearbeitet wird

Ziel: Ein geänderter Blueprint läuft im Editor so schnell wie seine Klasse.

Weg: Kerns eigener Compiler für die C++-Teilmenge. Aus dem Graphen entsteht typisierter Zwischencode, daraus im Browser
WebAssembly. Er dockt an `logic::NativeBlueprint` an (`kern/include/kern/logic/logic.h`: `attach`, `run`, `call`, `get`,
`set`) – dieselbe Schnittstelle, über die die Runtime die C++-Klassen erreicht (`Runtime::add`). Maßstab: zuerst unter
dem 10-Fachen der Klassen, dann unter dem 2-Fachen. Die Stufen müssen weiter bitgenau übereinstimmen; die Fälle dafür
gibt es (`kern/tests/logic_cases.h`, `game_cases.h`, die Tests „compiled as C++ must behave exactly like the interpreter“).

Teilschritte – jeder ein eigener Pull Request, gemergt bei grüner CI, danach veröffentlicht und dort geprüft:

1. **Erledigt:** die falschen Warnungen im Haupt-Blueprint sind weg (#114); der Test mit der Wanduhr misst Rechenzeit
   (#113). Eine Anzeige „läuft im Interpreter“ ist ausdrücklich keine Lösung (Chris, 2026-12-15: inakzeptabel) – der
   Rückfall selbst muss weg, nicht beschrieben werden.
2. **Erledigt:** die Messlatte. `tests/tempo/run.sh` misst drei Wege – Projekt als Klassen, Quelle, jeder Blueprint im
   Interpreter (was ein geänderter Blueprint heute im schlimmsten Fall bekommt) – und läuft in CI mit `CHECK=1`: Jedes
   Verhältnis muss unter seiner Grenze in `grenzen.txt` bleiben (heute 1,25 und 2500). Jeder weitere Schritt senkt die
   Grenze auf das Erreichte; erhöht wird sie nie. `tempo.cpp` liest das HUD jetzt über die Funktion `sc_hud` der App
   (so antwortet es in jeder Stufe), die Länge nicht mehr in offener Auswertungsreihenfolge. Der Test im Browser
   „Blueprint ändern → die Stadt steht, Play geht“ kommt mit Schritt 4 in die CI: Vorher wäre er immer rot und hielte
   jeden Merge auf, auch den der Ente.
3. **Als Nächstes:** typisierter Zwischencode aus dem Graphen, zuerst für die heißen Teile: Variablen, Rechnen, Schleifen, Listen, Structs.
4. WebAssembly aus dem Zwischencode im Browser, angedockt wie oben.
5. „Package Game“ baut kompiliert.

Danach: SpawnCity auf das Projekt als einzige Quelle umstellen (`src/*.cpp` entfällt); das Laden im Editor sichtbar
machen.

### Regeln

- Jeder Teilschritt ist ein eigener Pull Request mit einem Thema. Gemergt wird bei grüner CI (Merge-Commit, kein
  Force-Push). Veröffentlicht wird nur von `main` bei grüner CI. Danach die veröffentlichten Seiten prüfen, auch die
  Konsole des Browsers.
- Diese Datei im selben Pull Request fortschreiben.
- Vor jedem Pull Request vollständig prüfen, so weit es ohne CI geht (native Tests, betroffene Browser-Tests).
- Kein Test wird abgeschwächt oder übersprungen. Folgt ein Test einer geänderten Anzeige, prüft er weiter dieselbe Sache.
- Ursachen beheben, keine Umwege. Kein Caching: Jeder Lauf übersetzt alles (`kern/tools/run_dir.sh`).
- Im Viewport stehen keine Hinweistexte und keine Knöpfe.
- Box3D (`kern/third_party/box3d`) wird nur über den dokumentierten Patch geändert.
- SpawnCity (`kern/games/spawncity/`): Die Firmware (`firmware/`), der unverändert übernommene Code des Originals
  (`web/audio/`; `PARITY.md` nennt die Teile) und `web/view/original.html` bleiben, wie sie sind. TON, MUSIK und RESET
  bleiben. Die Ente bleibt neutral. Keine Runden, keine XP, kein Teilen, keine Freunde-Lobby, keine Missionen.
- Jedes veröffentlichte Update des Spiels bekommt einen Eintrag oben in
  `kern/games/spawncity/web/view/changelog_menu.mjs` (Berliner Zeit, nur neue Punkte), als kleiner Pull Request.
  Änderungen nur am Editor brauchen keinen.
- Der Server „mag“ (`kern/docs/lehrer-mag.md`): nur über `kern/tools/mag-*.sh`, keine Systeminstallationen, nur eigene
  Branches, kein Push auf `main` von dort, nicht für SpawnCity.
- Sprache: Dokumentation deutsch; Code, Kommentare und Commits englisch; mit Chris deutsch. Keine Aufwandsschätzungen in
  Entwicklertagen.

### Bauen und prüfen

- Native Tests der Engine (ASan, UBSan): `kern/tests/run.sh` – ein Teil des Namens wählt aus:
  `kern/tests/run.sh studio_logic`.
- Die Engine als WebAssembly: `kern/build.sh` (wasi-sdk 25, `WASI_SDK`); der Editor als eine Seite: `tools/build_studio.sh`.
- Ein Spiel nativ aus seinem Projekt: `kern/tools/build_native.sh --project <x.kproject> [--classes] -o <out> <quellen>`.
- Tests im Browser (Playwright): `kern/tests/e2e/blueprint_e2e.mjs` (Blueprint-Editor),
  `kern/games/spawncity/tests/studio_play.mjs` (SpawnCity im Editor), `kern/games/spawncity/tests/run_tests.sh`.
- Tempo: `kern/games/spawncity/tests/tempo/run.sh` (`CHECK=1`: mit den Grenzen; der Interpreter braucht Minuten).
- CI (`.github/workflows/`): „CI“ (`ci.yml`: Tests, Build, Browser-Tests, `deploy` nach `gh-pages`), „SpawnCity“
  (`spawncity.yml`), „Pollen-Referenz“. Ein Lauf dauert 40–60 Minuten; der Bau-Job darf 75 Minuten.

### Wo was steht

- Blueprints: `kern/include/kern/logic/logic.h` (Graph, `Value`, `Instance`, `Runtime`, `NativeBlueprint`),
  `kern/src/logic/logic.cpp` (Interpreter, Schlüssel, `Runtime::add`), `codegen.cpp` (JIT), `notation.cpp` (C++-Text
  schreiben und lesen, der Kleber der Klassen: `native_glue`), `kern/include/kern/logic/blueprint.h` (womit der C++-Text
  kompiliert).
- Editor: `kern/src/studio/` (`logic_edit.cpp`: Blueprint-Editor, `project_play.cpp`: das Spiel im Editor),
  `kern/web/studio/` (`studio.mjs`, `logic.mjs`, `game.mjs` mit den deutschen Texten), `kern/docs/studio.md`.
- Programm und Projekt: `kern/src/game/program.cpp`, `project.cpp`, `kern/docs/project.md`, `kern/docs/app.md`.
- SpawnCity (`kern/games/spawncity/`): `src/` (von Hand), `tools/cpp_to_blueprint.py` im Wurzelordner (macht daraus das
  Projekt), `level/spawncity.kproject`, `BLUEPRINTS.md`, `tests/`.
