# Für AIs, die hier weiterarbeiten

Diese Datei sagt, wo das Projekt steht, woran gerade gearbeitet wird und nach welchen Regeln. Sie wird mit jedem
Teilschritt im selben Pull Request fortgeschrieben: Wer einen Schritt abschließt, trägt ihn unter „Stand“ ein und rückt
„Woran gearbeitet wird“ nach. Was hier steht, ist gemessen oder im Code nachgesehen – Vermutungen gehören nicht hinein.

Zuletzt fortgeschrieben: 2026-12-15 (Teilschritt 1, auf den Stand von `main` gebracht).

## Was Kern ist und was gilt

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

## Stand

Veröffentlicht: der Editor unter https://kernengine.de/editor/?project=spawncity, das Spiel unter
https://kernengine.de/kern/games/spawncity/web/index.html.

- SpawnCity ist ein Beispielprojekt des Editors (File › Example Projects): 35 Programm-Blueprints mit 27.699 Knoten,
  im Content Drawer als Graph und als C++ (`kern/games/spawncity/level/spawncity.kproject`).
- Der Editor trägt die Blueprints seiner Beispielprojekte als C++-Klassen in sich (`tools/build_studio.sh`:
  `kern/build.sh --classes-of`). Unverändert läuft SpawnCity im Editor darum so schnell wie das Spiel: Die Stadt steht
  im Viewport, Play spielt das Spiel.
- Der Editor sagt, in welcher Stufe ein Blueprint läuft: die C++-Ansicht neben dem Namen, das Output Log, sobald
  Blueprints eines Spiels ohne ihre Klasse laufen (`Studio::say_tiers`, `kern/docs/studio.md` „Beispielprojekte“).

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
  Interpreter und JIT. Der Projekt-Build war gegen die Quelle 10–13 % langsamer (g++ -O3 ohne LTO; mit clang nicht
  gemessen). Kein CI-Job misst Tempo.

## Andere Arbeitsstränge auf `main`

Neben dem Blueprint-Strang arbeiten andere Sitzungen an der Ente: Lehrer-Training nach Pollens Rezepten (Laufen,
Aufstehen, das eine Netz „velstand“), der Servo HD-1910 (Messfahrten, Fits), `kern_robotd` auf dem Roboter und der
Server „mag“ (`kern/docs/lehrer-mag.md`). Diese Datei beschreibt den Blueprint-Strang; wer an der Ente arbeitet, folgt
den Pull Requests #115–#143 und den Dokumenten dort. Beide Stränge teilen `main`, die CI und die Regeln unten.

## Woran gearbeitet wird

Ziel: Ein geänderter Blueprint läuft im Editor so schnell wie seine Klasse.

Weg: Kerns eigener Compiler für die C++-Teilmenge. Aus dem Graphen entsteht typisierter Zwischencode, daraus im Browser
WebAssembly. Er dockt an `logic::NativeBlueprint` an (`kern/include/kern/logic/logic.h`: `attach`, `run`, `call`, `get`,
`set`) – dieselbe Schnittstelle, über die die Runtime die C++-Klassen erreicht (`Runtime::add`). Maßstab: zuerst unter
dem 10-Fachen der Klassen, dann unter dem 2-Fachen. Die Stufen müssen weiter bitgenau übereinstimmen; die Fälle dafür
gibt es (`kern/tests/logic_cases.h`, `game_cases.h`, die Tests „compiled as C++ must behave exactly like the interpreter“).

Teilschritte – jeder ein eigener Pull Request, gemergt bei grüner CI, danach veröffentlicht und dort geprüft:

1. **Erledigt:** Der Editor sagt die Stufe ehrlich (C++-Ansicht, Output Log); die falschen Warnungen im Haupt-Blueprint
   sind weg; der Test mit der Wanduhr misst Rechenzeit.
2. **Als Nächstes:** die Messlatte. `kern/games/spawncity/tests/tempo/` misst drei Wege – Quelle, Projekt als Klassen,
   Projekt im Interpreter – und läuft in CI mit einer Grenze, die mit jedem Schritt enger wird. Dazu ein Test im
   Browser: Blueprint ändern → die Stadt steht, Play geht. (`tempo.cpp` liest heute `text(sc_hud(&n), n)`; die
   Reihenfolge der Auswertung ist dort nicht festgelegt und mit g++ falsch – gehört in diesen Schritt.)
3. Typisierter Zwischencode aus dem Graphen, zuerst für die heißen Teile: Variablen, Rechnen, Schleifen, Listen, Structs.
4. WebAssembly aus dem Zwischencode im Browser, angedockt wie oben.
5. „Package Game“ baut kompiliert.

Danach: SpawnCity auf das Projekt als einzige Quelle umstellen (`src/*.cpp` entfällt); das Laden im Editor sichtbar
machen.

## Regeln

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

## Bauen und prüfen

- Native Tests der Engine (ASan, UBSan): `kern/tests/run.sh` – ein Teil des Namens wählt aus:
  `kern/tests/run.sh studio_says`.
- Die Engine als WebAssembly: `kern/build.sh` (wasi-sdk 25, `WASI_SDK`); der Editor als eine Seite: `tools/build_studio.sh`.
- Ein Spiel nativ aus seinem Projekt: `kern/tools/build_native.sh --project <x.kproject> [--classes] -o <out> <quellen>`.
- Tests im Browser (Playwright): `kern/tests/e2e/blueprint_e2e.mjs` (Blueprint-Editor),
  `kern/games/spawncity/tests/studio_play.mjs` (SpawnCity im Editor), `kern/games/spawncity/tests/run_tests.sh`.
- Tempo: `kern/games/spawncity/tests/tempo/run.sh`.
- CI (`.github/workflows/`): „CI“ (`ci.yml`: Tests, Build, Browser-Tests, `deploy` nach `gh-pages`), „SpawnCity“
  (`spawncity.yml`), „Pollen-Referenz“. Ein Lauf dauert 40–60 Minuten; der Bau-Job darf 75 Minuten.

## Wo was steht

- Blueprints: `kern/include/kern/logic/logic.h` (Graph, `Value`, `Instance`, `Runtime`, `NativeBlueprint`),
  `kern/src/logic/logic.cpp` (Interpreter, Schlüssel, `Runtime::add`), `codegen.cpp` (JIT), `notation.cpp` (C++-Text
  schreiben und lesen, der Kleber der Klassen: `native_glue`), `kern/include/kern/logic/blueprint.h` (womit der C++-Text
  kompiliert).
- Editor: `kern/src/studio/` (`logic_edit.cpp`: Blueprint-Editor, `project_play.cpp`: das Spiel im Editor),
  `kern/web/studio/` (`studio.mjs`, `logic.mjs`, `game.mjs` mit den deutschen Texten), `kern/docs/studio.md`.
- Programm und Projekt: `kern/src/game/program.cpp`, `project.cpp`, `kern/docs/project.md`, `kern/docs/app.md`.
- SpawnCity (`kern/games/spawncity/`): `src/` (von Hand), `tools/cpp_to_blueprint.py` im Wurzelordner (macht daraus das
  Projekt), `level/spawncity.kproject`, `BLUEPRINTS.md`, `tests/`.
