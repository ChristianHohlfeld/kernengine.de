# SpawnCity als Editor-Projekt: der Weg

## Das Spiel seit dem 26.11.2026: eine Drohne über der echten Stadt

Entscheidung des Besitzers (26.11., 18:07): der Umfang wird massiv verkleinert, damit die Engine heute
vollständig wird und das Spiel lauffähig bleibt. SpawnCity ist jetzt ein kleines Spiel auf der Engine, gebaut
wie Murmel (`kern/games/murmel`):

- **Die App** `sc::SpawnCity` (`src/spiel.h`, `src/spiel.cpp`) – `kern::run(sc::game(), embedded_project())`
  in `src/main.cpp`. Sie startet das Start-Level des Projekts (`level/spawncity.kproject`,
  `level/spawncity.klevel`) als simulierte Welt ohne Spieler und holt die Drohne aus der Vorlage `Drone`
  (`GameWorld::spawn`). Den festen Schritt der Drohne macht die App selbst: `GameWorld::step_once`, danach
  `Drone::step`, je 1/240 s, so viele, wie die Zeit des Frames erlaubt. Es gibt kein `FixedStep` und keinen
  Getter eines anderen Zustands. Die App der Engine ist das Spiel selbst (`sc::SpawnCity : kern::App`, `src/spiel.h`); früher eine schlanke `SpawnCityApp`, die und gibt Start,
  Frames und Stop an den Zustand `sc::SpawnCity` (`game()`), so wie die Exporte. Die App hat keine
  Shader-Erweiterungen (siehe unten).
- **Die Drohne**: `drone.*` mit der unveränderten Flugregler-Firmware (`firmware/`), Modell `drone_art.*`.
- **Die Stadt**: `city_stream`, `city_jobs`, `terrain`, `tiles`, `mvt`, `wire` (ohne Fassaden- und Wasser-Shader).
  Kacheln, Höhen und Luftbilder holt die Seite.
- **Steuerung, Einstellungen, Ton**: `controls`, `touch_play`, `settings`. Die Regel-Blueprints `Controls`
  und `Settings` stehen im Level. `sound_fx` und Kerns Mixer gelten für `?audio=kern`, sonst spielt die
  Seite den Ton des Originals aus `audio frame`.
- **Kartendaten** (`src/map_feed.cpp`): Kacheln, DEM und Luftbild holt das Spiel selbst über die Engine
  (`engine.fetches()`, `kern/net/fetch.h`) - auf der Seite wie im Editor (Play Project).
- **Exporte** (`src/main.cpp`): `sc_gamepad`, `sc_mouse`, `sc_pointer_lock`, `sc_touch_frame`, `sc_touch`, `sc_touch_view`, `sc_hud`, `sc_command`,
  `sc_audio_init`, `sc_audio_render`.
- **Die Seite** (`web/`): Die 22 Dateien „Unchanged from the original SpawnCity“ (`web/view/`, `web/audio/`)
  und `view/original.html` bleiben unverändert. `host.mjs` lädt Mehrspieler, VR, Leben und das Lücken-HUD
  nicht mehr und blendet die Knöpfe entfernter Bereiche aus (CAR, Spieler-Modus, FIND MATE, Waffen,
  Logbuch). Die Knöpfe TON, MUSIK und RESET bleiben (Einstellungen `audio.on` und `music.on`, Befehl `reset`).
- **Tests**: `tests/test_spiel.cpp` lässt die App auf einer App-Laufzeit mit ihrem Projekt laufen. Sie bekommt
  nur Tasten: scharf schalten, steigen, vorwärts fliegen, drehen, landen. Ein zweiter Lauf muss dieselbe
  Spur fliegen. Dazu kommen die Befehle (TON, MUSIK, Kameras, Pause, Startort, RESET) und die Tests der
  Bibliotheken (`test_drone`, `test_stream`, `test_terrain`, `test_map`, `test_controls`, `test_settings`,
  `test_entry`). `tests/input_check.mjs` prüft die Eingabe im Browser an der Drohne.
- **Determinismus** (Vorgabe des Besitzers): Was die Simulation beeinflusst, hängt nicht von der Wanduhr ab. Die
  Stadt baut Kacheln, Zellen und Straßen in Zeitscheiben (Millisekunden des Frames) – das ist nur Bild und Daten. In
  die Physik schreibt allein `CityStream::collide`, und das ruft die App vor jedem festen Schritt mit dem Ort der
  Drohne: der Boden unter ihr und um sie steht vor dem Schritt (koste es, was es wolle), je Schritt eine weitere
  Bodenkachel, der Gebäudesatz um den Weg voraus wird höchstens alle 60 Schritte (250 ms Spielzeit statt 250 ms Uhr)
  neu gewählt und mit 16 Gebäuden je Schritt gebaut; beim Start (`place`) alles auf einmal. Eine Bodenkachel mit
  gleichen Höhen wird nicht neu geschrieben. Vorher (bis `fee55914`) baute `update` die Kollision nach der Uhr: die
  Folge der Körper in Box3D (und damit die Kontakte) hing von der Last der Maschine ab, ein zweiter Flug wich um
  ~1e-5 m ab. `test_spiel` fliegt jetzt ohne Warten auf die Uhr zweimal bitgleich, auch unter Last.
- **Level per Skript**: `tools/small_level.py` (hat aus dem Level des großen Spiels das kleine gemacht;
  ein zweiter Lauf ändert nichts), `tools/level_templates.sh` (nur noch die Drohne).

### Herausgenommen am 26.11. – kommt als Baustein der Engine zurück

Nichts davon ist verloren: der letzte Stand mit allem ist **`d90426f3`** (Zweig `work-spiel`, Basis
`work-projekt` 0a8f32cb). Herausgenommen in `1845b07c` (Quelle), `2d019e78` (Level/Projekt), `64de83ea` (Tests)
und dem Commit der Seite. Diese Teile kommen als mitgelieferte Bausteine der Engine zurück (Soldat, Waffen,
Fahrzeuge …; Entwurf: Zweig `koordination`, `koordination/bausteine_entwurf.md`):

| Bereich | Dateien (`src/`, je `.cpp`/`.h`) | Tests, Seite, Level |
|---|---|---|
| Spielablauf des großen Spiels | `game` (Zustand `Game`, >800 Funktionen), `game_ui`, `game_look`, `game_world`, `game_controls`, `game_audio_web`, `game_details`, `game_lamps`, `rules.h` | `test_look`, `test_start`, `test_rules`, `test_main`-Fälle Wanted/CombatDetail/Guided/… |
| Mehrspieler, Netz, Lobby | `net_session`, `mp_rules`, `mp_art`, `town_sync`, `game_net`, `game_worldsync`, `game_townsync`, `game_destruction_sync`, `game_projsync`, `game_toss`, `game_swarm`, `game_seats`, `nostr`; Programm-Blueprint `qr_code` | `test_mp`, `test_nostr`; `web/mp_host.mjs`; Exporte `sc_net_push`, `sc_net_take`, `sc_voice_push` |
| Zu Fuß, Soldat, Waffen, Militär, Lenkwaffen, Ausrüstung, Jetpack | `weapons.h`, `game_weapons`, `game_foot_rounds`, `game_equipment`, `equipment`, `game_guided`, `guided`, `game_military`, `game_events`, `combat_rules`, `combat_detail`, `combat_art`, `game_combat.h`; Programm-Blueprint `combat_audio` | `test_combat`, `test_details`, `test_equipment`; Spieler und Kopf im Level; Regeln Military, Zombies, Sandbox, Fun, Race, Guided, CombatDetail, Jetpack |
| Fahrzeuge, Verkehr, Passanten, Leben, Ragdoll, Zerstörung, Fahndung | `car`, `vehicle_art`, `game_traffic`, `game_traffic_far`, `game_vehicle_damage`, `world_traffic`, `road_graph`, `people`, `people_art`, `life`, `life_art`, `game_life`, `ragdoll`, `interiors`, `destruction`, `game_barricades`, `world_marks`, `world_art`, `lamps`, `wanted`, `game_town`, `game_gaps`, `gaps_rules`, `spawn_guard`; Programm-Blueprint `person_hit` | `test_car`, `test_traffic`, `test_town`, `test_life`, `test_destruction`, `test_gaps`; `web/life.mjs`, `web/gaps_hud.mjs`; Vorlagen Car, Bus; Regeln Wanted, Traffic, Lamps, Sirens, SpawnGuard |
| Jet, Fallschirm | `jet`, `jet_seats` | `test_jet`; Vorlagen Jet, Parachute; Regel JetSeats |
| VR | `game_vr` | VR-Teil von `web/host.mjs`; Export `sc_vr_hand` |
| GPS live, Leistung | `gps_live`, `look`, `perf` | `test_start`, `test_look` |
| **Shader-Erweiterungen der Stadt: Fassaden (Fensterbänder, Nacht), Wasser** | `facades`, `water_look` | `tests/lowered` und `tests/converted` von beiden |

**Fassaden und Wasser kommen zurück, sobald der Konverter sie trägt.** Eine App gibt ihre Erweiterungen als
Zeiger auf Objekte der Engine (`App::extensions`). Die Probe 45867935971 zeigt, dass das heute nicht geschrieben
wird, aus zwei Gründen. Ein Zeiger ist kein Wert der Sprache („a pointer“). Und ein Zustand mit Basisklasse
als Feld der App ist kein Zustand („no object of it with static storage“). Den Getter eines anderen Zustands
im Test gibt es auch noch nicht (Punkt 3f, work-konverter). Bis dahin zeichnet die Stadt Wände und Wasser mit
dem Standard-Shader der Engine. Die Ströme der Erweiterungen (`city_stream`: Strom 0, `terrain`: Strom 1)
schreiben die Bibliotheken weiter; der Renderer übergeht sie ohne Erweiterung.

Die Tests der entfernten Bereiche gingen mit ihnen, ebenso ihre Differenztests (`tests/lowered`) und
Vergleichstests (`tests/converted`). Es wurde kein Test abgeschwächt.

**Browser-Tests, Workflows auf Abruf und Messung - umgestellt auf das kleine Spiel.** Was einen entfernten
Bereich prüfte, ging mit ihm und kommt mit ihm zurück:

| Test | jetzt (die Drohne) | herausgenommen, kommt mit dem Bereich zurück |
|---|---|---|
| `tests/smoke.mjs` (Workflow `spawncity.yml`) | Desktop mit Kacheln und Höhen, Telefon offline: Stadt mit Kollision, ARM, Steigen, Vorwärtsflug, drei Kameras, TON / MUSIK / RESET, keine Seitenfehler | die Liste der laufenden Blueprints (`blueprints`: ein Befehl des großen Spiels; die Logik der Welt ist ein Zeiger, den der Konverter nicht schreibt), zu Fuß (Gehen, Waffen, Q/4/Esc, Hilfezeile), Boden-/Wasserprüfung über `ground`, Auto, Schwimmen, Jet und Schleudersitz, Fallschirm, Mehrspieler mit zwei Tabs |
| `tests/compare.mjs`, `touch_compare.mjs` (Workflow `spawncity-compare.yml`) | Titel, Start, Kameras der Drohne, ARM, STOP, RESET, Menüs - Original und Kern nebeneinander | Schritte zu Fuß, Auto, Jet, große Karte |
| `tests/touch_check.mjs`, `profile.mjs` (Workflow `spawncity-profile.yml`) | Daumenknöpfe der Drohne, ARM- und Kamera-Tipp, TON / MUSIK / RESET; Profil der Drohne und ihrer Kameras | WAFFE- und DROHNE-Tipp, Sniper-Visier; Profile zu Fuß, Auto, Jet |
| `tests/view_check.mjs` (Workflow `spawncity-view.yml`) | Ansicht des Originals: Titel, START, die Drohne nach dem Start, ihre Kameras | Modi zu Fuß und Auto, Minikarte |
| `tests/shotfx_original.mjs`, Workflow `spawncity-shotfx.yml` | - (ganz heraus: Schusseffekte des Originals, die Vorlage der Waffen) | kommt mit den Waffen zurück |
| `tests/bench` (`tools/blueprint_bench.sh`) | `common`, `tiles`, `mvt`, `wire`, `settings` | Fälle von `qr_code`, `nostr`, `lamps`, `perf`, `person_hit`, `combat_audio` (und `jet_seats` in der Liste) |
| `kern/tests/e2e/blueprint_e2e.mjs` mit dem Level | prüft eine Regel, die das Spiel ausführt (ein Blueprint außerhalb „Source“), ohne Spielnamen | die feste Regel `Wanted` |

Die Seite bekommt das HUD weiter als JSON (`sc_hud`), den Ton über die eigenen Exporte (`sc_audio_*`).
Eingabe-Aktionen, Widgets und Mixer der Engine kommen erst, wenn die Seite des Originals das zulässt.
Die Daumenknöpfe der Drohne (`touch_play.cpp`): Höhen-Pad, ARM, STOP und die Kamera (`cam`, mit ihrem Namen
FPV / FOLLOW / THIRD, über dem rechten Stick; auf der Seite des Originals ist es `#soloCamera`) - ⇄ FPS, STRIKE
und die Waffe gingen mit ihren Bereichen (`test_controls` controls_touch_drone).

---


Ziel: SpawnCity ist ein Projekt des Kern-Editors – ein Level, Blueprints und Daten – und wird vom
Editor geladen und exportiert. Es enthält kein eigenes C++ mehr.

Der Weg dahin ist die Sprache selbst: Ein Blueprint und sein C++ sind dasselbe in zwei
Schreibweisen (`kern/docs/blueprint_cpp.md`); die Schreibweise ist ein Teil von C++. Was heute in
`src/` steht, ist gewöhnliches C++ und benutzt mehr von der Sprache als diesen Teil. Es wird in
die Schreibweise umgeschrieben – Datei für Datei, Funktion für Funktion, von einem Konverter
(`tools/cpp_to_blueprint.py`) – und ist danach ein Blueprint des Levels. Nichts von SpawnCity
wandert in die Engine. Die Engine und die Sprache bekommen nur, was allgemein ist: Fähigkeiten
der Sprache (Werte, Knoten), die dem Konverter noch fehlen, um eine Stelle zu schreiben.

spawncity.de bleibt bei jedem Schritt das exakte Drop-in: Jede Stufe ist für sich lauffähig,
getestet und live.

## Wo SpawnCity heute steht

- Es läuft schon auf der Welt der Engine (`kern::game::GameWorld`): Spieler (Kerns Soldat),
  Drohne, Jet, Fallschirm und Autos sind Actors eines Levels, das `build_level()` im Code baut.
- Dieses Level hat schon einen Level-Blueprint; er ruft in jedem Physikschritt einen Knoten des
  Spiels (die Kraftmodelle der Fahrzeuge).
- Das Level beginnt als Datei (`level/spawncity.klevel`): die Welt-Einstellungen und die Regeln,
  die schon Blueprints sind. `SpawnCity.command("blueprints")` in der Browser-Konsole zeigt, welche laufen und wie
  (Interpreter, kompiliertes WebAssembly).
- Alles andere ist C++ des Spiels: zu Beginn 31.549 Zeilen in 75 Dateien (ohne Header), dazu die
  Seite (`web/`).

## Inventar: was wohin geht

| Teil | Dateien | Zeilen |
|---|---|---:|
| Reine Regeln (Formeln und Tabellen des Originals) | `wanted`, `combat_rules`, `combat_detail`, `mp_rules`, `gaps_rules`, `guided`, `spawn_guard`, `jet_seats`, `lamps`, `world_traffic`, `controls`, `settings`, `equipment` | 2.643 |
| Spielablauf (was wann passiert) | `game`, `game_town`, `game_events`, `game_military`, `game_gaps`, `game_weapons`, `game_foot_rounds`, `game_equipment`, `game_details`, `game_guided`, `game_barricades`, `game_seats`, `game_traffic`, `game_traffic_far`, `game_vehicle_damage`, `game_lamps`, `game_life`, `game_world`, `game_ui`, `game_controls` | 11.159 |
| Welt | `city_stream`, `tiles`, `mvt`, `terrain`, `interiors`, `destruction`, `world_marks`, `road_graph`, `city_jobs`, `facades`, `water_look` | 5.351 |
| Fahrzeuge | `car`, `drone`, `jet` | 1.138 |
| Leben | `life`, `people`, `ragdoll` | 2.548 |
| Mehrspieler | `net_session`, `game_net`, `game_worldsync`, `game_destruction_sync`, `game_projsync`, `game_toss`, `game_swarm` | 3.713 |
| Eingabe, Bild, Ton | `touch_play`, `look`, `game_look`, `perf`, `game_vr`, `sound_fx`, `combat_audio`, `game_audio_web` | 2.972 |
| Modelle | `combat_art`, `life_art`, `people_art`, `vehicle_art`, `mp_art`, `world_art` | 1.234 |
| Hilfen | `nostr`, `qr_code`, `gps_live` | 631 |
| Einstieg | `main` | 160 |

Alles davon wird Blueprint des Projekts; `main` entfällt (der Host des Editors lädt das Projekt).

Die Seite (`web/`: Ansicht des Originals, Menüs, Ton des Originals) wird das Seitenmodul des
Projekts: Der Export des Editors nimmt es mit.

## Stufen

Jede Stufe endet live. „Fertig“ heißt: die Tests der Stufe sind grün, die drei Ausführungsarten
der Blueprints (Interpreter, JIT, die eigene C++-Klasse) liefern dasselbe, und der Eingabe- und der
Editor-Test der CI laufen durch.

### 0 – Fundament
- [x] **Blueprint-Funktionen:** Funktionen mit typisierten Eingängen und Rückgabewerten
  (Function Entry, Return, Call, pure Aufrufe), in allen drei Ausführungsarten, im Editor
  anlegbar; aus C++ aufrufbar (`logic::Instance::call`).
- [x] **Das Level als Datei:** `level/spawncity.klevel` ist das Projekt. `Game::start` startet es mit
  `GameWorld::start_level` (Welt-Einstellungen mit 240 Hz, einem Unterschritt, Schatten 110 m; Regel-Actors, der Spieler
  mit Kopf, die Fahrzeuge als Vorlagen); was das Gerät entscheidet, ist das Profil `mobile` des Projekts (Schatten 70 m,
  `profile=mobile`, `tools/level_world.py`). Kein Code baut oder ändert mehr ein Level. Die Fahrzeuge (Drone, Jet, Car, Bus,
  Parachute) sind Vorlagen (`kern/docs/runtime_actors.md`); `Game::start` setzt sie mit `GameWorld::spawn`
  (42 Autos und 8 Busse, am Telefon 28 und 5, 3 Polizeiwagen aus „Car“). Geschrieben hat sie
  `tools/level_templates.sh` aus den Starrkörpern der Fahrzeuge (`rigid_spec`); der Test
  `entry_vehicle_templates_are_the_rigid_specs` hält beide gleich.
  Die Datei öffnet sich im Editor; die CI prüft das (`kern/tests/e2e/blueprint_e2e.mjs`).
- [x] **Erstes Regelwerk als Blueprint:** die Fahndung (`wanted`) – Actor „Wanted“ im Level mit
  19 Funktionen und den Variablen Heat / HiddenMs. Die Formeln sind aus dem C++ gelöscht;
  `wanted.h` ist nur noch die Art, wie der übrige Code den Blueprint aufruft. Die Unit-Tests
  prüfen den Blueprint gegen die Tabelle des Originals (`tests/test_rules.cpp`).

So entsteht ein Regelwerk: ein leerer Actor im Ordner *Rules* des Levels, sein Blueprint mit einer
Funktion je Regel (meist Entry → Formel → Return), der Zustand als Variablen. Der C++-Code, der
die Regel noch braucht, ruft die Funktion über ihren Namen (`Instance::call_number`); verschwindet
auch dieser Code in einen Blueprint, entfällt der Aufruf.

### 1 – Blueprint ⇄ C++, exakt und umkehrbar

Vor allen weiteren Regeln. Ein Blueprint und sein C++ sind dasselbe in zwei Schreibweisen
(`kern/docs/blueprint_cpp.md`): gespeichert wird der Blueprint, das C++ ist die zweite, ebenfalls
änderbare Ansicht – eine Quelle, kein Auseinanderlaufen.

- [x] **Die Schreibweise, hin:** Ein Blueprint ist eine C++-Klasse (`logic::to_cpp`). Variablen
  sind Member, Funktionen sind Funktionen, Events sind Methoden, Branch ist `if`, Schleifen sind
  Schleifen, eine Formel ist der Ausdruck selbst, jeder Knoten ist ein Aufruf seiner Funktion. Im
  Text steht kein Rückruf in eine Knoten-Registry.
- [x] **Der Rückweg:** Dieses C++ wird wieder zum selben Blueprint eingelesen (`logic::from_cpp`),
  auch von Hand geschriebenes (frühes `return`, `else if`, Anweisungen nach einem `if`). Was nicht
  zur Schreibweise gehört, wird mit Zeile, Spalte und Grund abgelehnt.
- [x] **Der Beweis für die Schreibweise:** Für jeden Knotentyp der Bibliothek und jeden
  Test-Graphen ergibt Blueprint → C++ → Blueprint denselben Blueprint, der Text ist ein Fixpunkt,
  und der zurückgelesene Blueprint läuft genau gleich (`kern/tests/run.sh logic_notation`; für
  „Wanted“: `rules_wanted_blueprint_is_its_cpp`).
- [x] **Die Regeln dazu:** Namen sind C++-Namen, ein Exec-Ausgang hat einen Draht, Return liegt
  auf einem Weg seiner Funktion, ein Zufallswert hat einen Leser; kein Weg führt ohne Warten in
  sich selbst zurück, keine Funktion ruft sich selbst auf, eine Funktion, die als Wert gelesen
  wird, rechnet nur, Add to Variable zählt im Typ der Variablen. `check()` meldet Verstöße, der
  Editor nimmt solche Namen nicht an.
- [x] **Die C++-Ansicht im Editor:** **C++** in der Toolbar des Blueprint-Editors zeigt den Text
  des Blueprints; ändern und **Apply** (ein Undo-Schritt) macht ihn zum Blueprint. Bestehende
  Knoten behalten Id, Platz und Kommentar, neue stehen neben ihrem Vorgänger; Fehler nennen Zeile
  und Grund (`logic::apply_cpp`, Befehle `logicCpp` / `logicCppApply`).
- [ ] Die Ansicht komfortabler: Syntaxfarben, Vervollständigung der Knotennamen, neue Knoten
  ohne Überlappung einsortieren.
- [x] **Native Ausführung, Teil 1 – Blueprints aus Funktionen:** Der Text kompiliert gegen
  `kern/logic/blueprint.h`, so wie er dasteht. Was ein Knoten rechnet, steht einmal, als
  typisierte Funktion in `kern/logic/nodes.h`; der Interpreter ruft dieselbe Funktion auf wie der
  Text. Es läuft: Variablen, Funktionen, Formeln, alle Wert-Knoten, Branch, Sequence, For, While,
  Do Once, Do N, Gate, Flip Flop, die Switches – also „Wanted“ ganz. `logic::native_ready` sagt
  für jeden Blueprint, ob sein Text so läuft, und sonst, welcher Knoten fehlt. Beweis:
  `blueprint_native_test` (in `kern/tests/run.sh`) kompiliert die Texte von fünf Blueprints und
  vergleicht über 2000 Aufrufe Zeichen für Zeichen mit dem Interpreter; `wanted_native_test` (in
  SpawnCitys Tests) dasselbe für „Wanted“.
- [x] **Das Spiel führt den Text aus:** Der Build schreibt die Blueprints des Levels als
  C++-Klassen in `src/level_blueprints.cpp` (`tools/blueprint_cpp.sh`: der Text jedes Blueprints,
  der so laufen kann, und der Kleber `logic::native_glue`). `logic::Runtime` führt einen Graphen,
  dessen Klasse im Programm steckt, als diese Klasse aus (Stufe „native C++“); die Engine
  erreicht Funktionen und Variablen beim Namen nur an dieser Grenze. Die Klasse läuft nur für
  genau den Graphen, aus dem sie geschrieben wurde (Hash) – ein geändertes Level fällt auf den
  Interpreter zurück, bis neu gebaut ist. „Wanted“ läuft so im ausgelieferten SpawnCity; die
  Regel-Tests laufen auf der Klasse und vergleichen sie mit dem Interpreter.
- [x] **Events als Methoden der Klasse:** Begin Play, Tick und Custom Event sind Handler
  `on<id>`, die die Laufzeit über den Kleber aufruft – wer welches Event bekommt, entscheidet
  `Runtime::fire` für alle Stufen gleich. Dazu Call Event, Print und Game Time. Ein Handler, der
  sein eigenes Event auslöst, hat je Lauf seine eigenen Werte (im Interpreter wie im Text). Sieben
  der Tier-Fälle laufen so als Klassen und liefern dasselbe wie Interpreter und JIT.
- [x] **Warten und State Machines in der Klasse:** Delay, Retriggerable Delay und Tween sind
  Funktionen von `blueprint.h`, was folgt, ein Lambda; die Wartezeiten führt die Laufzeit für alle
  Stufen an einer Stelle. Every N Seconds und die State Machines (Timer, Bedingungen, Events)
  bleiben ebenfalls bei der Laufzeit – ein Code für jede Stufe –, die Klasse hat die Handler und
  `state_set` / `state_get` / `state_is`.
- [x] **Der Schleifenwächter, für jede Stufe derselbe:** Gezählt werden Schleifendurchläufe je
  Schritt, an einer Stelle (`Runtime::pass`); über der Grenze enden die Schleifen der Kette, der
  Rest läuft zu Ende, dann ist der Blueprint gestoppt. Interpreter, JIT und Klasse hören beim
  selben Durchlauf auf.
- [x] **Random, und Eingänge genau einmal:** Jeder Random-Knoten hat seine eigene Folge (vom
  Seed des Blueprints und seiner Id; `logic::random`), also ist gleich, in welcher Reihenfolge C++
  Argumente auswertet. Jeder Eingang eines Knotens wird genau einmal gelesen (Select liest beide
  Seiten, Tween die Dauer auch bei Stop); der JIT überlässt Knoten, die Zufall lesen, ihrer
  Knotenfunktion. Damit läuft die ganze Kernbibliothek als Klasse; alle 15 Tier-Fälle stimmen in
  jeder Stufe überein.
- [x] **Die Gameplay-Knoten als Funktionen:** Was ein Gameplay-Knoten tut, ist eine typisierte
  Funktion (`kern::game::nodes`, `kern/game/blueprint_nodes.h`) – Actors, Physik, Kampf, Effekte,
  die Events des Spiels, For Each Actor with Tag, die Roboter. Der Knoten der Bibliothek und die
  Klasse rufen dieselbe auf; jeder Eingang wird genau einmal gelesen. Wie ein Knoten aussieht
  (Name, Pins), steht getrennt davon (`logic_node_shapes.cpp`), deshalb kennt
  `tools/blueprint_cpp` die Knoten, ohne die Engine zu bauen. Damit ist **jeder Knoten der
  Bibliothek** eine Funktion: Jeder Blueprint, der fehlerfrei kompiliert, läuft als seine Klasse.
  Beweis: `game_native_test` (in `kern/tests/run.sh`) – zwei Levels, acht Blueprints mit jedem
  Gameplay-Knoten, vom Werkzeug des Spiel-Builds als Klassen geschrieben, im Interpreter und als
  Klassen gespielt und Zeile für Zeile verglichen.
- [x] **Der bisherige Export ist entfernt:** Die Schleife über Knotennummern (`generate_cpp`,
  die Stufe „native C++ (node loop)“) gibt es nicht mehr. Ein Blueprint hat genau ein C++ – seine
  Klasse; Download im Editor gibt sie, und ein Blueprint, der nicht kompiliert, hat keins.
- [x] **Funktionen, Events und Tiefe in jeder Stufe gleich:** Eine Funktion, die über ein Event
  wieder aufgerufen wird, während sie läuft, ist ein Aufruf wie jeder andere (der Interpreter
  übersprang den inneren Aufruf); jeder Aufruf hat seine Parameter, auch für den, der sie von
  außen liest. Wie tief Events ineinander liegen dürfen (64), zählt Funktionsaufrufe nicht mehr
  mit; Werte lesen einander ohne Grenze (der Interpreter hörte nach 48 auf). Tier-Fall
  `function_reentry`.
- [x] **Ganze Zahlen in jeder Stufe gleich:** `Int` ist eine ganze Zahl, wie ein Blueprint sie
  hält (`logic::normal`, in der Klasse der Typ `kern::logic::Whole`): bis 2^53 exakt, darüber
  die nächste Zahl eines `double`, nie über die Enden von 64 Bit. `Count += 1` addiert als Zahl
  und ist für jeden Wert definiert (vorher lief die Klasse dort in undefinierte
  `i64`-Arithmetik, der JIT ließ „keine Zahl“ und unendlich stehen, der Interpreter rundete nur
  in Variablen). Tier-Fall `whole_numbers`.
- [x] **Der JIT geht so tief wie die anderen Stufen:** Sein Stapel für offene Sequences und
  Schleifen ist so groß, wie der Graph ihn je brauchen kann (je laufender Kette lässt ein Knoten
  höchstens einmal etwas offen, und Ketten liegen höchstens 64 Events tief). Vorher stoppte er
  bei 512 offenen Schritten, wo Interpreter und Klasse weiterliefen. Ein Graph, der mehr als
  32 768 bräuchte, bleibt im Interpreter.
- [x] **Nativer Export:** `tools/export_game.sh level.klevel spiel.html` schreibt ein Level als
  eigenständiges Spiel mit diesen Klassen, voll optimiert (dieselbe Seite wie „Package Game“ im
  Editor, das Engine-Modul für das Level gebaut). Der Editor selbst läuft im Browser und kann
  kein C++ kompilieren – der Export ist deshalb ein Werkzeug des Repositorys. Browser-Test
  `export_e2e.mjs`: Die Blueprints des exportierten Spiels laufen als Klassen.
- [ ] Der JIT erzeugt Formeln und Funktionsaufrufe ebenfalls direkt (heute Rückruf).

### 2 – Die Sprache vervollständigen
- [x] Formel-Knoten (Formula): eine Formel als ein Knoten statt als Knotenkette.
- [x] **Listen (Arrays) und „For Each“:** Ein Pin oder eine Variable hält eine Liste von Werten
  eines Typs (`List<Float>`, `List<Text>`, `List<Actor>` …). Wert-Knoten lesen eine Liste (Make
  List, Length, Get Item, Contains, Find Item), Schritte ändern eine Listen-Variable (Add, Insert,
  Set Item, Remove Index, Remove Item, Clear), **For Each** geht durch eine Liste, wie sie beim
  Start der Schleife war; „All Actors with Tag“ gibt eine Actor-Liste. In C++:
  `list_add(Scores, x);`, `for (auto it9 = flow_for_each<Float>(n9, Scores); it9.next();)`.
  Eine Bedeutung je Knoten (`logic::list`), kein Index führt ins Leere, in Interpreter, JIT und
  Klasse dasselbe (Tier-Fall `lists`, Klassen-Fall `Lists`, jeder Knoten in jeder Einstellung).
  Im Editor: Listen-Pins, Listentypen für Variablen und Funktions-Pins, ein Eintrags-Editor;
  generische Knoten nehmen den Typ des ersten Drahts an.
- [x] Strukturen (benannte Felder) als Pin-Typ: `KERN_STRUCT(Weapon) { Text Name = ""; Float Damage = 10.0; };`, Variablen, Listen und Funktions-Pins des Typs, Felder aus Wert-Typen, Aufzählungen, Strukturen und Listen, Make (`struct_make<Weapon>(...)`), Break (`struct_break<Weapon>(w).Damage`) und Set Field (`Held.Damage = x;`); im Editor mit Feld-Editor in Details.
- [x] Datentabellen: Eine Tabelle ist eine Variable, die eine Liste einer Struktur ist – eine Zeile je Eintrag, eine Spalte je Feld; der Editor zeigt und bearbeitet sie als Tabelle. **Find Row** holt die Zeile, deren Feld ein Wert ist (`list_find_row<&Item::Key>(Shop, key)` gibt `.found`, `.row`, `.index`). Kein eigener Begriff neben Listen und Strukturen; die Daten stehen im Blueprint des Levels und werden mit ihm kompiliert.
- [x] Aufzählungen (Enum) als Pin-Typ mit Auswahl: `KERN_ENUM(Mode, Closed, Open)`, Variablen, Listen und Funktions-Pins des Typs, „Switch on Enum“ (`case Mode::Open:`), Namen und Plätze der Werte als Knoten.
- [x] Lokale Variablen in Funktionen: je Funktion eigene Variablen, die bei jedem Aufruf mit ihrem Default beginnen – in C++ die lokalen Variablen am Anfang des Rumpfs (`Float Total = 0.0;`), gelesen und gesetzt mit denselben Knoten wie jede Variable. Nur auf einem Weg der eigenen Funktion (wie Return).
- **Entschieden: Eine Funktion ruft sich nicht selbst auf** – weder direkt noch über andere; Wiederholen ist Sache der Schleifen. Das bleibt eine Regel der Sprache, kein offener Punkt: Was ein Knoten sich merkt (Schleifenstand, Do Once, Wartezeit), gehört dem Knoten des Blueprints, nicht einem Aufruf – deshalb ist ein Blueprint in Graph, JIT und Klasse dasselbe und im Editor Schritt für Schritt zu verfolgen. Keiner der 17 Regel-Blueprints von SpawnCity hat es gebraucht (die Umkehrung einer Kurve und die Farbvergabe sind Schleifen).
- [x] Blueprint-Bibliotheken: Funktionen eines Actors von anderen Blueprints aus aufrufen. Ein Blueprint sagt, wie die Funktion aussieht (`KERN_EXTERN StarsResult Stars(Actor who = Actor{});` – kein Rumpf), und ruft sie mit **Call on Actor** auf dem Blueprint eines Actors auf, ohne Target auf dem des Levels: `func_call_on<"Stars">(target, kern::out(n7.stars), who);`. Das Level-Blueprint ist damit die Bibliothek für alle. Hat das Ziel die Funktion nicht, gelten die erklärten Defaults; Aufrufe liegen höchstens 64 tief. In Interpreter, JIT und Klasse dasselbe (Tier-Fall `call_on`).
- [x] Typen des Projekts: Aufzählungen und Strukturen, die mehrere Blueprints eines Levels haben – in jedem gleich. Ein Blueprint holt sich den Typ eines anderen („+ An enum / A struct of another Blueprint…“; wer eine Funktion eines anderen erklärt, bekommt die Typen ihrer Pins von selbst), oder ein eigener Typ wird in Details zum Typ des Projekts. Eine Änderung daran geschieht in allen Blueprints, die ihn haben, als ein Schritt, und wird als Ganzes abgelehnt, wenn einer nicht folgen kann. Jeder Blueprint trägt die Erklärung selbst (`project`, im C++ `KERN_PROJECT_ENUM` / `KERN_PROJECT_STRUCT`): Er bleibt für sich lesbar und ausführbar, die drei Ausführungsarten sehen einen gewöhnlichen Typ. Editor-Test `studio_logic_project_types`, Browser-Test Abschnitt 1i.

### 3 – Die reinen Regeln als Blueprints
In dieser Reihenfolge (klein nach groß; jede Datei verschwindet, ihre Tests bleiben):
`combat_detail`, `spawn_guard`, `guided`, `jet_seats`, `lamps`, `gaps_rules`, `controls`,
`settings` (Datentabelle), `world_traffic`, `equipment`, `combat_rules`, `mp_rules`.

- [x] **`combat_detail`** – Actor „CombatDetail“ im Level: die Aufzählungen Critical und Round,
  die Tabellen Profiles und Rounds (Listen der Strukturen CriticalProfile und RoundSpec) und
  sieben Funktionen (IsCritical, DetonationAt, Accelerate, ClockUpdate, MomentumNs,
  BulletImpulse …). (Die Abstimmung über eine Spielregel stand zuerst auch hier; sie ist jetzt
  allein in „Multiplayer“.) `combat_detail.cpp` rechnet
  nichts mehr: Es ruft den Blueprint auf, wie `wanted.cpp`. Die Tests sind dieselben; dazu läuft
  der Blueprint als seine Klasse gegen den Interpreter (1007 Aufrufe, Wert für Wert gleich).
  **Gemessen** (Test `details_blueprint`, Build mit Speicherprüfung): ein Aufruf von ClockUpdate
  aus C++ kostet als Klasse rund 4 µs, im Interpreter rund 80 µs – das Spiel läuft mit der Klasse.
- [x] **`guided`** – Actor „Guided“: die Lenkrakete. Sechzehn Zahlen als Variablen (Speed, TurnG,
  Cooldown, PickPx, Range …), die Struktur Missile, die Aufzählung Result und die Funktionen
  UpdateDodge, PickScore, Launch, Track und Step (der Flug: von der Schiene fallen, steigen, flach
  fliegen, stürzen, zünden). `guided.cpp` ruft nur noch auf; die Flugtests sind dieselben und
  laufen gegen den Blueprint. Klasse gegen Interpreter: mit CombatDetail und Wanted 1306 Aufrufe.
- [x] **`spawn_guard`** – Actor „SpawnGuard“: die Strukturen Viewer und Footprint, die Abstände
  und Winkel als Variablen, die Funktionen ConeHalfAngle, SeenBy, CanSpawn, FootprintsOverlap. Ob
  ein Gebäude den Punkt verdeckt, fragt der Blueprint die Welt selbst: **Line Trace by Channels**
  gegen den Kanal „World“ – kein Rückruf ins C++ mehr. Dafür hat die Engine Box3Ds Abfragefilter
  bekommen (Kategorie und Maske, `physics::QueryFilter`) und das Level benannte Kollisionskanäle
  (SpawnCity: World, Vehicle, Drone, Query). Die Tests laufen in einer GameWorld mit einem
  Gebäude; ein „Fahrzeug“ im Weg verdeckt nichts.
- [x] **`jet_seats`** – Actor „JetSeats“: die Aufzählungen Seat und Result, die Struktur Row und
  die Funktionen Claim, Release, Drop, Valid, Get und SeatOf. Jede nimmt die Tabelle (eine Liste
  von Row) und gibt sie so zurück, wie sie danach ist – die Tabelle selbst hält weiter die
  Session (jede ihre eigene), entschieden wird im Blueprint.
- Der Aufruf aus C++ steht einmal in `blueprint_call.h` (`rules::Blueprint`).
- [x] **`lamps`** (die Regeln je Lampe) – Actor „Lamps“: sechs Zahlen als Variablen
  (HeadHitRadius, PoleRadius, ToppleSpeed, BlastMin, BlastDefault, BlastToppleShare) und die
  Funktionen Flat, Worse, ShotAt, BlastReach, BlastFate und CarFate – wann ein Schuss den Kopf
  trifft, was eine Explosion und ein Auto mit dem Mast machen, welcher Zustand der schlimmere ist.
  Das Feld selbst – tausende Lampen im Raster, 64-Bit-Zellschlüssel – bleibt in `lamps.cpp` und
  fragt je Lampe den Blueprint; es ist ein System und gehört zu Stufe 4 (ein Blueprint-Int ist nur
  bis 2^53 exakt).
- [x] **`gaps_rules`, Teil Sirenen** – Actor „Sirens“: Tonhöhen, Pegel und Hörweite als Variablen,
  die Aufzählung Organic und die Funktionen HornHz, WhoopHz, SirenGain, SirenCutoff, VoiceUpdate
  (Doppler aus der Abstandsänderung), PostArrivalGraceMs und OrganicRate. Offen aus `gaps_rules`:
  Rauchfeld, VisualPose und die Hashes – das sind Systeme (Stufe 4).
- [x] **`controls`** – Actor „Controls“: die Eingabe-Mathematik. Totzonen, Kurven und Zeiten als
  Variablen (die Blickkurve als drei Listen ihrer Stützpunkte, die Tastenhilfe als Tabelle Hints),
  die Strukturen Look und Cook, die Aufzählung DeviceEvent und vierzig Funktionen: WalkPadAxis,
  ShapeFpsStick, FpsDynamicCurve, LookAxisStep, FpsAimAssist, GamepadAxis, GameStickLeft / Right
  (mit der Umkehrung der Kurve des Flugreglers in 30 Halbierungen), RateStickStep, LookAdd /
  LookStep, ViewButtonStep, VoiceChordStep, ReleaseLatchStep, GrenadePull / Step / Release,
  DeviceInput, HintLine … `controls.cpp` hält nur noch, was ein Modus zwischen zwei Bildern
  behält, und ruft auf.
- [x] **`settings`** – Actor „Settings“: die Tabelle aller 60 Einstellungen als Datentabelle
  (Variable Options, eine Liste der Struktur Option: Key, Section, Label, Help, Min, Max, Step,
  Default, Toggle, Live – im Editor als Tabelle zu bearbeiten) und die Funktionen Snap (ein Wert,
  wie die Einstellung ihn nimmt), Word (true / on, false / off) und InSection. `settings.cpp` hat
  keine Tabelle mehr: Es liest sie beim Start aus dem Blueprint, hält die Werte des Spielers und
  schreibt das JSON für die Seite. Die Stick-Kurve `fineness_axis` gab es doppelt – sie ist
  PhoneAxis in „Controls“.
- [x] **`equipment`, Teil Jetpack** – Actor „Jetpack“: Schub, Treibstoff und Zeiten als
  Variablen, die Struktur Pack, die Funktionen Ignite und Update (Schubstoß, Halten, Steiggrenze,
  das Abfangen vor einer harten Landung, Nachfüllen). Offen aus `equipment`: Flugbuch und
  Musik-Synthesizer – Aufzeichnung und Klangerzeugung, also Systeme (Stufe 4).
- [x] **`world_traffic`, die Gesetze** – Actor „Traffic“: Ampelzeiten, Abstände und Wartezeiten
  als Variablen und elf Funktionen – JunctionLights, JunctionRadius, Light (welche Phase für
  welche Richtung), MustStop (Rot; Gelb, wenn es noch reicht), StopSpeed, YieldReach,
  YieldHalfWidth, Honk, SideReach, Bodies, GapSpeed. `world_traffic.cpp` behält die Kreuzungen
  der Straßen und die Schleifen über Autos und Leute (wer wo ist, wer eine Kreuzung hält) und
  fragt die Gesetze je Auto; je Paar Auto–Passant wird kein Blueprint gerufen (das wären
  tausende Aufrufe je Bild). Diese Schleifen sind ein System (Stufe 4).
- [x] **`combat_rules`** – fünf Actors:
  **„Military“** (die Uhr der Armee als Funktion Update über der Struktur Clock, die
  Trefferchancen von Hubschrauber, Soldat und Gangster, der Streufehler des Panzers, Flak,
  Jagdbomber-Timing, wer von den Passanten flieht, rennt oder zurückschlägt – und 47 Zahlen als
  Variablen), **„Zombies“** (die Runden der Zombienächte: Update, Spawned, NextRound, Hp, Speed),
  **„Sandbox“** (die Gegner als Datentabelle Enemies, ChooseEnemy, Budget, EnemyHitChance und der
  Chaos-Score mit Combo), **„Fun“** (Punkte auf Risiko: die Aufträge als Datentabelle Contracts,
  die Struktur Run mit 18 Feldern, Apply für jedes der zwölf Ereignisse, Multiplier) und
  **„Race“** (die Tore als Datentabelle Gates, GateAxes, Crossed, Update über Runden und
  Bestzeit). `combat_rules.cpp` rechnet nichts mehr außer den Hashes, die einer Zelle oder einer
  Person ihre eigene Zufallszahl geben. Die Zahlen, die das Spiel überall liest
  (`combat::kJetSpeed` …), sind keine C++-Konstanten mehr, sondern die Variablen der Blueprints,
  beim Binden gelesen. Eine doppelte Zahl (der Zombie-Treffer stand zweimal im C++) ist weg.
- [x] **`mp_rules`, die Regeln** – Actor „Multiplayer“: die Farben der Spieler (Palette,
  ColorSlots), Schaden je Waffe und Körperzone (Datentabelle Weapons), JudgeHit, Regen,
  RespawnOffset, SpawnRingOffset, die einstimmige Abstimmung (CreateBallot, CastVote), VoiceGain,
  die Pfeile und Plätze der Marker (BearingArrow, LocateMapPeer, SafeMobileMarkerPoint) und die
  Pings (PingFade, PingToggles, PingExpired). In `mp_rules.cpp` bleibt, was Daten bewegt: die
  Zeitleisten der Posen, der Sprach-Codec und seine Ströme, die Geometrie der Routen, die
  Punktetafel, die dichteste Gruppe für den Einstieg – Systeme (Stufe 4).
- **Damit sind die Regeln aller dreizehn Dateien Blueprints** (17 Actors im Ordner „Rules“ des
  Levels). Was in den Dateien noch steht, sind Brücken und Systeme.
- **Zahlen an der Grenze (32 Bit im Spiel, 64 Bit im Blueprint).** Ein Blueprint rechnet in
  64 Bit, wie das JavaScript des Originals, und nennt seine Schwellen dezimal (0,1 · 2,6 · 0,42).
  Das C++ des Spiels hält seinen Zustand in 32 Bit; dort ist „0,1“ die Zahl 0,100000001490116…
  – unverändert weitergereicht läge sie knapp jenseits einer Schwelle 0,1, auf der sie genau
  steht. Darum geht jede 32-Bit-Zahl als die Dezimalzahl hinüber, für die sie steht
  (`rules::decimal` in `blueprint_call.h`: die kürzeste Dezimalzahl, die genau diese 32-Bit-Zahl
  ist); zurück wird eine Zahl des Blueprints mit `static_cast<f32>` wieder eine 32-Bit-Zahl. Damit antwortet jeder Vergleich einer Zahl des Spiels mit einer
  Schwelle genau wie vorher in 32 Bit – auf der Schwelle und auf beiden Seiten; der Weg ist
  eineindeutig (zurück in 32 Bit ist es dieselbe Zahl) und erhält die Ordnung. Geprüft im Test
  `controls_numbers_cross_exactly`: 29 Schwellen der Regeln mit je vier 32-Bit-Nachbarn zu beiden
  Seiten, dazu 200.000 Zahlen hin und zurück. Die drei Prüfungen, die zwischenzeitlich „knapp
  unter der Schwelle“ prüften, prüfen wieder genau auf ihr. Was eine Regel aus mehreren Zahlen
  *ausrechnet*, rechnet sie in 64 Bit – in Interpreter, JIT und Klasse und auf jeder Plattform
  Bit für Bit gleich (die Vergleichsläufe der Stufen prüfen das mit jedem Aufruf).
- **Entschieden: Die Blueprint-Sprache rechnet weiter in 64 Bit, nicht in 32.** Das Maß ist
  spawncity.de, nicht der C++-Port dazwischen. Das Original ist JavaScript und rechnet jede
  Regel in 64 Bit: In keiner seiner 251 Dateien unter `sim/` (Stand 9108537) steht ein
  `Math.fround`. Wo das alte C++ Zwischenergebnisse auf 32 Bit rundete, wich *es* vom Original
  ab; ein Blueprint rechnet dort jetzt, was das Original rechnet. Eine Sprache in 32 Bit wäre
  zudem nicht in sich stimmig: Ganze Zahlen wären nur bis 2^24 genau (heute 2^53), die Zeiten
  des Mehrspielers in Millisekunden passten nicht mehr hinein, und es bräuchte einen zweiten
  Zahlentyp in allen drei Ausführungsarten.
- **Zwei Spieler im Browser.** `tests/smoke.mjs` (`SC_SMOKE=mp`) spielt Host und Client in zwei
  Tabs. Dabei gefunden und behoben: Ein Client, der nicht binnen sechs Sekunden zum Host
  durchkam, blieb für immer draußen – er fragt jetzt jede Sekunde erneut (Test
  `mp_a_client_keeps_asking_until_the_host_answers`). Zwei veraltete Erwartungen des Tests sind
  berichtigt (die Antwort auf einen Treffer nennt die Zone; Friendly Fire ist an, nicht aus).
  Der Test selbst braucht eine Maschine, die zwei Tabs flüssig zeichnet: Mit Software-WebGL auf
  zwei Kernen verlieren sich die Spieler wieder (eine Session lebt in echter Zeit), deshalb läuft
  er nicht in der CI. Was eine Session tut – Treffer, Abstimmung, Kill, Effekte, Pings, Stimme,
  Übergabe des Hosts –, prüft `tests/test_mp.cpp` ohne Browser.
- **Der wackelnde Browser-Test** (ein Klick im Blueprint-Test lief selten in Playwrights 30 s):
  kein Fehler der Seite. Mit Software-WebGL liefert der Browser zeitweise sekundenlang kein Bild
  (gemessen im hängenden Zustand: der Thread der Seite zu 97 % untätig, zwei Bilder in zwölf
  Sekunden); ein Klick wartet auf zwei ruhige Bilder. Der Test gibt der Seite jetzt zwei Minuten.
- **Eine Abstimmung statt zwei.** Die einstimmige Abstimmung über eine Spielregel
  (rules_vote_engine.mjs) gab es im C++ zweimal – für die Session und für die Konsole – und
  dadurch zuerst auch in zwei Blueprints. Sie steht jetzt einmal, in „Multiplayer“: CreateBallot,
  CastVote (mit dem, was die einzelne Stimme bewirkt hat: auch „ignored“), Stale, BallotName.
  Auch ob die laufende Abstimmung der Session verfallen ist, fragt die Session dort (vorher ein
  eigener Vergleich im C++).
- **Gemessen** (wie das Spiel gebaut, -O2, `SC_TEST_RELEASE=1 run_tests.sh controls_call_cost`):
  Ein Aufruf einer Regel aus C++ kostet als Klasse rund 0,2 µs (eine Formel), 0,3 µs (mehrere
  Knoten, eine Schleife, eine zweite Funktion) bis 0,7 µs (eine Struktur hinein und heraus). Je
  Bild sind das für die Steuerung und den Verkehr zusammen weit unter einer Millisekunde.
- Geschrieben wird so ein Regel-Blueprint als sein C++-Text und mit
  `tools/blueprint_cpp.sh --apply level.klevel <Actor> text.cpp` in das Level gelegt (dieselbe
  Lesart wie „Apply“ in der C++-Ansicht des Editors); das Level bleibt die eine Quelle.

### 4 – Der Konverter: C++ zu Blueprints

#### Der Weg ab hier (festgelegt 13.11.2026): die Sprache trägt, der Konverter bildet ab

**Warum.** Der Konverter hat drei Dinge, die die Sprache nicht kann, durch Ersatzformen
ausgedrückt: ein Objekt als Struktur, die jede Methode hinein- und wieder herausbekommt; eine Map
als Liste; eine 64-Bit-Zahl als Struktur aus zwei Hälften. Sie rechnen bitgleich, aber:

- Sie kosten mehr als der Quelltext. In der Klasse (dem nativen Export) kopiert jede Methode ihr
  Objekt (98 Stellen), jedes Anhängen an eine Liste in einem Objekt kopiert die Liste zweimal,
  jedes Lesen eines Listeneintrags kopiert den Eintrag (`list_get` gibt einen Wert), For Each
  kopiert die Liste und jeden Eintrag noch einmal, eine Map wird durchsucht.
- Der Blueprint hat nicht mehr die Gestalt des Quelltexts (2.471-mal `struct_break`).
- `Game` tragen sie nicht: 248 Felder (eine Struktur hat höchstens 96), 329 Funktionen mit 13.917
  Zeilen – mehr als die Hälfte dessen, was wartet. Weitere rund 5.000 Zeilen warten auf Zeiger.

**Grundsatz.** Die Sprache ist der erlaubte Teil von C++. Für jeden ihrer Bausteine gilt:

1. Er hat einen Knoten (Blueprint und C++ sind dasselbe, `kern/docs/blueprint_cpp.md`).
2. Er bedeutet in jeder Stufe dasselbe (Interpreter, JIT, Klasse).
3. In der Klasse kostet er, was das C++ kostet, das er darstellt.

Der Konverter bildet Baustein auf Baustein ab, jede Stelle für sich. Für alles, was die Sprache
nicht hat, gibt es genau zwei Antworten:

- **Die Sprache bekommt den Baustein** – allgemein, in jeder Stufe, mit Knoten, Schreibweise,
  Regeln (`check`) und den Tests der Engine.
- **Die Stelle wird in erlaubtes, gewöhnliches C++ gleicher Kosten umgeschrieben** – eine Regel
  des Konverters, etwa eine Methode als Funktion mit einer Referenz auf ihr Objekt.

Eine Form, die Gestalt oder Kosten ändert, ist keine von beiden.

**Die Abbildung.**

| C++ des Spiels | Blueprint |
|---|---|
| Klasse mit Feldern | Struktur des Projekts |
| Methode `Car::step(dt)` | Funktion `Car_step(Car& self, Float dt)`: eine Referenz auf das Objekt, geändert am Platz |
| das eine Objekt mit dem Zustand des Spiels (`Game`, über alle seine Dateien) | ein Blueprint: seine Felder sind die Variablen, seine Methoden die Funktionen |
| Quelldatei, Header | je ein Blueprint im Ordner „Source“; hält er keinen Zustand, ist er eine Bibliothek: jede Funktion und jeder Typ steht einmal im Projekt, jeder ruft sie direkt |
| `a.b[i].c = x;`, `a.items.push_back(x);` | derselbe Schritt auf demselben Platz |
| Parameter `T&` | Referenz-Parameter |
| Parameter `const T&` oder Wert | Eingang |
| Zeiger auf ein Objekt der Engine | Handle (`Int`) |
| Zeiger als Parameter | Referenz-Parameter |
| Zeiger als Feld auf ein Objekt des Spiels (fünf Felder: dreimal die Stadt, die Firmware der Drohne, eine Liste) | Parameter der Funktionen, die es brauchen |
| `std::vector` | Liste; eine Liste von Listen ist eine Liste von Strukturen mit einem Feld |
| `std::map`, `std::set`, `std::unordered_map`, `std::unordered_set` | Map, Set – in der Reihenfolge, die der Quelltext festlegt (Schlüssel) oder offen lässt (dann: des Einfügens) |
| `float`, `double` | `Float` (64 Bit – die Festlegung der Sprache) |
| ganze Zahlen, mit denen gezählt wird | `Int` |
| `u64`, `i64` als Bitmuster | `Int64` |
| Funktion der Engine | Knoten der Engine; in der Klasse der Aufruf selbst |

**Was die Sprache dafür bekommt.**

1. **Plätze.** *(In der Engine seit 13.11.2026, 18:55 – `kern/docs/blueprint_cpp.md`, „Plätze“.)*
   Jeder Knoten, der eine Variable nennt, kann einen Platz in ihr nennen: eine Variable, ein Feld
   eines Platzes, einen Eintrag einer Liste an einem Platz – gelesen, gesetzt, erhöht und als Liste
   geändert, wo er steht: `Cars[i].Wheels[j].Slip += x;`, `list_add(Log.Cur.Path, p);`. Es gibt
   ein Set für jeden Platz; „Set Field“ und „Set List Item“ waren Sonderfälle davon und sind als
   eigene Knoten entfallen (alte Dokumente werden beim Laden umgestellt). Ein Platz neben einer
   Liste ist in jeder Stufe ein eigener Eintrag mit den Defaults, von dem nichts bleibt; jeder
   Eintrag jeder Liste ist ein Platz, auch ein `Bool`. Der Konverter schreibt seit
   19:30 Plätze statt Kopien, wo eine Funktion auf ihren eigenen Variablen arbeitet
   (`self_.cur_.path[i].x = v;`, `list_add(self_.pieces_, p);`, gelesen `self_.cur_.t`): im Level
   stehen damit 1.414 statt 2.471 `struct_break` und 243 statt 367 `list_get`.
2. **Referenz-Parameter.** *(In der Engine seit 13.11.2026, 21:13 – `kern/docs/blueprint_cpp.md`,
   „Referenz-Eingänge“.)* Ein Eingang einer Funktion ist ein Wert oder eine Referenz: `Car& self`
   – der Aufruf nennt einen Platz, die Funktion liest und ändert ihn dort – oder `const Car& self`
   – sie liest ihn dort. In ihr ist er wie eine Variable benannt; nichts wird hinein- oder
   herauskopiert, in keiner Stufe (Klasse: eine Referenz von C++; Interpreter: der Platz, den der
   Aufruf genannt hat). Dazu eine Regel (`check`): Solange ein Aufruf einen Platz in einer Liste
   hält, ändert nichts in ihm die Länge dieser Liste, und nichts in ihm startet Handler – so
   bleibt „kein Index führt ins Leere“ in jeder Stufe wahr, auch in der Klasse. Dabei festgelegt,
   damit es in jeder Stufe dasselbe ist: Einen Platz zu nennen ändert nirgends etwas – jede
   Nennung neben einer Liste hat ihren eigenen Eintrag (zuerst war es einer je Typ, den jede
   Nennung zurücksetzte: was eine Funktion davon hielt, hing in der Klasse von der Reihenfolge ab,
   in der ein Compiler eine Anweisung ausrechnet). Und die Regel von C++ für Defaults: Die
   Referenzen stehen vor den Eingängen als Wert.
   Der Konverter schreibt seit 22:20 Referenzen: Eine Methode bekommt ihr Objekt als `T& self`
   (98 Methoden) oder `const T& self` (46), ein Parameter `T&` ist ein Referenz-Eingang, ein
   `const T&` einer Struktur, Liste oder eines Texts eine const-Referenz – 315 Referenz-Eingänge im
   Level. Kein Objekt wird mehr hinein- und herausgegeben (vorher 98 Kopien `self_ = self;` und
   ein Ergebnis-Struct je Methode): Der Aufruf nennt den Platz (`RoadGraph_rebuild_link(self, len,
   a, b);`, `Rng_range(rng, -1.0, 1.0)`). Im Level stehen 333 statt 1.414 `struct_break` und 69
   statt 243 `list_get`. Der Test vergleicht weiter alles, was eine Funktion gibt und ändert: was
   sie zurückgibt und was sie aus ihren Referenzen gemacht hat.
3. **Kosten in der Klasse.** *(Seit 13.11.2026, 23:42.)* Was nur liest, kopiert nicht: Get Item
   und Break geben in der Klasse den Eintrag, wie er dasteht (`const T&`), Suchen und Entfernen
   vergleichen ohne Kopie; was eine Funktion nur liest, bekommt sie als const-Referenz (Schritt 2).
   For Each behält seine Bedeutung (die Liste, wie sie beim Start war – eine Kopie); der Konverter
   schreibt `for (auto& x : liste)` darum als Zählschleife auf der Liste, wo sie steht – der
   Eintrag eines Durchlaufs ist der Platz `liste[n.index]`, gelesen und geändert ohne Kopie, eine
   Schleifenvariable als Wert ist eine Kopie wie im C++, ein `break` beendet die Schleife. Im
   Level stehen damit 273 `struct_break` (am Morgen: 2.471), 60 `list_get` (367) und kein For Each des Konverters mehr (62); zwei Funktionen mehr sind geschrieben (Schleifen, die ihre Einträge ändern und von innen zurückkehren).
4. **Bibliotheken.** Eine Funktion eines Blueprints ohne Zustand ruft jeder andere Blueprint
   direkt – in der Klasse ein gewöhnlicher Aufruf. Damit steht jede Funktion einmal im Projekt
   (davor: in jedem Blueprint, der sie benutzt). *(In der Engine seit 14.11.2026, 00:50 –
   `kern/docs/blueprint_cpp.md`, „Bibliotheken“; im Editor seit 01:25 – `kern/docs/studio.md`; im
   Konverter seit 06:00 – „Der Konverter heute“ unten.)* So ist es
   festgelegt (13.11.2026, 23:45):
   - **Eine Bibliothek ist ein Blueprint, der nichts behält:** keine Variablen, keine Events,
     Timer oder Zustände, und kein Knoten, der zwischen zwei Aufrufen etwas behält (Do Once,
     Gate, Flip Flop, die eigene Folge eines Random, ein Warten). Sie hat Typen, Konstanten und
     Funktionen.
   - **Eine Konstante ist eine Variable, die gelesen, aber nie geändert wird** (seit 14.11.2026,
     02:25): `KERN_CONST Float Gravity = 9.81;` – in C++ `static inline const`. Jeder Blueprint
     kann sie haben; eine Bibliothek hat nur solche. Wer sie ändern will, bekommt in Text, Editor
     und Lauf dieselbe Absage. Die Konstanten einer Bibliothek sind ihre eigenen: Wer die
     Bibliothek benutzt, hat seine – auch unter demselben Namen.
     Im Text: `struct Random : virtual kern::Library { … };` (`kern::Library` ist
     `kern::Blueprint`: der Name sagt, was der Blueprint ist).
   - **Ein Blueprint benutzt Bibliotheken:** `struct Destruction : virtual kern::Blueprint, virtual
     Random, virtual Geometry { … };`. Er hat damit ihre Typen (`Rng`, ohne sie noch einmal zu
     deklarieren – in C++ ist es *ein* Typ, darum bindet eine Referenz) und ruft ihre Funktionen
     beim Namen der Bibliothek: `n13 = Random::range(rng, -1.0, 1.0);`. Das ist gewöhnliches C++:
     der Aufruf einer Funktion einer Basisklasse, einmal übersetzt, direkt.
   - **Der Graph bleibt für sich lesbar:** Er hält, wie die Funktionen und Typen aussehen, die er
     von seinen Bibliotheken benutzt (wie heute bei `KERN_EXTERN` und den Typen des Projekts);
     der Text zeigt sie nicht noch einmal. Wer den Text liest, braucht die Bibliothek – wie ein
     C++-Compiler ihren Header. Was er nicht benutzt, hält er nicht (seit 14.11.2026, 03:35):
     die Funktionen, die er aufruft, die Typen, die er nennt. Eine Bibliothek, die etwas
     dazubekommt, ändert an ihren Benutzern nichts – nicht ihren Graphen, nicht ihren Hash,
     nicht ihre übersetzte Klasse; zwei Bibliotheken dürfen je einen Typ desselben Namens haben,
     solange ein Blueprint keinen von beiden nennt.
   - **Interpreter und JIT:** Beim Start wird der Blueprint mit seinen Bibliotheken zu einem
     Graphen gebunden (ihre Funktionen heißen dort `Random::range`); danach ist ein Aufruf einer
     Bibliotheksfunktion ein Aufruf wie jeder andere – auch mit Referenzen. Keine zweite
     Laufzeit, kein Sonderweg.
   - **Der Konverter** schreibt jede Quelldatei und jeden Header als einen Blueprint, jede
     Funktion einmal, und jeden Typ in der Bibliothek, die ihn definiert. *(Seit 14.11.2026,
     06:00.)* `car.h` ist die Bibliothek `car` (ihre Typen, ihre `inline`-Funktionen), `car.cpp`
     die Bibliothek `car_cpp`, `kern/math/math.h` – soweit das Programm es aufruft –
     `engine_math_math`. Was ein Header definiert, steht dort, wo es jeder hat, der den Header
     einbindet; darum folgt, wer wen benutzt, der Reihenfolge der `#include` – ohne Kreise. Eine
     Funktion eines Headers, die eine Quelldatei braucht, steht bei dieser. Eine Funktion, die in
     einer *anderen* Quelldatei steht, ruft noch niemand auf: Der Test einer Datei hält den
     Quelltext alles dessen, was eine Funktion aufruft, und den einer anderen Quelldatei hat er
     nicht – das ist der nächste Schritt (die Tests teilen ihre Quelltexte).
5. **Map und Set** als Typen, mit ihren Knoten.
6. **`Int64`**: die ganze Zahl mit 64 Bit, die bei 2^64 umbricht, mit ihren Rechen- und Bit-Knoten.
7. **Engine-Aufrufe direkt** in der Klasse (heute: durch `Host::engine`, beim Namen, mit
   eingepackten Werten), und der Host des Spiels, der sie im Interpreter an die echte Engine gibt.
8. **Der Rest** in der Reihenfolge des Protokolls („worauf die anderen warten“): Text formatieren,
   lokale Funktionen (Lambdas), der Zustand einer Datei, Rückrufe der Engine als Events … – jede
   Stelle mit einer der zwei Antworten.

**Der Beweis je Schritt.**

- **Bitgleich** wie bisher: Quelltext, Interpreter und Klasse, ohne Toleranz.
- **Kosten:** Derselbe Test zählt für jeden verglichenen Aufruf, wie oft Quelltext und Klasse
  Speicher anfordern; fordert die Klasse öfter an, ist das ein Fehler. Die Zeit misst ein
  Export-Build (ohne Prüfwerkzeuge) für dieselben Aufrufe gegen den Quelltext.
  - **Der Test zählt (seit 14.11.2026, 07:25).** Der Speicherverwalter der Tests zählt, während
    die Funktion selbst läuft – im Quelltext um ihren Aufruf (`kern::converted::counted`), in der
    Klasse zwischen den zwei Meldungen ihres Aufrufcodes (`logic::native_probe`, eine allgemeine
    Messstelle der Engine: Argumente bauen und Ergebnisse zurückgeben liegt außerhalb). Der
    Vergleichstest prüft dabei auch, dass wirklich die Klasse läuft.
  - **Übergeben statt kopieren (seit 14.11.2026, 09:15).** Die Klasse reicht einen Wert weiter,
    wo ihn danach nichts mehr braucht – `std::move` im Text, vom Graphen aus entschieden
    (`kern/docs/blueprint_cpp.md`, „Übergeben statt kopieren“): eine lokale Variable oder ein
    Eingang als Wert dort, wo sie zum letzten Mal gelesen wird (auch in Schleifen: `All =
    Make(All)` kopiert nichts), und was der Schritt direkt davor gab. Der Leser nimmt `std::move`
    nur an diesen Stellen an. Dazu der Baustein **Take** (`var_take`): Er gibt, was an einem Platz
    steht, und lässt ihn leer – der Konverter schreibt damit `std::move` aus einem Feld
    (`take_points_log`), wo vorher „kopieren, dann leeren“ stand. Und Make (Struktur, Liste)
    reicht durch, was es bekommt. Im Klassentext des Levels steht `std::move` an 683 Stellen.
  - **Listen in einem Zug (seit 14.11.2026, 10:30).** Vier Bausteine tun, was `std::vector` mit
    einer Anforderung tut: Set Length (`list_resize`), Append List (`list_append`), Insert List
    (`list_insert_list`) und Reserve (`list_reserve`) – `kern/docs/blueprint_cpp.md`, „Listen“.
    Der Konverter schreibt damit `resize`, `assign`, `std::vector<T>(n)`, `insert` einer ganzen
    Liste und `reserve` als je einen Schritt; vorher waren es Schleifen aus einzelnen Add, deren
    Liste mehrmals wuchs (`SmokeField_new`: 7 statt 1, `People::take_deaths`: 4 statt 1).
  - **Der Stand:** Von 600 verglichenen Funktionen fordert die Klasse bei 499 nicht öfter an als
    ihr Quelltext (am Morgen 470). Bei 101 tut sie es; der Test nennt jede (`cost:` in seiner
    Ausgabe) und ist noch kein Fehler – er wird es, sobald die Liste leer ist. Was bleibt, nach
    Häufigkeit:
    1. **Listen fester Länge** (`f32 m[16]`, `std::array`) sind in der Sprache Listen und liegen
       im Speicher, im C++ nicht – etwa 45 Funktionen: jede `Mat4` und alles, was Matrizen baut
       (`*Art_put`: 9 statt 2), die 256-Bit-Zahlen in `nostr` (`powm`: 197.802 statt 0).
       → Die Sprache bekommt Listen fester Länge (in Arbeit).
    2. **Eine Funktion gibt in C++ eine Referenz zurück** (`const CarSpec& spec() const`), im
       Blueprint eine Kopie (`Car_spec`, `Jet_spec`: 1 statt 0). → Ausgänge als Referenz.
    3. **Ein Text aus einem festen Wortlaut** (`const char*`) ist in der Klasse ein `std::string`
       – 10 Funktionen (die Shader-Texte: 1 statt 0).
    4. **Einzelne**, viele nur in einem von 300 Aufrufen teurer (`clock_ms`, `kind_of` …): jede
       wird angesehen, sobald 1 bis 3 erledigt sind – ein Teil fällt mit ihnen weg.
- **Gestalt:** Nach 1 bis 3 steht im Level keine Methode mehr, die ihr Objekt hinein- und
  herausbekommt; nach 5 und 6 keine Map als Liste und kein `Whole64`.

**Reihenfolge.** 1 bis 4, dann `Game` als Blueprint, dann 5 bis 7, dann 8. Nach jedem Schritt wird
der Konverter um die Ersatzform kürzer, alles wird neu gewandelt, verglichen und gepusht.

Was unten zu `Whole64`, zu „Maps und Sets sind Listen“ und zu Methoden auf einem Objekt steht,
beschreibt den Stand davor und wird Schritt für Schritt ersetzt.

**Stand 25.11.2026 – Abschluss in drei Stufen** (Entscheidung mit Chris: es gibt Zwischenabschlüsse, jeder für sich
sauber und live). (1) *Der bewiesene Stand geht live:* das Spiel läuft wie bisher aus seinem C++; daneben stehen die
Blueprints, die der Konverter daraus schreibt, jeder im Test Bit für Bit an seine Quelle gebunden. Das gebaute Spiel
trägt, was es ausführt: `build.sh` bettet das Level ohne den Ordner „Source“ ein (`tools/embed_level.py --without`);
die Tests betten das ganze Level ein. (2) *Der Rest der Konvertierung:* die noch wartenden Funktionen und jede
`cost:`-Zeile (die Klasse fordert öfter Speicher an als die Quelle), in kleinen Schritten nach `work`. (3) *Umschalten*
(Stufe 5) und das Projekt im Editor (Stufe 6) – erst, wenn die Klasse so schnell ist wie ihr C++.

**Kursprüfung 18.11.2026.** Der Weg oben gilt unverändert; geprüft gegen den ganzen Verlauf (313
Commits seit `main`). Drei Festlegungen, damit er nicht wieder verrutscht:

1. **Die Zahlen der Sprache bleiben 64 Bit** (Stufe 3, „Entschieden“). Ein zweiter Zahlentyp in
   32 Bit, am 15.11. erwogen, wird nicht gebaut: Das Maß ist spawncity.de, das in 64 Bit rechnet,
   nicht der C++-Port dazwischen. Der Vergleichstest bindet den Blueprint an den Quelltext in den
   Zahlen der Sprache; beim Umschalten (Stufe 5) rechnet die Datei, was das Original rechnet.
2. **Antwort (b) – Umschreiben in den Teilsatz („Absenkung“) – braucht den Beweis, nicht die
   Begründung.** `tools/source_diff.py` hält die Datei, wie sie vor dem Umschreiben stand, und wie
   sie jetzt steht, in einem Test (`tests/lowered/`), ruft jedes Paar von Funktionen mit demselben
   gewürfelten Zustand und vergleicht Bit für Bit – Rückgabe, jeden Parameter, das Objekt, den
   Zustand der Datei – und zählt, dass die neue Fassung nie öfter Speicher anfordert. Das gilt für
   jede Umschreibung, auch rückwirkend für die seit `main` (zuerst bewiesen: `settings`,
   `city_jobs`, 32 Paare). Eine Umschreibung ohne diesen Test wird nicht gemergt.
3. **Eine Datei, ein Auftrag.** Zwei Pakete haben dieselben Stellen zweimal verschieden
   umgeschrieben (`settings`, `update_scores`, `toss_`). Aufträge werden nach Dateien des Spiels
   geschnitten, nicht nach Gründen des Konverters; der Konverter bekommt nur, was allgemein ist.

Der Vergleich gegen die Engine selbst (nicht nur gegen ihren Stellvertreter) läuft seit 15.11. im
Test mit (`KERN_TEST_ENGINE=real`).

**Bewusste Abweichungen** (eine Änderung der Quelle, die ihr Verhalten mit Absicht ändert – keine Absenkung;
der Differenztest hält genau sie fest, jede andere Abweichung ist ein Fehler):

| Funktion | was anders ist | Grund | Beleg |
|---|---|---|---|
| `Game::stop()` (game.cpp, a5a157f2, 8b27771d) | beendet `swarm_cruiser_`, `life_`, `cars_`, `remote_car_`, `remote_bus_` vor `world_` (vorher blieben sie bis `~Game`) | Das Original griff beim Abbau nach dem Ende von `world_` auf die beendete Physik zu (`~Car` → `detach` auf `rig_world_`, ASan heap-use-after-free) – undefiniert, also nicht Bit für Bit abbildbar. Entschieden vom Koordinator 25.11.2026 | `tests/lowered/builds/game` (Basis 8971e5c3, `--ends 'Game::stop()=…'`): jedes andere Feld gleich, jedes dieser fünf danach leer wie `{}`; `Game::~Game()` gleich |

**Stand 25.11.2026, 15:30 (Abschluss 1: `work` = der bewiesene Stand, live).** Voller Lauf auf mag
`work-abschluss1-voll-130718-2` (convert, suite, engine rc=0) und CI-Lauf 45621562516 (alle Jobs grün, die
Spiel-Suite in 24 Teil-Läufen): 1.763 von 1.847 Funktionen des Programms sind als Blueprints geschrieben (24.611 von
30.990 Zeilen), 158 Blueprints; 1.718 Funktionen sind mit ihrem Quelltext Bit für Bit verglichen – gegen den
Stellvertreter der Engine und gegen die Engine selbst. Offen für Abschluss 2 (aus `convert.log` dieses Laufs): 126
Grundursachen mit 4.798 Zeilen, davon 31 Funktionen (2.769 Zeilen) „its source does not compile with a Blueprint's
numbers yet“ (Test-Schreiber) und 13 Funktionen von Game mit Zeigern; dazu 711 `cost:`-Zeilen (die Klasse fordert
öfter Speicher an als die Quelle). Der Abschnitt darunter ist der Stand vom 14.11.

**Stand 14.11.2026, 23:35 (Schlusslauf auf `work`).** 1.360 von 1.817 Funktionen des Programms
(11.947 von 30.758 Zeilen) stehen als Blueprints im Level – 155 Blueprints (70 von Quelldateien,
`Game` als ein Zustand, 84 von Headern und Formen); 1.316 Funktionen vergleicht der Test Bit für Bit
mit ihrem Quelltext, jede einmal. Dazu kamen seit 17:00:
- **Ende eines Spiels:** End Play (`event.end`, `KERN_EVENT(onN, event_end)`), einmal, wenn das Spiel
  endet oder der Actor die Welt verlässt; was das eine Objekt des Programms von der Engine hält, gibt
  es dort frei (in umgekehrter Reihenfolge der Felder, wie der Destruktor des Compilers).
- **Regel-Blueprints beim Namen:** `ActorBlueprint` hält keinen Zeiger mehr, sondern die Logik, in
  der es läuft, und findet den Actor bei jedem Aufruf beim Namen (`Host::find_actor`); C++ und
  Knoten (Call on Actor, Get Variable on Actor) gehen durch einen Weg in `Runtime`. Neuer Knoten Has
  Blueprint. Alle Bind-Funktionen des Spiels nehmen die Logik (`Runtime&`).
- **Bytes:** `std::bit_cast` zwischen einer Zahl und ihren Bits (Bits of Float 32 / Float 32 of Bits,
  64 Bit über Int64) und zu den Bytes einer Struktur; Copy Bytes (`memcpy` zwischen Listen von Zahlen,
  am Platz); die Netz-Nachrichten über `wire.h` (eine Struktur je Zahl, ihre Bytes im Layout von C++).
- **Engine:** Methoden von Engine-Objekten sind ihre Knoten, nicht Funktionen der Header-Blueprints;
  was die Engine durch einen Zeiger mit einer Anzahl dahinter schreibt, ist eine Ausgabe-Liste
  (`mixer.render` – offen: `frames` zählt Frames, die Engine schreibt 2 × frames Floats; der
  Verteiler auf die echte Engine muss das so sagen).
- **Zeiger:** die Stellen, die mit „a pointer“ warteten, nennen den Platz selbst (Index, Referenz,
  lokale Funktion mit Referenz); `Mat4::look_at(…, bool& ok)`.
- **Konverter:** Typnamen wie C++ sie sucht (erst die Klasse und die Namensräume um die
  Deklaration); Referenzen, deren Typ der Compiler nur mit dem Namen der Bibliothek nennt
  (`const value_type &`); eine Konversion einer Konversion mit dem Wert dazwischen; Makros für Werte
  im Test; Dumps über Namensräume verbunden (fc ↔ hwcontract); Methoden-Regeln im Test.
- **Spiel im Teilsatz:** keine Funktion ruft sich selbst, Abfragen (`const`) ohne Gedächtnis
  (`Terrain::corridor_set`, `water_cell`), Texte der Regel-Tabellen als `std::string`, die Sender des
  Radios im Header.

Worauf die anderen warten, nach Zeilen (Schlusslauf): `Terrain::node_height` (39 Funktionen, 1.829
Zeilen – bis 23:20 an einem Gedächtnis in `corridor_set`, das jetzt weg ist), Text zerlegen
(`rfind`, `substr`, `strtod` in den Befehlen von `Game`: 1.362), Funktionen von `Game`, deren Test
die Quelle noch nicht übersetzt (`Game` ist dort nicht deklariert: 523 und Folgen), Aufrufe von
`Session::to_host` (460), Referenzen auf Einträge, deren Liste sich ändert (456), statische lokale
Variablen.

**Stand 14.11.2026, 17:00 (auf `work`, geschrieben, Schlusslauf läuft).**
- **`Game` als Blueprint:** Eine Klasse, von der das Programm genau ein Objekt mit statischer
  Lebensdauer hält und sonst keins macht (ohne Basisklasse, ohne virtuelle Funktionen), ist der
  Zustand eines Blueprints (`state_classes`): Felder → Variablen, Methoden → Funktionen ohne
  `self`. Ihre Methoden stehen in vielen Dateien; jede ist ein Teil (`Game/game_net_cpp`), im Baum
  ihrer Datei gewandelt, `main` setzt die Teile zu einem `kern::Blueprint` zusammen. Einheiten, die
  sich gegenseitig rufen, werden neu gewandelt, sobald etwas geschrieben ist, das sie rufen
  wollten (bis zum Fixpunkt). Der Test eines Teils setzt und vergleicht alle Variablen.
- **Schritt 5 – Map, Set:** `kern::Map`/`kern::Set` (kern/core/map.h) halten die Reihenfolge, in
  der die Schlüssel kamen (wie eine Map des JavaScript-Originals), mit einem Index über einen
  überall gleichen Hash. Das Spiel benutzt sie statt der Container der Standardbibliothek; die
  Sprache hat sie als Map/Set (Knoten, Plätze `M[i]`, Notation `Map<Int64, List<Int>>`); keine Map
  als Liste mehr.
- **Schritt 6 – Int64:** 64 Bit wie u64/i64 von C++, die Knoten wie WebAssemblys i64; `Whole64`
  und tools/blueprint_whole64.h sind entfernt.
- **Regel-Blueprints:** Get Variable on Actor (`func_get_on`), Call on Actor mit einem Ausgang als
  Wert (`number`, `flag`). *(17:00)* Jeder Aufruf des Spiels ist typisiert: Strukturen und Listen
  sind Werte (`kern::fields_of` nennt die Felder einer einfachen Struktur der Reihe nach); das Spiel
  hält je Regel-Struct eine Struktur mit den Feldern des Blueprints (32-Bit-Zahlen als die Dezimalzahl,
  für die sie stehen); der Konverter prüft jeden Pin gegen den Blueprint des Actors. Die Aufrufe mit
  Listen von Values sind entfernt.
- **Sort List:** `std::stable_sort` ist Sort List (nach einer reinen Funktion des Blueprints – das
  Lambda – oder der eigenen Ordnung). Das Spiel ordnet überall stabil, wie das Original
  (`Array.prototype.sort` ist stabil); `std::sort` wartet, weil es gleiche Einträge offenlässt.
- **Variablen des Programms:** Eine Variable eines Namensraums des Programms (nicht const) ist eine
  Variable des Blueprints seines einen Objekts (`Game`), nach ihren Namensräumen benannt; eine
  Funktion, die keine Methode ist und eine solche Variable teilt (oder eine solche Funktion ruft),
  ist eine Funktion dieses Blueprints, im Teil ihrer Datei.
- **Engine-Objekte (Paket L):** make/release als Knoten aus Konstruktoren und Destruktoren; Getter
  statt öffentlicher Felder (`Engine::renderer()` …).

#### Der Konverter heute
`tools/cpp_to_blueprint.py` liest die Quellen mit dem Parser des Compilers (clangs Syntaxbaum)
und schreibt sie in der Schreibweise:

- Jeder Header und jede Quelldatei wird der Blueprint eines Actors im Ordner „Source“ des Levels
  (`terrain.h` → `terrain`, `terrain.cpp` → `terrain_cpp`) – eine Bibliothek: ihre Funktionen sind
  seine Funktionen, die Konstanten, die sie benutzen, seine Konstanten, die Typen, die die Datei
  definiert, seine Typen. Wer mit einem Typ rechnet oder eine Funktion aufruft, benutzt den
  Blueprint, in dem sie stehen (`common::clampf(v, 0.0, 1.0)`): Jede Funktion und jeder Typ steht
  einmal im Projekt. Eine Funktion eines Headers, die eine Quelldatei braucht (sie ruft etwas auf,
  das in einer steht), steht bei der Quelldatei gleichen Namens. Von den Headern der Engine wird
  ebenso geschrieben, was das Programm aufruft (`kern/math/math.h` → `engine_math_math`).
- Ein Typ hat im ganzen Projekt einen Namen, gebildet aus seinem eigenen: Die Namensräume und
  Klassen, in denen er steht, gehören dazu (`net::Session` ist `net_Session`, `Car::Wheel`
  `Car_Wheel`, `kern::physics::Body` `physics_Body`). Die Knoten der Engine nennen die Typen der
  Engine genauso (`tools/engine_api.py`). Typen, die der Konverter aus denen der Sprache bildet
  (die Zeile einer Liste von Listen, ein Paar), stehen in der Bibliothek `shapes` – oder, aus
  Typen des Programms gebildet, beim letzten von ihnen.
- So läuft er: Zuerst wird jede Quelldatei einmal gelesen, für den Plan des Ganzen – welche
  Funktionen es gibt, welche welche aufruft, wie die Typen heißen. Dann wird jeder Blueprint nach
  denen geschrieben, die er aufruft, mit dem, was ein Aufruf ihrer Funktionen wissen muss. Am
  Ende wird jeder Blueprint aus dem zusammengesetzt, was alle Dateien über ihn sagen, und alles
  ins Level gelesen – eine Bibliothek vor denen, die sie benutzen, alle oder keiner.
- Gerechnet wird mit der Arithmetik der Blueprint-Sprache: Zahlen in 64 Bit, ganze Zahlen exakt,
  eine Division durch null ergibt 0, Vektoren in 32 Bit. Das ist in Interpreter, JIT und Klasse
  und auf jeder Maschine gleich. Wo das C++ eine Zahl ausdrücklich auf 32 Bit bringt (das Kreuzprodukt
  zweier 2D-Vektoren, ein Vektor geteilt durch eine Zahl), tut es der Blueprint auch (`single` in der
  Formel). Vorzeichenlose 32-Bit-Arithmetik und Bit-Operationen haben eigene Formel-Funktionen.
- **Der Beweis je Funktion, Bit für Bit:** `--test` schreibt zu jeder Datei einen Test
  (`tests/converted/`). In ihm steht der Quelltext jeder umgeschriebenen Funktion noch einmal, wie er
  ist – mit allem, was er nennt (Klassen, Konstanten, Aufzählungen, Typnamen, Hilfsfunktionen), in der
  Reihenfolge der Übersetzungseinheit – und wird mit den Zahlen der Blueprint-Sprache übersetzt:
  `f32` ist `double`, Zahlen ohne das `f`, das sie auf 32 Bit bringt, die Funktionen der Zahlen
  (`sin`, `pow`, `sqrt` …) sind die der Formel (`kern::math`), und ein Vektor hält seine Komponenten
  in 32 Bit, gelesen sind sie Zahlen wie alle anderen (`kern::converted::wide` in `kern/test/converted.h`); was
  Vektoren als Ganzes tun, tun die Funktionen der Engine, wie in den Knoten. Dieser Quelltext steht in
  einem eigenen Namensraum: Vom Programm selbst ist dort nichts erreichbar – was er nennt und der
  Test nicht hält, übersetzt nicht, statt still auf die 32-Bit-Funktion des Programms zu fallen.
  Jede Funktion wird 300-mal mit denselben Argumenten aufgerufen: dieser Quelltext, der Blueprint im
  Interpreter und der Blueprint als kompilierte Klasse. Alle drei Ergebnisse müssen **dieselben Bits**
  haben (auch 0.0 und −0.0 sind zwei Ergebnisse); es gibt keine Toleranz. Methoden werden auf einem
  gewürfelten Objekt ihrer Klasse aufgerufen; verglichen wird alles, was der Aufruf gibt und ändert.
- Was nicht verglichen werden kann, weil C++ dort nichts festlegt, zählt der Test und vergleicht es
  nicht: einen Aufruf, in dem der Quelltext durch null teilt oder die Zahlen verlässt (Wurzel aus
  Negativem), und einen, in dem er einen Eintrag außerhalb einer Liste liest oder schreibt, aus einer
  leeren Liste nimmt, ganze Zahlen durch null teilt, Bits um die Breite der Zahl schiebt, eine Zahl
  in einen ganzzahligen Typ bringt, der sie nicht hält, oder eine in einen Aufzählungswert, den es
  nicht gibt. Dafür führt der Test diese Stellen im Quelltext durch Funktionen (`kern::converted::at`,
  `quot`, `shl`, `fits` …), die den Wert geben, wo es einen gibt, und den Aufruf sonst markieren.
  Für einen markierten Aufruf werden neue Argumente gewürfelt (bis zum Zwanzigfachen); je Funktion
  müssen mindestens 20 Aufrufe verglichen sein, sonst schlägt der Test fehl. Objekte einer Klasse
  mit Konstruktor baut der Test zur Hälfte mit dem Konstruktor (ihre Teile passen dann zusammen),
  zur Hälfte Feld für Feld.
- Die Schleifengrenze einer Laufzeit (`Runtime::budget`, 200.000 Durchläufe je Schritt) ist Sache
  des Programms: Der Test setzt sie hoch, weil Funktionen des Spiels lange schleifen (ein Klang,
  Abtastwert für Abtastwert gerechnet; eine Zahl hoch 256 Bit). Das Spiel muss das beim Umschalten
  (Stufe 5) ebenso tun. Eine Funktion, die lange rechnet, wird so oft verglichen, wie zwei Sekunden
  Platz lassen – mindestens 20-mal. Braucht die kompilierte Klasse für einen Aufruf länger als 5 ms,
  wird dieser Aufruf nur mit der Klasse verglichen: Der Interpreter bräuchte dafür Minuten (er löst
  jeden Schritt über Namen auf). Dauert ein einzelner Aufruf Sekunden (eine 256-Bit-Zahl hoch eine
  256-Bit-Zahl, Glied für Glied in 32 Bit), werden so viele verglichen, wie 20 Sekunden Platz
  lassen – mindestens fünf. Der Test nennt jede solche Funktion in seiner Ausgabe (`note:`).
- **64-Bit-Zahlen als Bitmuster.** Eine Zahl, die das Programm `u64`, `i64`, `uint64_t` oder
  `int64_t` schreibt, ist ein Bitmuster: ein Schlüssel aus zwei 32-Bit-Zahlen, ein Hash, der
  Zustand eines Zufallsgenerators. Eine ganze Zahl des Blueprints ist bis 2^53 exakt – das reicht
  dafür nicht. Im Blueprint ist so eine Zahl die Struktur `Whole64` aus ihren beiden 32-Bit-Hälften,
  und was C++ mit ihr rechnet (addieren, multiplizieren, schieben, teilen, vergleichen – alles um
  2^64 herum), rechnen die Funktionen aus `tools/blueprint_whole64.h`: C++ von der Art, die der
  Konverter umschreibt. Sie stehen in jedem Blueprint, der sie benutzt, und werden wie die
  Funktionen des Programms Bit für Bit mit ihrem Quelltext verglichen – über den ganzen Bereich
  von 64 Bit. Offen lässt C++ dort nur: vorzeichenbehaftetes Rechnen, das die 64 Bit verlässt, eine
  Division durch null, ein Schieben um 64 oder mehr (`kern::converted::plus_bits`, `quot_bits`,
  `shl_bits` … markieren den Aufruf). Eine Zahl, die `size_t`, `long` … geschrieben ist, ist eine,
  mit der gezählt wird: die ganze Zahl des Blueprints (siehe unten).
- **Maps und Sets sind Listen.** Eine Map ist im Blueprint die Liste ihrer Zeilen – Strukturen aus
  Schlüssel (`first`) und Wert (`second`) –, ein Set die Liste seiner Schlüssel. Die Reihenfolge ist
  die, in der die Schlüssel hineinkamen (`std::map` und `std::set`: die der Schlüssel) – was
  `std::unordered_map` offen lässt, ist damit festgelegt, und im Test steht an ihrer Stelle eine Map
  mit genau dieser Reihenfolge (`kern::converted::wide::Map`, `Set`). Nachschlagen ist der Knoten Find Row
  (`list_find_row<&Zeile::first>(liste, schlüssel)`); `m[k]` legt die Zeile an, wenn es sie nicht
  gibt, wie in C++ – auch wenn nur gelesen wird; `insert`, `emplace`, `try_emplace`,
  `insert_or_assign`, `erase`, `find`, `count`, `contains`, `at` sind Schritte und Werte über diese
  Liste. Ein Iterator (in eine Map, ein Set oder eine Liste) ist die Stelle, an der er steht – eine
  ganze Zahl; `end()` ist die Länge der Liste, `it->second` der Eintrag an der Stelle, `++it` die
  nächste. `auto [a, b] = wert;` und `for (auto& [k, v] : map)` sind Namen für die Teile des Werts:
  wo sie stehen, steht der Teil (`wert.first`).
- Ein Stück Quelltext, das mit den Zahlen der Sprache nicht übersetzt (es ruft etwas, das nicht
  umgeschrieben ist), nimmt der Konverter aus dem Test und nennt die Funktion als nicht verglichen.
- Eine Funktion wird geschrieben, wenn alles in ihr einen Platz in der Schreibweise hat – und
  alles, was sie aufruft. Die anderen bleiben C++, bis der Konverter oder die Sprache den Platz
  hat. Der Lauf nennt, worauf sie warten, nach Zeilen geordnet.

**Was der Beweis sagt und was nicht.** Er sagt: Der Blueprint rechnet genau das, was der Quelltext
sagt, in den Zahlen der Sprache – überall gleich. Er sagt nicht, dass das dieselben Bits sind wie im
heutigen Programm: Das rechnet dieselben Formeln mit `f32` in 32 Bit, die Sprache in 64 Bit (wie das
JavaScript-Original). Das ist die Festlegung der Sprache, kein Spielraum des Tests.

Stand (14.11.2026, 06:00): 572 von 1.748 Funktionen des Programms (3.107 von 29.089 Zeilen) stehen
als Blueprints im Level, dazu 30 Funktionen aus Headern der Engine, die sie aufrufen: 118
Bibliotheken im Ordner „Source“ – 58 von Quelldateien, 60 von Headern (und `shapes`) –, mit 222
Typen, jeder einmal. Gezählt werden jetzt auch die Funktionen, die in Headern stehen (davor: die
1.428 der Quelldateien, von denen 358 geschrieben waren; jede davon ist es weiter). Der Test
vergleicht jede Funktion, die etwas gibt oder ändert, Bit für Bit mit ihrem Quelltext – 600
Vergleiche, jede Funktion einmal, in dem Blueprint, in dem sie steht (davor 516, weil Funktionen
aus Headern in jedem Blueprint standen, der sie benutzt: 379 verschiedene); keine ist
ausgenommen. Das Spiel führt für diese Dateien weiter ihr C++ aus (Stufe 5).

Worauf die anderen warten, nach Zeilen: der Zustand von `Game` (328 Funktionen, 13.818 Zeilen:
geteilte Zeiger, Typen der Engine mit eigenem Innenleben); Klassen mit einem Zeiger auf die Welt,
den Renderer, den Mixer oder die Physik der Engine (`Life`, `PeopleArt`, `Car`, `Marks`,
`Destruction`, `Drone`, `Interiors`, `Ragdolls`, `Terrain`, `CityStream` …: rund 7.000 Zeilen, dazu
rund 800 Zeilen mit Zeigern im Rumpf); `Session` (Netz der Engine: 664); die Aufrufe der Regel-Blueprints (482); Text formatieren
und zeichenweise lesen.

Aufruf (in `kern/games/spawncity`):

    ../../../tools/cpp_to_blueprint.py --convert sc --program firmware=fc,hwcontract --level level/spawncity.klevel \
        --project level/spawncity.kproject --folder Source --classes level_blueprints.h --whole-program \
        --test tests/converted -I../../include -I../../third_party/box3d/include -Isrc -- src/*.cpp

Was als Nächstes dazukommt, in der Reihenfolge der Zeilen, die darauf warten:
1. [x] **Objekte:** Die Daten einer Klasse sind eine Struktur, ihre Methoden Funktionen über diesen
   Wert (`Shake_add(self, amount)` gibt das geänderte `self` zurück). Parameter, durch die eine
   Funktion schreibt (`f32& out`), sind weitere Ergebnisse; gibt eine Funktion mehreres zurück, ist
   ihr Ergebnis eine Struktur (`Shake_sample_out`). Der Aufrufer speichert zurück, was sich
   geändert hat – auch in ein Feld, eine Komponente eines Vektors oder einen Eintrag einer Liste,
   Ebene für Ebene. Konstruktoren sind Funktionen, die den Wert bauen (`Projector_new`);
   Default-Argumente stehen beim Aufruf.
2. [x] **Lambdas:** eine lokale Funktion (`auto f = [&](…) { … };`) ist eine Funktion des
   Blueprints; was sie von ihrer Umgebung benutzt, sind ihre ersten Eingänge, was sie davon ändert,
   weitere Ergebnisse – bei jedem Aufruf zurückgespeichert. Per Wert gefangen: die Werte, wie sie
   bei der Deklaration sind. Sie wird mit der Funktion verglichen, in der sie steht.
   - [ ] Lambdas als Argumente (`std::sort`, `remove_if`, `find_if`) und `std::function`.
2a. [x] **Typen:** Namen, die das Programm Typen gibt (`using Bytes32 = …`); Aufzählungen mit
   eigenen Zahlen (die Zahlen stehen als Liste in einer Variablen, wo ein Wert als Zahl gebraucht
   wird); `std::pair` als Struktur; eine Liste in einer Liste als Struktur, die sie hält;
   `std::unique_ptr` und `std::optional` als Liste mit keinem oder einem Eintrag (`p->x`,
   `p.reset()`, `if (p)`, `std::make_unique`, `std::move`); `++i` in einem Ausdruck; eine
   Referenz als Name für eine Stelle (`T& x = a.b[i];` – wo `x` steht, steht `a.b[i]`); ein `if`,
   das eine Variable deklariert; `sizeof a / sizeof a[0]`.
3. [x] **Schleifen mit `break` / `continue`** (Flags, die den Rest des Durchlaufs überspringen),
   `do-while`, Schleifen, die die Einträge ihrer Liste ändern (der Eintrag ist eine lokale
   Variable und wird am Ende des Durchlaufs zurückgespeichert), `a = b = c`.
4. **Sprache:**
   - [x] Ganze Zahlen, wie eine Maschine sie hat: Die Formel hat `band`, `bor`, `bxor`, `shl`,
     `shr` (Bits) und `wrap32`, `wrap32s`, `mul32` (Rechnen, das bei 32 Bit umbricht) – in jeder
     Stufe dieselben Funktionen. Der Konverter schreibt vorzeichenlose 32-Bit-Arithmetik und
     Bit-Operationen damit (Hashes, Paketformate).
   - [x] Eine Struktur hat bis zu 96 Felder (vorher 32).
   - [x] Die Typen der Engine: Der Konverter liest die Header der Engine mit (zweiter Lauf des
     Compilers, dieselben Knoten-Namen) – was dort eine schlichte Struktur ist (Quat, Vec4, Mat4,
     Camera, Aabb …), ist eine Struktur des Blueprints, und was die Header an Funktionen dazu
     definieren (`Quat::rotate`, `Mat4::translation`), wird wie der Code des Spiels geschrieben.
   - [x] Ganze Zahlen in 64 Bit, mit denen gezählt wird (`size_t`, Längen, Indizes): Eine
     vorzeichenlose 64-Bit-Zahl ist im Blueprint die ganze Zahl, die ihre Bits mit Vorzeichen
     gelesen sind (2^64 − 1 ist −1). Was C++ um 2^64 herum addiert, subtrahiert und multipliziert,
     kommt so exakt gleich heraus, solange die Zahlen innerhalb von 2^53 um null liegen; Vergleiche
     und die Umwandlung in eine Zahl sagen es aus. Der Test markiert einen Aufruf, in dem der
     Quelltext diesen Bereich verlässt.
   - [x] 64-Bit-Zahlen als Bitmuster (Schlüssel aus zwei 32-Bit-Zahlen, FNV-Hash): die Struktur
     `Whole64` aus zwei 32-Bit-Hälften, gerechnet von den Funktionen aus
     `tools/blueprint_whole64.h` (siehe oben).
   - [x] Listen: einfügen und löschen an einer Stelle oder über einen Bereich (`erase`, `insert`),
     `resize`, `assign`, Listen, die ein Konstruktor baut (`std::vector<T> v(n, x)`, aus einem
     Bereich), `std::swap`, `std::reverse`.
   - [x] Maps und Sets als Listen ihrer Zeilen, Iteratoren als Stellen, Namen für die Teile eines
     Werts (`auto [a, b]`) – siehe oben.
   - [ ] Text formatieren und zerlegen; Listen sortieren und durchsuchen; `std::priority_queue`.
   - [ ] Zeiger: ein Zeiger auf ein Objekt des Spiels ist sein Platz in einer Liste oder ein Actor;
     ein Zeiger auf die Welt, den Renderer oder den Mixer der Engine ist die Engine selbst (6).
5. [ ] **Aufrufe zwischen Blueprints als Werte:** eine reine Funktion eines anderen Blueprints
   ohne Umweg über einen Schritt (heute: Call on Actor) – damit rufen umgeschriebene Funktionen die
   Regel-Blueprints der Stufe 3 direkt auf, wo das C++ heute über `blueprint_call.h` geht, und
   Funktionen anderer Dateien.
5a. [ ] **Der Zustand des Spiels:** `Game` und die Systeme, die es einmal gibt (Gelände,
   Stadt, Leben, Sitzung), sind Blueprints mit Variablen statt Strukturen; ihre Methoden ändern
   diese Variablen. Kleine Klassen, die es oft gibt, bleiben Strukturen in Listen.
6. [ ] **Die Engine als Knoten:** was die Quellen von der Engine aufrufen – Physik (Körper,
   Gelenke, Abfragen), Kamera, Renderer und Meshes, Netz, Ton, Zeit –, allgemein und für jedes
   Spiel.

   **Plan (13.11.2026).** Rund 21.000 der 28.544 Zeilen warten hierauf: `Game` und fast jede
   Klasse mit Zustand hält einen Zeiger auf die Welt der Physik, den Renderer oder den Mixer und
   ruft sie auf. Die Quellen rufen 154 Funktionen der Engine, die ihre Header nur deklarieren
   (`physics::World` 39, `GameWorld` 21, Netz 13, `Mixer` 10, `Renderer` 9, Meshes bauen 10 …).
   - **Ein Knoten je Funktion.** Was ein Header der Engine deklariert und nicht selbst definiert,
     ist ein Knoten: `World::cast_ray` ist `world.cast_ray`, in C++ `world_cast_ray(welt, von,
     nach)`. Eine `const`-Methode und eine freie Funktion ohne Seiteneffekt ist ein Wert, alles
     andere ein Schritt; was eine Funktion durch einen Parameter schreibt (`std::vector<u64>& out`),
     ist ein weiterer Ausgang. Was Rümpfe im Header hat, wird wie bisher umgeschrieben.
   - **Erzeugt aus den Headern** (`tools/engine_api.py`, mit dem Baum des Compilers wie der
     Konverter): die Tabelle der Funktionen mit ihren Pins (`src/game/engine_api.gen.cpp`), die
     Funktionen der Blueprint-Klasse (`include/kern/game/engine_nodes.gen.h`) und der Verteiler,
     der einen Aufruf mit seinen Werten an die Funktion der Engine gibt. Eine Funktion, deren Typen
     keinen Platz haben (ein Callback), bekommt keinen Knoten und wird genannt.
   - **Ein Objekt der Engine ist ein Handle:** Ein Zeiger oder eine Referenz auf eine Klasse der
     Engine mit eigenem Innenleben (`physics::World*`, `Renderer*`, `Mixer*`) ist im Blueprint eine
     ganze Zahl, die der Host vergibt; sie ist der erste Eingang der Knoten dieser Klasse. Schlichte
     Strukturen der Engine (`Pose`, `BodySettings`, `RayHit`) sind Strukturen, die der Blueprint
     deklariert – der Pin nennt den Namen.
   - **Alle Stufen gehen durch eine Tür:** `logic::Host::engine(function, in, out)`. Interpreter,
     JIT und Klasse rufen dieselbe Funktion des Hosts mit denselben Werten; das Spiel bindet dort
     die echte Engine, ein Test einen Stellvertreter.
   - **Der Beweis** bleibt Bit für Bit: Der Quelltext im Test läuft gegen Stellvertreter-Klassen
     der Engine (erzeugt), die jeden Aufruf mit seinen Argumenten aufzeichnen und die Antwort
     würfeln (aus der Form des Ausgangs, die die Tabelle nennt); der Blueprint läuft gegen einen
     Host, der dasselbe tut. Verglichen werden das Ergebnis und die Aufzeichnung: dieselben Aufrufe,
     in derselben Reihenfolge, mit denselben Bits. Reine Funktionen der Engine (Meshes bauen,
     Klänge rechnen) ruft der Test auf beiden Seiten echt auf.
   - Reihenfolge: (a) `Host::engine`, Tabelle, Knoten und Klassen-Funktionen in der Engine, mit
     Tests der Engine; (b) der Generator über alle Header; (c) der Konverter: Handles, Aufrufe als
     Knoten, Stellvertreter im Test; (d) der Verteiler auf die echte Engine – Voraussetzung für
     Stufe 5.
   - **Stand (13.11.2026, 12:45).**
     - [x] (a) + (b): Die Engine hat die Knoten. `tools/engine_api.py` liest 17 Header (Physik,
       Renderer, Meshes, Ton, Netz, Spielwelt, Jobs, App) und schreibt die Tabelle
       (`kern/src/logic/engine_api.gen.cpp`), die Funktionen der Blueprint-Klasse
       (`kern/include/kern/logic/engine_nodes.gen.h`) und den Fall der Engine-Tests
       (`kern/tests/engine_case.gen.h`): 540 Funktionen sind Knoten, 54 warten (Zeiger, durch die
       die Engine schreibt; Typen mit eigenem Innenleben als Wert) – seit 14.11.2026, 06:00, neu
       erzeugt nach dem Stand der Header: 531 Knoten, 63 warten, und die Pins nennen die Typen
       der Engine bei dem Namen, den jeder Typ in einem Blueprint hat (`physics_Body`,
       `game_PlayInput` – davor `Body`, und bei gleichen Namen `Shape_2`). Ein Zeiger auf Daten, die nur
       gelesen werden (`const Vec3* rotation`, `const f32* samples` mit ihrer Anzahl daneben), ist
       die Liste dieser Daten – leer für `nullptr`. Die Tür ist `logic::Host::engine`; der
       Stellvertreter der Tests ist `logic::EngineStandIn` (antwortet aus der Form der Ausgänge,
       abhängig vom Aufruf und davon, wie viele vor ihm kamen, und hält jeden Aufruf fest). Die
       Engine prüft jeden Knoten ihrer Bibliothek in jeder Stufe: Der erzeugte Blueprint „Engine"
       ruft jede dieser Funktionen einmal, im Interpreter und als kompilierte Klasse.
     - [x] (c) Der Konverter schreibt Engine-Aufrufe als diese Knoten (eingeschaltet seit 13.11.,
       15:55): 353 Funktionen, 2.682 Zeilen, 58 Dateien, 511 Vergleiche. Was er dabei
       tut: Ein Zeiger oder eine Referenz auf ein Objekt der Engine, dessen Daten keine Struktur
       sein können, ist ein `Int` (Handle; `nullptr` ist 0). Jeder Engine-Aufruf ist ein eigener
       Schritt vor der Anweisung, in der er steht – er läuft genau einmal, wo C++ ihn ruft; ein
       Wert geht in eine lokale Variable, ein Schritt mit Ausgängen in das Glied des Knotens
       (`struct { RayHit result = …; } n12;`). Steht er in einem Teil eines Ausdrucks, den C++
       nicht immer auswertet (`a && w->valid(b)`, `c ? x : y`), wird daraus ein `if`, das eine
       Variable setzt. Eine Funktion, die einen Schritt der Engine enthält, ist nicht „pure": Wer
       sie ruft, ruft sie als Schritt (`n12 = Car_reapply(…);`, gelesen wird `n12.Result`) und ist
       dann selbst so eine Funktion. Die Pins müssen die der Tabelle der Engine sein, sonst wartet
       die Funktion.
     - [x] (c) Der Test dazu ist geschrieben: Für jede Klasse der Engine, von der der Quelltext
       ein Objekt hält, hat der Test eine Stellvertreter-Klasse (`TestWriter.stand_ins`) mit genau
       den gerufenen Methoden – Signatur aus dem Header, in den Typen des Tests. Jede Methode gibt
       ihre Argumente als Werte an den Stellvertreter der Engine (`kern::converted::engine_call`) und
       nimmt die Antwort zurück (`take` je Struktur, das Gegenstück zu `arg`). Objekte würfelt der
       Test aus einem kleinen Vorrat (`kern::converted::engine_object`, Handle 1..6). Der Host der
       Blueprints im Test hat denselben Stellvertreter. `Tally::take` vergleicht zusätzlich die
       drei Aufzeichnungen (Quelltext, Interpreter, Klasse): dieselben Aufrufe in derselben
       Reihenfolge mit denselben Bits; die erste Abweichung nennt er.
     - [x] (c) Eingeschaltet. Dabei festgelegt:
       - Eine Funktion wird nur geschrieben, wenn ihr Test sie vergleicht. Was der Test noch nicht
         vergleichen kann, wartet mit Grund – und mit ihr, was sie ruft (die Datei wird ohne sie
         noch einmal umgeschrieben). Fällt die Definition einer Methode aus dem Test, fällt ihre
         Deklaration mit: Was sie ruft, übersetzt dann nicht, statt nicht zu linken.
       - Ein Quelltext, der außerhalb einer Liste liest, hat verlassen, was C++ festlegt; tut er
         das in einer Schleife weiter (bis zu einer Länge, die es nicht gibt), liefe er endlos.
         Nach zehntausend solchen Lesern gibt der Test den Aufruf auf und würfelt neu
         (`kern::converted::open_read`).
       - Offen (wartet mit Grund): `pistol` (Feld-Zuweisung im Test), drei Funktionen mit
         `std::initializer_list<…>` als Argument, `Jet::step` und `PeopleArt::projectile` (ihr
         Quelltext mischt in `?:` eine Zahl mit einer Vektor-Komponente), Methoden schlichter
         Engine-Strukturen, die nur die Engine definiert (`MeshData::as_input`), Engine-Objekte,
         die eine Klasse als Wert hält.
     - [ ] (d) **Volle Geschwindigkeit im Export:** In der exportierten Klasse ruft die Funktion
       eines Engine-Knotens die Funktion der Engine direkt und typisiert
       (`world_of(welt)->cast_ray(a, b)`), ohne Werte zu verpacken; die Tür bleibt für Interpreter
       und Tests. Derselbe Generator schreibt das. Vor dem Umschalten der ersten Datei.
   - **Kein Zwischenspeicher im Konverter.** Jeder Lauf liest den Syntaxbaum frisch vom Compiler
     und übersetzt jeden Test neu – ein Baum zu einem anderen Stand der Header ist ein anderer Baum.

### 5 – Umschalten
Eine Datei schaltet um, sobald sie ganz durchläuft: Ihr C++ wird gelöscht, das Spiel läuft auf
ihrem Blueprint, und ihre bisherigen Tests prüfen den Blueprint. Bis dahin ist das C++ die Quelle,
aus der der Konverter den Blueprint schreibt, und der Vergleichstest hält beide gleich.

**Wie (festgelegt 18.11.2026).** Das übrige C++ ruft eine umgeschaltete Datei als ihre Klasse –
direkt, typisiert, mit den Typen des Blueprints:

- **Wo sie steht.** Der Blueprint einer umgeschalteten Datei steht im Level im Ordner „Program“
  (die übrigen im Ordner „Source“, die Regeln in „Rules“). „Source“ gehört dem Konverter: Ein
  voller Lauf schreibt dort alles neu und verwirft, was er nicht mehr schreibt. Ein Blueprint eines
  anderen Ordners ist eine Quelle für sich – der Lauf schreibt ihn nicht und verwirft ihn nicht;
  was er von den Bibliotheken in „Source“ benutzt (Typen wie die Zeile einer Liste von Listen,
  Funktionen), schreibt der Lauf weiter, sonst bleibt das Level, wie es war, und der Lauf sagt,
  was fehlt (`tools/cpp_to_blueprint.py`, `kept_by_others`).
- **Ein Typ.** Das Spiel nimmt die Typen der Klasse – einen Typ je Struktur, keinen zweiten des
  Spiels daneben, keine Umwandlung von Strukturen oder Listen je Aufruf; eine Referenz bindet
  direkt (`blueprints::qr_code::qr_Code code;` und `encode(text, code)`). An der Grenze zu C++,
  das noch nicht umgeschaltet ist, bleiben nur einzelne Zahlen (siehe „Zahlen an der Grenze“:
  hinein `rules::decimal`, heraus `static_cast<f32>`; eine ganze Zahl ist ein `Int`, das jede
  ganze Zahl von C++ nimmt und gibt). Die Grenze verschwindet, wenn der Aufrufer umschaltet.
- **Ein Header aus dem Projekt.** `tools/blueprint_cpp.sh --project level/spawncity.kproject level.klevel
  src/level_blueprints.cpp src/level_blueprints.h` – derselbe Generator, der alle Blueprints als Klassen schreibt –
  schreibt die Klassen der Blueprints des Projekts (des Programms; nie nach einem Ordnernamen) und der Bibliotheken, die sie benutzen, in den
  Header: je einmal, unter ihren Namen im Namensraum `blueprints` (`blueprints::qr_code_cpp`), dazu
  `blueprints::bind`. `build.sh` und `tests/run_tests.sh` schreiben ihn; der Konverter mit
  `--classes src/level_blueprints.h` ebenso, bevor er die Quellen liest.
- **Ein Objekt je Klasse, einmal gebunden.** Das Objekt ist das, als das die Logik des Levels den
  Blueprint ausführt: `blueprints::bind(logic)` bindet beim Start jede Klasse an die Instanz, die
  als sie läuft (`kern::logic::bind_blueprint`, `kern/logic/blueprint_class.h`, einmal gesucht);
  danach ist jeder Aufruf ein gewöhnlicher Aufruf einer Methode:
  `kern::logic::blueprint<blueprints::qr_code_cpp>().encode(text, code)`. Nichts wird beim Namen
  nachgeschlagen, kein Wert verpackt, kein Actor je Aufruf gesucht.
- **Die Schleifengrenze** (`Runtime::budget`) setzt das Spiel wie der Test: `rules::kLoopBudget`
  (`blueprint_call.h`) – die Funktionen des Spiels schleifen lange (ein Code Bit für Bit, ein Klang
  Abtastwert für Abtastwert). Der Vergleichstest, der Differenztest und das Spiel nehmen dieselbe.
- **Die Tests der Datei** prüfen den Blueprint: Sie binden die Klasse an eine Laufzeit, in der der
  Blueprint läuft (`kern::test::BlueprintRun`), und rufen sie wie das Spiel. Ihr Vergleichstest
  (`tests/converted/test_<datei>.cpp`) entfällt mit dem C++, mit dem er verglich.
- **Zahlen:** Die Datei rechnet jetzt in den Zahlen der Sprache (64 Bit) – was das Original
  rechnet. Wo ein Test deshalb einen anderen Wert sieht, wird er nicht weich gemacht: Die Stelle
  wird mit beiden Werten gemeldet; das Maß ist spawncity.de.

Umgeschaltet:
- [x] **`qr_code`** (`qr_code.h`, `qr_code.cpp`): die Blueprints `qr_code` (die Struktur `qr_Code`,
  `Code_dark`) und `qr_code_cpp` (der Kodierer: `encode`, `read_format`). Das Spiel ruft sie im
  Befehl `qr` (`game_net.cpp`), der Test `mp_qr_code_structure` prüft den Blueprint.

- **Das gebaute Spiel** trägt, was es ausführt: `build.sh` bettet das Level ohne „Source“ ein
  (`tools/embed_level.py --without Source`), aber mit den Bibliotheken, die die bleibenden Blueprints
  benutzen (`uses`, auch mittelbar: `qr_code_cpp` ruft `shapes`); Header und Klassen entstehen aus
  diesem Level.
- **Ein Objekt der Engine, das ein anderer Blueprint ist** (seit 25.11.2026): `&sc::facades()` – der Getter des
  einen Objekts eines Zustands, der eine Schnittstelle der Engine implementiert – ist, wo die Engine ein solches
  Objekt nimmt, dessen Handle: `func_engine_object(actor_find("Facades"))` (Knoten Engine Object of Blueprint). Ein
  Array von Zeigern auf Objekte der Engine ist eine Liste ihrer Handles. Eine statische lokale Variable einer Methode
  des Zustands, deren Anfang berechnet wird (`static ShaderExtension* ext[2] = {&a(), &b()};`), ist eine Variable des
  Blueprints mit einem Bool `<name>_met` daneben: beim ersten Durchlauf der Deklaration bekommt sie ihren Anfang –
  wie C++ ihn dann berechnet (SpawnCityApp::extensions).
- **Der Konverter liest eine Klasse aus dem Level** (seit 25.11.2026): Eine Funktion des übrigen C++,
  die eine umgeschaltete Datei ruft, wird wie jede andere geschrieben. Ein Typ der Klasse
  (`blueprints::qr_code::qr_Code`) ist der Typ dieser Bibliothek mit den Feldern und Defaults, die
  das Level hat; ein Aufruf `kern::logic::blueprint<blueprints::qr_code_cpp>().encode(t, c).Result`
  ist `qr_code_cpp::encode(t, c)` – Eingänge, Referenzen und Result wie der Blueprint sie hat. Die
  Typen der Sprache, wie eine Klasse sie hält (`Int`, `U8`, `Text`, `List`, `Fixed`), sind die
  Typen der Notation; was C++ zwischen ihnen und seinen Zahlen umwandelt, ist dieselbe Umwandlung
  (`Sized<T>(x)` wie `static_cast<T>(x)`). Der Vergleichstest lässt die gerufenen Klassen laufen und
  bindet sie an die Logik der Quelle (`bind_blueprint<blueprints::X>(bp.source_logic())`).
  Benannte Grenzen (die Funktion wartet mit dem Grund): eine Klasse, die etwas hält (nur eine
  Bibliothek wird direkt gerufen); eine Funktion mit mehreren Ausgängen; Map, Set und Callback in
  einer Klasse; ein Typ einer Bibliothek aus „Source“ in einer Klasse; Konstanten einer Klasse.
- **Geschwindigkeit** ist kein Tor fürs Umschalten (Chris, 25.11.2026): Sie wird am Ende optimiert;
  je umgeschalteter Datei wird sie gemessen und notiert (`qr_code`: encode v5 C++ 36–47 µs, Klasse
  730–970 µs, Messung 18.11.).

Was das Umschalten der übrigen Dateien braucht:
- Die Aufrufer einer Datei ändern sich mit ihr (Typen und Aufrufe der Klasse statt des C++) – sie
  stehen fast alle in Teilen von `Game`, die noch warten; wer eine Datei umschaltet, ändert sie mit.
- Dateien, die die Engine rufen, brauchen die Engine-Aufrufe direkt in der Klasse (Schritt 6 (d)).

### 6 – Das Projekt laden
Das Projekt ist die Datei des Levels: `level/spawncity.klevel` mit den Actors, ihren Blueprints,
den Typen des Projekts und den Daten – dazu das Seitenmodul (`web/`: Ansicht, Menüs, Ton).

- [x] Der Editor öffnet die Datei wie jedes Level (Kern Studio: Open); jeder Blueprint ist im
  Blueprint-Editor als Graph und als C++ zu sehen und zu ändern.
  **25.11.2026:** `kern/tests/e2e/blueprint_e2e.mjs` öffnet das ganze Projekt – alle 175 Blueprints (109.289 Knoten),
  keiner über 20 s; der langsamste, Game (36.373 Knoten, 823 Funktionen), in 15,5 s (CI 45662141502). Davor hing der
  Editor an Game: sein Zustand suchte je Pin alle Drähte und lief je Aufruf alle Funktionskörper ab. Jetzt: ein
  Verzeichnis der Drähte und ein Gang über alle Körper (`Graph::bodies`); ein Blueprint über 2.000 Knoten zeigt den
  Körper einer Funktion auf einmal (Blätter: `logicSheet`, `logicReveal`, `logicFind`), die Listen, die alle Knoten
  teilen, stehen einmal im Zustand (Test `studio_blueprint_sheets`). Offen für den Schritt Geschwindigkeit: die Prüfung
  des mit seinen Bibliotheken verknüpften Blueprints bei jedem Zustand (der Rest der 15 s von Game).
- [x] `tools/blueprint_cpp.sh level.klevel out.cpp` schreibt die Blueprints als Klassen;
  `tools/export_game.sh level.klevel spiel.html` baut daraus das eigenständige Spiel.
- [ ] Das Projekt nennt sein Seitenmodul und die Einstellungen der Laufzeit (Schleifenwächter,
  Schrittweite), damit der Export des Editors ohne `build.sh` auskommt.
- [ ] Solange noch C++ in `src/` steht, baut `build.sh` beides zusammen: das Level mit seinen
  Blueprints als Klassen und das restliche C++.
- [ ] Der Export des Editors ist das Drop-in für spawncity.de (CI vergleicht); `src/` ist leer und
  wird gelöscht.

## Regeln für jeden Schritt
- Es gibt zu jeder Zeit genau eine Quelle einer Regel oder eines Systems. Für die Regeln der
  Stufe 3 ist das der Blueprint. Für eine Datei, die der Konverter noch nicht ganz schreibt, ist
  es ihr C++: Der Blueprint daneben ist daraus erzeugt (nie von Hand geändert) und durch den
  Vergleichstest an das C++ gebunden, bis die Datei umschaltet.
- Werte und Verhalten bleiben die des Originals; die bestehenden Tests wandern mit und prüfen
  danach den Blueprint.
- Box3D wird nicht getunt; Physik bleibt nach `kern/docs/physics.md`.
- Die Engine und die Blueprint-Sprache bleiben allgemein: Was hier dazukommt – Knoten, Typen,
  Fähigkeiten der Sprache –, ist für jedes Spiel gebaut, nicht für SpawnCity. Code von SpawnCity
  wandert nicht in die Engine. Was nur
  SpawnCity ist (Werte, Regeln, Inhalte), steht im Projekt: in seinem Level, seinen Blueprints
  und seinen Daten.
