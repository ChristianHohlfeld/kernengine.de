# Blueprints als C++: die zweite Schreibweise

Ein Blueprint und sein C++-Text sind **dasselbe in zwei Schreibweisen**. Jeder Knoten ist genau
eine Anweisung oder genau ein Ausdruck; jede Anweisung und jeder Ausdruck des Textes ist genau ein
Knoten. Der Weg vom Graphen zum Text und der Weg zurück sind beide vollständig und verlustfrei –
nichts wird zur Laufzeit in einer Knoten-Registry nachgeschlagen, nichts geht beim Hin- und
Herwandeln verloren.

Gespeichert wird der Blueprint (im Level, `.klevel`). Das C++ ist die zweite Ansicht derselben
Sache: Man kann sie lesen und ändern, und was man ändert, ist der Blueprint.

```
kern/include/kern/logic/logic.h      to_cpp, from_cpp, apply_cpp, canonical, same_blueprint, cpp_name_ok, cpp_problem, cpp_names, native_ready
kern/include/kern/logic/blueprint.h  wogegen der Text kompiliert: kern::Blueprint, kern::Node, kern::formula, kern::to, KERN_PURE, KERN_LAYOUT
kern/include/kern/logic/blueprint_class.h  wie das C++ eines Programms einen Blueprint direkt als seine Klasse ruft: bind_blueprint, blueprint<T>()
kern/include/kern/logic/nodes.h      was die Knoten rechnen, als typisierte Funktionen – für den Interpreter und für den Text dieselben
kern/include/kern/game/blueprint_nodes.h  dasselbe für die Gameplay-Knoten (kern::game::nodes) und ihre Aufrufe in der Klasse
kern/src/logic/notation.cpp          Shape (was steht wo), Writer (Graph → Text), Reader (Text → Graph)
kern/src/game/logic_node_shapes.cpp  die Gameplay-Knoten, wie die Bibliothek sie kennt: Namen, Pins, Einstellungen (braucht nichts vom Spiel)
kern/src/game/logic_nodes.cpp        was die Gameplay-Knoten tun (kern::game::nodes), an ihre Knoten gebunden
kern/src/studio/logic_edit.cpp       logicCpp, logicCppApply (die C++-Ansicht des Editors)
kern/tests/test_main.cpp             logic_notation_*, studio_logic_cpp_view, logic_native_blueprints, game_blueprints_as_classes (der Beweis, siehe unten)
kern/tests/blueprint_native.h        die Fälle des nativen Tests: Blueprints, Aufrufe, der erzeugte Treiber
kern/tests/game_cases.h              zwei Levels, deren Blueprints jeden Gameplay-Knoten benutzen, mit ihren Szenarien
kern/tests/game_native_test.cpp      spielt sie im Interpreter und als Klassen und vergleicht
tools/blueprint_cpp.cpp, .sh         die Blueprints eines Levels als C++-Klassen, die ein Spiel einbindet (die eines Ordners, die es direkt ruft, in einem Header)
tools/export_game.sh, .mjs           der native Export: ein Level als Spiel, die Klassen einkompiliert
```

| Funktion | Bedeutung |
|---|---|
| `to_cpp(graph, name, text)` | Der Blueprint als C++, in der einen kanonischen Form. |
| `from_cpp(text, graph)` | Der Blueprint, der dieser Text ist. Was nicht zur Schreibweise gehört, wird mit Zeile, Spalte und Grund abgelehnt. |
| `apply_cpp(text, vorher, graph)` | Der Text als Änderung an einem Blueprint: Ohne Layout-Block behält jeder Knoten, den es noch gibt, Id, Platz und Kommentar; neue bekommen neue Ids und stehen neben ihrem Vorgänger. |
| `canonical(graph)` | `from_cpp(to_cpp(graph))`: derselbe Blueprint in der Form, die sein Text ergibt. |
| `same_blueprint(a, b)` | Derselbe Blueprint – Knoten für Knoten, Draht für Draht, Wert für Wert –, egal in welcher Reihenfolge gespeichert. |
| `cpp_problem(graph)` | Warum ein Graph nicht als C++ geschrieben werden kann (leer: er kann). `check()` meldet dasselbe als Fehler. |
| `cpp_names(graph)` | Für Levels von früher: benennt um, was kein C++-Name ist („Ball Seen“ → `BallSeen`), samt allen Verwendungen. Läuft beim Laden eines Levels. |
| `native_ready(graph, warum)` | Kann ein C++-Compiler den Text dieses Blueprints ausführen, so wie er dasteht? Ja, wenn er fehlerfrei kompiliert und jeder seiner Knoten eine Funktion von `blueprint.h` ist (`NodeDef::native` – in Kerns Bibliothek jeder). |
| `cpp_class_name(owner, graph)` | Der Klassenname für den Blueprint eines Actors: sein Name als C++-Name, den nichts in der Klasse trägt. |
| `native_glue(graph, name, text)` | Der Kleber hinter dem Text: macht die Klasse für die Engine beim Namen erreichbar (`logic::NativeBlueprint`) und meldet sie unter dem Hash des Graphen an; gibt dem C++ des Programms ihr Objekt (`NativeBlueprint::object`, siehe „Aus C++ direkt“). Kein Teil der Schreibweise. |

## Stand

- **Fertig:** die Schreibweise in beide Richtungen, für jeden Knotentyp der Bibliothek, mit den
  Regeln, die sie braucht, und dem Beweis als Test.
- **Fertig:** die C++-Ansicht im Editor (siehe unten): ansehen, ändern, anwenden.
- **Fertig für die ganze Knotenbibliothek, samt Schleifenwächter:** Der Text wird von einem
  C++-Compiler ausgeführt, so wie er dasteht (siehe „Vom Compiler ausgeführt“) – Variablen,
  Funktionen, Formeln, alle Wert-Knoten, Branch, Sequence, Schleifen, Do Once, Do N, Gate, Flip
  Flop, die Switches; alle Events, Call Event, Print, Game Time; Delay, Retriggerable Delay,
  Tween; State Machines; Random; **und alle Gameplay-Knoten** – Actors, Physik, Kampf, Effekte,
  die Events des Spiels, die Roboter. Jeder Knoten ist eine typisierte Funktion; nichts wird zur
  Laufzeit nachgeschlagen. Es gibt keinen Knoten mehr, den ein Compiler nicht ausführt.
- **Fertig: Das Spiel führt diesen Text aus.** Der Build schreibt die Blueprints eines Levels als
  C++-Klassen in eine Quelle des Spiels (`tools/blueprint_cpp.sh`); `logic::Runtime` lässt einen
  Graphen, dessen Klasse im Programm steckt, als diese Klasse laufen (Stufe „native C++“).
  SpawnCitys Regel-Blueprint „Wanted“ läuft so im ausgelieferten Spiel.
- **Fertig: Maps, Sets und Int64.** `Map<Int, Float>`, `Set<Text>` in der Reihenfolge, in der ihre
  Schlüssel kamen (`kern::Map`, `kern::Set`), und 64 Bit wie `u64`/`i64` von C++ (`Int64`) – als
  Typen von Variablen, Feldern, Pins und lokalen Variablen, mit ihren Knoten, in jeder Stufe
  dasselbe (siehe „Maps und Sets“, „Int64“).
- **Fertig: ein C++ je Blueprint.** Den früheren Export (eine Schleife über Knotennummern, die in
  die Knoten-Bibliothek zurückrief) gibt es nicht mehr.
- **Fertig: der native Export.** `tools/export_game.sh level.klevel spiel.html` schreibt ein Level
  als eigenständiges Spiel, dessen Engine-Modul für dieses Level gebaut ist: alle Blueprints als
  ihre C++-Klassen, voll optimiert. Die Seite ist die, die „Package Game“ im Editor schreibt.
- **Fertig: Listen und „For Each“.** Ein Pin oder eine Variable kann eine Liste von Werten eines
  Typs sein (`List<Float>`, `List<Text>` …). Die Wert-Knoten lesen eine Liste, die Schritte ändern
  eine Listen-Variable, For Each geht durch eine Liste – in beiden Schreibweisen und in jeder
  Stufe gleich (siehe „Listen“).
- **Fertig: Aufzählungen (Enums).** Ein Blueprint deklariert eigene Typen mit benannten Werten
  (`KERN_ENUM(Mode, Closed, Opening, Open);`). Eine Variable, eine Liste, die Ein- und Ausgänge
  einer Funktion und Pins können von so einem Typ sein; ein Wert ist genau einer der Werte –
  weder Zahl noch Text. Sieben Knoten arbeiten damit, darunter Switch on Enum mit einem Weg je
  Wert – in beiden Schreibweisen und in jeder Stufe gleich (siehe „Aufzählungen“).
- **Fertig: Strukturen (Structs).** Ein Blueprint deklariert eigene Typen mit benannten Feldern
  (`KERN_STRUCT(Weapon) { Text Name = ""; Float Damage = 10.0; };`). Ein Feld ist ein Wert-Typ,
  eine Aufzählung, eine weiter oben deklarierte Struktur oder eine Liste davon. Eine Variable,
  eine Liste, die Ein- und Ausgänge einer Funktion und Pins können von so einem Typ sein. Make
  baut einen Wert aus seinen Feldern, Break gibt die Felder – in beiden Schreibweisen und in
  jeder Stufe gleich (siehe „Strukturen“).
- **Fertig: Konstanten.** `KERN_CONST Float Gravity = 9.81;` wird gelesen wie eine Variable und
  nie geändert – die Prüfung meldet jeden Knoten, der es täte. Auch eine Bibliothek hat sie.
- **Fertig: Bibliotheken.** Ein Blueprint, der nichts behält, wird von anderen benutzt: Sie haben
  seine Typen und rufen seine Funktionen direkt – `Workshop::skid(Spare[i], 1.0);` –, auch mit
  Referenzen. Jede Funktion steht einmal im Projekt (siehe „Bibliotheken“).
- **Fertig: Lesen kopiert nicht (in der Klasse).** Get Item und Break geben den Eintrag, wie er
  dasteht (`list_get<T>` und `struct_break<S>` sind in der Klasse `const T&`), Find, Contains und
  Remove Item vergleichen ohne Kopie. Die Bedeutung ist die von Werten – in jeder Stufe dieselbe.
- **Fertig: Referenz-Eingänge.** Ein Eingang einer Funktion kann der Platz sein, den der Aufruf
  nennt – `void Skid(Wheel& wheel)`, aufgerufen `Skid(Cars[i].Wheels[j]);` –, zum Ändern oder
  (`const Wheel&`) zum Lesen, ohne Kopie; mit der Regel, dass ein gehaltener Eintrag bleibt, wo er
  ist (siehe „Referenz-Eingänge“).
- **Fertig: Plätze.** Eine Variable, ein Feld davon, ein Eintrag einer Liste darin – beliebig
  tief – wird gelesen, gesetzt, erhöht und als Liste geändert, wo es steht:
  `Cars[i].Wheels[j].Slip += 0.1;`. Kein Herauslesen und Zurückschreiben, in keiner Stufe; ein
  Platz neben einer Liste ist ein eigener Eintrag mit den Defaults, von dem nichts bleibt (siehe
  „Plätze“).
- **Die Stufen stimmen überein:** Was Interpreter, JIT und Klasse verschieden taten – Funktionen,
  die über Events wieder aufgerufen werden, die Tiefe von Events und Werten, ganze Zahlen an
  ihren Enden, der Stapel des JIT –, ist gleichgezogen (28 Tier-Fälle, in jeder Stufe dasselbe).

## Im Editor

Im Blueprint-Editor öffnet **C++** in der Toolbar die zweite Ansicht desselben Blueprints: sein
Code, ohne den Layout-Block (wo die Knoten stehen, bleibt beim Graphen).

- Der Text folgt dem Graphen: Undo, ein umbenannter Pin, ein anderer Blueprint – die Ansicht zeigt
  immer, was der Blueprint gerade ist, solange man nicht darin tippt.
- **Apply** (Ctrl+Enter) macht den Text zum Blueprint, als ein Undo-Schritt. Knoten, die es noch
  gibt, behalten Id, Platz und Kommentar; neue stehen neben ihrem Vorgänger. Danach zeigt die
  Ansicht den Text in der kanonischen Form.
- Was sich nicht lesen lässt, wird nicht angewendet: Die Fehlerzeile nennt Zeile, Spalte und
  Grund, ein Klick setzt den Cursor dorthin. **Reset** verwirft die Änderungen.
- Neben dem Namen steht, dass ein C++-Compiler diesen Text ausführt, so wie er dasteht („runs as
  compiled C++“) – das gilt für jeden Blueprint, der fehlerfrei kompiliert.
- **Download** lädt die Quelle, die ein Spiel-Build für diesen Blueprint kompiliert: seine eigene
  Klasse – der Text und dahinter der Kleber (`blueprint_<name>.cpp`, dasselbe, was
  `tools/blueprint_cpp.sh` für ein ganzes Level schreibt). Ein Blueprint, der nicht kompiliert,
  hat kein C++; Download sagt dann, warum.
- Die Klasse heißt wie der Actor, als C++-Name (`cpp_class_name`): „Door 1“ ist `Door1`; heißt
  schon eine Funktion oder Variable darin so, `Door1Blueprint`.
- Kann der Blueprint gerade nicht als C++ geschrieben werden (ein Regelverstoß, siehe unten),
  steht dort der Grund; behoben wird er im Graphen.

## Ein Beispiel

```cpp
struct Demo : kern::Blueprint {
  // ---- variables ----
  /// How hot it is.
  Float Heat = 1.0;
  Int Count = 0;
  Bool Open = false;

  // ---- functions ----
  struct LevelResult { Float Result = 0.0; Bool Hot = false; };
  /// The level for a heat.
  KERN_PURE LevelResult Level(Float heat = 0.0, Float scale = 2.0) {
    if (math_compare<">">(heat, 10.0)) {
      return {kern::formula<f32, f32>([](auto h, auto s) { return h * s; }, heat, scale), true};
    }
    return {0.0, false};
  }

  void Cool(Float by = 1.0) {
    if (math_compare<"<=">(Heat, 0.0)) {
      return;
    }
    Heat = math_sub(Heat, by);
    if (Open) {
      Count += 1;
    } else if (math_compare<">">(Heat, 5.0)) {
      Count += 2;
    }
    debug_print(kern::to<Text>(Count), false);
  }

  // ---- events ----
  KERN_EVENT(on1, event_tick)
  void on1(Float delta) {
    n1 = {delta};
    Cool(delta);
    flow_delay(n9, 0.5, [this] {
      Heat += n1.delta;
    });
  }

  // ---- what nodes give and keep ----
  struct { Float delta = 0.0; } n1;
  kern::Node<9> n9;
};

KERN_LAYOUT(Demo) {
  node(10, 0, 0);
  ...
  next_id(35);
}
```

## Die Abbildung

| Blueprint | C++ |
|---|---|
| der Blueprint | `struct Name : kern::Blueprint { ... };` |
| Aufzählung (mit Beschreibung) | `/// Beschreibung` und `KERN_ENUM(Mode, Closed, Opening, Open);` – im Abschnitt „types“, über den Variablen |
| Struktur (mit Beschreibung) | `/// Beschreibung` und `KERN_STRUCT(Weapon) { Text Name = ""; Float Damage = 10.0; };` – im Abschnitt „types“, nach den Aufzählungen und über den Variablen; jedes Feld steht da wie eine Variable |
| Variable (mit Beschreibung) | `/// Beschreibung` und `Float Heat = 0.0;` |
| Konstante (gelesen wie eine Variable, nie geändert) | `KERN_CONST Float Gravity = 9.81;` – in C++ `static inline const`: eine für die Klasse. Kein Set, kein Add, kein Listen-Schritt, keine Referenz, die sie ändern könnte; von außen (`Instance::set`) nicht setzbar |
| Funktion mit Ausgängen | `struct FnResult { Float y = 0.0; };` und `FnResult Fn(Float x = 1.5) { ... }` |
| Funktion ohne Ausgänge | `void Fn(...) { ... }` |
| Funktion „pure“ (als Wert-Knoten angeboten) | `KERN_PURE` vor der Funktion |
| Make Callback (eine Funktion einer Bibliothek, die die Engine ruft) | `callback<&Lib::fn>(platz)`, Typ `Callback<Float(Float, Float)>` |
| Objekt der Engine (eine Schnittstelle der Engine; kern/docs/engine_object.md) | Typ `Object<kern::App>`, kein Objekt `Object<kern::App>{}` – nie eine Zahl; Liste `List<Object<kern::App>>` |
| Eingang einer Funktion als Wert | `Float by = 1.0` – mit seinem Default |
| Bibliothek (ein Blueprint, der nichts behält) und wer sie benutzt | `struct Workshop : virtual kern::Library { … };` · `struct Garage : virtual kern::Blueprint, virtual Workshop { … };` – Aufruf `Workshop::skid(Spare[i], 1.0);` (siehe „Bibliotheken“) |
| Eingang einer Funktion als Referenz (der Aufruf nennt einen Platz) | `Car& car` – die Funktion ändert den Platz; `const Car& car` – sie liest ihn nur. Im Aufruf steht der Platz: `Drive(Cars[i], 0.5);` (siehe „Referenz-Eingänge“) |
| Typ des Projekts (mehrere Blueprints des Levels haben ihn, alle gleich) | `KERN_PROJECT_ENUM(Mode, Closed, Open);` · `KERN_PROJECT_STRUCT(Door) { Mode State = Mode::Closed; };` – sonst wie `KERN_ENUM` / `KERN_STRUCT` |
| Funktion eines anderen Blueprints | `KERN_EXTERN FnResult Fn(Float x = 1.5);` – wie sie aussieht, ohne Rumpf (mit `struct FnResult { ... };` darüber, wenn sie Ausgänge hat) |
| Call on Actor | `func_call_on<"Fn">(target, kern::out(n7.y), x);` – erst das Target (`Actor{}`: der Blueprint des Levels), dann `kern::out(...)` mit allen Ausgängen in ihrer Reihenfolge als Felder des Members `n7` (oder `kern::out()`, wenn niemand sie liest), dann die Eingänge |
| Get Variable on Actor | `func_get_on<"Speed", Float>(target)` – was die Variable des Namens im Blueprint von Target jetzt hält, als Wert des Typs der Einstellung (die Null des Typs, wo Target keine solche Variable hat oder eine, deren Typ nicht zu ihm wird: „Ein Weg“); ein Wert-Knoten |
| Has Blueprint | `func_has_blueprint(target)` – ob Target (`Actor{}`: das Level) einen Blueprint hat, der läuft (ohne Fehler, nicht gestoppt); ein Wert-Knoten |
| Engine Object of Blueprint | `func_engine_object<kern::App>(target)` – das Objekt der Engine, das der Blueprint auf Target als die Schnittstelle der Einstellung ist (App, ShaderExtension …), als `Object<kern::App>` (kern/docs/engine_object.md) – einmal gemacht, jedes Mal dasselbe. Kein Objekt, und das Log sagt den Grund: Target hat keinen laufenden Blueprint, er implementiert keine oder eine andere Schnittstelle, der Host hat keine Objekte der Engine, der Build hat die Schnittstelle nicht (`Runtime::engine_object`); ein Wert-Knoten |
| Is Valid Object | `object_valid<kern::audio::Mixer>(x)` – verweist es auf ein Objekt der Engine (nicht `Object<…>{}`)? Die Einstellung Class ist jede Klasse der Engine mit Objekten (`engine_classes`); C++ fragt so einen Zeiger (`if (p)`, `p != nullptr`) |
| Same Object | `object_equal<kern::audio::Mixer>(a, b)` – dasselbe Objekt (dieselbe Welt, dasselbe Handle; keins und keins sind dasselbe)? C++ vergleicht so zwei Zeiger (`a == b`) |
| Handle of Object | `object_handle<kern::App>(x)` – sein Handle in seiner Welt als Int (zum Zeigen, zum Zählen): der eine ausdrückliche Übergang zu Int; keine Funktion der Engine nimmt eins, und kein Int wird ein Objekt |
| Function Entry | der Anfang des Funktionsrumpfs; seine Ausgänge sind die Parameter |
| Lokale Variable einer Funktion | `Float Total = 0.0;` als erste Zeilen des Funktionsrumpfs – eine lokale Variable von C++; gelesen und gesetzt wie jede Variable (`Total`, `Total = x;`, `Total += x;`, `Hit.Damage = x;`, `list_add(n7, Seen, x);`) |
| Platz (eine Variable, ein Feld davon, ein Eintrag einer Liste darin – beliebig tief) | wie C++ ihn schreibt: `Cars[i].Wheels[j].Slip` – die Einstellung „path“ des Knotens (`[].Wheels[].Slip`), jeder Index ein Eingang (siehe „Plätze“) |
| Return | `return {wert, wert};` bzw. `return;` |
| Event | `KERN_EVENT(on5, event_custom<"Hit">)` und `void on5(Actor actor, Float value, Text text) { ... }` |
| Begin Play, End Play | `KERN_EVENT(on1, event_begin)` · `KERN_EVENT(on2, event_end)` – End Play läuft einmal, wenn das Spiel endet (`Runtime::end`, `GameWorld::stop`) oder der Actor die Welt verlässt (`Runtime::remove`), und nur, wenn Begin Play gelaufen ist; in jeder Stufe gleich |
| State Machine | `kern::Machine machine3 = machine("Door").state(...).on_event(...).after(...).when(...).automatic(...);` |
| Knoten-Einstellungen (Parameter) | Template-Argumente: `flow_tween<"smooth">`, `event_custom<"Hit">` |
| Einstellung, die einen Typ nennt („Type“ von Select, Reroute, den Listen-Knoten; „Enum“ der Knoten einer Aufzählung; „Struct“ von Make und Break) | der Typ selbst: `logic_select<Float>(pick, a, b)`, `value_reroute<List<Text>>(x)`, `list_make<Vector, "2">(a, b)`, `enum_name<Mode>(wert)`, `struct_make<Weapon>(...)` |
| Eingänge eines Knotens | Funktionsargumente, in der Reihenfolge der Pins |
| unverdrahteter Eingang | der eingetippte Wert als Literal |
| Wert-Knoten (pure) | ein Ausdruck: `math_add(a, b)` |
| Get Variable | der Name der Variablen – oder der Platz, den der Knoten nennt: `Held.Damage`, `Cars[i].Wheels[j].Slip` |
| Set / Add to Variable | `Heat = wert;` / `Heat += wert;` – an einem Platz genauso: `Held.Damage = wert;`, `Scores[i] = wert;`, `Cars[i].Speed += wert;`; wird ihr Ergebnis gelesen: `n5.value = (Heat += wert);` |
| Take Variable | `var_take(Punkte);` – der Platz ist das Argument, eine Variable oder ein Platz in ihr (`var_take(Cars[i].Wheels);`); wird sein Ergebnis gelesen: `var_take(n7, Punkte);` und `n7.value`. Gibt, was am Platz steht, und lässt dort den leeren Wert des Typs (siehe „Übergeben statt kopieren“) |
| Schritt, der eine Liste ändert (Add to List, Insert, Remove, Clear – und in einem Zug: Set Length, Append List, Insert List, Reserve, Copy Bytes) | `list_add(Scores, wert);` – der Platz der Liste ist das erste Argument, eine Variable oder eine Liste darin (`list_add(Cars[i].Wheels, rad);`); wird sein Ergebnis gelesen: `list_add(n7, Scores, wert);` und `n7.index`. Copy Bytes nennt die Zahlen beider Listen als Einstellungen: `list_copy_bytes<"u8", "f32">(Out, 0, Grid, 0, n);` (siehe „Die Bytes eines Werts“) |
| Wert-Knoten auf einer Liste (Length, Get Item, Contains, Find, Lists Equal, Make List) | `list_get<Float>(Scores, 0)`, `list_equal<Int>(Members, Roster)`, `list_make<Text, "2">("a", "b")` – die Einstellung „Type“ ist der Typ der Einträge |
| Schritt, der eine Map oder ein Set ändert (Set at Key, Add Key, Remove Key, Remove Index, Clear, Reserve) | `map_set(Cells, key, wert);`, `set_add(Seen, key);` – der Platz ist das erste Argument; wird sein Ergebnis gelesen: `map_add(n7, Cells, key);` und `n7.added`, `n7.index` (siehe „Maps und Sets“) |
| Wert-Knoten auf einer Map oder einem Set (Length, Has Key, Key At, Find) | `map_find<Int, Float>(Scores, 7).value`, `set_contains<Text>(Words, "a")` – die Einstellungen „Key“ und „Value“ sind die Typen der Schlüssel und Werte |
| Rechnen mit 64 Bit (Int64 Add, Divide Unsigned, Shift Right, Less Unsigned …) | `int64_add(a, b)`, `int64_div_unsigned(a, b)`, `int64_less(a, b)` – was die 64 Bit bedeuten, sagt der Knoten (siehe „Int64“) |
| For Each | `for (auto it9 = flow_for_each<Float>(n9, Scores); it9.next();) { ... }` – im Rumpf `n9.item` und `n9.index` |
| Wert-Knoten einer Aufzählung (Equal, Enum to Text, Text to Enum, Enum to Index, Index to Enum, All Values) | `enum_name<Mode>(State)`, `enum_from_name<Mode>(text).value`, `enum_values<Mode>()` – die Einstellung „Enum“ ist die Aufzählung selbst |
| Make und Break einer Struktur | `struct_make<Weapon>("Bow", Kind::Ranged, 12.0)` – ein Wert je Feld, in der Reihenfolge der Felder; `struct_break<Weapon>(Held).Damage` – das Feld bei seinem Namen |
| Call Function | `Fn(args);` – oder `n14 = Fn(args);`, wenn seine Ergebnisse gelesen werden |
| Function Value | `Fn(args).y` |
| Formel-Knoten | `kern::formula<f32, f32>([](auto a, auto b) { return a * b; }, wertA, wertB)` – die Typen der Eingänge, die Formel als Rumpf (siehe „Formeln“) |
| Umwandlung an einem Draht (Int → Float …) | `kern::to<Float>(wert)` |
| ein Wert, den nach diesem Eingang nichts mehr braucht | `std::move(wert)` – der Draht ist derselbe, der Text reicht den Wert weiter, statt ihn zu kopieren (siehe „Übergeben statt kopieren“) |
| Branch | `if (wert) { ... } else { ... }` |
| Sequence | `{ ... } { ... }` – ein Block je Ausgang |
| For Loop (jeder Schleifen-Knoten) | `for (auto it12 = flow_for(n12, 0, 9); it12.next();) { ... }` – danach folgt „Completed“ |
| While Loop | `while (loop(wert)) { ... }` – danach folgt „Completed“ |
| Knoten, der entscheidet, ob es weitergeht (Do Once, Gate, Do N) | `if (flow_do_once(n7, "exec", false)) { ... }` |
| Knoten mit mehreren Wegen (Switch, Flip Flop) | `switch (flow_flip_flop(n13)) { case 0: { ... } break; case 1: { ... } break; }` |
| Switch on Enum | `switch (flow_switch_enum<Mode>(State)) { case Mode::Closed: { ... } break; ... }` – die Fälle sind die Werte der Aufzählung, bei ihren Namen; der Text hat einen für jeden Wert |
| Knoten, der wartet (Delay, Tween) | `flow_delay(n8, 0.5, [this] { ... });` – was danach läuft, ist ein Lambda |
| Schritt, der einfach weitergeht | `debug_print(text, true);` |
| was ein Knoten gibt und anderswo gelesen wird | Member `struct { Float value = 0.0; } n12;`, gelesen als `n12.value` |
| was ein Knoten sich merkt (Schleifenindex, Do Once, Wartezeit, Zufallsfolge) | Member `kern::Node<12> n12;` bzw. `struct : kern::Node<12> { Int index = 0; } n12;` |
| was ein Schritt einer Funktion gibt oder eine ihrer Schleifen sich merkt, wo es nur der Weg dieser Funktion nach ihm liest | lokal in der Methode, als erste Zeilen ihres Rumpfs nach den lokalen Variablen: `FnResult n14;`, `struct { Float value = 0.0; } n12;`, `struct : kern::Node<9> { Int index = 0; } n9;` – jeder Aufruf hat seine eigenen (siehe „Werte eines Aufrufs“) |
| Wert, den mehrere Eingänge lesen | ein Name: `const auto n7 = [&] { return math_add(a, b); };`, gelesen als `n7()` |
| Schritt, zu dem mehrere Drähte führen (oder keiner) | eine eigene Methode `void go9() { ... }`, jeder Draht ist ein Aufruf `go9();` |
| Wert, den niemand liest | `(void)math_add(1.0, 2.0);` in `void detached() { ... }` |
| Position, Kommentar, Kommentarboxen, nächste Id | `KERN_LAYOUT(Name) { node(id, x, y, "Kommentar"); box(...); next_id(n); }` |

Der Name einer Knotenfunktion ist der Knotentyp mit `_` statt `.` (`math.add` → `math_add`).

### Typen und Literale

| Pin-Typ | C++ | Literal |
|---|---|---|
| bool | `bool` | `true`, `false` |
| ganze Zahl fester Breite (siehe „Zahl-Typen“) | `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64` | `12`, `-3`, `200`, `18446744073709551615u` (eine Zahl, die der Typ genau hält; `-9223372036854775807 - 1`) |
| Fließkommazahl (siehe „Zahl-Typen“) | `f32`, `f64` | `0.5f`, `12.0f` (f32), `0.5`, `1e+21` (f64); unendlich/NaN: `std::numeric_limits<f32>::infinity()`, `::quiet_NaN()` |
| Vector | `Vector` | `Vector{1.0, -2.5, 3.0}` (drei `f32`: `kern::Vec3`) |
| Vector2 | `Vector2` | `Vector2{1.0, -2.5}` (zwei `f32`: `kern::Vec2` – seine Knoten `vector2_make`, `vector2_break`, `vector2_add`, `vector2_sub`, `vector2_scale` rechnen, was seine Operatoren in `kern/math/math.h` rechnen; `dot`, `cross`, `length` eines `Vec2` sind die der Engine: `engine_dot` …) |
| Text | `Text` | `"a \"b\"\n"` (Escapes `\n \t \r \" \\` und oktal `\ooo`) |
| Actor | `Actor` | `Actor{}` (keiner – das einzige Literal: ein Akteur kommt aus seiner Welt, project.md 7.; Same Actor `actor_equal(a, b)`, Id of Actor `actor_id(a)`) |
| Liste eines dieser Typen | `List<bool>`, `List<i64>`, `List<u8>`, `List<f32>`, `List<Vector>`, `List<Vector2>`, `List<Text>`, `List<Actor>` | `List<f32>{1.0f, 2.5f}`, leer: `List<f32>{}` |
| Aufzählung des Blueprints, Liste ihrer Werte | ihr Name: `Mode`, `List<Mode>` | `Mode::Open`, `List<Mode>{Mode::Closed, Mode::Open}`, leer: `List<Mode>{}` |
| Struktur des Blueprints, Liste davon | ihr Name: `Weapon`, `List<Weapon>` | `Weapon{"Knife", Kind::Melee, 25.0}` – ein Wert für jedes Feld, in der Reihenfolge der Deklaration; `List<Weapon>{Weapon{...}, Weapon{...}}`, leer: `List<Weapon>{}` |
| Map – Werte eines Typs unter Schlüsseln, in der Reihenfolge, in der die Schlüssel kamen (siehe „Maps und Sets“) | `Map<Int, Float>`, `Map<Text, Cell>`, `Map<Kind, List<Float>>` | `Map<Int, Float>{{3, 1.5}, {1, 2.0}}` – die Einträge in ihrer Reihenfolge, je `{Schlüssel, Wert}`; leer: `Map<Int, Float>{}` |
| Set – Schlüssel in der Reihenfolge, in der sie kamen | `Set<Int>`, `Set<Int64>`, `Set<Text>` | `Set<Text>{"a", "b"}`, leer: `Set<Text>{}` |
| Liste fester Länge – der Typ eines **Platzes**: einer Variablen, eines Felds, eines Ein- oder Ausgangs, einer lokalen Variablen (siehe „Listen fester Länge“) | `Fixed<Float, 16>`, `Fixed<Weapon, 4>` | `Fixed<Float, 3>{1.0, 2.5}` – die Einträge bis zum letzten, der nicht null ist: Was nicht dasteht, ist null, wie in C++ (lauter Nullen: `Fixed<Float, 3>{}`); mehr als die Länge ist ein Fehler |

Zahlen stehen in der kürzesten Form, die genau denselben Wert ihres Typs wieder ergibt (`std::to_chars`).
Kein Draht wandelt um: Haben seine Enden verschiedene Typen, ist das ein Fehler des Graphen; eine Umwandlung
ist ein Knoten (`num_cast<f64, i32>(x)`, To Text `num_text<f32>(x)`). Der Wert
einer Aufzählung wandelt sich in nichts um, auch nicht mit `kern::to` (siehe „Aufzählungen“);
für den Wert einer Struktur gilt dasselbe (siehe „Strukturen“).

### Listen

Eine Liste hält Werte **eines** Typs, in ihrer Reihenfolge; der erste Eintrag hat den Index 0. In
C++ ist `List<Float>` ein `std::vector`, dessen `[]` nie neben die Liste greift (`kern::List`,
siehe „Plätze“) – eine Listen-Variable ist ein Member wie jede andere. Jeder Eintrag ist ein
eigenes Objekt, auch ein `Bool` (`std::vector<bool>` packt seine Einträge in Bits, und auf ein Bit
kann nichts zeigen): Darum ist jeder Eintrag jeder Liste ein Platz.

```cpp
List<Float> Scores = List<Float>{1.0, 2.5};
List<Text> Names = List<Text>{};

KERN_EVENT(on1, event_custom<"Hit">)
void on1(Actor actor, Float value, Text text) {
  list_add(Scores, value);
  Total = 0.0;
  for (auto it4 = flow_for_each<Float>(n4, Scores); it4.next();) {
    Total += n4.item;
  }
  if (list_contains<Text>(Names, text)) {
    debug_print(kern::to<Text>(Scores), true);
  }
}
```

- **Eine Liste auf einem Draht ist ein Wert.** Wer sie liest, hat die Liste, wie sie in dem
  Moment war – eine Kopie, kein Verweis. Geändert wird nur ein Platz: Die Schritte Add, Insert,
  Remove Index, Remove Item und Clear nennen den Platz ihrer Liste – eine Variable oder eine
  Liste darin – als Einstellung, und in C++ steht er als erstes Argument (nach `n<id>`), weil
  die Funktion genau diese Liste ändert. Eine ganze Liste setzt man wie jede Variable
  (`Scores = werte;`), einen Eintrag an seinem Platz (`Scores[i] = wert;`).
- **Kein Index führt ins Leere.** Get Item jenseits der Liste gibt den Nullwert des Typs, ein
  Platz neben der Liste (`Scores[99]`) ist ein eigener Eintrag mit den Defaults, von dem nichts
  bleibt,
  Remove Index tut dort nichts, Insert fügt vor dem ersten bzw. hinter dem letzten Eintrag ein,
  Find gibt −1. Es gibt kein Lesen oder Schreiben neben der Liste – in keiner Stufe.
- **For Each geht durch die Liste, wie sie beim Start der Schleife war.** Was der Rumpf mit der
  Variablen tut (hinzufügen, leeren), ändert den Lauf nicht. Der Stand der Schleife gehört dem
  Knoten (`n9`), wie der Index einer For-Schleife: Startet der Rumpf dieselbe Schleife noch
  einmal (über ein Event), läuft die innere ganz, und die äußere ist danach zu Ende.
- **Eine Liste wird nur zu Text.** `kern::to<Text>(Scores)` ergibt `[1, 2.5]`; sonst passt eine
  Liste nur in einen Eingang ihres eigenen Typs, und nichts wird still zu einer Liste. (Eine Liste
  einer Aufzählung wird auch nicht zu Text: die Namen ihrer Werte kennt nur die Aufzählung.)
- **In einem Zug.** Was `std::vector` mit einer Anforderung von Speicher tut, tut ein Schritt:
  `list_resize(Scores, 10, 0.0);` (Set Length: am Ende abgeschnitten oder mit dem Wert
  aufgefüllt – kleiner als 0 ist leer, mehr als 16.777.216 Einträge werden es nicht),
  `list_append(Scores, weitere);` und `list_insert_list(Scores, index, weitere);` (eine ganze
  Liste hinein, in ihrer Reihenfolge – auch die Liste in sich selbst: ihre Einträge, wie sie
  waren), `list_reserve(Scores, 64);` (Platz vorhalten: Nichts, was man lesen kann, ändert sich –
  die Liste wächst danach so weit, ohne noch einmal Speicher anzufordern). Eine Schleife aus
  einzelnen Add wächst mehrmals; darum gibt es diese Schritte.
- **Vergleichen.** Lists Equal sagt, ob zwei Listen eines Typs dasselbe halten: gleich viele Einträge,
  und jeder gleich dem an seiner Stelle – `list_equal<Int>(Members, Roster)`, in C++ das `==` zweier
  `std::vector` (`a != b` ist `logic_not(list_equal<Int>(a, b))`). Verglichen wird wie bei Contains
  und Find Item: Zahlen nach ihrem Wert (ein NaN gleicht nichts), Strukturen Feld für Feld. Gelesen
  wird, wo die Listen stehen – der Vergleich kopiert nichts; eine Liste fester Länge passt wie jede.
  Eine Liste von Strukturen schreibt der Konverter so, wenn das `==` der Struktur in C++ dasselbe sagt:
  `= default`, oder von Hand jedes Feld genau einmal, in der Reihenfolge der Deklaration, mit `&&`
  verbunden (`return x == o.x && y == o.y;`), und jedes Feld selbst so vergleichbar (Zahlen, Flags,
  Aufzählungen, Texte als `std::string`, Vektoren, Listen und Strukturen davon). Ein anderes `==` ist
  das eigene der Struktur und wartet.
- **Ordnen.** Sort List bringt eine Liste an ihrem Platz in eine Reihenfolge, stabil (gleiche Einträge
  behalten ihre): `list_sort<nullptr>(Scores);` nach der eigenen Ordnung der Einträge (Zahlen, ganze
  Zahlen, Flags, Texte, Werte von Aufzählungen, Int64 nach den Bits als `u64`), oder
  `list_sort<&Board::Before>(*this, Scores);` nach einer reinen Funktion des Blueprints, die zwei
  Einträge nimmt (als Wert oder als const-Referenz) und ein Flag gibt: Steht der erste vor dem
  zweiten? `*this` ist das Objekt, auf dem sie läuft – die Klasse, in der der Aufruf steht, auch
  wenn sie eine Bibliothek ist, die andere Blueprints benutzen (deren Funktion kommt dann mit, wie
  eine, die sie aufruft). In C++ ist das `std::stable_sort(v.begin(), v.end(), before)`.
- **Die generischen Knoten** (Length, Get Item, Contains, Find, Make List, For Each, auch Select
  und Reroute) tragen den Typ als Einstellung; im Editor nimmt ein solcher Knoten den Typ des
  ersten Drahts an, der an ihn kommt.
- **Was sie tun, steht einmal:** `kern::logic::list` in `kern/logic/nodes.h` – die Knoten des
  Interpreters und die Funktionen der Klasse rufen dieselben Funktionen auf.
- Gameplay: „All Actors with Tag“ (`actor_all_with_tag(tag)`) gibt eine `List<Actor>`.

### Listen fester Länge

Ein **Platz** kann als Liste fester Länge deklariert sein: Er hat immer genau so viele Einträge.
Ein Wert, der an einem **Eingang** steht, dessen Typ eine Liste fester Länge ist (das Feld einer Struktur bei Make Struct,
der Eingang einer Funktion), wird ebenso mit seinem Typ geschrieben: `struct_make<Trio>(Fixed<Float, 3>{1.5, -2.0}, 7)` – die
Länge ist die des Eingangs (`PinDef::count`, aus dem Typ des Felds bzw. des Eingangs). Der Leser lehnt eine andere Länge ab;
`List<Float>{…}` dort liest er wie bisher (dieselben Einträge, der Rest null). In C++ fordert das keinen Speicher an.

In C++ ist `Fixed<Float, 16>` ein `std::array` – es liegt dort, wo es steht, und fordert keinen
Speicher an (eine `List` ist ein `std::vector`: Jede hat ihren eigenen Speicher). Damit kostet
eine Matrix im Blueprint, was sie im C++ kostet.

```cpp
KERN_STRUCT(Mat4) {
  Fixed<Float, 16> m = Fixed<Float, 16>{1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0};
};
Fixed<Float, 3> Axis = Fixed<Float, 3>{0.0, 0.0, 1.0};

struct ScaledResult { Fixed<Float, 3> v = Fixed<Float, 3>{}; };
ScaledResult Scaled(const Fixed<Float, 3>& v, Float by = 2.0) {
  Fixed<Float, 3> Made = Fixed<Float, 3>{};
  for (auto it3 = flow_for(n3, 0, 2); it3.next();) {
    Made[n3.index] = math_mul(v[n3.index], by);
  }
  return {std::move(Made)};
}
```

- **Die Länge gehört zur Deklaration des Platzes**, nicht zum Wert: Eine Variable, ein Feld einer
  Struktur, ein Eingang (als Wert oder als Referenz), ein Ausgang und eine lokale Variable einer
  Funktion können sie haben – 1 bis 65.536 Einträge. Was durch einen Pin fließt, ist eine Liste:
  Ein Pin hat keine Länge, und die Knoten, die Listen lesen (Length, Get Item, Contains, Find, For
  Each), lesen eine Liste fester Länge wie jede andere – in der Klasse dort, wo sie steht
  (`kern::logic::Items`, ohne Kopie).
- **Einträge werden gesetzt und gelesen wie die einer Liste** (`Axis[1] = wert;`,
  `Jetzt.m[i]`), auch neben der Liste gilt dasselbe (siehe „Plätze“).
- **Nichts ändert die Länge.** Add, Insert, Remove, Clear, Set Length, Append, Insert List und
  Reserve an einem solchen Platz sind ein Fehler des Graphen (`"Axis" is a list of a fixed length
  (3): its entries are set …`).
- **Was als Ganzes dort gesetzt wird, hat danach die Länge des Platzes:** eine längere Liste wird
  abgeschnitten, eine kürzere mit dem Nullwert ihrer Einträge aufgefüllt – bei einem Set, bei
  Make einer Struktur, bei dem Wert, den ein Aufruf einem Eingang gibt, bei dem, was ein Return
  gibt, bei einem Wert von außen (`Instance::set`). Ein Take lässt lauter Nullwerte zurück. In
  der Klasse tut das die Zuweisung an `Fixed`, im Interpreter `logic::fitted`.
- **Als Ganzes gelesen ist es eine Liste** – eine Kopie mit eigenem Speicher, wie
  `std::vector(a.begin(), a.end())`. Von einem festen Platz an einen festen (`A.m = B.m;`) wird
  nichts angefordert.
- **Make List gibt, was es bekommt, als das, was es ist** – so viele Einträge, in der Klasse ein
  `Fixed`: an einem festen Platz gesetzt (`Jetzt.m = list_make<Float, "16">(...)`,
  `struct_make<Mat4>(list_make<Float, "16">(...))`) fordert es keinen Speicher an; wo eine Liste
  gebraucht wird, wird es eine.
- **Eine Referenz ist der Platz selbst, nichts wandelt um:** `Fixed<Float, 3>&` bekommt einen
  Platz, der als `Fixed<Float, 3>` deklariert ist – keine `List<Float>` und keine andere Länge.
- **Im Dokument** steht die Länge als `"count"` neben dem Typ; im Editor als „Length“ neben dem
  Typ einer Variablen, eines Felds, eines Pins oder einer lokalen Variablen (0: beliebig lang).

### Maps und Sets

Eine **Map** hält Werte eines Typs, jeden unter einem Schlüssel; ein **Set** hält Schlüssel. Ihre
Einträge stehen in der Reihenfolge, in der ihre Schlüssel kamen – wie eine `Map` und ein `Set`
von JavaScript: Wer durch eine geht, bekommt diese Reihenfolge, auf jeder Maschine, in jeder Stufe
und in jedem Build. In C++ ist `Map<Int, Float>` ein `kern::Map` (`kern/core/map.h`, für den
Blueprint `kern::logic::Map`), `Set<Int>` ein `kern::Set` – derselbe Behälter, den ein Programm
statt `std::unordered_map` und `std::unordered_set` benutzt; ein Schlüssel wird über einen Index
gefunden, dessen Hash überall derselbe ist (er entscheidet nur, wie schnell, nie, wo ein Eintrag
steht).

```cpp
KERN_STRUCT(Cell) {
  Int Count = 0;
  List<Text> Tags = List<Text>{};
};
Map<Int, Float> Scores = Map<Int, Float>{{3, 1.5}, {1, 2.0}};
Map<Text, Cell> Cells = Map<Text, Cell>{};
Set<Int64> Seen = Set<Int64>{};

KERN_EVENT(on1, event_custom<"Hit">)
void on1(Actor actor, Float value, Text text) {
  map_set(Scores, 7, value);
  map_add(n4, Cells, text);
  Cells[n4.index].Count += 1;
  list_add(Cells[n4.index].Tags, "hit");
  Total = map_find<Int, Float>(Scores, 7).value;
  map_remove(Scores, 3);
}
```

- **Schlüssel** sind Bool, Int, Int64, Text oder der Wert einer Aufzählung – Typen, deren Gleichheit
  genau ist. Ein Float, ein Vector, eine Liste, eine Struktur ist kein Schlüssel (`the keys of a map
  or a set are Bool, Int, Int64, Text or an enum`). **Werte** einer Map sind jeder Typ, den eine
  Variable haben kann, auch Listen und Strukturen – aber keine Map, kein Set und keine Liste fester
  Länge (eine Map in einer Map ist eine Map, deren Werte eine Struktur mit einer Map als Feld sind –
  so, wie eine Liste von Listen).
- **Der Typ** steht im Dokument als `"type": "map"` mit `"of": "int>float"` (Schlüssel `>` Wert;
  ein Typ des Blueprints mit seinem Namen: `"text>struct:Cell"`, `"enum:Kind>float_list"`), ein Set
  mit `"of": "int64"`. Im Text der Fehler und im Editor: `map<int>float>`, „Map of Integer to Float“.
- **Ein Eintrag kommt ans Ende.** Set at Key gibt einem Schlüssel seinen Wert – seinem Eintrag oder
  einem neuen am Ende; Add Key legt einen neuen Eintrag mit dem Nullwert des Werttyps an (eine
  Struktur mit ihren Defaults), es sei denn, der Schlüssel hat schon einen. Beide sagen, ob er neu
  war (`added`), und wo er steht (`index`). Kommt ein Schlüssel wieder, nachdem er herausgenommen
  wurde, steht er am Ende.
- **Herausnehmen** – Remove Key, Remove Index – lässt die anderen Einträge in ihrer Reihenfolge;
  der nach dem herausgenommenen steht danach an dessen Stelle. Remove Index jenseits der Map tut
  nichts.
- **Kein Index führt ins Leere.** Key At jenseits gibt den Nullwert des Schlüsseltyps, Find gibt
  `found = false`, den Nullwert des Werttyps und `index = -1`.
- **Ein Wert einer Map ist ein Platz – bei der Stelle seines Eintrags:** `Cells[i]`, `Cells[i].Count
  += 1`, `list_add(Cells[i].Tags, x)` (siehe „Plätze“). Die Stelle ist die in der Reihenfolge der
  Schlüssel, nicht der Schlüssel selbst: Den Schlüssel findet Find, Set at Key und Add Key geben
  seine Stelle. Ein Platz neben der Map ist ein eigener Eintrag mit den Defaults, von dem nichts
  bleibt – wie neben einer Liste. Ein Schlüssel ist kein Platz: Er wird nie geändert, wo er steht.
- **Ein gehaltener Eintrag bleibt, wo er ist:** Hält ein Aufruf einen Platz in einer Map
  (`Touch(Cells[i])`), tut nichts in ihm einen Schritt, der Einträge hinein- oder herausnimmt –
  auch Set at Key und Reserve nicht (`check()`, siehe „Referenz-Eingänge“). In der Klasse stehen die
  Einträge hintereinander im Speicher; ein neuer kann sie verschieben.
- **Eine Map auf einem Draht ist ein Wert**, wie eine Liste: Wer sie liest, hat sie, wie sie war.
  Sie passt nur in einen Eingang derselben Schlüssel und Werte und wird in nichts umgewandelt,
  auch nicht in Text.
- **Im Dokument** steht eine Map als `[[schlüssel, wert], ...]` in der Reihenfolge ihrer Einträge,
  ein Set als `[schlüssel, ...]`; ein Int64 als Schlüssel ist der Text seiner Bits als u64
  (`"18446744073709551615"`). Steht ein Schlüssel zweimal da, gilt der erste; im Text ist das ein
  Fehler (`the key 1 is said twice`).
- **Was sie tun, steht einmal:** `kern::logic::map` und `kern::logic::set` in `kern/logic/nodes.h`
  – die Knoten des Interpreters (auf `MapEntries`, einer `kern::Map` der Werte des Interpreters)
  und die Funktionen der Klasse (auf `kern::logic::Map`) rufen dieselben Funktionen auf dem
  gleichen Behälter auf. Der JIT ruft die Knotenfunktionen.
- **Kosten in der Klasse**, wie das C++, das der Blueprint ist: Find, Has Key und Set at Key eines
  vorhandenen Schlüssels fordern keinen Speicher an; ein neuer Eintrag hängt sich an einen
  `std::vector` an (Reserve hält Platz vor, wie bei einer Liste), der Index wächst, wenn er halb voll
  ist. Herausnehmen schiebt die folgenden Einträge nach vorn und baut den Index neu – das kostet so
  viel, wie Einträge hinter dem herausgenommenen stehen.

### Zahl-Typen

Die Sprache hat die Zahl-Typen des C++-Teilsatzes, jeder ein eigener Pin-Typ: `bool`, `i8`, `i16`, `i32`, `i64`,
`u8`, `u16`, `u32`, `u64`, `f32`, `f64`. Vorgaben im Editor: „Float“ ist `f32` (wie die Engine, Grafik und Physik
rechnen), „Int“ ist `i64`. Eine Operation rechnet in ihrem Typ, wie C++ es tut – `f32 + f32` rundet auf f32, jeder
Zwischenwert (`a*b + c` ist nicht das double-Ergebnis einmal gerundet), `u32 * u32` bricht bei 2^32 um. Die eine
Implementierung steht in `kern/logic/numbers.h` (`kern::logic::num`): Interpreter (PureNodes), Klasse und JIT
rufen dieselben Funktionen; sin, exp, pow … sind die der Engine (`kern::dm`, musl, mit f-Varianten: nativ wie in
WebAssembly dieselben Bits), sqrt, floor, fmod sind in IEEE exakt.

Die Knoten der Zahlen haben ihren Typ als Einstellung: `math_add<f32>(a, b)`, `math_compare<"<", i64>(a, b)`,
`math_shift_left<u32>(h, 5)`, `math_sin<f64>(x)` (Radiant, wie C++). Eine Umwandlung ist ein Knoten für jede
Umwandlung, die C++ kennt (IntegralCast, FloatingCast, IntegralToFloating, FloatingToIntegral, Promotion):
`num_cast<To, From>(x)` – wie `static_cast<To>(x)`; `num_bit_cast<u32, f32>(x)` wie `std::bit_cast`.

Was C++ offenlässt, legt `numbers.h` fest – auf jeder Plattform gleich; der Konverter meldet eine solche Stelle der
Quelle als Fehler:
- ganze Zahlen: `+ - *` brechen im Zweierkomplement an ihrer Breite um (signed-Überlauf ist in C++ UB); `-x` und
  `abs` der kleinsten signed-Zahl geben sie selbst;
- `/` und `%` durch 0 geben 0; kleinste signed-Zahl `/ -1` gibt sie selbst, `% -1` gibt 0; sonst auf null zu wie C++;
- ein Shift geht um die Weite modulo der Breite (wie x86 und WebAssembly); `>>` einer signed-Zahl bringt das Vorzeichen;
- Fließkomma → ganze Zahl: auf null zu; NaN → 0; außerhalb der Enden das nähere Ende (wie `trunc_sat` von WebAssembly);
- `fmin`/`fmax` von 0 und −0: −0 bzw. 0;
- **ein Platz der Sprache rechnet mit seinem Typ**: in der Klasse ist jede Zahl der Sprache – Variable, Feld eines
  Structs der Sprache (auch der Spiegel eines Engine-Structs), lokale Variable, Ein- und Ausgang einer Funktion, Eintrag
  einer Liste, Schlüssel und Wert einer Map, Eingang einer Formel – ein `kern::logic::num::Typed<T>`. Die Klasse nennt sie
  `i64`, `f32` … (die Namen der Sprache im Bereich der Klasse, `EngineNodesOf` in engine_nodes.gen.h); `Count += n`,
  `a * b`, `x << n`, `a < b` bleiben der Text und sind die Funktionen aus numbers.h (`Count += n` ist `add(Count, n)`, bricht
  um wie der Add-Knoten). Ein eingebauter Operator von C++ kommt auf einem Platz nicht vor: zwei Operanden verschiedener
  Typen (oder ein Fließkomma-Literal anderen Typs: `x + 0.5` bei `f32 x`) nimmt der Compiler nicht an – statt still auf
  den Operator von C++ auszuweichen, ist es ein Fehler (`= delete`), wie der Leser es ablehnt. Eine Funktion von C++ (ein
  Knoten der Engine, eine Funktion von PureNodes) bekommt die Zahl selbst – genau als ihren Typ (`Typed<i32>` gibt ein
  `i32`, nie ein `f64`: das wäre eine Umwandlung, `num_cast`). An der Tür der Engine gibt der Platz seine Zahl an einer
  Stelle (`engine_values::Direct<Num<T>>`), eine Zahl der Engine wird dort ein Platz; die Kleber nach außen (native_glue,
  Exporte, Callbacks) ebenso. Ohne Compiler-Schalter (`-fwrapv` ist abgelehnt). Beleg: der Klassen-Fall `Wrap` (jede
  ganze Zahl und f32, Add to Variable auf Variable, Feld, lokaler Variable und Listen-Eintrag, Add/Multiply/Divide und
  Formeln an allen Paaren der Ränder; blueprint_native_test unter UBSan ohne Meldung, Klasse == Interpreter) und
  `numbers_places_compute_as_numbers_h` (Interpreter und JIT == numbers.h, f32 == C++ in f32 ohne höhere Zwischengenauigkeit);
- **das eine NaN**: welches NaN eine Rechnung gibt (Vorzeichen, Nutzlast), legen IEEE 754 und C++ nicht fest – x86 gibt
  für `0 * inf` ein negatives, und ein Compiler darf die Operanden von `a + b` tauschen, dann kommt das NaN des anderen
  durch (GCC mit -O1 tut es). Die Sprache legt es fest: solange gerechnet wird, ist ein NaN „ein NaN“ (kein Schritt zahlt
  dafür); **wo seine Bits sichtbar werden**, ist es das eine stille NaN `0x7fc00000` (f32) bzw. `0x7ff8000000000000` (f64):
  Bit Cast (`num_bit_cast`), die Bytes einer Struktur und Copy Bytes, eine Zahl als Text (`nan`), Speichern/Laden (JSON
  `"nan"`), der Vergleich von Ergebnissen in den Tests (zwei NaN sind gleich, alles andere bitgenau: −0 ≠ 0, ±inf).
  Eine Funktion in numbers.h (`num::seen`, `seen_bits`, `same_seen`), an genau diesen Übergängen gerufen, im Interpreter,
  in der Klasse und im JIT (der die Funktion des Knotens ruft) dieselbe. Beleg: `numbers_one_nan_where_its_bits_are_seen`
  (derselbe Ausdruck mit vertauschten Operanden, NaN beider Vorzeichen, in C++ – gebaut von GCC und clang –, Interpreter
  und Klasse: an jedem Übergang dieselben Bits).
Der Rest ist C++: ganze Zahl → schmalere behält die unteren Bits, Zahl → bool ist `!= 0`, ganze Zahl → Fließkomma und
f64 → f32 die nächste (jenseits von f32: ±inf). Fließkomma ist IEEE 754 wie in C++: `x / 0` ist ±inf, `0 / 0` und
`sqrt(-1)` NaN. Ein Wert behält beim Rechnen seine Bits (`Value` hält jede Zahl als ihre Bits); gesehen wird ein NaN
als das eine NaN (oben).

**Was sich gegenüber den alten Knoten ändert** (vor den Zahl-Typen: ein Float = f64, ein Int als double):
Divide und Modulo von Fließkommazahlen durch 0 gaben 0 – jetzt IEEE (inf, NaN); Square Root einer negativen Zahl gab 0
– jetzt NaN; Log von 0 und Negativem gab 0 – jetzt -inf/NaN; Asin/Acos klemmten auf [-1, 1] – jetzt NaN außerhalb;
Power gab bei nicht-endlichem Ergebnis 0 – jetzt das Ergebnis von `pow`; Compare `==`/`!=` hatte eine Toleranz 1e-9 –
jetzt der Vergleich von C++; Sin/Cos/Atan2 rechneten in Grad – jetzt Radiant; Round/Floor gaben ein Int – jetzt den
Fließkomma-Typ (wie `std::round`); Modulo heißt Remainder (`math.rem`); ein Int war bis 2^53 genau – jetzt i64 mit
Umbruch; Int64 und die Breite am Platz (`U8` …, `"of":"u32"`) gehen in den Typen auf; kein Draht wandelt mehr um (auch
nicht Zahl → Text, Zahl → Vector, bool ↔ Zahl).

Ein Text, ein Level oder ein Projekt mit den alten Typnamen (`"float"`, `"int"`, `"int64"`, `Float`, `Int`, `U8` …)
wird nicht gelesen – Fehler mit Ort und Grund; keine Rückwärtskompatibilität.

**Das Datenmodell des Subsets** ist eines, unabhängig von der Plattform: das von 64-Bit-Linux (LP64). `int` ≡ i32,
`unsigned` ≡ u32, `short` ≡ i16, `char` ≡ i8, `long` und `long long` ≡ i64, `unsigned long` und `unsigned long long` ≡ u64,
`size_t` ≡ u64, `ptrdiff_t` ≡ i64; `long double`, `intptr_t` und `uintptr_t` sind Fehler des Konverters mit Ort. Der Blueprint
rechnet auf JEDER Plattform so (auch in WebAssembly, wo die Klassen kern::u64 nutzen); die Bezugs-Übersetzung einer
Subset-Quelle für den Vergleich ist die mit diesem Datenmodell (64 Bit nativ) - eine Subset-Quelle direkt als wasm32 zu
bauen, ist nicht die Bezugsgröße.

**Text eines Werts.** Kein Draht macht einen Text: eine Zahl wird Text durch `num_text<T>(x)` (To Text: eine ganze Zahl
dezimal, eine Fließkommazahl die kürzeste Dezimalzahl, die sie wieder ergibt – `std::to_chars` –, `inf`, `-inf`, `nan`,
bool `true`/`false`), eine Liste durch `list_text<T>(l)` (List to Text: `[1, 2.5, 3]`, jedes Element wie sein To Text).
`kern::to<…>` gibt es nicht mehr. Ein Literal hat seinen Typ wie in C++: `0.5f` f32, `0.5` f64, `7` eine ganze Zahl, die
in jeden Typ geht, der sie genau hält (`u8 x = 200;`), ein u64 jenseits von i64 mit `u` (`18446744073709551615u`); eine
Liste nennt ihren Typ (`List<f32>{0.5f}`; `List<i64>{1}` ist keine `List<f64>`).

**An der Tür der Engine** hat ein Pin den Typ der Signatur: `f32` bleibt `f32`, `u32` bleibt `u32`, ein `Vec3` sind drei
f32 (`engine_values::Num<T>` in `engine_host.h`/`engine_direct.h`) – nichts wird an der Tür umgewandelt. Dieselbe Zahl
unter anderem Namen (u64 ist auf einer Plattform `unsigned long`, auf einer anderen `unsigned long long`) ist dieselbe;
`std::size_t` ist in der Sprache `u64` auf jeder Plattform – wo er 32 Bit hat (wasm32), wandelt die Tür, was nie
abschneidet (keine Größe ist größer als der Speicher).

### Aufzählungen

Ein Blueprint kann Aufzählungen (Enums) deklarieren: einen eigenen Typ mit benannten Werten, etwa
`Mode` mit den Werten `Closed`, `Opening`, `Open`. Von diesem Typ kann eine Variable sein, ebenso
eine Liste (`List<Mode>`), die Ein- und Ausgänge einer Funktion und Pins. `KERN_ENUM` deklariert
dafür im `struct` des Blueprints ein `enum class Mode : kern::i64` – auch dieser Text ist C++, das
ein Compiler übersetzt, so wie er dasteht:

```cpp
struct Door : kern::Blueprint {
  // ---- types ----
  /// What the door is doing.
  KERN_ENUM(Mode, Closed, Opening, Open);

  // ---- variables ----
  Mode State = Mode::Closed;
  List<Mode> Seen = List<Mode>{Mode::Closed, Mode::Open};
  Text Log = "";

  // ---- functions ----
  struct TakeResult { Mode now = Mode::Closed; Int count = 0; };
  TakeResult Take(Mode to = Mode::Open, List<Mode> more = List<Mode>{}) {
    State = to;
    Seen = more;
    return {State, list_length<Mode>(more)};
  }

  // ---- events ----
  KERN_EVENT(on1, event_begin)
  void on1() {
    switch (flow_switch_enum<Mode>(State)) {
      case Mode::Closed: {
        State = Mode::Opening;
      } break;
      case Mode::Opening: {
      } break;
      case Mode::Open: {
        Log = text_append(Log, enum_name<Mode>(State), "");
      } break;
    }
    for (auto it7 = flow_for_each<Mode>(n7, enum_values<Mode>()); it7.next();) {
      list_add(Seen, n7.item);
    }
  }

  // ---- what nodes give and keep ----
  struct : kern::Node<7> { Mode item = Mode::Closed; Int index = 0; } n7;
};
```

- **Deklariert wird über der ersten Verwendung.** `KERN_ENUM(Name, Wert, Wert …);` steht im
  Abschnitt „types“, über den Variablen. Ein `///`-Kommentar darüber ist die Beschreibung der
  Aufzählung.
- **Ein Wert ist genau einer ihrer Werte,** geschrieben `Mode::Open`; eine Liste davon ist
  `List<Mode>{Mode::Closed, Mode::Open}`.
- **Nichts wandelt sich um.** Ein Wert einer Aufzählung ist weder Zahl noch Text: `State = 1;`,
  `Count = State;` und `kern::to<Int>(State)` lehnt der Leser ab, mit der Zeile und dem Grund.
  Auch ein Wert der einen Aufzählung passt nicht dorthin, wo eine andere verlangt ist, und eine
  `List<Mode>` wird – anders als die übrigen Listen – nicht zu Text. Wo eine Zahl oder ein Text
  gebraucht wird, sagt ein Knoten, was gemeint ist (Enum to Index, Enum to Text – siehe die
  Tabelle unten).
- **Die Einstellung, die die Aufzählung nennt, ist der Typ selbst** – wie jede Einstellung, die
  einen Typ nennt: `enum_name<Mode>(State)`. Die generischen Knoten stehen im Typ der
  Aufzählung: `logic_select<Mode>(pick, a, b)`, `list_get<Mode>(Seen, 0)`,
  `value_reroute<List<Mode>>(Seen)`.
- **Switch on Enum** ist ein `switch` über den Wert:
  `switch (flow_switch_enum<Mode>(wert)) { case Mode::Closed: { ... } break; ... }`. Die Fälle
  sind die Werte der Aufzählung, bei ihren Namen, und der Text hat einen Fall für jeden Wert (so
  will C++ ein `switch` über ein `enum` haben); ein Fall, an dem kein Draht hängt, ist leer. Beim
  Lesen ist ein Fall, der fehlt, dasselbe wie ein leerer.
- **Von außen** – Code, der eine Variable einer Instanz setzt oder eine ihrer Funktionen aufruft
  (`Instance::set`, `Instance::call`) – ist, was kein Wert der Aufzählung ist, ihr erster Wert.
- **In jeder Stufe gleich:** Interpreter, JIT und die Klasse des Blueprints liefern dieselben
  Ergebnisse – Wert für Wert geprüft, wie bei jedem Knoten.
- **Was sie tun, steht einmal:** `kern::logic::enums` in `kern/logic/nodes.h`, für die Knoten des
  Interpreters und für die Funktionen der Klasse.

Die Knoten einer Aufzählung und ihre Funktionen (`E` ist die Aufzählung):

| Knoten | C++ | Ergebnis |
|---|---|---|
| Switch on Enum | `flow_switch_enum<E>(wert)` | der Weg des Werts: ein `case` je Wert |
| Equal (Enum) | `enum_equal<E>(a, b)` | `Bool`: Sind A und B derselbe Wert? |
| Enum to Text | `enum_name<E>(wert)` | der Name des Werts |
| Text to Enum | `enum_from_name<E>(text)` | `.value`: der Wert mit diesem Namen; `.found`: Gibt es ihn? Heißt kein Wert so, ist `.value` der erste Wert und `.found` falsch |
| Enum to Index | `enum_index<E>(wert)` | die Stelle des Werts unter den Werten der Aufzählung; die erste ist 0 |
| Index to Enum | `enum_from_index<E>(index)` | `.value`: der Wert an dieser Stelle; `.valid`: Gibt es sie? Wenn nicht, ist `.value` der erste Wert und `.valid` falsch |
| All Values | `enum_values<E>()` | eine `List<E>` mit jedem Wert, in ihrer Reihenfolge – etwa für ein For Each |

### Strukturen

Ein Blueprint kann Strukturen (Structs) deklarieren: einen eigenen Typ mit benannten Feldern,
etwa `Weapon` mit den Feldern `Name`, `Type`, `Damage`. Jedes Feld hat einen Typ und einen
Default. Von diesem Typ kann eine Variable sein, ebenso eine Liste (`List<Weapon>`), die Ein- und
Ausgänge einer Funktion und Pins. `KERN_STRUCT` deklariert dafür im `struct` des Blueprints ein
gewöhnliches C++-`struct` – auch dieser Text ist C++, das ein Compiler übersetzt, so wie er
dasteht:

```cpp
struct Arena : kern::Blueprint {
  // ---- types ----
  KERN_ENUM(Kind, Melee, Ranged);
  /// What a weapon does.
  KERN_STRUCT(Weapon) {
    Text Name = "";
    Kind Type = Kind::Melee;
    Float Damage = 10.0;
    List<Float> Falloff = List<Float>{};
  };

  // ---- variables ----
  Weapon Held = Weapon{"Knife", Kind::Melee, 25.0, List<Float>{}};
  List<Weapon> Rack = List<Weapon>{};

  // ---- events ----
  KERN_EVENT(on1, event_begin)
  void on1() {
    Held.Damage = math_mul(struct_break<Weapon>(Held).Damage, 2.0);
    list_add(Rack, struct_make<Weapon>("Bow", Kind::Ranged, 12.0, List<Float>{1.0, 0.5}));
  }
};
```

- **Deklariert wird über der ersten Verwendung.** `KERN_STRUCT(Name) { Felder };` steht im
  Abschnitt „types“, nach den Aufzählungen und über den Variablen. Ein `///`-Kommentar darüber
  ist die Beschreibung der Struktur. Ein Feld steht da wie eine Variable: `Typ Name = Default;`.
- **Ein Feld** ist ein Wert-Typ, eine Aufzählung des Blueprints, eine Struktur, die **über** dieser
  deklariert ist, oder eine Liste von einem davon. Keine Struktur enthält sich selbst – auch nicht
  über andere. Eine Struktur hat mindestens ein Feld und höchstens 96.
- **Ein Wert steht mit jedem Feld da,** in der Reihenfolge der Deklaration:
  `Weapon{"Knife", Kind::Melee, 25.0, List<Float>{}}`; eine Struktur darin ebenso
  (`Slot{Weapon{...}, 1}`), eine Liste davon ist `List<Weapon>{Weapon{...}, Weapon{...}}`.
- **Make** baut einen Wert aus einem Wert je Feld: `struct_make<Weapon>(name, kind, damage, falloff)`.
  **Break** gibt die Felder eines Werts; gelesen wird ein Feld bei seinem Namen:
  `struct_break<Weapon>(Held).Damage`. Ein Feld einer Variablen ist ein **Platz**: gelesen
  `Held.Damage`, gesetzt `Held.Damage = wert;` – die anderen Felder bleiben, wie sie sind (siehe
  „Plätze“). Wird gelesen, was der Schritt gibt (das Feld, wie es jetzt ist):
  `n5.value = (Held.Damage = wert);`.
- **Nichts wandelt sich um.** Ein Wert einer Struktur ist weder Zahl noch Text, und er passt nur
  dorthin, wo dieselbe Struktur verlangt ist; `kern::to<Text>(Held)` lehnt der Leser ab. Auch
  eine `List<Weapon>` wird nicht zu Text.
- **Die Einstellung, die die Struktur nennt, ist der Typ selbst.** Die generischen Knoten stehen
  im Typ der Struktur: `logic_select<Weapon>(pick, a, b)`, `list_get<Weapon>(Rack, 0)`,
  `flow_for_each<Weapon>(n7, Rack)`. Ein Eintrag jenseits der Liste ist der Default der Struktur –
  jedes Feld mit seinem Default.
- **Gleich sind zwei Werte, wenn alle ihre Felder gleich sind.** So vergleichen Contains, Find
  Item und Remove Item (`list_contains<Weapon>(Rack, Held)`); in C++ ist das der Operator `==`
  der Struktur, den `KERN_STRUCT` mitbringt.
- **Von außen** – Code, der eine Variable einer Instanz setzt oder eine ihrer Funktionen aufruft
  (`Instance::set`, `Instance::call`) – ist, was keine Struktur dieses Typs ist, ihr Default:
  kein Struktur-Wert, einer mit anderen Feldern, einer, in dem ein Feld nicht von seinem Typ ist.
  In einer Liste gilt das Eintrag für Eintrag.
- **In der Datei des Graphen** ist ein Wert ein Objekt seiner Felder bei ihren Namen
  (`{"Name": "Knife", "Damage": 25}`), eine Liste davon ein Array solcher Objekte. Ein Feld, das
  dort fehlt, hat seinen Default.
- **In jeder Stufe gleich:** Interpreter, JIT und die Klasse des Blueprints liefern dieselben
  Ergebnisse – Wert für Wert geprüft, wie bei jedem Knoten. Der Klebstoff der Klasse
  (`logic::native_glue`) wandelt zwischen dem Wert der Engine und dem C++-`struct` Feld für Feld,
  mit Code, der je Struktur geschrieben wird.
- **Was sie tun, steht einmal:** `kern::logic::structs` in `kern/logic/nodes.h`, für die Knoten
  des Interpreters und für die Klasse.

Die Knoten einer Struktur (`S` ist die Struktur):

| Knoten | C++ | Ergebnis |
|---|---|---|
| Make S | `struct_make<S>(feld, feld, …)` | ein Wert der Struktur aus einem Wert je Feld |
| Break S | `struct_break<S>(wert).Feld` | das Feld des Werts |
| Find Row (Find S by Feld) | `list_find_row<&S::Feld>(liste, wert)` | `.found`, `.row`, `.index`: der erste Eintrag einer Liste von S, dessen Feld der Wert ist |
| Set an einem Platz (Set Variable mit Pfad) | `Variable.Feld = wert;` | ändert das eine Feld der Variablen; gibt das Feld, wie es jetzt ist |
| Bytes of S | `struct_bytes<S, "20: u32@0 u16@4 …">(wert)` | die Bytes des Werts im Layout der Einstellung (siehe „Die Bytes eines Werts“) |
| S of Bytes | `struct_of_bytes<S, "20: u32@0 u16@4 …">(bytes, at)` | der Wert, dessen Bytes bei `at` in der Liste beginnen |

### Die Bytes eines Werts

Ein Protokoll auf einem Draht, eine Datei, eine Prüfsumme lesen und schreiben die Bytes einer
Struktur: in C++ `std::bit_cast` oder `std::memcpy` zwischen einer Struktur und Bytes – ihre
Objektdarstellung. Die Sprache hat das als zwei Knoten einer Struktur aus Zahlen. Wie C++ die
Struktur auslegt, ist ihre Einstellung „Layout“: die Größe in Bytes, dann für jedes Feld, in der
Reihenfolge der Felder, die Zahl, als die C++ es hält, und wo es beginnt.

```cpp
KERN_STRUCT(Frame) { Int Magic = 827736398; Int Version = 1; Int Sequence = 0; Int Vx = 0; };
// #pragma pack(1) struct Frame { uint32_t magic; uint16_t version, sequence; int16_t vx; };
Fixed<U8, 10> Bytes = struct_bytes<Frame, "10: u32@0 u16@4 u16@6 i16@8">(Now);
Frame Back = struct_of_bytes<Frame, "10: u32@0 u16@4 u16@6 i16@8">(Bytes, 0);
```

- **Die Zahlen:** `bool` (ein Feld vom Typ Bool), `u8 i8 u16 i16 u32 i32` (Int: geschrieben wird
  die Zahl auf so viele Bits gekürzt, wie C++ sie umwandelt; gelesen, wo ein `i` steht, mit
  Vorzeichen), `u64 i64` (Int64: die 64 Bit), `f32 f64` (Float: die Bits der Zahl als `float` –
  gerundet, wie C++ rundet – oder als `double`). Ein NaN behält Vorzeichen und die oberen Bits
  seiner Nutzlast und ist still – auf jeder Plattform dasselbe, nicht das, was eine Maschine
  gerade tut (WebAssembly lässt es offen).
- **Die Bytes stehen little-endian**, auf jeder Plattform gleich (die Engine läuft nur auf
  solchen). Ein Byte, das kein Feld deckt (was C++ als Füllung lässt), ist 0.
- **Bytes of S** gibt so viele Bytes, wie das Layout groß ist, je eine Zahl 0 bis 255 (eine `List<U8>`) – in der
  Klasse eine Liste fester Länge (`Fixed<U8, N>`): sie liegt, wo sie steht, nichts wird
  angefordert, wie bei `std::array<uint8_t, N>`.
- **S of Bytes** liest die Felder aus einer Liste von Zahlen, beginnend bei `at`. Ein Byte ist
  das, was C++ einem `unsigned char` von der Zahl lässt: ihre letzten 8 Bit. Wo die Liste keins
  hat – vor ihr, hinter ihr –, ist es 0 (kein Index führt ins Leere).
- **Regeln (`check`):** Das Layout ist lesbar, 1 bis 65.536 Bytes groß, jedes Feld liegt darin,
  keine zwei teilen sich ein Byte, es hat so viele Felder wie die Struktur, und jedes passt zum
  Typ seines Felds. Eine Struktur mit einem Feld anderer Art (Text, Vektor, Liste, Aufzählung,
  Struktur) hat keine Bytes.
- **In jeder Stufe dasselbe:** `kern::logic::bytes` in `kern/logic/nodes.h` – der Interpreter
  liest die Felder aus dem Wert, die Klasse aus dem `struct`, Bit für Bit gleich; der JIT gibt
  die Knoten ihrer Funktion. Tier-Fall `bytes`, im Klassenvergleich jede Zahl, ein Byte ohne
  Feld und Felder in anderer Reihenfolge als die Bytes.
- **Der Konverter** schreibt damit, was das Programm mit den Bytes eines Werts tut: das Layout
  liest er beim Compiler ab (`-fdump-record-layouts`, das, was C++ für diese Struktur festlegt,
  auch unter `#pragma pack`); `memcpy(&wert, bytes, sizeof wert)` ist S of Bytes; ein Zeiger auf
  Bytes (`const void*`, `const uint8_t*`), dem ein Aufruf `&wert` gibt, bekommt die Bytes des
  Werts (Bytes of S, eine Liste fester Länge); `std::bit_cast<std::array<uint8_t, N>>(wert)` sind
  seine Bytes ebenso (Bytes of S, N so groß wie die Struktur); `offsetof(S, feld)` ist die Zahl, die
  das Layout sagt. Ein `float` ist im Layout `f32` (das Feld ein Float). Eine Struktur mit Füllung,
  einer Zahl, deren Breite die Plattform bestimmt (`long`, `size_t`, `char`), einer Aufzählung,
  einem Bitfeld oder einem Feld, das keine Zahl ist, hat dort noch keine Bytes und wartet mit Grund.
  Der Test hält einen `float` des Programms als 64-Bit-Zahl; wo das Programm die Bytes einer
  Struktur mit einem nimmt, schreibt er sie aus, wie das Layout des Programms sie legt (der `float`
  als seine 32 Bit, gerundet, wie C++ einen `double` zu einem `float` macht – `converted::layout`).
- **Die Bytes einer Liste von Zahlen** (`std::memcpy` zwischen einer Liste von `float`, `u32`, …
  und Bytes – oder zwischen zwei Listen von Zahlen) sind ein Schritt auf dem Platz der Liste, in die
  geschrieben wird: **Copy Bytes**, in einem Zug.

  ```cpp
  // std::memcpy(out.data(), grid.data(), out.size());   out: std::vector<u8>, grid: std::vector<f32>
  list_copy_bytes<"u8", "f32">(Out, 0, Grid, 0, list_length<Int>(Out));
  // std::memcpy(v + 2, in.data + h, 8);                 v: f32[4], in: kern::Span<const u8>
  list_copy_bytes<"f32", "u8">(V, 2, In, H, 8);
  ```

  Die erste Einstellung ist die Zahl, als die C++ jeden Eintrag des Platzes hält, die zweite die
  der Einträge von Items (`u8 i8 u16 i16 u32 i32`: ein Int, `u64 i64`: ein Int64, `f32 f64`: ein
  Float – wie oben, little-endian; ein `f32` sind die 32 Bit der Zahl als `float`). Dann: wo im
  Platz (`At`, ein Eintrag), was (`Items`), ab welchem ihrer Einträge (`From`) und wie viele Bytes
  (`Count`) – wie `memcpy(ziel + at, quelle + from, count)`. Ein Byte, das Items nicht hat (vor
  ihnen, hinter ihnen), ist 0; eines, das hinter oder vor dem Platz läge, wird nicht geschrieben:
  die Liste behält ihre Länge (auch eine Liste fester Länge kann der Platz sein); ein Eintrag, von
  dem nur einige Bytes geschrieben werden, behält die anderen. Items werden gelesen, wie sie vorher
  waren – eine Liste in sich selbst wie `memmove`. Es kostet, was `memcpy` kostet: ein Durchgang über
  die geschriebenen Einträge, nichts wird angefordert (nur wo eine Liste in sich selbst als eine
  andere Zahl kopiert wird, als sie ist, werden ihre Einträge vorher genommen). In jeder Stufe
  dieselbe Funktion (`kern::logic::bytes::copy` in `kern/logic/nodes.h`); `check` verlangt, dass die
  Zahl zur Liste passt. Tier-Fall `copy_bytes`, Unit-Test `logic_copy_bytes` (gegen `memcpy` und
  `memmove` von C++). Der Konverter schreibt so jedes `memcpy` / `memmove`, dessen Zeiger auf
  Einträge von Listen von Zahlen zeigen (`v.data()`, `v.data() + k`, ein Array, ein Zeiger in eine
  Liste, `span.data`) – die Zahl liest er am Typ des Zeigers ab –, und eines aus `&wert` einer
  Struktur aus Zahlen in eine Liste von Bytes (dessen Bytes, Bytes of S). Ein `char` (sein Vorzeichen
  ist das der Plattform), ein `long`, ein `bool` hat keine solche Zahl; zwischen zwei Listen von
  Bytes bleibt es die Schleife über ihre Einträge.
- **Die Bits einer Zahl** (`std::bit_cast` zwischen einer Gleitkommazahl und einer ganzen Zahl
  ihrer Breite) sind eigene Knoten: Bits of Float 32 (`math_bits_of_float32(x)`: die 32 Bit der
  Zahl als `float`, 0 bis 2^32 − 1) und Float 32 of Bits (`math_float32_of_bits(b)`: der `float`
  der letzten 32 Bit des Int), für 64 Bit Bits of Float und Float of Bits mit einem Int64. Ein NaN
  ist wie oben still, mit Vorzeichen und den oberen Bits seiner Nutzlast. Der Konverter schreibt
  `std::bit_cast<u32>(f)`, `std::bit_cast<i32>(f)` (das Zweierkomplement der 32 Bit),
  `std::bit_cast<f32>(u)`, `std::bit_cast<u64>(d)` und `std::bit_cast<f64>(w)` damit.

### Plätze

Ein **Platz** ist eine Variable – oder was von ihr aus über Felder und Listeneinträge erreicht
wird, beliebig tief: `Held.Damage`, `Scores[i]`, `Cars[i].Wheels[j].Slip`. C++ schreibt ihn so, und
so steht er im Text. Im Graphen nennt der Knoten seine Variable (Einstellung „variable“, bei einer
lokalen dazu „scope“) und den Weg von ihr zum Platz (Einstellung „path“: `[].Wheels[].Slip` – ein
Feld bei seinem Namen, ein Listeneintrag als `[]`); für jeden Listeneintrag hat der Knoten einen
Index-Eingang (`path0`, `path1` …).

```cpp
KERN_STRUCT(Wheel) { Float Slip = 0.5; List<Float> Marks = List<Float>{}; };
KERN_STRUCT(Car) { Float Speed = 0.0; List<Wheel> Wheels = List<Wheel>{}; };
List<Car> Cars = List<Car>{};

void Skid(Int car = 0, Int wheel = 0, Float by = 0.1) {
  Cars[car].Wheels[wheel].Slip += by;                    // Add to Variable an einem Platz
  Cars[car].Speed = math_mul(Cars[car].Speed, 0.5);      // Set und Get an einem Platz
  list_add(Cars[car].Wheels[wheel].Marks, by);           // ein Listen-Schritt auf einer Liste an einem Platz
}
```

- **Jeder Knoten, der eine Variable nennt, kann einen Platz in ihr nennen:** Get, Set, Add to
  Variable und Take und die Schritte, die eine Liste ändern (Add, Insert, Remove Index, Remove
  Item, Clear). Es gibt keinen Unterschied zwischen einer Variablen und einem Platz in ihr: Was an
  dem einen geht, geht an dem anderen.
- **Geändert wird am Platz.** Nichts wird herausgelesen und zurückgeschrieben: In der Klasse ist
  `Cars[car].Wheels[wheel].Slip += by;` genau diese Zeile C++ auf den Membern; der Interpreter
  ändert den Wert der Variablen an derselben Stelle (`Instance::change`).
- **Ein Platz neben einer Liste ist ein eigener Eintrag mit den Defaults, von dem nichts
  bleibt.** Führt ein Index des Wegs neben seine Liste, geht der Platz dort in einem eigenen
  Eintrag weiter, der die Defaults seines Typs hat – eine Struktur die Defaults ihrer Felder.
  Gelesen wird dort dieser Default; was dort geschrieben wird, liest niemand; eine Funktion, die
  den Platz als Referenz bekommt, arbeitet auf diesem Eintrag, und nach dem Aufruf ist er weg.
  Was ein Schritt gibt, ist, was er auf diesem Eintrag gibt (`n5.value = (Cars[99].Speed +=
  1.0);` gibt den Default plus 1).
- **Einen Platz zu nennen ändert nichts.** Jede Nennung neben einer Liste hat ihren eigenen
  Eintrag: Zwei solche Plätze sind zwei Einträge, und was eine Funktion hält, bleibt, was es
  ist, wenn irgendwo ein anderer Platz genannt wird – auch in derselben Anweisung, gleich in
  welcher Reihenfolge ein Compiler sie ausrechnet. In jeder Stufe dasselbe: in der Klasse durch
  `kern::List` (`kern/logic/nodes.h`), deren `[]` neben der Liste einen solchen Eintrag gibt (er
  bleibt, bis die Engine die Klasse wieder verlassen hat – `beside::Visit`); im Interpreter durch
  `Instance::spot`. Wo der Eintrag da ist, kostet `[]` in der Klasse einen Vergleich.
- **Ein Platz ist vom Typ dessen, was dort steht.** Die Pins des Knotens haben diesen Typ (der
  Wert eines Set, die Menge eines Add, der Eintrag eines Listen-Schritts); Add zählt Zahlen, ein
  Listen-Schritt braucht eine Liste. Führt der Weg durch etwas, das die Variable nicht hat –
  ein Feld, das es nicht gibt, ein Eintrag von etwas, das keine Liste ist –, meldet `check()` es
  mit der Stelle (`Held.Damage is float: it has no entries`).
- **Dokumente von früher:** Set Field und Set List Item waren eigene Knoten. Beim Laden wird
  jeder zu dem Set an seinem Platz, das er ist (`Held.Damage = wert;`, `Scores[index] = wert;`).

### Übergeben statt kopieren

Eine Liste, ein Text, eine Struktur mit einem von beiden hält eigenen Speicher. Wo C++ so einen
Wert weiterreicht, statt ihn zu kopieren, tut es die Klasse eines Blueprints auch – sonst kostete
sie mehr als der Quelltext, aus dem sie kommt. Dafür gibt es zwei Dinge: `std::move` im Text,
und den Baustein **Take**.

```cpp
struct PfadResult { List<Vector> punkte = List<Vector>{}; };
PfadResult Pfad(List<Vector> start = List<Vector>{}, Int n = 3) {
  List<Vector> Punkte = List<Vector>{};
  Punkte = std::move(start);           // der Eingang wird hier zum letzten Mal gelesen
  for (auto it3 = flow_for(n3, 1, n); it3.next();) {
    n4 = Glatt(std::move(Punkte));     // Punkte wird gesetzt, bevor es wieder gelesen wird:
    Punkte = std::move(n4.punkte);     // Punkte = Glatt(Punkte) kopiert nichts
  }
  return {std::move(Punkte)};          // der Aufruf ist vorbei
}

struct LeerenResult { List<Float> log = List<Float>{}; };
LeerenResult Leeren() {
  var_take(n6, Log);                   // Take: gibt die Liste, Log ist danach leer
  return {std::move(n6.value)};        // was der Schritt direkt davor gab
}
```

- **`std::move(wert)` steht genau dort, wo den Wert danach nichts mehr braucht.** Das sind zwei
  Fälle, und der Text eines Graphen hat es in genau diesen:
  - **eine lokale Variable der Funktion oder einer ihrer Eingänge als Wert, als Ganzes, wo sie zum
    letzten Mal gelesen wird:** Nichts sonst, was der Schritt liest, nennt sie (`return {Punkte,
    list_length<Vector>(Punkte)};` kopiert), und auf keinem Weg von dem Schritt aus wird sie
    gelesen, bevor ein Set sie als Ganzes neu setzt. In einem Return ist das immer so – C++ tut
    dort dasselbe bei `return Punkte;`. In einer Schleife zählt die nächste Runde mit: Was jede
    Runde liest, wird kopiert; was jede Runde erst neu setzt, wird übergeben. Jeder Aufruf hat
    seine lokalen Variablen für sich (in der Klasse sind es die von C++), darum ist das allein
    eine Frage der Schritte dieses Aufrufs.
  - **die Variable, die ein Wert als ersten Eingang liest und die der eine Schritt, der diesen Wert liest,
    als Ganzes auf ihn setzt** – bei einem Knoten, der das von sich sagt (`NodeDef::takes_first`: Append):
    `O = text_append(std::move(O), x, "");` hängt dort an, wo O seine Zeichen hat. Den alten Wert liest danach
    nichts mehr (der Schritt setzt O sofort neu); was die anderen Eingänge lesen, ist vorher gelesen, und ist
    ein anderer Eingang O selbst (`text_append(std::move(O), O, "")`), nimmt text_append O, wie es war.
  - **was der Schritt direkt davor gab** (`n4.punkte`), wenn dieser Eingang es als einziger liest.
    „Direkt davor“: ein einfacher Schritt, dessen einer Weg zu diesem Schritt führt, und kein
    anderer Weg führt hierher – der Schritt läuft genau einmal nach jedem seiner Läufe, und
    dazwischen läuft nichts. (Was ein Schritt gibt, steht in einem Member der Klasse, den alle
    Läufe teilen: Läge ein Schritt dazwischen, der einen Handler auslösen kann, könnte ein zweiter
    Lauf den Wert nehmen, den der erste noch liest.)

  Das gilt für jeden Schritt (ein Set, ein Aufruf, ein Return, ein Knoten der Engine); ein While
  liest seine Bedingung vor jeder Runde, ein Wert-Knoten, wann immer er gelesen wird – sie
  übergeben nichts. Variablen des Blueprints bleiben, wo sie sind: Die nimmt nur ein Take.
- **Der Graph sagt dazu nichts.** Der Draht ist derselbe Draht; übergeben oder kopiert, der Wert,
  der ankommt, ist derselbe, in jeder Stufe. `std::move` ist allein Sache des Textes:
  `Writer::hands_over` (notation.cpp) entscheidet es aus dem Graphen – „wird noch gebraucht“ ist
  dort eine Rechnung über die Schritte eines Aufrufs (`Writer::needed_after`: wohin die Wege
  führen, was jeder Schritt liest und setzt; wo ein Weg im Rumpf einer Schleife endet, folgt die
  Schleife wieder, in einem Block einer Sequence die Blöcke danach).
- **Der Leser nimmt `std::move` nur dort an.** Fehlt es, wo der Text es hätte, ist es derselbe
  Graph (und `to_cpp` schreibt es hin). Steht es woanders – an einem Wert, der noch gebraucht
  wird, an einer Variablen des Blueprints, an einem Wert-Knoten, an einer Zahl –, wird der Text
  mit der Stelle abgelehnt: C++ ließe dort einen Platz leer, den der Blueprint noch liest.
- **Take** (`var.take`, „Take Variable“) ist ein Schritt an einem Platz, wie Set: Er gibt, was dort
  steht, und lässt den leeren Wert des Typs zurück – eine Liste ohne Einträge, einen leeren Text,
  0, eine Struktur mit ihren Defaults. In der Klasse ist das `std::exchange(platz, {})`: Die Liste
  wird weitergereicht, nicht kopiert. Im Interpreter tauscht der Knoten den Wert am Platz gegen
  den leeren (`Instance::change`). Neben einer Liste gibt er den Default, wie jedes Lesen dort.
  Für die Regel der gehaltenen Listeneinträge (Referenz-Eingänge) ist ein Take ein Set: Er setzt
  etwas an die Stelle dessen, was dort stand.

### Texte des Programms

Ein Text, der im Blueprint ausgeschrieben ist – der Wert an einem Pin, der Default einer Variablen
oder eines Felds, ein Eintrag einer ausgeschriebenen Liste –, gehört zum Programm. In der Klasse
ist `Text` deshalb kein `std::string`, sondern `kern::logic::Text` (`nodes.h`):

- **Ein ausgeschriebener Text wird nicht kopiert.** `Text Name = "spawncity-facades";` verweist auf
  die Zeichen, die das Programm ohnehin hält – wie ein `const char*` auf ein Literal in C++. Den
  Wert weiterzugeben, in eine Struktur zu setzen, aus einer Funktion zu geben, zu vergleichen
  fordert keinen Speicher an, wie lang der Text auch ist.
- **Ein Text, der beim Laufen entsteht**, hält seine Zeichen selbst, so wie ein `std::string`:
  Append, eine Zahl als Text, was die Engine gibt. Ihn zu kopieren kostet, was es in C++ kostet;
  wo er zum letzten Mal gelesen wird, reicht `std::move` ihn weiter.
- **Die Knoten lesen die Zeichen, wo sie stehen** (`text_equal`, `text_contains`, `text_length`);
  `text_append` fordert für das Ergebnis einmal Speicher an. Der Name eines Werts einer
  Aufzählung (`enum_name`) ist ebenfalls ein Text des Programms.
- **Im Interpreter ändert sich nichts**: Dort ist ein Text ein Wert wie jeder andere. Was ein
  Blueprint rechnet, ist in jeder Stufe dasselbe, Zeichen für Zeichen.

Wer die Klasse von Hand aus C++ ruft: Ein `std::string` wird zu einem `Text` (er wird gehalten),
ein Literal auch (es wird referenziert). Ein Puffer, in den geschrieben wird (`char b[64]`), wird
abgelehnt – seine Zeichen gehören in einen `std::string`. Gelesen wird ein `Text` als
`std::string_view` (`text.view()`), als eigener `std::string` mit `text.str()`.

### Text formatieren

**Format Text** (`text.format`) macht einen Text aus einem Format, wie es `printf` in C hat, und den
Werten seiner Umwandlungen – Zeichen für Zeichen, was `snprintf` gibt:

```cpp
Text Zeit = text_format<"%02d:%06.3f">(-1, minuten, sekunden);   // "03:07.250"
Text Kurz = text_format<"%s">(3, name);                          // höchstens 3 Bytes, wie snprintf mit Größe 4
```

- Das Format ist die Einstellung; seine Umwandlungen bestimmen die Eingänge, in ihrer Reihenfolge:
  `%d %i %u %x %X %o %c` nehmen ein Int, `%f %F %e %E %g %G` ein Float, `%s` einen Text, `%%` ist ein
  Prozentzeichen. Flags `- + Leerzeichen 0 #`, Breite und Genauigkeit als Zahlen (bis 512); `*`
  gibt es nicht. Breiten der ganzen Zahlen wie in C: `hh` 8, `h` 16, ohne 32, `l ll j z t` 64 Bit.
- Der erste Eingang **Most**: höchstens so viele Bytes (das `size - 1` von `snprintf`); kleiner als
  0: alles.
- Zahlen werden exakt gerundet (`std::to_chars`, die Rundung von `printf`: die nächste Dezimalzahl
  zum binären Wert, bei Gleichstand gerade) – auf jeder Maschine derselbe Text. (Einzige bekannte
  Abweichung von glibc: `%#g`, wo glibc gegen den C-Standard eine Null zu wenig schreibt.)
- Ein Format, das der Knoten nicht kennt, ist ein Fehler des Graphen, mit Grund.

### Texte lesen

Was `std::string` und `std::string_view` über ihre Zeichen sagen, sagt je ein Knoten – mit derselben
Antwort, Zeichen für Zeichen (`logic::texts`, `nodes.h`). Ein Platz in einem Text ist ein `Int`; wo
C++ `npos` gibt (ein `size_t`, der kein Platz ist), ist es **−1** – der `size_t`, mit Vorzeichen
gelesen, wie ein Blueprint jeden `size_t` hält –, und ein Platz, der hineingeht, wird ebenso gelesen
(−1: `npos`, „bis zum Ende“).

```cpp
Int Leer = text_find(Befehl, " ", 0);                 // cmd.find(' ')
Bool Ist = math_compare<"==">(kern::to<Float>(text_rfind(Befehl, "set ", 0)), 0.0);   // cmd.rfind("set ", 0) == 0
Text Rest = text_sub(Befehl, 4, -1);                  // cmd.substr(4)
Befehl = text_erase(std::move(Befehl), 0, 3);         // cmd.erase(0, 3) – am Platz, ohne Kopie
```

| Knoten | C++ | gibt |
|---|---|---|
| Find Text, Find Last Text | `find(b, from)`, `rfind(b, from)` | den Platz oder −1 |
| Find First Of, Find Last Of, Find First Not Of, Find Last Not Of | `find_first_of(set, from)` … | den Platz oder −1 |
| Sub Text | `substr(at, count)` | die Zeichen (count −1 oder über das Ende: bis zum Ende) |
| Starts With, Ends With | `starts_with(b)`, `ends_with(b)` | Bool |
| Text Less | `a < b` | Bool – Byte für Byte als `unsigned char`, wie `std::string` ordnet |
| Insert Text, Erase Text, Replace Text | `insert(at, b)`, `erase(at, count)`, `replace(at, count, b)` | den geänderten Text |
| Repeat Text | `std::string(count, c)` | den Text so oft hintereinander (höchstens 2^24 Zeichen) |
| Reserve Text | `reserve(count)` | den Text, wie er ist – in der Klasse mit Platz für Count Zeichen (höchstens 2^24) |
| Text of Bytes | `std::string(reinterpret_cast<const char*>(bytes) + at, count)` | Count Bytes einer Liste ab At, jedes auf 8 Bit geschnitten |
| Bytes of Text | `std::vector<u8>(text.begin(), text.end())` | die Bytes des Texts als `List<U8>` |
| Insert Text Bytes (Schritt) | `bytes.insert(bytes.begin() + at, text.begin(), text.end())` | die Bytes des Texts in eine Liste ganzer Zahlen, wo sie steht, in einem Zug |

- **Wo C++ wirft** (`at` hinter dem Ende bei `substr`, `insert`, `erase`, `replace`: `std::out_of_range`,
  was ein Programm ohne Ausnahmen beendet), gibt Sub Text den leeren Text, die drei anderen den Text,
  wie er ist – in jeder Stufe gleich.
- **Kosten wie in C++:** Die Knoten lesen die Zeichen, wo sie stehen; Sub Text macht einen Text aus
  einem Teil (wie `substr`: eine Kopie seiner Zeichen). Insert, Erase und Replace ändern den Text, den
  sie bekommen – reicht der Text ihn mit `std::move` weiter, ändern sie ihn am Platz, ohne Kopie. (Ein
  Teil eines `std::string_view` ist in C++ keine Kopie, im Blueprint schon: ein Text hält seine
  Zeichen – bis 15 Zeichen ohne Anforderung von Speicher, wie `std::string`.) Ebenso Append: Ein Text,
  den der Text mit `std::move` weiterreicht und der seine Zeichen hält, bekommt das Angehängte an seinem
  Platz – `Log = text_append(std::move(Log), x, "")` kostet, was `log += x` kostet; mit Reserve Text vorher
  ohne neue Anforderung.
- `compare()` sagt in C++ nur sein Vorzeichen fest zu – der Konverter schreibt es nicht, `==` und `<`
  schon.

### Zahlen und Wörter aus einem Text

**Parse Float**, **Parse Float 32**, **Parse Int**, **Parse Int Unsigned** lesen eine Zahl an einem
Platz eines Texts, wie C sie liest: `strtod`, `strtof`, `strtoll`, `strtoull` (und mit ihnen `atof`,
`atoi`, `atol`, `strtol`, `strtoul` – `long` hat 64 Bit). **Scan Text** liest wie `sscanf`:

```cpp
ParsedFloat Z = text_parse_float(Befehl, 6);          // std::strtod(cmd.c_str() + 6, &end): Z.value, Z.end
Int N = int64_to_int(text_parse_int(Befehl, 7, 10).value);   // std::atol(cmd.c_str() + 7)
text_scan<"%lf %lf %95[^\n]">(n12, Befehl, 6, Lat, Lon, Name);   // sscanf(cmd.c_str() + 6, …, &lat, &lon, name)
Lat = n12.v0;  Lon = n12.v1;  Name = n12.v2;          // n12.count: was sscanf gibt
```

- **Der Text als C-String an einem Platz** (`s.c_str() + at`): von `at` bis zu seinem ersten Null-Byte;
  ein `at` hinter dem Text (oder unter 0 – in C ein Zeiger ins Nichts) liest einen leeren.
- **End** ist der Platz direkt hinter dem Gelesenen – nichts gelesen: `at` selbst, wie Cs `end`-Zeiger
  der ist, den der Aufruf bekam. Die ganzen Zahlen geben ihre 64 Bit als `Int64` (jenseits des Bereichs
  das Ende des Bereichs wie C, unsigned mit `-` davor das Zweierkomplement); Base 0 liest das Präfix
  (`0x`, `0b`, `0`).
- **Scan Text:** Das Format ist die Einstellung; jede Umwandlung, die einen Wert gibt, hat einen Ausgang
  (`v0` …) und einen Eingang **Before** mit dem, was dort vorher stand – es bleibt, wo der Scan nicht
  hinkommt (wie die Variable, in die `sscanf` nicht schrieb). `%d %i %u %o %x %X %b` geben ganze Zahlen
  (`hh h` und ohne: 8, 16, 32 Bit als Int – wie C sie abschneidet; `l ll j z t q L`: 64 Bit als Int64),
  `%f %e %g %a` (`F E G A`) eine Zahl (ohne: ein `float`, `l`: ein `double`), `%s` und `%[…]` ein Wort,
  `%n` die gelesenen Zeichen; Breiten, `*` (gelesen, nicht gegeben), `%%`; ein Leerzeichen im Format
  liest jede Folge von Leerzeichen. **Count**: wie viele Werte gelesen wurden, −1, wenn der Text vor dem
  ersten endete. Was das Format nicht hat (`%c`, `%m`, `%Lf`, `$`), ist ein Fehler des Graphen, mit Grund.
- **Zeichen für Zeichen wie glibc** (2.39, im Modus von C23, mit dem C++ übersetzt: `0b` vor einer
  binären Zahl; C-Locale): dieselben Zeichen gelesen, derselbe Wert, dieselbe Anzahl – `logic::scan`
  geht den Weg von glibcs Scanner Schritt für Schritt (`"100ergs"` mit `%f`: 100, das `e` ist gelesen;
  `"0x"` mit `%f`: kein Wert; `%x` von `"0xg"`: 0). Den Wert einer endlichen Zahl rechnet die
  C-Bibliothek aus den gelesenen Zeichen (korrekt gerundet – auf jeder Maschine derselbe);
  unendlich, NaN und die Nutzlast einer NaN (`"nan(0x7f)"`) rechnet der Knoten selbst, wie glibc.
  Gegen glibc geprüft mit 12 Millionen Eingaben und Formaten, ohne eine Abweichung.
- In der Klasse fordern die Knoten keinen Speicher an (eine Zahl von mehr als 255 Zeichen ausgenommen);
  Scan Text macht einen Text nur für ein Wort, das es liest – eines bis 15 Zeichen ohne Anforderung.

### Referenz-Eingänge

Ein Eingang einer Funktion ist ein **Wert** – der Wert, den er beim Aufruf hatte – oder eine
**Referenz**: Dann gibt der Aufruf keinen Wert, sondern nennt einen Platz (eine Variable, ein
Feld, einen Listeneintrag – siehe „Plätze“), und die Funktion arbeitet auf diesem Platz, wo er
steht. Nichts wird hinein- oder herauskopiert.

```cpp
/// Ändert das Rad, das der Aufruf nennt.
void Skid(Wheel& wheel, Float by = 0.5) {
  wheel.Slip += by;
  list_add(wheel.Marks, wheel.Slip);
}
/// Liest das Auto, wo es steht.
KERN_PURE WearResult Wear(const Car& car, Int wheel = 0) {
  return {car.Wheels[wheel].Slip, car.Name};
}

void Drive(Car& car, Int wheel = 0) {
  car.Speed += 1.0;
  Skid(car.Wheels[wheel], 0.25);          // ein Platz in dem, was die Funktion selbst bekommen hat
}

KERN_EVENT(on1, event_tick)
void on1(Float delta) {
  Drive(Cars[2], 0);                       // der Platz: ein Eintrag einer Liste
  Heat = Wear(Mine, 1).slip;
}
```

- **`Car& car`** – die Funktion liest und ändert den Platz. **`const Car& car`** – sie liest ihn
  nur; so ein Eingang kann auch ein Platz sein, der selbst nur gelesen wird (ein Eingang als
  Wert, eine andere const-Referenz), und eine Funktion, die als Wert gelesen wird (`KERN_PURE`),
  hat nur solche. Ein Referenz-Eingang hat keinen Default: Der Aufruf nennt seinen Platz.
- **Die Referenzen stehen vor den Werten** (Regel, `check()`): Ein Eingang als Wert steht mit
  seinem Default im Kopf (`Float by = 0.5`), und in C++ hat nach einem Parameter mit Default jeder
  weitere einen. Der Editor hält diese Reihenfolge (ein Eingang, der Referenz wird, rückt hinter
  die letzte Referenz), der Leser meldet einen Kopf, der sie nicht hat.
- **In der Funktion ist er wie eine Variable benannt:** gelesen `car`, `car.Speed`,
  `car.Wheels[i].Slip`; gesetzt und geändert wie jeder Platz. Im Graphen sind das die
  Variablen-Knoten mit den Einstellungen „variable“ (der Eingang) und „scope“ (die Funktion); der
  Function Entry hat für einen Referenz-Eingang keinen Pin. Auch in einem Eingang als Wert kann
  ein Platz gelesen werden (`given.Wheels[0].Slip`) – geändert wird er nicht.
- **Der Aufruf nennt den Platz** statt eines Werts: eine Variable des Blueprints, eine lokale
  Variable oder ein Eingang der Funktion, in der der Aufruf steht, und von dort Felder und
  Listeneinträge. Im Graphen sind das Einstellungen des Call-Knotens (`<Eingang>.variable`,
  `<Eingang>.path`, je Listeneintrag ein Index-Eingang `<Eingang>.path0` …; „scope“ nennt die
  Funktion, in der der Aufruf steht). Der Platz hat genau den Typ des Eingangs – nichts wandelt
  sich um.
- **Eine Sicht zum Lesen ist kein Platz** (Regel des Konverters, der Knoten der Engine und des Lesers
  gleich): Ein `const T*`, durch den eine Funktion nur liest, und ein `kern::Span<const T>` sind im
  Blueprint ein **Eingang als Wert** – `List<T> values` (der Zeiger dazu sein Platz darin, `Int
  values_at`). Dorthin geht eine Liste jeder Länge und ebenso eine Liste fester Länge
  (`const f32 rec[3]`, `Fixed<Float, 3>`: ihre Einträge als Liste) – ein Referenz-Eingang dagegen hätte
  genau einen Typ. So ruft das Spiel `m.push_extra(rec)` der Engine (`MeshData::push_extra(const f32*)`)
  mit einem Array, ein anderes mit `v.data() + k`. Eine Sicht zum **Schreiben** (`kern::Span<T>`) ist
  der Platz: `List<T>& out`, ein Referenz-Eingang – was die Funktion hineinschreibt, steht beim
  Aufrufer. Eine solche Sicht auf eine andere Liste zu setzen (`out = other;`) wartet mit Grund.
  Die Knoten der Engine nehmen ein `Span<const T>` und einen `const T*` mit `Count` ebenso als Liste
  (`tools/engine_api.py`). In der Klasse ist der Wert eine Liste des Aufrufs (aus einem Array: seine
  Einträge kopiert); im Interpreter teilt er die Einträge, bis jemand schreibt.
- **In jeder Stufe dasselbe.** In der Klasse ist der Eingang eine Referenz von C++. Im
  Interpreter ist er für die Dauer des Aufrufs der Platz, den der Aufruf genannt hat
  (`Instance::Spot`): Jeder Knoten, der ihn liest oder ändert, tut es dort. Nennt der Aufruf
  einen Platz neben einer Liste, arbeitet die Funktion auf dessen eigenem Eintrag (siehe
  „Plätze“) – und wem sie ihn weitergibt, auf demselben.
- **Ein Eintrag, der gehalten wird, bleibt, wo er ist** (Regel, `check()`): Nennt ein Aufruf
  einen Platz in einer Liste (`Cars[i]`, `Cars[i].Wheels[j]`), dann ändert nichts, was die
  Funktion tut – sie selbst oder was sie aufruft –, die Länge dieser Liste oder setzt eine andere
  an ihre Stelle. So bleibt „kein Index führt ins Leere“ auch dort wahr, wo die Referenz eine
  Referenz von C++ ist. Die Liste selbst als Referenz zu geben und zu ändern
  (`Fill(Cars[i].Marks)`), ein Feld des Eintrags zu ändern oder eine andere Liste – das alles
  geht.
- **Handler, während ein Eintrag gehalten wird** (geprüft): Führt die Funktion einen Schritt aus,
  der Handler starten kann (Call Event, Call on Actor, ein Gameplay-Schritt: `NodeDef::raises`),
  weiß niemand vorher, ob ein Handler die Liste ändert – C++ hätte dann eine Referenz ins Leere
  (undefiniert). Der Aufruf wird darum geprüft, in jeder Stufe gleich: vor ihm wird jede Liste
  beliebiger Länge (jede Map, jeder besessene Wert) auf dem Weg zum Eintrag gemerkt, nach ihm
  muss sie dieselbe Länge haben – in der Klasse auch ihre Einträge an derselben Stelle (`data()`) –,
  sonst endet der Lauf dort mit einem Fehler wie am Schleifenwächter (`Runtime::held_lost`: die
  Schleifen der Kette enden, die Kette läuft zu Ende, der Blueprint wird angehalten). Im Text steht
  die Prüfung um den Aufruf – sie folgt aus dem Graphen, der Leser liest sie als nichts:
  `const kern::logic::Held held_12(Cars, Cars[n4.index].Wheels); Car_step(Cars[n4.index].Wheels[0]); held_after(held_12);`
  (die Listen von außen nach innen; die Klasse sieht eine innere nur an, solange die äußere blieb).
  Der Interpreter und der JIT prüfen die Längen in `Instance::call`. Eine Funktion, die als Wert
  gelesen wird, rechnet nur – sie startet keine Handler; startet sie doch welche, wird ein solcher
  Eintrag abgewiesen. Ein Eintrag einer Liste fester Länge (`Fixed<Car, 2> Two`, siehe „Listen
  fester Länge“) bleibt immer, wo er ist: `Shout(Two[1])` braucht keine Prüfung,
  `Hum(Two[1].Marks[0])` prüft `Two[1].Marks`.
- **Von außen** (`Instance::call`, der Kleber der Klasse) nimmt ein Referenz-Eingang einen Wert:
  Er ist dann eine eigene Variable des Aufrufs, die mit diesem Wert beginnt, und was die
  Funktion aus ihr gemacht hat, steht hinter den Ausgängen in `results` – für jeden
  Referenz-Eingang, der nicht const ist, in der Reihenfolge der Eingänge.
- **Call on Actor gibt Werte:** Eine Funktion eines anderen Blueprints (`KERN_EXTERN`) hat keine
  Referenz-Eingänge. Hat der andere Blueprint sie unter einem anderen Namen, sagt ihn
  `KERN_EXTERN_AS("Update") ZombiesUpdateResult Zombies_Update(...);` (JSON: `"remote"`) – so ruft ein
  Blueprint die Funktionen „Update“ zweier Actors, die verschieden aussehen; Call on Actor ruft sie in
  jeder Stufe beim Namen des anderen Blueprints.

### Bibliotheken

Eine **Bibliothek** ist ein Blueprint, der nichts behält: Er hat Typen, Konstanten
(`KERN_CONST`) und Funktionen, keine Variablen, keine Events, keine State Machines – und keinen Knoten, der zwischen zwei Aufrufen
etwas behält (Do Once, Gate, Flip Flop, die eigene Folge eines Random, ein Warten). Andere
Blueprints **benutzen** sie: Sie haben dann ihre Typen und rufen ihre Funktionen direkt auf. So
steht jede Funktion einmal im Projekt.

```cpp
struct Workshop : virtual kern::Library {                       // eine Bibliothek
  KERN_STRUCT(Wheel) { Float Slip = 0.5; List<Float> Marks = List<Float>{}; };

  /// Ändert das Rad, das der Aufruf nennt.
  void skid(Wheel& wheel, Float by = 0.5) {
    wheel.Slip += by;
    list_add(wheel.Marks, wheel.Slip);
  }
  struct wearResult { Float slip = 0.0; };
  KERN_PURE wearResult wear(const Wheel& wheel) {
    return {wheel.Slip};
  }
};

struct Garage : virtual kern::Blueprint, virtual Workshop {     // ein Blueprint, der sie benutzt
  List<Wheel> Spare = List<Wheel>{};                            // Wheel: der Typ der Bibliothek
  Float Seen = 0.0;

  void Check(Int at = 0) {
    Workshop::skid(Spare[at], 1.0);                             // direkt, mit einem Platz des Aufrufers
    Seen = Workshop::wear(Spare[at]).slip;
  }
};
```

- **Im Text ist die Bibliothek eine Basis.** `virtual kern::Library` sagt, dass der Blueprint
  eine Bibliothek ist (`kern::Library` ist `kern::Blueprint`); wer Bibliotheken benutzt, nennt sie
  als weitere Basen: `struct Garage : virtual kern::Blueprint, virtual Workshop, virtual Parts`.
  Auch eine Bibliothek kann Bibliotheken benutzen (`virtual kern::Library, virtual Parts`). Das
  `virtual` heißt: Ein Blueprint und seine Bibliotheken teilen, was ein Blueprint ist – es gibt
  eine Welt, ein Budget, jede Bibliothek einmal.
- **Der Aufruf nennt die Bibliothek:** `Workshop::skid(Spare[at], 1.0);`, was ein Aufruf gab, ist
  `Workshop::twiceResult n5;`. In C++ ist das der Aufruf einer Funktion einer Basisklasse: einmal
  übersetzt, direkt. Eine Referenz ist ein Platz des Aufrufers, wie bei einer eigenen Funktion.
- **Der Name einer Bibliothek ist ein Name von C++ wie jeder andere:** Eine Variable, eine
  Funktion, ein Eingang darf so heißen wie eine Bibliothek, die der Blueprint benutzt (`Rng rng`
  neben `rng::next(rng)`) – wo die Bibliothek gemeint ist, steht `Bibliothek::name`, und C++ sucht
  dort nur nach einem Typ. Darum heißt kein Typ des Blueprints wie eine seiner Bibliotheken. Die
  Eingänge und lokalen Variablen einer Bibliotheksfunktion sind Namen der Bibliothek: Sie stoßen
  an keinen Namen dessen, der sie benutzt.
- **Die Typen der Bibliothek hat, wer sie benutzt** – auch die der Bibliotheken, die sie selbst
  benutzt –, ohne sie noch einmal zu deklarieren: In C++ ist `Wheel` *ein* Typ, darum bindet eine
  Referenz. Ein Name ist ein Typ: Nennt ein Blueprint einen Typ, den zwei seiner Bibliotheken
  deklarieren – oder er selbst und eine Bibliothek –, wird er abgelehnt. Was er nicht nennt,
  stört ihn nicht.
- **Die Konstanten einer Bibliothek sind ihre eigenen.** Ihre Funktionen lesen sie; wer die
  Bibliothek benutzt, hat seine eigenen – auch unter demselben Namen (in C++ verdeckt der eigene
  Member den der Basis; im einen Graphen des Interpreters heißt die der Bibliothek
  `Workshop::Step`).
- **Der Graph hält, was er von seinen Bibliotheken benutzt – und nur das:** wie die Funktionen
  aussehen, die er aufruft (Funktionen ohne Rumpf, `from` und der Name `Workshop::skid`), und die
  Typen, die er nennt (`from`: die Bibliothek, die sie deklariert) – in seinen Variablen, in dem,
  was seine Funktionen nehmen, geben und behalten, in den Einstellungen seiner Knoten –, samt
  denen, aus denen ihre Felder sind. Der Text zeigt beides nicht noch einmal. Was er nicht
  benutzt, hält er nicht: Bekommt eine Bibliothek einen Typ oder eine Funktion dazu, bleiben ihre
  Benutzer, wie sie sind – ihr Graph, ihr Hash, ihre übersetzte Klasse. Wer einen Text liest, der
  Bibliotheken nennt, braucht sie (`from_cpp(…, blueprints)`) – wie ein C++-Compiler ihren
  Header: Beim Lesen und bei einem Schritt im Editor steht alles der Bibliotheken zur Wahl
  (`take_libraries(…, whole)`), danach hält der Graph wieder, was er benutzt.
- **Interpreter und JIT führen einen Graphen aus:** Beim Start wird der Blueprint mit seinen
  Bibliotheken gebunden (`logic::link`): Die Funktionen, die er aufruft – und die sie aufrufen –,
  stehen dann mit ihrem Rumpf darin, unter ihrem Namen `Workshop::skid`. Ein Aufruf ist danach ein
  Aufruf wie jeder andere, in jeder Stufe dasselbe – mit den Typen, die diese Rümpfe nennen
  (der Blueprint selbst muss sie nicht halten). Die Regeln, die Aufrufen folgen (kein
  Selbstaufruf, „nur rechnen“, gehaltene Einträge), urteilen über diesen einen Graphen. Hält der
  Blueprint etwas anders, als seine Bibliothek es jetzt hat, bindet er nicht – und sagt, was.
- **Die Klasse** ist registriert unter dem Hash dieses einen Graphen: Ändert sich eine
  Bibliothek, passt die übersetzte Klasse ihrer Benutzer nicht mehr, und sie laufen im
  Interpreter, bis neu gebaut ist.

#### Die Bibliotheken der Engine

Was die Engine über sich selbst sagt, liefert die Engine und nicht das Level eines Spiels. Jeder Header der Engine, den ein
Blueprint benutzen kann, ist eine **Bibliothek der Engine**. Ihr Name folgt dem Pfad: `kern/physics/physics.h` heißt
`engine_physics_physics`. Sie enthält die Funktionen, die der Header definiert, und die Typen, die er für Blueprints
**ausdrücklich kennzeichnet**:

```cpp
struct KERN_BLUEPRINT_TYPE Pose { Vec3 position; Quat rotation; };      // kern/core/base.h
enum class KERN_BLUEPRINT_TYPE BodyType : u8 { fixed, kinematic, dynamic };
```

- Nur gekennzeichnete Typen sind Werte eines Blueprints. Die übrigen Typen bleiben in der Engine, etwa `logic::Graph`,
  `game::Level`, `game::Actor` und die Komponenten. Ein Knoten der Engine, der einen ungekennzeichneten Typ nimmt oder
  gibt, ist kein Knoten (`tools/engine_api.py --list` nennt ihn mit Grund).
- **Erzeugt beim Bau der Engine:** `tools/engine_api.py --libraries` übersetzt die Header (`tools/cpp_to_blueprint.py
  --engine <header>`) und schreibt `kern/src/logic/engine_libraries.gen.cpp`. Die Datei steht wie die anderen `*.gen.*`
  im Repo, deshalb braucht der Bau kein clang. Jede Bibliothek hat eine **Marke** (Hash ihres Textes).
- **Welche Header Bibliotheken sind**, steht in keiner Liste: Jeder Header unter `kern/include/kern` (ohne `*.gen.h` und
  `test/`), der einen Typ mit `KERN_BLUEPRINT_TYPE` kennzeichnet, ist genau eine Bibliothek, benannt nach seinem Pfad
  (`kern/input/actions.h`: `engine_input_actions`; `cpp_to_blueprint.marked_headers`). Fehlt einer im Bau, bricht der
  Konverter ab, bevor er etwas wandelt, mit Header und Grund. Was ein Text nennt (Bibliothek, Typ, Funktion), prüft er
  bei jedem Text, den er schreibt – dieselbe Prüfung wie `tools/engine_api.py --check <texte>` (`engine_names_missing`).
  Fall: `tools/converter_cases/libraries.py`.
- **Da in jeder Laufzeit, in jedem Leser und im Editor**, ohne dass ein Level sie enthält (`kern/logic/engine_libraries.h`).
  `with_engine(blueprints)` ist der eine Weg, auf dem jeder Leser eine Bibliothek findet: Ein Name der Engine ist immer
  die Bibliothek der Engine. libraries_of, take_libraries, link, from_cpp und apply_cpp gehen ihn selbst.
- **Ein Level enthält keine Bibliothek der Engine und keine Kopie ihrer Typen oder Funktionen.** Es nennt sie in `uses`
  und notiert ihre Marken (`"engine": {"engine_physics_physics": "<marke>"}`). Beim Lesen bekommt jeder Blueprint, was er
  von ihnen benutzt, aus der Engine (`hold_engine`). Bekommt ein Engine-Struct ein Feld dazu, bleibt das Level gültig.
  Ein Level, das doch eine Kopie hält (einen Akteur `engine_*` oder einen Typ oder eine Funktion mit
  `"from": "engine_…"`), wird abgelehnt, mit Akteur, Name und Grund. Einen zweiten Leseweg gibt es nicht.
- **Der Konverter schreibt keine Bibliothek der Engine in Level oder Projekt**, auch wenn eine Quelle des Programms einen
  Header der Engine einbindet und seine Funktionen ruft (`engine_library`): Er schreibt ihren Text und ihren Test, sein
  Protokoll sagt „engine_math_math: the engine - a library of the engine …“, und was das Programm von ihr benutzt, ist nie
  deshalb im Projekt. Nur ein Lauf über die Engine selbst (`--engine`) schreibt sie. Fall: `tools/converter_cases/placement.py`.
- Eine Bibliothek der Engine benutzt nur Bibliotheken der Engine. Paar-Typen, die die Engine braucht, stehen in ihr selbst
  und nie in `shapes` (Test `engine_libraries_use_no_library_of_a_level`).
- Im Editor stehen sie unter „Engine“ und sind schreibgeschützt.
- Ihre Klassen schreibt `tools/blueprint_cpp` aus den Graphen der Engine, nicht aus dem Level. Die Felder binden deshalb immer
  so, wie der Header der Engine sie deklariert.
- `tools/engine_api.py --check <level | texte>` nennt, was ein Level oder ein Verzeichnis von Texten von den
  Bibliotheken der Engine braucht, das diese nicht haben (Typen und Funktionen, mit wer sie nennt). Das geht ohne clang
  und ohne vollen Lauf.
- Ein Level notiert die Marken. Passt ein Blueprint beim Lesen nicht mehr zur Engine, nennt die Meldung, was sich seither
  geändert hat (`engine_physics_physics: written with …, the engine has …`).

### Exporte: eine Funktion unter festem C-Namen
Ein Programm gibt seinem Host (dem Skript einer Seite) Funktionen unter festen Namen – das C++ eines
Programms schreibt dafür `KERN_EXPORT(name)`. Ein Blueprint kann das selbst: Die Funktion trägt den Namen
und sagt, wie ihre Werte hinüberkommen (`Function::exported`, `Function::wire`; im Level `"export"`,
`"wire"`):

```cpp
KERN_EXPORT_AS("game_hud", "text len bytes len i32 -> text") game_hudResult game_hud(Text ask = "", Int ask_length = 0, List<Int> data = List<Int>{}, Int data_length = 0, Int view = 0) { ... }
```

- Ein Wort je Eingang und je C-Parameter, in ihrer Reihenfolge; nach `->` der eine Ausgang (oder keiner).
  `i32`, `u32`, `f32`, `f64`: eine Zahl dieses C-Typs (eine Zahl oder ein Bool als Wert; C++ wandelt sie,
  wie C++ wandelt – `f32` ist, was der Host als 32-Bit-Zahl gibt). `text`: hinein ein Zeiger auf die
  Zeichen, so viele, wie das `len` danach sagt (ohne `len` bis zur 0), heraus ein Stück (unten). `bytes`: hinein ein Zeiger auf u8 – eine `List<Int>`
  der Bytes, so viele, wie das `len` danach sagt (es muss folgen). `len`: ein Int-Eingang, die Länge davor
  (u32) – so kommt das C++ `const char* text, u32 length` eines Programms Wort für Wort herüber.
  `at`: ein Int-Eingang ohne C-Parameter, direkt nach `bytes` – der Platz in der Liste. Ein Zeiger des C++ ist
  im Blueprint die Liste und der Platz darin (wie überall, wo der Konverter einen Zeiger liest); vom Host kommt
  der Anfang, also 0. So wird `const u8* bytes, u32 length` zu `bytes at len`. `floats`: wie `bytes`, ein Zeiger
  auf f32 – eine `List<Float>`, jede Zahl, wie C++ ein f32 wandelt (`const f32* samples, u32 count` wird
  `floats at len`).
- Heraus geht ein Text oder eine Liste – `bytes` (eine `List<Int>`, jeder Eintrag als u8), `floats` (eine
  `List<Float>`, jede als f32), wie C++ wandelt – als Stück `{Zeiger, Länge}`: Die C-Funktion hat einen letzten
  Parameter `u32* out_len`, einen Platz, den der Host gibt; sie gibt den Zeiger zurück und schreibt die Länge dorthin.
  Leer: null (ein Text: `""`), Länge 0. Das Stück gehört dem Export selbst – jede Export-Funktion hält ihren eigenen
  Platz (`kern::logic::export_text<&f>`, `export_bytes<&f>`, `export_floats<&f>` in `kern/logic/blueprint_class.h`),
  bis sie das nächste gibt: Kein Export überschreibt, was ein anderer gab, und ein Aufruf auf einem anderen Faden
  (der Audio-Rückruf) berührt nur seinen Platz. Hält der Platz schon so viel, fragt der Export keinen Speicher an.
  Das C++ eines Programms gibt ebenso (`return kern::logic::export_text<&sc_hud>(hud_json(), out_len);`); der
  Konverter liest so einen Export als Funktion, die den Wert gibt, und `out_len` als keinen Eingang.
- Die Klasse schreibt den Export in ihren Kleber (`logic::native_glue`): eine C-Funktion unter dem Namen, die die
  Funktion am Objekt ruft, das das Programm gebunden hat (`kern::logic::bind_blueprint<T>(runtime)` – die erste
  Instanz, die als T läuft – oder `bind_blueprint<T>(instance)` für genau diese; `kern/logic/blueprint_class.h`).
  Nichts bindet still, keine Instanz wird „die zuletzt gestartete“; nichts wird beim Namen gesucht. Die
  Programm-Laufzeit (`kern::game::Program`, `kern/docs/project.md` 4.) bindet beim Start jeden ihrer Blueprints, der als
  seine Klasse läuft – mit Exporten oder ohne, auch eine Bibliothek (`NativeBlueprint::bind_class`, im Kleber:
  `bind_blueprint_object`) –, und löst sie am Ende: das C++ des Programms ruft sie mit `blueprint<T>()`, ohne selbst zu
  binden. Zwei Objekte einer Klasse im Programm: der Start wird mit dem Namen abgewiesen (`program_binds_the_exports`,
  `program_beside_an_app_of_cpp`).
  Ein Export in einem Blueprint einer **Welt** wird abgewiesen: beim Lesen des Levels mit Stelle, von `validate`
  (Play startet nicht) und im Editor als Fehler des offenen Blueprints.
- **Exporte gehören zum Programm, nicht zu Welten:** je Klasse ist genau ein Objekt gebunden. Ein zweites
  `bind_blueprint`, solange eines gebunden ist, wird mit Fehler abgewiesen (`kern::fail`: „… is bound already“) – wer
  umbinden will, sagt es (`rebind_blueprint`) oder löst vorher (`unbind_blueprint`). Ein gebundenes Objekt, das endet,
  löst sich selbst (Kleber). Wird ein Export gerufen, während nichts gebunden ist, meldet er das über den Fehlerweg der
  Engine mit seinem Namen und Grund (`kern::logic::export_unbound`: „the export sc_hud: no instance of its Blueprint is
  bound“) und gibt dann ein leeres Stück – kein stiller Wert.
- Interpreter und JIT haben keine Exporte: ein Export gibt es im Programm, das die Klassen übersetzt.
- `logic::export_ok` sagt, was nicht passt (der Leser und das Level weisen es ab).

### Knoten der Engine

Was nur die Engine kann – ein Strahl durch die Physik, ein Mesh zeichnen, einen Ton mischen –, ist
ein Knoten (`tools/engine_api.py` liest die Header der Engine und schreibt die Tabelle
`kern/src/logic/engine_api.gen.cpp`, die Funktionen der Klasse `engine_nodes.gen.h` und den Fall
`kern/tests/engine_case.gen.h`, der jeden Knoten einmal aufruft): `kern::physics::World::cast_ray`
ist `engine.world.cast_ray`, im Text `engine_world_cast_ray(world, from, to …)`. Interpreter und
JIT rufen ihn durch eine Tür, `logic::Host::engine`; ein Test bindet dort den Stellvertreter
`logic::EngineStandIn`, der aus der Form jedes Ausgangs antwortet – gleich in jeder Stufe – oder
die Engine selbst. Eine Liste in der Form hat 0 bis 2 Einträge; eine Liste fester Länge – ein Feld,
das in C++ ein Array ist (`f32 m[16]` von `Mat4`: Form `{[16n]}`) – genau so viele, wie C++ hält; was da sein kann oder nicht (`std::optional`, `std::unique_ptr` eines Werts: Form `[?…]`) – keinen oder einen, nie zwei. Die Klasse ruft die Funktion der Engine selbst (unten: „In der Klasse der Aufruf
selbst“).

- **In der Klasse der Aufruf selbst** (`kern/logic/engine_direct.h`): Gibt der Host der Klasse die
  Objekte der Engine (`Host::engine_objects`, in der Klasse `kern_world.engine` – der Host eines
  Spiels, `GameWorld`, tut das), dann ist `engine_world_cast_ray(World, From, To, Filter, 0)` der
  Aufruf `objects.get<physics::World>(World)->cast_ray(From, To, filter, {})`: typisiert, ohne
  `logic::Value`, ohne Liste von Werten, ohne Namen. Jeder Eingang wird aus dem C++-Typ, den er in
  der Klasse hat, was die C++-Funktion nimmt – eine Zahl die Zahl, eine Struktur des Blueprints die
  der Engine Feld für Feld (der Reihe nach: die Struktur des Blueprints hat die Felder der Engine,
  sonst übersetzt die Klasse nicht), ein Enum der Wert an derselben Stelle –, und was die Funktion
  gibt, wird ebenso der Typ der Klasse. Was die Klasse schon als den Typ hält, den die Funktion
  nimmt, wird übergeben, wie es dasteht: ein `Float`, wo sie `f64` nimmt, ein `Vector` als `Vec3`,
  ein `Vector2` als `Vec2`, eine `List<Vector>` als `std::vector<Vec3>` (auch als Zeiger mit Anzahl), ein Text, der im
  Programm ausgeschrieben ist oder beim Lauf entstand, als `const char*`, `std::string_view` oder
  `const std::string&` – ohne Kopie. Ein Handle wird einmal nachgeschlagen, in denselben
  `EngineObjects`, die die Tür benutzt: ein Objekt, ein Handle, wer auch fragt. Wo die Funktion
  der Engine keinen Speicher anfordert, fordert der Aufruf keinen an.
  Er tut, was die Tür mit demselben Aufruf tut, Bit für Bit – auch wo ein Aufruf scheitert (ein
  Handle ohne Objekt der Klasse: der Host erfährt es, `Host::engine_failed`, die Ausgänge sind
  ihre Nullen; eine Struktur ihre Defaults) und wo niemand einen Ausgang liest (ein Objekt der
  Engine darin hat sein Handle trotzdem). Hat der Host keine Objekte oder gibt er sie nicht (ein
  Test, der die Aufrufe mitschreibt; der Stellvertreter), ruft dieselbe Klasse durch die Tür.
  `tools/engine_api.py` schreibt beides aus derselben Tabelle: die Aufrufe hinter der Tür
  (`kern/src/<Teil>/engine_calls.gen.cpp`) und die Funktionen der Klasse (`engine_nodes.gen.h`);
  `engine_values::Direct<…>` sagt je Typ des Blueprints, was `engine_values::Conv<…>` der Tür über
  einen Wert sagt. Geprüft: der native Fall „Engine“ spielt seine Aufrufe auf Objekten ein
  weiteres Mal auf der Engine selbst – der Interpreter durch die Tür, die Klasse direkt, jede
  Variable gleich, und die Klasse nicht ein Mal durch die Tür (`kern/tests/blueprint_native.h`,
  `native_show.h`); seine freien Funktionen ebenso, dreimal (Tür, Klasse, Tür), jedes Mal in einem eigenen
  Prozess, der vom selben Zustand der Engine ausgeht (die Nummer des nächsten Jobs, ihr letzter Fehler …), und
  mit den Jobs der Engine auf dem Frame-Thread (`kern::jobs::set_threads(false)`: wann ein Job läuft, legen die
  Aufrufe fest) – alle drei geben dasselbe, Zeichen für Zeichen; nur was eine Uhr gibt, ist nicht zweimal
  dasselbe: Eine Funktion, die eine Uhr liest, sagt es in ihrem Header (`KERN_CLOCK f64 now_ms();`), die
  Tabelle hat es (`EngineFunction::clock`), und der Test vergleicht die Variablen nicht, die aus ihr kommen; `engine_calls_class_calls_the_engine_itself` vergleicht dieselbe Klasse mit und
  ohne Objekte und mit C++ selbst, `engine_calls_class_asks_for_no_memory` zählt die
  Speicheranforderungen (`kern/tests/test_main.cpp`). Ein Build, der Klassen bindet, bindet die
  Teile der Engine, deren Funktionen sie rufen (ein Knoten, den keine Klasse ruft, braucht nichts).

- **Eine Methode eines Objekts der Engine ist ihr Knoten** (ein Objekt mit einem Leben für sich:
  eine Klasse – die Physik, der Renderer, der Mixer –, eine Struktur, die nicht kopiert werden kann
  oder ein solches Objekt hält; im Blueprint ein `Object<I>` seiner Klasse, kern/docs/engine_object.md). Das gilt auch, wo ihr Header sie
  definiert (`int width() const { return width_; }`, `bool ready() const`): was das Objekt hält,
  ist das der Engine. Der Konverter schreibt einen Aufruf von ihr als den Knoten, und keine Funktion
  eines Blueprints – der Plan des Programms folgt ihm nicht, kein Blueprint eines Headers der Engine
  wird darum geschrieben oder als solche Funktion getestet.
- **Was eine Funktion durch einen Parameter schreibt, ist ein weiterer Ausgang:** durch eine
  Referenz (`std::vector<u64>& out`), durch einen Zeiger, der null sein darf (`bool* changed =
  nullptr` – der Aufruf nimmt den Wert, wo er ihn will, oder nirgends), und durch einen Zeiger auf
  Zahlen mit ihrer Anzahl daneben (`void render(f32* out, Count<2> frames)`): eine Liste der Zahlen,
  die die Engine dort hinschreibt (`out`, List<Float>), die Anzahl bleibt ein Eingang. In der
  Tabelle nennt der Ausgang seine Anzahl (`EnginePin::count`); der Stellvertreter gibt nicht mehr
  Einträge, als sie sagt – den Platz, den der Aufruf ihm gibt. Der Aufruf `mixer_.render(out_.data(),
  frames)` schreibt die Zahlen des Knotens in die Liste, auf die der Zeiger zeigt, ab dem Eintrag,
  auf den er zeigt, einen nach dem anderen; die Liste behält ihre Länge, wie in C++. **Dass die
  Zahl neben einem Zeiger seine Anzahl ist, sagt allein ihr Typ:** `kern::Count<Per>` (kern/core/base.h
  – die ganze Zahl, die er hält; Per Zahlen oder Einträge je Gezähltem): `void render(f32* out,
  Count<2> frames)` schreibt 2 × frames Zahlen; die Tabelle sagt es (`EnginePin::per`), der
  Stellvertreter gibt so viele, der Aufruf im Test nimmt so viele. Ebenso für einen Zeiger, den die
  Engine liest: `push_incoming(from, const u8* data, Count<1> bytes)`, `triangulate(const f64* xy,
  Count<2> vertex_count, …)` – die Tür und die Klasse weisen eine kürzere Liste ab, der Test der
  Quelle zeichnet Per × Anzahl Werte auf. Steht neben einem Zeiger eine ganze Zahl eines anderen
  Typs, sagt sie nichts über seine Länge: `tools/engine_api.py` hält mit der Liste dieser
  Erklärungen an (kein Name wird gelesen, keine Länge geraten).
- **Eine Funktion, die einen Text formatiert wie printf** – ihre Erklärung sagt es:
  `bool fail(const char* format, ...) __attribute__((format(printf, 1, 2)))`, `log(level, format, ...)` –
  ist ein Knoten, der den fertigen Text nimmt (Eingang `text`, Text) und ein Schritt ist (sie schreibt
  ihn irgendwohin: den letzten Fehler, das Protokoll). Die Tür und die Klasse geben ihn der Engine als
  `fail("%s", text)` – die Engine schreibt ihn, wie sie das Format geschrieben hätte. Der Konverter
  schreibt den Aufruf `fail("bad %d", n)` als `engine_fail(text_format<"bad %d">(-1, n))` (Format Text,
  ein ausgeschriebenes Format, wie bei snprintf); der Test der Quelle zeichnet den Text auf, den das
  Format mit seinen Werten macht (vsnprintf) – verglichen wird Text gegen Text, Bit für Bit.
- **Der Knoten auf der Engine selbst** (`kern/logic/engine_host.h`): `logic::call_engine(objects,
  function, in, out)` ruft die echte Funktion eines Knotens – `tools/engine_api.py` schreibt jeden
  Aufruf aus den Headern (`kern/src/<Teil>/engine_calls.gen.cpp`, ein Teil der Engine je Datei: ein
  Build hat die Funktionen der Teile, die er bindet). Jeder Eingang wird, was die C++-Funktion nimmt,
  jeder Ausgang kommt aus dem, was sie gibt oder schreibt; welcher C++-Typ ein Pin ist, sagt der
  Compiler, welcher Typ des Blueprints, sagt die Tabelle – passt beides nicht zusammen (ein Int-Pin,
  wo C++ ein `TextureAsset` hat; eine Struktur `physics_Shape`, wo es `game::Shape` ist), übersetzt
  die Datei nicht: Das prüft jede Beschreibung gegen die echte Funktion. Was die Engine durch einen
  Zeiger schreibt, bekommt genau den Platz, den die Tabelle sagt, und einen Zaun dahinter; schreibt
  sie darüber hinaus, scheitert der Aufruf (die Tabelle sagt dann nicht, was die Engine tut).
  `logic::EngineObjects` hält die Objekte hinter den Handles: was ein Make-Knoten macht oder eine
  Funktion als Wert gibt, gehört ihm bis zum Release (oder bis es endet, in umgekehrter Reihenfolge);
  was eine Funktion als Referenz oder Zeiger gibt, ist das des Hosts – dasselbe Objekt hat immer
  dasselbe Handle. Handles zählen ab 1 in der Reihenfolge, in der die Objekte kamen. Der Host eines
  Spiels (`GameWorld`) ruft so die Engine; ein Test, der Quelle und Blueprint gegen die echte Engine
  vergleicht, gibt jeder Seite eigene Objekte, gleich aufgesetzt: Ein Handle, das sie noch nicht
  kennt, nennt ein Objekt, wie C++ es ohne Argumente macht (`engine_make_default`). Nimmt sein
  Konstruktor Werte und andere Objekte der Engine (`Client(Transport&, config, salt)`,
  `GameWorld(Renderer&)`), bekommt jeder Wert seine Null (wie C++ ihn ohne Argumente macht), ein
  Zeiger auf ein Objekt null, und jedes Objekt hinter einer Referenz wird ebenso mitgemacht – ohne
  Handle, gehalten mit dem Objekt (`MadeWith`) und nach ihm beendet; ein Parameter mit Default bleibt
  beim Default. Hat die Engine von der Klasse hinter der Referenz keinen Konstruktor (`Transport`),
  wird die eine Klasse gemacht, die von ihr abgeleitet ist und so gemacht werden kann – gibt es keine
  oder mehrere, wird das Objekt nicht gemacht (`tools/engine_api.py --list` nennt, welche Klassen und
  warum). Erzeugt in `kMakers` jeder `engine_calls.gen.cpp`; keine Liste von Klassen.

### Plätze der Engine

Sagt eine Methode eines Objekts der Engine in ihrem Header, dass sie ein Platz ist – `KERN_PLACE` vor der Erklärung
(`kern/core/base.h`: `KERN_PLACE std::vector<ShotEvent>& shots() { return shots_; }`) –, dann ist ihr Knoten ein
**Platz der Engine** (`EngineFunction::place`, in der Liste `place`), keine Kopie. Ausdrücklich, nicht erkannt: eine
Methode ohne `KERN_PLACE` ist nie ein Platz, auch wenn ihr Rumpf ein Feld nachschlägt. Wer `KERN_PLACE` schreibt, muss
einen Platz schreiben: eine Referenz ohne `const` auf etwas, das das Objekt hält, nur nachgeschlagen – der Rumpf genau
`return feld_;` oder `return feld_[i];` mit dem einen Eingang `i` –, und was sie gibt, ist kein Objekt der Engine.
Sonst hält `tools/engine_api.py` an und nennt Funktion, Datei, Zeile und Grund (ein `assert` im Rumpf macht aus einem
Platz nie still eine Kopie). Jede andere Funktion, die `T&` gibt, bleibt ein Knoten, der eine Kopie gibt.

```cpp
void Shoot() {
  engine_game_world_shots(n12, World);   // auto& shots = world->shots();  - einmal gebunden
  list_add(n12.result, Shot);             // shots.push_back(shot);
  n12.result[0].to = Vector{0.0, 0.0, 1.0};  // shots[0].to = {0, 0, 1};
  Count = list_length<game_ShotEvent>(n12.result);  // shots.size()
}
struct { engine_game_world_shots_place<List<game_ShotEvent>> result = {}; } n12;
```

- **Der Platz ist der Ausgang des Knotens.** Läuft der Knoten, bindet er den Platz (in C++: `auto& r = f();`,
  ein Aufruf). Die Knoten von Plätzen – Get, Set, Add to, Take, die Schritte einer Liste, auch mit Weg
  (`n12.result[i].to`) – nennen ihn statt einer Variablen: Einstellung `bound` = Id des Knotens (statt
  `variable`), der Weg wie gehabt. Sein Member ist immer `<knoten>_place<Typ> result = {};`
  (`engine_values::Place`), auch wo ihn niemand nennt. Der Editor bietet diese Knoten auf einem Platz der Engine
  an wie auf einer Variablen („Places of the Engine“).
- **Regeln (check).** Vom Platz geht kein Draht (ein Draht wäre ein Schnappschuss; die Klasse liest, was jetzt
  dort steht). Der bindende Knoten liegt auf jedem Weg zu jedem Knoten, der den Platz nennt, in derselben Kette
  – ein Platz gilt, solange in C++ die Referenz gälte: im Lauf der Funktion, in dem der Knoten lief; über ein
  Warten (ein latenter Knoten) oder einen anderen Einstieg hinweg nicht. Ein Platz ist kein Referenz-Argument
  eines Aufrufs. „Gehaltener Eintrag bleibt“ gilt wie für Variablen; ein Eintrag neben der Liste ist ein eigener
  mit den Defaults, von dem nichts bleibt.
- **Interpreter und JIT (durch die Tür).** Der Knoten ruft seine Funktion durch die Tür (aufgezeichnet, wie
  jeder Aufruf) und hält im Ausgang die Eingänge, mit denen er band. Jedes Nennen liest durch die Tür
  `<funktion>@get` (`engine.game_world.shots@get`), jede Änderung liest so und setzt danach `<funktion>@set`
  (`kern/src/<Teil>/engine_calls.gen.cpp`, aus derselben Tabelle). Scheitert `@get` (das Handle nennt kein
  Objekt mehr), erfährt es der Host, gelesen wird die Null des Typs, geschrieben wird ins Leere. Der JIT
  übernimmt einen Graphen mit Plätzen nicht; er läuft im Interpreter.
- **Klasse (direkt, typisiert, ohne Kopie).** Binden ist ein Nachschlagen: das Handle und die Adresse dessen,
  was die Engine hält (`P::C`, z. B. `std::vector<kern::game::ShotEvent>`). Jedes Nennen arbeitet dort: ein
  Feld eines Eintrags wird gelesen, wie C++ es liest (ein 32-Bit-Feld der Engine wird erst beim Lesen eine
  64-Bit-Zahl und beim Schreiben zurück), `list_add` hängt an die Liste der Engine an, `list_length` zählt ohne
  zu lesen – kein `logic::Value`, keine Kopie: Nennen fordert keinen Speicher an, wo C++ keinen anfordert.
  `logic::EngineObjects` zählt die Freigaben (`generation()`): Ist seit dem Binden ein Objekt geendet, schlägt
  die Klasse das Handle neu nach, wie die Tür es jedes Mal tut – sie schreibt nie auf einen toten Zeiger und
  sagt dem Host dasselbe wie die Tür (`<funktion>@get`), liest die Null des Typs, schreibt ins Leere. Ohne
  Objekte der Engine (ein Test mit dem Stellvertreter) liest dieselbe Klasse durch die Tür (`@get`) in eine
  eigene Kopie und setzt jede Änderung zurück (`@set`) – was der Interpreter tut.
- **Stellvertreter.** `logic::EngineStandIn` hält je Funktion und Eingängen, was hinter dem Platz steht
  (anfangs aus der Form des Ausgangs, wie jede Antwort); `@get` gibt es, `@set` setzt es – beides sind keine
  Aufrufe, die er aufzeichnet (die Quelle ruft `shots()` einmal und schreibt dann in den Speicher).
- **Geprüft:** der native Fall „EnginePlaces“ (`kern/tests/blueprint_native.h`: Felder, Einträge, Listen in
  Einträgen, 32-Bit-Felder, die Schritte einer Liste, neben der Liste, Freigabe während gebunden, ein Platz ohne
  Objekt) gegen den Stellvertreter und auf der Engine selbst – der Interpreter durch die Tür, die Klasse direkt,
  jede Variable und alles, was der Host erfährt, gleich; im Fall „Engine“ jeder Platz der Tabelle;
  `engine_places_class_names_the_engines_list` vergleicht die Liste der Engine mit dem, was C++ mit
  `BuildingBuilder::chunks()` tut, Bit für Bit, und zählt die Speicheranforderungen; der Fall mit jedem Knoten
  hat einen Platz (`kern/tests/test_main.cpp`).
- **Ein Eintrag eines Arrays des Objekts.** Ist der Rumpf genau `return feld_[p];` – `feld_` ein Array fester
  Länge N des Objekts, `p` der eine Parameter (ganze Zahl oder Aufzählung, Umwandlungen erlaubt;
  `BusSettings& bus(Bus b) { return buses_[static_cast<u32>(b)]; }`) –, ist der Knoten ebenso ein Platz: er
  bindet den Eintrag, den sein Eingang nennt, und hält die Eingänge, mit denen er band (`@get`/`@set` bekommen
  sie, `@set` den Wert danach). Ein Index außerhalb 0…N−1 nennt keinen Eintrag – C++ lässt den Aufruf offen –:
  der Aufruf scheitert in jeder Stufe gleich („the input b names no entry: there are 6“), gelesen wird die Null,
  geschrieben ins Leere. In der Klasse hält der Platz die Eingänge in den Typen von C++ (`P::In`, ohne
  Speicher), `P::at` prüft den Index. Geprüft: `engine_place_at_an_entry_of_an_array` und der Fall „Engine“
  (dort auch an einem gemachten Objekt, der Eingang bei seinem Default).
- **Ein Platz als Eingang einer Funktion der Engine.** Ein Knoten, der einen Platz nennt (ein Eintrag, ein Feld
  eines Eintrags: `n12.result[i].mesh`), kann der Eingang eines Knotens der Engine sein – `kern::weld(c.mesh)` auf
  einem Eintrag von `b.chunks()`. Der Eingang bekommt, was jetzt dort steht (gelesen, wie jedes Nennen liest:
  `engine_values::input_value`); was die Funktion daraus macht, ist ihr Ausgang und wird mit Set dorthin
  gesetzt, wie C++ es dort hinterlässt. In jeder Stufe gleich; geprüft im Fall „EnginePlaces“ (`Weld`) und in
  `engine_places_class_names_the_engines_list` gegen `kern::weld` auf der Liste von C++.

### Felder eines Objekts der Engine

Ein öffentliches Feld eines Objekts der Engine mit Handle (`Mesh::visible`, `Mesh::material`, `TextureDesc::width`) ist
ein Platz der Engine wie das, was `T& f() { return f_; }` nennt: Knoten `engine.<klasse>.<feld>` (Handle → Platz),
`EngineFunction::field`. `tools/engine_api.py` nimmt jedes öffentliche, nicht statische Feld, das kein `const`, keine
Referenz, kein Zeiger, kein Array und kein Objekt der Engine ist (sonst wartet es, `--list` nennt es) – eine Regel,
keine Liste. Anders als eine Methode fragt das Binden die Engine nichts: der Knoten ruft keine Funktion (Interpreter,
JIT, Klasse; keine Aufzeichnung), Lesen und Setzen gehen wie bei jedem Platz durch `<feld>@get` / `<feld>@set`.
Der Konverter schreibt `m->visible`, `td.width = 64` als diesen Platz (Emit.engine_field); `m->material.viewmodel` liest
das Feld `viewmodel` des Platzes. Im Test hält der Stellvertreter des Objekts jedes Feld, das das Programm nennt, als
eigenes Feld – C++ liest und setzt es dort, ungesehen – und `converted::FieldSync` gleicht es mit der Engine ab: vor
jedem Aufruf der Engine gesetzt, danach gelesen, ebenso, wenn ein Aufruf der Quelle beginnt und endet (wie die Plätze).

### Rückrufe der Engine (Callback)

Wo die Engine eine Funktion des Programms ruft – eine Höhe je Punkt (`kern::HeightSampler`, ein Zeiger auf eine
Funktion mit ihrem `void*`), ob eine Stelle verformt ist (`std::function<bool(f64, f64, f64)>` in `RoadOptions`) –,
gibt ihr ein Blueprint einen **Callback**: eine Funktion einer Bibliothek als Wert, den nur die Engine ruft.

```cpp
struct Ground : virtual kern::Library {
  KERN_STRUCT(Field) { Float Base = 1.0; Float Slope = 0.5; };
  struct heightResult { Float h = 0.0; };
  KERN_PURE heightResult height(const Field& f, Float x = 0.0, Float y = 0.0) { ... }
};
struct Site : virtual kern::Blueprint, virtual Ground {
  Field Here = Field{2.0, 0.5};
  Callback<Float(Float, Float)> Kept = Callback<Float(Float, Float)>{};
  void Make() { Kept = callback<&Ground::height>(Here); }
};
```

- **Typ** `Callback<R(A…)>` (Pin-Typ `callback`, `TypeRef::of` die Signatur `float(float,float)`; ohne Ergebnis
  `Callback<void(Int)>`): R und A sind Bool, Int, Float, Vector, Int64 – was C++ als Wert übergibt. Ein Callback steht in
  einer Variablen, einem Feld, einem Ein- oder Ausgang, einer lokalen Variablen; nicht in einer Liste, Map oder einem Set.
  Unbound ist `Callback<…>{}`: ruft die Engine ihn, bekommt sie die Null von R.
- **Make Callback** (`func.callback`, Wert-Knoten, `callback<&Lib::fn>(platz)`, ohne Platz `callback<&Lib::fn>()`): nennt
  eine **Funktion einer Bibliothek** mit höchstens einem Ausgang. Ist ihr erster Eingang eine const-Referenz, bindet der
  Knoten ihn an den Platz, den er nennt (Einstellungen wie die Referenz-Eingänge von Call); die übrigen Eingänge gibt die
  Engine. Gelesen wird der Platz, wie er steht, wenn die Engine ruft.
- **Regeln (check):** die Funktion braucht nichts von der Welt – auf ihrem Weg und dem der Funktionen, die sie ruft, kein
  Knoten der Engine oder des Spiels, kein Print, keine Game Time, kein Random, kein Call Event/Call on Actor, nichts, was
  wartet oder sich etwas merkt (`NodeDef::world`). Darum darf die Engine sie rufen, wann und wie oft sie will: sie ändert
  nichts, und jede Stufe gibt dasselbe. Ein Blueprint ruft, vergleicht und wandelt einen Callback nicht.
- **Interpreter und JIT:** der Wert hält die Nummer der Instanz, die Funktion und den Platz (`Instance::Spot`); die Engine
  ruft ihn synchron auf dem Frame-Thread (`Callable::call` → `Instance::call_inside`). Ist die Instanz zu Ende, ist er
  unbound.
- **Klasse:** `kern::logic::Callback<R(A…)>` sind zwei Wörter, `{R (*fn)(void*, A…); void* place;}` – der Thunk ruft die
  Funktion der Bibliothek auf `the_library<L>` (eine Bibliothek hält nichts) mit dem Platz. Zur Engine gehen sie Feld für
  Feld (`HeightSampler{fn, user}`: dieselben Kosten wie der Zeiger mit `void*` in C++) oder als `std::function`, die die
  beiden Wörter hält (keine Anforderung).
- **Tür:** `Conv<Callback<…>>` macht den Funktionszeiger mit `void*` (ein Trampolin auf den `Callable`) bzw. die
  `std::function`. Was ein Aufruf der Engine an Callbacks bekommt, bleibt für den Aufruf; einer Methode eines Objekts der
  Engine gegeben (sein Handle zuerst), bleibt es mit dem Objekt, bis es endet (`EngineObjects::kept_by`).
- **Tabelle:** `tools/engine_api.py` erkennt die C++-Form am Typ – ein Struct der Engine aus genau einem Zeiger auf eine
  Funktion mit `void*` vorn und einem `void*`, oder `std::function<R(A…)>`; Form `c<gibt>(<nimmt>)`, z. B. `cn(nn)`.
- **Stellvertreter:** `EngineStandIn` ruft jeden Callback, den ein Aufruf bekommt, dreimal mit aus dem Aufruf gewürfelten
  Eingängen; was er gibt, steht in der Aufzeichnung und geht in die Antwort ein. Einem Objekt gegeben, ruft er ihn bei
  jedem späteren Aufruf auf diesem Objekt wieder, bis es freigegeben wird – so wird auch der behaltene Weg verglichen.
- Geprüft: `logic_callbacks` (kern/tests/test_main.cpp).

### Schnittstellen der Engine (ein Blueprint als Objekt, das die Engine ruft)

Eine Klasse der Engine mit virtuellen Funktionen – `kern::App` (extensions, start, update, resized, stop),
`kern::ShaderExtension` (name, die Stücke des Shader-Texts, bind, frame_uniforms …) – ist eine **Schnittstelle**: die
Engine ruft ein Objekt von ihr. Ein Blueprint kann dieses Objekt sein (Entscheidung E-c2). Anders als ein Callback (eine
Funktion einer Bibliothek, ohne Welt) ist es ein Blueprint mit Zustand, der in der Welt läuft.

```cpp
struct Water : kern::Blueprint, kern::Implements<kern::ShaderExtension> {
  Float Time = 0.0;
  struct nameResult { Text result = ""; };
  KERN_OVERRIDE KERN_PURE nameResult name() { return {"water"}; }
  KERN_OVERRIDE void frame_uniforms(Object<kern::UniformCache> cache = Object<kern::UniformCache>{}, Object<kern::Renderer> renderer = Object<kern::Renderer>{}) {
    engine_uniform_cache_set_float(cache, 3, Time);
  }
};
```

- **Sprache:** `Graph::implements` nennt die Schnittstelle mit ihrem Namen in den Blueprints (`EngineInterface::name`:
  `App`, `ShaderExtension`, `net_Transport` – die eine Regel der Engine-Namen: der C++-Name unter `kern::`, `::` als `_`,
  `logic::engine_class_name`); JSON `"implements"`, im Text die letzte Basis mit dem **Typ** der Schnittstelle,
  `kern::Implements<kern::ShaderExtension>` (kein Text; ein Typ, der keine Schnittstelle ist, ist ein Fehler beim Lesen
  und in der Klasse ein `static_assert` mit Grund). Welche Funktionen des Blueprints die Engine ruft, sagt jede selbst:
  `KERN_OVERRIDE` (`Function::overrides`, JSON `"overrides"`) – nicht der Name allein. Sie sind, was die Engine ruft: jede hat die Eingänge des
  Knotens dieser Funktion nach dem ersten (das Objekt ist der Blueprint selbst) und seine Ausgänge, in ihrer Reihenfolge,
  von ihren Typen – ein Objekt der Engine als `Object<I>` seiner Klasse (`Object<kern::Engine> engine`, kern/docs/engine_object.md), ein Struct der Engine als Struct des Blueprints
  (`Frame frame`), `const char*` als Text.
- **Regeln (check):** die Schnittstelle gibt es; jede reine virtuelle Funktion hat der Blueprint; jede Funktion mit dem
  Namen einer virtuellen hat deren Eingänge und Ausgänge (keine Referenz: die Engine übergibt Werte) und ist seine eigene;
  eine Bibliothek ist kein Objekt. Fehler mit Grund: eine Funktion mit `KERN_OVERRIDE`, die die Schnittstelle nicht hat
  (ein Tippfehler `upadte` – die Meldung nennt die Funktionen der Schnittstelle), eine Funktion mit dem Namen einer
  virtuellen ohne `KERN_OVERRIDE`, und `KERN_OVERRIDE` in einem Blueprint, der nichts implementiert. Eine nicht reine,
  die der Blueprint nicht hat, ist die der Schnittstelle – `check` sagt das als Hinweis (kein Fehler), je Funktion.
  Geprüft: `engine_interface_overrides_are_said`.
- **Engine:** `tools/engine_api.py` schreibt aus dem Header je Schnittstelle die Tabelle (`engine_interfaces()`,
  `EngineVirtual`: Name, Knoten, rein) und im `engine_calls.gen.cpp` ihres Teils den **Adapter**
  (`Implements_<Name>`, eine Klasse, die von der Schnittstelle erbt): jede virtuelle Funktion gibt dem Blueprint, was die
  Engine ihr gibt, als Werte (`Conv<…>::to`; ein Objekt der Engine als Handle in denselben `EngineObjects`, `adopt`), ruft
  seine Funktion beim Namen (`Implementer`, an der Grenze wie `Instance::call` – jede Stufe) und gibt der Engine, was er
  gibt (`Conv<…>::from`; ein Text bleibt mit den Objekten, eine Liste hinter einem `Span` im Adapter bis zur nächsten
  Frage). Gab er nichts (er ist zu Ende, der Aufruf scheiterte), bekommt die Engine die Null dessen, was sie fragte
  (`""` für einen Text). `logic::engine_implement(objects, instance)` macht das Objekt der Engine eines laufenden
  Blueprints; das Handle nennt auch ein Objekt der Schnittstelle (was man der Engine gibt: `engine.renderer.init(…,
  extensions)`).
- **Klasse:** `kern::logic::implementation(blueprint)` macht das Objekt der Schnittstelle aus der Klasse eines Blueprints
  (sie leitet von `kern::Implements<I>` ab): `ClassImplements_<Name><B>` in `engine_nodes.gen.h`, je virtuelle Funktion
  die der Klasse gleichen Namens, typisiert gerufen – was die Engine gibt, als `engine_values::Given` (gelesen, wo die
  Klasse es liest), ein Objekt der Engine als Handle in den `EngineObjects` der Klasse; was sie gibt, mit `Direct::from`.
  Eine reine, die die Klasse nicht hat, sagt der Compiler. Kein Wert, kein Name dazwischen. Geprüft:
  `engine_interface_a_class_implements`.
- **Der feste Schritt einer Welt** (`kern/game/runtime.h`, `kern/docs/project.md` 6.1): ein Objekt, das
  `kern::game::FixedStep` ist (C++ oder ein Blueprint mit `kern::Implements<kern::game::FixedStep>`), gibt das Programm
  seiner Welt mit `GameWorld::set_fixed_step`; die Welt ruft `fixed_step(dt)` in jedem festen Schritt nach der Physik
  und vor dem Event Tick der Blueprints. Geprüft: `game_world_fixed_step`. (Die frühere Anmeldung eines Knotentyps aus
  einem Objekt, `register_node_type`, ist entfernt.)
- **Die App aus dem Projekt** (`kern/game/program.h`, `kern/docs/project.md` 4.): der Einstieg des Programms
  `int kern_main() { return kern::run(kern::game::embedded_project()); }` startet ein `kern::game::Program`: EINE Logik-Laufzeit der
  Programm-Blueprints des Projekts (`"blueprints"`), in ihrer Reihenfolge – ohne Welt, ohne Renderer; ihre Bibliotheken
  findet sie nur im Projekt. Begin Play läuft, die App ist das Objekt der Engine des einen Blueprints, der `App`
  implementiert. Keine Programm-Blueprints, keiner oder zwei mit `App` (mit Namen), ein zweiter Start, solange es läuft:
  kein Start, und die Meldung sagt warum. Die Welten startet das Programm selbst (GameWorld als Objekt der Engine): jede
  ist eine Laufzeit neben der des Programms; ihre Blueprints finden Bibliotheken erst im Level, dann im Projekt
  (`GameWorld::set_project`), derselbe Name an beiden Orten ist ein Fehler. Geprüft: `program_from_the_project`,
  `game_project_library_search`.
- **Zeiger und Referenzen:** was die Engine durch einen Zeiger mit einem `Count` daneben gibt, ist eine Liste
  (`send(to, const u8* data, Count<1> bytes)`); was die Funktion durch eine Referenz schreibt (`Address& from`), ist ein
  Eingang und ein Ausgang – gesetzt auf das, was der Blueprint gibt; was sie durch einen Zeiger mit Count schreibt
  (`u8* data, Count<1> max_bytes`), ist ein Ausgang, geschrieben höchstens so weit, wie der Count Raum sagt
  (`Calls.handed`). Ein Zeiger ohne Count wartet (`ShaderExtension::material_uniforms`, `EngineVirtual::waits`): dort
  läuft die der Schnittstelle; wäre sie rein, implementierte kein Blueprint die Schnittstelle (`EngineInterface::waits`).
  Geprüft: `engine_interface_with_pointers` (net::Transport, Interpreter und Klasse), nativer Fall „Loop“.
- **Editor:** im Abschnitt „Libraries“ die Auswahl „Implements …“ (Befehl `logicImplements`), mit den Funktionen jeder
  Schnittstelle (eine mit `?` darf fehlen).
- **Konverter:** eine Klasse des Programms, von der es genau ein statisches Objekt gibt (der Zustand eines Blueprints,
  `state_classes`) – `static T x;` in einer Funktion des umgewandelten Namensraums (`Game& game() { static Game g; return g; }`)
  oder im Einstieg `int kern_main() { static MeinSpiel app; return kern::run(app); }` außerhalb jedes Namensraums –
  und die das Programm auf keinem anderen Weg macht (Feld, lokale Variable, Wert, `new`), darf als einzige Basis eine Schnittstelle der Engine haben (öffentlich, eine Klasse der Engine, deren
  Funktionen alle virtuell sind und die nichts hält – `class SpawnCityApp final : public kern::App`,
  `engine_interface_of`): ihr Blueprint implementiert sie (`kern::Implements<kern::App>` im Text, ihre Funktionen mit `KERN_OVERRIDE`), ihre Overrides sind seine
  Funktionen mit den Namen der Schnittstelle – sobald jede reine geschrieben ist (bis dahin hat die Engine kein Objekt
  von ihm: was noch wartet, hält die Schnittstelle von ihm fern wie jeden Aufrufer); was dann nicht passt, sagt check().
  Ist eine solche Klasse kein Zustand, sagt die Wartemeldung warum („has a base class, and it is no state: 2 objects of
  it have static storage …“ / „… makes objects of it in other ways too“ / „its base is no interface of the engine“).
  Die Parameter ihrer Overrides sind Werte in der Reihenfolge von C++ (die Engine reicht Werte: `update(Int, Frame)`).
  Die Variablen des Programms (einer Datei, eines Namensraums) und was sie teilt – ein Export, der den Zustand über
  seinen Getter erreicht (`game().add(n)`) – gehören dem einen Zustand, der keine Schnittstelle implementiert; hat das
  Programm keinen solchen, sondern hält seine App den Zustand selbst (`class Spiel final : public kern::App`, ihr Objekt
  `static` in `spiel()`), dann der App: die Exporte sind Funktionen ihres Blueprints wie ihre eigenen Methoden (Fall
  `appstate`). Eine andere Schnittstelle (ShaderExtension) ist nur das Objekt der Engine – ihr gehört nichts davon.
- Geprüft: `engine_interface_a_blueprint_implements` (die Adapter von ShaderExtension und App auf dem Interpreter, die
  Regeln, das Ende des Blueprints), die nativen Fälle „Water“ und „Running“ (`kern/tests/blueprint_native.h`: dieselben
  Aufrufe auf der Klasse), `studio_logic_implements`.

**Die Blueprints der Welt.** Was eine Logik laufen lässt, sieht ein Blueprint mit dem Knoten der Engine
`engine.game.blueprints_running` (`kern::game::blueprints_running(const logic::Runtime&)`, das Handle aus
`engine.game_world.logic_runtime`): je Blueprint Name, Stufe, Zahl der Funktionen und Knoten seines Graphen, ob er
angehalten ist (`game_BlueprintRunning`), in der Reihenfolge der Logik. Das ist der eine Weg (keine zweiten Knoten je Index,
deren Index zwischen zwei Fragen einen anderen Blueprint nennen könnte). Die Sprache selbst (`kern::logic::`) hat keine
Knoten; was ein Programm von ihr zeigt, geht durch diese Funktion. Geprüft: `engine_blueprints_running`.

### Formeln

Eine Formel ist ein Ausdruck in C++ über ihre Eingänge, und sie ist **dieselbe Rechnung wie die Knoten, für die
sie steht**: jede Operation ist die Funktion aus `kern/logic/numbers.h`, die der Knoten dieser Operation ruft
(`a + b` zweier `u32` die von Add, die bei 2^32 umbricht), in der Reihenfolge, in der sie dasteht, jeder Wert in
seinem Typ – kein Schritt in einem breiteren. Im Text steht sie als Lambda mit den Typen ihrer Eingänge:

`Heat = kern::formula<f32, u32>([](auto h, auto n) { return h * 0.5f + num_cast<f32, u32>(n); }, Heat, Count);`

- **Eingänge**: jeder Name, den die Formel liest, ist ein Eingang, vom Typ, den die Einstellung „Types“ des Knotens
  für ihn nennt (in der Reihenfolge, in der die Namen zuerst vorkommen; im Text die Typen von `kern::formula<…>`,
  die Parameter des Lambdas sind genau diese Namen). Die Drähte in die Eingänge sind Drähte wie überall: ein Wert
  des Typs des Eingangs, nichts wandelt.
- **Typen**: zwei Werte, die sich treffen, haben einen Typ – `a + b` eines `u32` und eines `i64` ist ein Fehler mit
  Stelle („the values meeting here are a u32 and an i64“); umgewandelt wird nur ausdrücklich, mit
  `num_cast<To, From>(x)` (der Knoten Cast) oder `num_bit_cast<To, From>(x)` (Bit Cast), dieselbe Schreibweise wie
  sonst im Text. Was die Formel gibt, hat den Typ ihres Ausdrucks; so ist der Ausgang des Knotens getypt.
- **Zahlen**: `0.5f` ist ein `f32`, `0.5`, `1e3` ein `f64` – sie treffen nur ihren Typ (`a * 0.5` eines `f32` ist ein
  Fehler: „with f after it“). Eine ganze Zahl (`7`, `7u`) nimmt den Typ dessen, was sie trifft, und muss eine
  solche sein (`a + 300` eines `u8` ist ein Fehler, `7u` trifft nur vorzeichenlose, `2` trifft kein `f32`: `2.0f`);
  allein (`c ? 1 : 0`, `1 << n`) ist sie die von C++: `i32`, über dessen Ende `i64` (`7u`: `u32`, `u64`).
  `true`, `false`. Eine Operation nur auf geschriebenen Zahlen ist abgelehnt (ihr Wert ist selbst eine Zahl).
- **Operatoren** binden wie in C++: `+ - * /`, `%` (ganze Zahlen; für Kommazahlen `fmod`), `-` `~` `!` davor, `<< >>`
  (die Weite eine ganze Zahl jedes Typs), `< <= > >= == !=` (geben ein `bool`), `& | ^` (ganze Zahlen), `&& ||` (bools),
  `c ? a : b`. Was numbers.h festlegt, wo C++ offenlässt, gilt auch hier (ganze Zahlen brechen um, `/` und `%` durch 0
  geben 0, ein Shift um seinen Rest; Kommazahlen nach IEEE: `/ 0` ist ±inf).
- **Funktionen** (die der Knoten): `min max abs clamp(x, lo, hi)`, für Kommazahlen `lerp(a, b, t) sqrt floor ceil
  trunc round sin cos tan asin acos atan atan2(y, x) exp expm1 log log10 pow hypot copysign fmin fmax fmod` (die
  Mathematik der Engine, musl, die f-Variante beim `f32`) und `isnan isinf isfinite signbit` (geben ein `bool`).

In der Klasse ist jeder Eingang ein `logic::num::Typed<T>` (numbers.h): seine Operatoren und Funktionen sind die
von numbers.h, zwei verschiedene Typen treffen sich nicht (der Compiler lehnt `a + b` eines `Typed<u32>` und eines
`Typed<i64>` ab wie die Formel), eine ganze Zahl nimmt den Typ, den sie trifft, eine Kommazahl nur den eigenen. So
rechnet das Lambda, was der Knoten rechnet, Bit für Bit – nicht C++s eigene Operatoren, die ein `u8` auf `int`
heben und einen Überlauf mit Vorzeichen, eine Division durch 0 oder einen Shift um die Breite offenlassen.
Zurückgelesen wird der Rumpf als Formel in ihrer einen kanonischen Schreibweise (`Formula::text()`): einfache
Leerzeichen, Klammern nur, wo sie etwas ändern – und um eine andere Operation unter `& | ^ << >>`, um `&&` in `||`
und um einen Vergleich in einem Vergleich, wie Compiler es verlangen.
Belegt in `logic_formulas` (jede Operation und jeder Fehler mit Stelle) und `logic_formula_is_its_nodes` (für jeden
der zehn Zahl-Typen: Formel == ihr Knotenbaum im Interpreter, und `kern::formula` == C++s eigene Rechnung, wo C++ sie
festlegt), dazu die Fälle `formula_<typ>` und `formula_casts` (logic_cases.h) in allen Stufen.

## Wo was steht

**Parameter oder Member.** Die Werte eines Events oder einer Funktion sind in ihrem eigenen Rumpf
die Parameter (`delta`). Wer sie von woanders liest – nach einem Warten, aus einer `go`-Methode,
aus einem anderen Event –, liest den Member `n1.delta`; dafür beginnt der Rumpf mit
`n1 = {delta};`.

**Nach einem Warten.** Was auf einen wartenden Knoten folgt, läuft später und ist ein Lambda, das
nur `this` behält. Darin gibt es keine Parameter mehr, nur Member und Variablen.

**Ein Event, das sich selbst wieder auslöst.** Die Werte eines Events gehören dem einen Lauf
seines Handlers – wie die Parameter eines Methodenaufrufs. Löst ein Handler sein eigenes Event
aus (Call Event), hat der innere Lauf seine Werte, und wenn er zu Ende ist, hat der äußere wieder
die eigenen: im Rumpf ohnehin (Parameter), und auch für den, der sie von außen liest (`n1.value`).
Graph und Text halten das gleich (`Runtime::fire`, der Kleber).

**Eine Funktion, die wieder aufgerufen wird, während sie läuft.** Sich selbst aufrufen darf eine
Funktion nicht (Regel). Löst sie aber ein Event aus, kann dessen Handler sie noch einmal aufrufen
– das ist ein Aufruf wie jeder andere, in C++ wie im Graphen. Jeder Aufruf hat seine Parameter;
ist der Handler zu Ende, hat der unterbrochene Aufruf die eigenen wieder, auch für den, der sie
von außen liest (`n20.x` aus einer `go`-Methode). Für den Graphen macht das `Runtime::fire`, für
die Klasse ihr Kleber – beide an derselben Stelle: um den Handler, der in einem laufenden
Blueprint startet.

**Lokale Variablen.** Eine lokale Variable einer Funktion ist in C++ eine lokale Variable ihres
Rumpfs: Jeder Aufruf beginnt mit ihrem Default, und mit dem Aufruf ist sie vorbei. Darum steht
jeder Knoten, der sie liest oder setzt, im Rumpf ihrer Funktion – nicht in einem Lambda nach einem
Warten, nicht in einer `go`-Methode, nicht in einem Event (Regel, wie bei Return). Im Graphen nennt
der Knoten die Funktion in seiner Einstellung „scope“; der Text schreibt sie nicht, denn der Rumpf,
in dem er steht, sagt es. Der Interpreter und das JIT halten sie wie die anderen Variablen (Zahlen
in Slots), setzen sie bei jedem Aufruf auf den Default und geben – wie bei den Parametern – einem
unterbrochenen Aufruf die eigenen zurück, wenn ein Handler die Funktion währenddessen noch einmal
aufgerufen hat (`Runtime::fire`).

**Aufrufe auf anderen Blueprints.** Call on Actor geht in jeder Stufe denselben Weg:
`Runtime::call_on` sucht den Blueprint des Targets (ohne Target den des Levels), ruft die Funktion
beim Namen und gibt die Ergebnisse so zurück, wie der Aufrufer sie erklärt hat – der Reihe nach,
umgewandelt wie an einem Draht, und die erklärten Defaults, wo das Ziel die Funktion nicht hat. In
der Klasse ist `func_call_on` genau dieser Aufruf (`kern::out` nimmt die Ergebnisse entgegen);
`KERN_EXTERN` erklärt nur, nichts davon wird aufgerufen. So ein Aufruf zählt mit, wenn Ketten
ineinander liegen (höchstens 64), denn er kann im Kreis gehen: Eine Funktion, die sich auf ihrem
eigenen Actor aufruft, läuft noch einmal, während sie läuft – jeder Aufruf mit seinen eigenen
Parametern und lokalen Variablen, in C++ ohnehin, im Interpreter und im JIT, weil `call_on` dem
unterbrochenen Aufruf die seinen zurückgibt. Was Knoten geben und behalten (`n7`), gehört wie immer
dem Blueprint, nicht dem Aufruf.

**Das Target beim Namen.** Find Actor by Name (`actor_find("Military")`) fragt in jeder Stufe den
Host: `logic::Host::find_actor` – der Interpreter und das JIT im Knoten, die Klasse über
`kern_world.host`, alle drei mit demselben Aufruf. Der Host eines Spiels nennt den Actor seiner Welt
(`GameWorld::find_actor`: ein lebender des Namens, sonst irgendeiner, sonst keiner); ein Host ohne
Welt nennt keinen – es sei denn, er nennt eigene: ein Test gibt so den Instanzen seiner Runtime Namen
(`Runtime::add(g, self, …)` mit dem `self`, das `find_actor` für den Namen gibt), und Call on Actor
und Get Variable on Actor treffen sie, wie sie im Spiel die Actors des Levels treffen.

**Aufrufe aus C++.** Das C++ eines Programms ruft eine Funktion des Blueprints eines Actors so, wie
Call on Actor sie ruft: `kern::logic::ActorBlueprint` (kern/logic/actor_blueprint.h) ist der
Blueprint eines Actors des Levels, beim Namen des Actors gemacht. Das Programm bindet ihn an die Logik,
in der die Blueprints des Levels laufen (`bool bind(kern::logic::Runtime&)`), sobald seine Welt läuft;
danach findet **jeder Aufruf** den Actor beim Namen (`Host::find_actor`) und dessen laufenden Blueprint
(`Runtime::find`) – wie `actor_find("Military")` im Blueprint, bei jedem Aufruf. Kein Zeiger auf einen
Blueprint wird gehalten: Ein Actor, dessen Blueprint ersetzt wird, wird mit dem neuen gerufen, ein
Name, den der Host nicht kennt, ist kein Actor – der Blueprint des Levels. Ein Aufruf gibt die Werte
typisiert hinein und nimmt die Ausgänge der Reihe nach in die Plätze, die `std::tie` nennt:

```cpp
kern::logic::ActorBlueprint rules{"Military"};
if (!rules.bind(logic)) return false;   // (der Actor hat keinen Blueprint, der läuft)
f64 chance = 0;
rules.call("HitChance", std::tie(chance), distance, speed);
```

ist als Blueprint `if (!func_has_blueprint(actor_find("Military"))) …` und
`func_call_on<"HitChance">(actor_find("Military"), kern::out(n7.chance), distance, speed);` – mit
`KERN_EXTERN HitChanceResult HitChance(Float d = 0.0, Float speed = 0.0);`. `bind` gibt zurück, ob der
Actor einen Blueprint hat, der läuft (ohne Fehler, nicht gestoppt): **Has Blueprint**
(`func_has_blueprint(Actor)`, unter „Functions“; Target leer: das Level). Die Logik, an die gebunden
wird, ist im Blueprint seine eigene – ein Blueprint läuft in genau einer, der seines Levels. Darum
ist ein Parameter `kern::logic::Runtime&` einer Funktion im Blueprint kein Pin: Er nennt die Logik, in
der die Funktion läuft, und die gibt der Aufruf nicht noch einmal mit (der Konverter schreibt eine
Funktion mit einem solchen Parameter, wo jeder Aufruf ihr die Logik weitergibt, die er selbst
bekommen hat).

**An einen Actor einer Welt gebunden.** Das C++ eines Programms, das eine Welt fährt (ein
`kern::game::GameWorld`, das es selbst macht – die Blueprints des Programms sind keine ihrer Actors),
bindet den `ActorBlueprint` an **die Welt**: `bool bind(World&)` für jede Welt von Actors
(`kern::logic::WorldOfActors`: `actor_named`, `world_id`, `running`, `logic_runtime` – `GameWorld` ist
eine, ein Test hat eine eigene). `bind` nimmt einmal den Actor seines Namens in dieser Welt
(`GameWorld::actor_named`: seine Id und die Welt, project.md 7) und gibt Has Blueprint von ihm; jeder
Aufruf geht danach an den Blueprint genau dieses Actors in genau dieser Welt
(`Runtime::call_on`/`get_on` ihrer Logik). Läuft die Welt nicht mehr oder ist sie neu gestartet (eine
neue Welt, in der der Actor der alten nichts nennt), erreicht ein Aufruf nichts: die Nullen, und der
Grund wird gesagt (`log`, `last_error`: „the program's C++: Call on Actor: actor 1 (Door) is of world 5
- its world does not run any more (the GameWorld was stopped)“) – kein Zeiger auf eine beendete Logik
wird gehalten. Die Welt selbst hält er bei ihrer Adresse: Sie lebt, solange das Programm an sie
bindet, wie jedes Objekt, das C++ als Referenz hält.

```cpp
kern::logic::ActorBlueprint g_rules{"Controls"};
bool bind(kern::game::GameWorld& world) { return g_rules.bind(world); }   // (nach world.start…)
f64 smoothstep01(f64 t) { return g_rules.number("Smoothstep01", t); }
```

ist als Blueprint des Programms eine Variable vom Typ Actor, die der Konverter
`<datei>_<name>` nennt (`Actor controls_g_rules = Actor{};`), und `bind` ist
`controls_g_rules = engine_game_world_actor_named(world, "Controls");` mit
`func_has_blueprint(controls_g_rules)`; die Aufrufe sind `func_call_on<…>(controls_g_rules, …)`,
`func_get_on<…>(controls_g_rules)` – die Logik des Programms reicht sie an die Welt des Actors weiter
(`Host::world_runtime`, project.md 7). Die Funktionen, die ihn rufen, sind darum Funktionen des
Blueprints des einen Objekts des Programms (des Zustands), wie jede, die eine Variable des Programms
teilt – auch die freien Funktionen einer **anderen Datei** als der des Zustands (die Eingabe-Mathematik
eines Spiels in `controls.cpp`, der Zustand – auch die App selbst – in `spiel.cpp`) und die Methode
eines Werts dieser Datei (`LookAxis::step`: ihr Objekt ist ihr erster Eingang): Sie stehen im Teil
ihrer Datei (`<Zustand>/controls_cpp`), und der Test des Teils, der `bind` nur als Stück der anderen
Datei hält, hat die Welt mit `actor_named` (Fall `worldapp` + `worldpads`). Der Actor ist in jedem
Test der der Engine (`kern::logic::ActorHandle`), keine Kopie.
Ein `ActorBlueprint`, der an eine Welt **und** an eine Logik gebunden wird, wartet mit Grund:
Ein Blueprint hält den Actor einer Welt oder nennt den Actor dort, wo seine Logik läuft – nicht
beides. Geprüft: `cpp_reaches_actors_of_its_worlds` (kern/tests: zwei Welten mit Actors gleicher Id,
Interpreter und Klasse, Welt gestoppt und neu gestartet), `tools/converter_cases` (`worldrules`,
`worldmix`): der Test vergleicht die Quelle – ihr `ActorBlueprint` an die Welt des Tests gebunden
(`kern::test::BlueprintRun` ist eine) – mit dem Blueprint im Interpreter und als Klasse.

**Ein Weg.** Call on Actor und Get Variable on Actor gehen durch denselben Weg der Laufzeit, gleich wer
ruft – ein Knoten (mit den Pins, die sein Blueprint erklärt) oder das C++ des Programms (mit seinen
Typen), in jeder Stufe: `Runtime::call_on(target, function, args, got, caller)` und
`Runtime::get_on(target, name, as, out)`. Dort ist festgelegt:

- Ziel 0 ist der Blueprint des Levels.
- Hat das Ziel keinen Blueprint, oder einen, der nicht läuft (`disabled`: Fehler, gestoppt), oder hat
  er die Funktion nicht, gibt der Aufruf nichts: Der Knoten hat die erklärten Defaults, das C++ die
  Nullen seiner Typen.
- Aufrufe auf Blueprints schachteln höchstens 64 tief; darüber wird der Aufruf ausgelassen und
  gemeldet (mit dem Namen dessen, der ruft – im C++: „the program's C++“).
- Ist der Blueprint des Ziels mitten in einem Aufruf derselben Funktion (Interpreter, JIT), hat der
  unterbrochene Aufruf danach seine eigenen Werte zurück – wie in der Klasse, deren Methoden ihre
  Parameter und lokalen Variablen selbst halten.
- Eine Variable wird gelesen, wenn ihr Typ zu dem wird, als den der Leser sie liest
  (`logic::convertible`: eine Zahl zu einer Zahl, der Wert einer Aufzählung zu dem einer Aufzählung,
  eine Struktur zu einer Struktur, eine Liste zu einer Liste ihrer Art); sonst ist es die Null des
  Typs. Welche Struktur und welche Aufzählung der Leser meint, sagt sein eigener Typ: Der Wert wird zu
  ihm wie ein Wert von außen (was keiner seiner Werte ist, ist sein Default) – wie die Ausgänge eines
  Aufrufs, über deren Namen der Blueprint des Ziels auch nichts sagt.

Werte sind
Flags, ganze Zahlen, Kommazahlen (64 Bit: eine 32-Bit-Zahl geht als die Dezimalzahl hinein, für die
sie steht), Vektoren (`Vec3` oder ein eigener Typ des Programms, der zu einem `Vec3` wird und aus einem
gemacht wird), Texte, Werte von Aufzählungen, Strukturen und Listen von all dem. Eine Struktur
ist eine einfache Struktur des Programms (ein Aggregat: öffentliche Felder, kein eigener Konstruktor,
keine Basis), deren Felder der Reihe nach die des Structs im Blueprint des Actors sind –
`kern::fields_of(s)` (kern/core/fields.h) nennt sie, ohne dass eine Liste der Felder daneben steht.
Ein Feld ist selbst ein solcher Wert, eine Kommazahl darin hat 64 Bit. Der Konverter prüft jeden Pin
gegen den Blueprint des Actors: ein Wert für sich wird umgewandelt wie an einem Draht (im C++ in den
Typ seines Platzes, im Blueprint in den erklärten), ein Feld einer
Struktur und ein Eintrag einer Liste nicht – sie müssen den Typ des Blueprints haben, sonst wartet
der Aufruf mit Grund. Jeder Ausgang beginnt mit der Null seines
Typs: Ist kein Blueprint gebunden, hat der Actor keinen, der läuft, oder hat er die Funktion nicht,
gibt der Aufruf das – wie Call on Actor die erklärten Defaults gibt, und die Erklärung einer Funktion
eines anderen Blueprints hat die Nullen. Die Werte werden vor den Ausgängen genommen: Ein Wert darf aus
einem Platz kommen, in den ein Ausgang geht.

Eine Funktion mit einem Ausgang ist dort auch ein Wert: `f64 s = rules.number("Speed", x);`,
`bool seen = rules.flag("Seen", p);` – als Blueprint derselbe Call on Actor mit einem Ausgang. Eine
Variable des Blueprints liest `rules.get<f64>("MaxSpeed")` – als Blueprint
`func_get_on<"MaxSpeed", Float>(actor_find("Military"))` (Get Variable on Actor), eine Liste von
Strukturen `rules.get<std::vector<GateRow>>("Gates")` – `func_get_on<"Gates", List<GateRow>>(…)`;
wo kein Blueprint gebunden ist, der Actor keinen hat oder der die Variable nicht, ist es die Null des
Typs.

**Wie tief es geht.** Gezählt werden Events, die aus Handlern heraus Handler erreichen: höchstens
64 ineinander, dann wird die Kette gestoppt und es wird gemeldet – in jeder Stufe beim selben
Event. Funktionsaufrufe zählen nicht mit. Sie schachteln höchstens 65.536 tief
(`Runtime::kCallsDeep`) – im Interpreter und mit dem JIT ein Rahmen je Aufruf, nicht ein Aufruf von
C++, also unabhängig vom Stapel der Maschine; der Aufruf darüber stoppt die Kette und den Blueprint
(„function calls nest more than 65536 deep“), in beiden Stufen beim selben Aufruf. Die Klasse ruft
ihre Methoden wie C++, ohne Zähler: Wie tief C++ kommt, lässt C++ offen (sein Stapel) – ein Aufruf,
der so tief führt, wird im Vergleichstest nicht verglichen. Werte lesen einander so tief, wie der Graph es vorgibt (ein Ausdruck in
C++ hat auch keine Grenze).

**Wege, die sich wieder treffen.** Führen alle Wege eines Branch (oder Switch) in denselben Knoten,
steht der hinter dem `if` – wie man es in C++ schreibt:

```cpp
if (Open) {
  Count += 1;
} else {
  Count += 2;
}
debug_print("done", false);
```

Kehrt der True-Weg immer zurück (`return`), steht der False-Weg ohne `else` dahinter. Ein Branch
im False-Weg ist ein `else if`.

**Wege, die sich anders treffen.** Führen Drähte aus verschiedenen Zusammenhängen in einen Knoten
(oder durch einen anderen als seinen ersten Exec-Eingang), ist er eine Methode `go<id>`, bei
mehreren Exec-Eingängen `void go11(Text entry)` mit Aufrufen wie `go11("open");`.

**Ein Weg endet.** Nach `return` ist Schluss. Nach einem wartenden Knoten, einer Sequence, einem
Knoten ohne Exec-Ausgang oder einem `go<id>()` ist der Weg im Graphen ebenfalls zu Ende – in C++
ginge es aber mit der nächsten Zeile weiter. Deshalb steht danach in derselben Liste nichts mehr,
und ein `if`, dessen Zweig so endet, hat keine gemeinsame Fortsetzung. Der Leser lehnt Texte ab,
in denen C++ weiterliefe, wo der Graph aufhört.

**Funktionen mit Ausgängen.** Endet ein Weg ohne Return-Knoten, behalten die Ausgänge ihre
Vorgaben: Der Rumpf endet dann mit `return {};` (kein Knoten).

**Werte eines Aufrufs.** Was ein Schritt einer Funktion gibt (`n14 = Fn(args);`, `n5.value = (Heat += x);`)
und was eine Schleife der Funktion sich merkt, während sie läuft (Index, Eintrag), gehört dem Aufruf, wie ein
Wert in C++: Es steht lokal in der Methode – als erste Zeilen ihres Rumpfs, nach den lokalen Variablen, nach
Ids –, wenn jeder Schritt, der es liest (auch über Werte), auf dem Weg dieser Funktion steht und erst nach ihm
kommt: Kein Weg vom Function Entry zu einem Leser geht an dem Schritt vorbei (eine Schleife, deren Rumpf vor ihm
liest, ein anderer Ausgang einer Sequence oder eines Branch tun das). Eine Schleife gibt ihre Werte in ihrem Rumpf:
was nach Completed ihren Index liest, liest nach einer Schleife ohne Durchlauf, was sie in einem früheren Aufruf gab –
ihr Zustand bleibt dann ein Member. Sonst bleibt es ein Member der Klasse:
gelesen in einem anderen Rumpf (`go<id>`, ein Event, ein Wert mehrerer Rümpfe), nach einem Warten, oder wo der
Schritt in diesem Aufruf noch nicht gelaufen sein kann (dann liest man, was er im letzten Aufruf gab – in jeder
Stufe). Was ein Knoten über Aufrufe hinweg behält (Do Once, Gate, Flip Flop, Wartezeit, Zufallsfolge), bleibt
immer ein Member. Der Leser nimmt einen solchen Wert auch als Member an (die Form früherer Texte – derselbe
Blueprint); geschrieben wird er lokal. Eine Deklaration im Rumpf einer Funktion für einen Knoten, der nicht so
dieser Funktion gehört, weist er ab.

### Konverter: woher die Identität einer Deklaration kommt

Der Konverter (`tools/cpp_to_blueprint.py`) liest jede Quelldatei mit **einem** Lauf des Compilers – ein Baum
(`unit_dump`: `clang -ast-dump=json` ohne Filter), darin die Deklarationen jedes Namensraums: der des Programms,
seine weiteren (`--program`), der der Engine, der eigene unbenannte der Datei, was außerhalb jedes Namensraums steht
(Exporte, `kern_main`). Was in einem Kopf des Systems steht (Standardbibliothek, C-Bibliothek: außerhalb der Ordner
des Programms und der Engine), wird überlesen, ohne als JSON gelesen zu werden. clang nennt einen Knoten bei seiner
Adresse; so ein Name ist eine Identität **nur innerhalb dieses einen Baums** (ein Verweis `referencedDecl` und die
Deklaration, auf die er zeigt, stehen im selben Lauf). Zwei Läufe werden nie über Adressen verbunden – sie träfen
sich oder nicht nach Zufall (die Länge eines Pfads verschob sie). Darum ist die Ausgabe dieselbe, wo immer die
Quellen liegen: `tools/converter_cases/run.sh` wandelt einen Fall aus zwei verschieden langen Ordnern und vergleicht
Texte und Level Byte für Byte.

### Konverter: Runden, und wer wartet

Die Blueprints werden in Runden gewandelt: jede Runde nimmt, was die Blueprints der Runde davor geschrieben haben
(ihre Tabellen – je Funktion geschrieben oder der Grund, warum sie wartet). Eine Funktion wartet aus **eigenem**
Grund (etwas, das kein Blueprint ist; ihr Test vergleicht sie noch nicht) oder nur, **weil sie eine wartende
ruft** („it calls X(), which waits“). Vor jeder Runde bildet der Konverter in einem Schritt über alle Tabellen und
Teile, wer – selbst oder über andere, wie lang die Kette auch ist – eine Funktion mit eigenem Grund ruft
(`reaching_own`): jede solche wartet, und keine andere Funktion lehnt sich an sie an (das Anlehnen gilt nur Kreisen,
in denen nichts aus eigenem Grund wartet – sie werden zusammen geschrieben). So wartet eine Aufrufkette über
Dateien in **einer** Runde, nicht ein Glied je Runde; ihr Grund nennt die Funktion, die sie ruft. Das Protokoll sagt
je Runde, warum sie nötig ist („for the first time“, „what X gave is new“, „what waits of what it calls“ …). Fall:
`tools/converter_cases/run.sh` (chain).

## Regeln: was kein Blueprint sein darf

Damit jeder Blueprint genau ein C++ hat, gelten für Blueprints diese Regeln. `check()` meldet
Verstöße als Fehler am betroffenen Knoten; der Editor nimmt solche Namen gar nicht erst an.

- **Namen** von Variablen, Funktionen und Funktions-Pins sind C++-Namen: Buchstaben, Ziffern,
  `_`; kein Wort von C++ (`int`, `class` …) und keins der Schreibweise (`Bool`, `Int`, `Float`,
  `Vector`, `Text`, `Actor`, `loop`, `machine`, `entry`, `detached`, `kern`, `n12`, `go12`,
  `on12`, `it12`, `machine12`); nicht der Name eines Knotens (`math_add`).
- Variablen und Funktionen teilen sich einen Namensraum; `FnResult` gehört der Funktion `Fn`.
  Ein Funktions-Eingang heißt nicht wie eine Variable oder Funktion, eine Variable nicht wie der
  Ausgang eines Events im selben Blueprint (`value`, `actor`, `delta` …).
- Der Name einer **Aufzählung** und die Namen ihrer Werte sind ebenfalls C++-Namen: Buchstaben,
  Ziffern und `_`, keine Ziffer am Anfang, kein Wort von C++ und keins der Schreibweise
  (`Float` …). Der Name einer Aufzählung endet nicht auf `_list`, und sie heißt nicht wie eine
  Variable oder Funktion. Keine zwei Werte einer Aufzählung heißen gleich, und jede Aufzählung
  hat mindestens einen Wert.
- Der Name einer **Struktur** und die Namen ihrer Felder sind ebenfalls C++-Namen, mit denselben
  Regeln: kein Wort von C++ und keins der Schreibweise, nicht der Name eines Knotens. Der Name
  einer Struktur endet nicht auf `_list`, und sie heißt nicht wie eine Variable, eine Funktion
  oder eine Aufzählung. Keine zwei Felder einer Struktur heißen gleich, und kein Feld heißt wie
  eine Aufzählung oder Struktur des Blueprints. Eine Struktur hat mindestens ein Feld und
  höchstens 96; ein Feld ist von einem Typ, der über der Struktur deklariert ist – keine Struktur
  enthält sich selbst.
- **Ein Exec-Ausgang hat einen Draht.** Mehreres nacheinander ist eine Sequence.
- **Return** liegt auf einem Weg seiner eigenen Funktion: nicht nach einem Warten, nicht in einem
  Event; treffen sich Wege davor, dann alle aus einem Branch oder Switch.
- **Ein Wert, der bei jedem Lesen neu ist** (Random …), wird von genau einem Eingang gelesen –
  und alles, was ihn weiterreicht, ebenfalls. Zwei Leser bekämen zwei verschiedene Zahlen; wer
  dieselbe Zahl zweimal braucht, legt sie in eine Variable.
- Die Eingänge einer Formel sind C++-Namen.
- **Kein Weg führt ohne Warten in sich selbst zurück.** Schritte wiederholt ein Schleifen-Knoten
  (While, For). Mit einem Delay dazwischen ist es ein Timer – das geht. Ein Gate, das sich selbst
  schließt, oder ein Do Once, das sich zurücksetzt, ist kein Weg zurück: In Reset, Open, Close,
  Toggle und Stop endet der Weg (`NodeDef::first_entry_only`). Das Update eines Tweens läuft
  schon mit Play (`NodeDef::now_outputs`): denselben Tween aus seinem eigenen Update neu zu
  starten, ist ein Weg zurück. Aus Finished ist es ein Tween, der sich wiederholt – Finished
  kommt immer erst mit dem letzten Update in einem späteren Schritt, nie mit Play selbst (auch
  bei Dauer 0).
- **Eine lokale Variable** wird auf einem Weg ihrer eigenen Funktion gelesen und gesetzt: nicht
  nach einem Warten, nicht in einem Event oder einer anderen Funktion; treffen sich Wege davor,
  dann alle aus einem Branch oder Switch. Sie heißt nicht wie eine Variable, eine Funktion oder
  ein Typ des Blueprints und nicht wie ein Pin ihrer Funktion; zwei Funktionen dürfen je eine
  desselben Namens haben.
- **Eine Funktion eines anderen Blueprints** (`KERN_EXTERN`) hat hier keinen Rumpf: kein Function
  Entry, kein Return, kein Call und kein Function Value mit ihrem Namen, keine lokalen Variablen,
  nicht pure. Aufgerufen wird sie mit Call on Actor – ein Schritt.
- **Eine Funktion darf sich selbst aufrufen**, auch über andere Funktionen – als Schritt (Call
  Function), jeder Aufruf mit seinen eigenen Werten (Parameter, lokale Variablen, was seine Schritte
  geben und seine Schleifen sich merken), wie in C++. Nicht als Wert: Eine Funktion, die als Wert
  gelesen wird (pure), in einem solchen Kreis läse sich selbst – ein Wert hat keine Kreise. Und
  was ein Schritt einer Funktion im Kreis gibt, liest nur ihr eigener Weg nach ihm (siehe „Werte
  eines Aufrufs“: sonst wäre es ein Member für alle Aufrufe).
- **Eine Funktion, die als Wert gelesen wird (pure), rechnet nur:** kein Set oder Add (außer auf ihre eigenen lokalen Variablen), kein
  Warten, kein Do Once, Gate oder Flip Flop, keine Aktion – und was sie als Schritt aufruft,
  rechnet ebenfalls nur. Verzweigen, Schleifen und andere Werte lesen darf sie. So ist es gleich,
  wie oft und in welcher Reihenfolge ein Wert gelesen wird.
- **Ein Referenz-Eingang** nennt im Aufruf einen Platz seines Typs; geändert wird er nur, wenn er
  nicht const ist und der Platz geändert werden darf (kein Eingang als Wert, keine
  const-Referenz). Ein Eingang als Wert und eine const-Referenz werden gelesen, nicht gesetzt.
  Eine Funktion, die als Wert gelesen wird, hat nur const-Referenzen; eine Funktion eines
  anderen Blueprints (`KERN_EXTERN`) keine. Die Referenzen stehen vor den Eingängen als Wert
  (die haben einen Default, und in C++ hat nach einem Parameter mit Default jeder weitere einen).
- **Ein Eintrag, der gehalten wird, bleibt, wo er ist:** Solange ein Aufruf einen Platz in einer
  Liste oder einer Map hält, ändert nichts in ihm die Länge dieser Liste oder Map oder ersetzt sie, und nichts in ihm
  kann Handler starten (siehe „Referenz-Eingänge“).
- **Eine Map und ein Set** haben Schlüssel vom Typ Bool, Int, Int64, Text oder einer Aufzählung; die
  Werte einer Map sind keine Map, kein Set und keine Liste fester Länge. Eine Map hat keine feste
  Länge (`"count"` steht nur bei einer Liste).
- **Add to Variable** zählt Zahlen: Integer oder Float. Menge und Ergebnis haben den Typ der
  Variablen – eine ganze Zahl wird ganzzahlig erhöht (`Count += 1;`).

Außerdem gilt, unabhängig von der Speicherreihenfolge: Die Handler eines Events laufen in der
Reihenfolge ihrer Knoten-Ids.

## Was der Leser annimmt – und was nicht

`from_cpp` liest C++, wie man es schreibt, und `to_cpp` schreibt es danach in der kanonischen
Form:

- `if (c) { return {1.0}; } return {2.0};` (frühes Return), `else if`, Anweisungen nach einem
  `if` (sie hängen an allen offenen Enden seiner Zweige).
- ganze Zahlen, wo ein Float steht (`Heat = 1;`).
- Anweisungen nach den Blöcken einer Sequence sind ihr letzter Block.
- Fehlt bei Switch on Enum der `case` eines Werts, ist das dasselbe wie ein leerer.
- Fehlt bei einem Feld einer Struktur oder bei einer Variablen `= Wert`, ist ihr Default der leere
  Wert des Typs (bei einer Struktur: jedes Feld mit seinem Default).
- Ohne `KERN_LAYOUT`-Block bekommen neue Knoten Ids und Plätze automatisch.
- Ein Wert ohne `std::move`, wo der Text des Graphen es hat (derselbe Graph).
- Eine ausgeschriebene Liste (`List<Float>{1.0, 2.0}`) als Default eines Platzes fester Länge: Es
  sind seine Einträge, wie C++ sie nähme (nicht mehr, als er hat).

Abgelehnt wird – immer mit Zeile, Spalte und dem Grund, oft mit der richtigen Schreibweise:

- alles außerhalb der Schreibweise (`int x = 3;`, `break`, Operatoren wie `a + b` außerhalb einer
  Formel, eigene Klassen),
- die Knoten, die ihre eigene Form haben, als Aufruf (`var_set<"Heat">(wert);` – es heißt
  `Heat = wert;`; `list_set(Scores, 0, wert);` – es heißt `Scores[0] = wert;`),
- ein Weg, der durch etwas führt, das die Variable nicht hat (`Heat.X = 1.0;`,
  `Held.Damage[0]`),
- unbekannte Namen, falsche Anzahl von Werten, falscher Typ ohne `kern::to`,
- eine Struktur, die nicht mit jedem Feld ausgeschrieben ist (`Weapon has 3 field(s) (Label, Type,
  Damage): Weapon{...} gives a value for each, in that order`), ein Feld vom falschen Typ, ein
  Feld, das die Struktur nicht hat (`Held.Range = 1.0;`), eine Struktur, die über ihrer
  Deklaration benutzt wird oder sich selbst enthält,
- `std::move` an einem Wert, der noch gebraucht wird (`std::move hands over a value nothing needs
  again …`),
- ein Parameter in einem Lambda nach einem Warten,
- fehlende oder falsche Deklarationen (`n12 is not declared: struct { Float value = 0.0; } n12;`),
- ein Layout, das nicht zu den Knoten des Textes passt.

## Die kanonische Form

`canonical(g)` ist der Blueprint so, wie sein Text ihn ergibt: die Knoten nach Id sortiert, die
Drähte in fester Reihenfolge, jede Einstellung und jeder eingetippte Wert ausgeschrieben, Formeln
in ihrer einen Schreibweise. Es ist derselbe Blueprint (`same_blueprint`) und läuft genau gleich.
Nicht erhalten bleibt nur, was keine Wirkung hat: ein eingetippter Wert unter einem Draht, Felder
einer Transition, die ihre Art nicht benutzt.

## Vom Compiler ausgeführt

Der Text ist gültiges C++20. Er beginnt mit `#include "kern/logic/blueprint.h"` und braucht sonst
nichts: Der Blueprint ist ein `struct`, seine Variablen sind Member, seine Funktionen Methoden,
jeder Knoten ein Funktionsaufruf, jede Formel ein Lambda. Kein Rückruf in eine Knoten-Bibliothek,
kein Nachschlagen eines Pins oder einer Variablen beim Namen – der Compiler sieht alles und
optimiert es wie handgeschriebenen Code.

**Eine Bedeutung je Knoten.** Was ein Knoten rechnet, steht genau einmal: als typisierte Funktion
in `kern/logic/nodes.h` (`math_clamp`, `text_append`, `kern::math::…` für Formeln, die
Umwandlungen `kern::to`, die Knoten mit Gedächtnis wie Do Once und Gate auf ihren vier Zahlen).
Der Interpreter ruft für seinen Knoten dieselbe Funktion auf wie der Text. Graph und Text können
deshalb nicht verschieden rechnen – es gibt nur eine Stelle, an der gerechnet wird.

**Was so läuft: alles.** Jeder Knoten der Bibliothek ist eine Funktion von `blueprint.h` oder
eine Form der Schreibweise (`NodeDef::native`; die Tests kompilieren einen Blueprint mit jedem
einzelnen). `logic::native_ready(graph, &warum)` sagt es für einen Blueprint: Er muss fehlerfrei
kompilieren (`check()`), mehr nicht. Bringt ein Spiel eigene Knoten mit, die noch keine Funktion
sind, nennt `native_ready` den Knoten; so ein Blueprint läuft im Interpreter oder im JIT.

**Gameplay-Knoten.** Was ein Gameplay-Knoten tut, steht genau einmal: als typisierte Funktion in
`kern::game::nodes` (`kern/game/blueprint_nodes.h`, definiert in `src/game/logic_nodes.cpp` und `src/game/weather.cpp`) –
`actor_location(spiel, self, actor)`, `combat_damage(spiel, self, ziel, schaden, verursacher)`.
Der Knoten der Bibliothek ruft sie auf, und die Klasse ruft sie auf:

```cpp
KERN_EVENT(on1, game_overlap_begin)
void on1(Actor actor, Actor other) {
  Visits += 1;
  game_add_score(5.0);
  if (actor_has_tag(other, "player")) {
    actor_spawn<"Crate">(n7, actor_location(other), Vector{0.0, 0.0, 0.0}, Vector{1.0, 1.0, 1.0});
    actor_impulse(n7.spawned, Vector{0.0, 0.0, 300.0});
  }
}
```

- Das Spiel und der eigene Actor kommen aus der Welt der Klasse (`kern_world`); ein leer
  gelassener Actor-Eingang (`Actor{}`) meint Self – in der Funktion, also für Graph und Text
  gleich.
- Ein Wert-Knoten mit mehreren Ausgängen gibt ein `struct`, dessen Felder wie die Pins heißen:
  `actor_velocity(a).speed`, `walker_tof(Actor{}).distance`.
- Ein Schritt, dessen Ausgänge gelesen werden, bekommt seinen Member als erstes Argument und
  füllt ihn: `physics_trace(n40, start, end, Actor{});`, danach `n40.hit`, `n40.location`.
- Einstellungen sind Template-Argumente: `actor_spawn<"Crate">`, `game_sound<"builtin:confirm">`,
  `game_input<"jump", "pressed">`.
- For Each Actor with Tag ist eine Schleife wie jede: `for (auto it9 = flow_for_each_tag(n9,
  "crate"); it9.next();) { ... n9.actor ... }`. Die Liste gilt, wie sie beim Start der Schleife
  war, und gehört dem Knoten (wie der Index eines For Loop).
- Die Events des Spiels (On Begin Overlap, On Hit, On Damaged, On Input Action …) sind Handler
  wie alle Events; wer welches bekommt, entscheidet die Laufzeit.
- Ohne Spiel (eine Klasse, die jemand einfach anlegt; ein Test ohne Welt) tun diese Knoten
  nichts und geben nichts – ihre Eingänge werden trotzdem gelesen, wie Argumente eben.

Wie ein Gameplay-Knoten *aussieht* (Name, Pins, Einstellungen), steht getrennt von dem, was er
tut: `src/game/logic_node_shapes.cpp` braucht nichts vom Spiel. Deshalb kennt
`tools/blueprint_cpp` die Knoten, ohne die Engine zu bauen; `logic_nodes.cpp` bindet die
Funktionen an (`Library::edit`).

**Stadtmaterialien und Wetter.** Die folgenden Aufrufe verwenden die bestehende C++-Notation 1.
Die vier Wetterknoten arbeiten auf derselben Fläche der Spielwelt. Die Werte der Wetterwiese sind
in `studio.md` beschrieben. Alle skalaren Wetterwerte sind `f64`, die Richtungen und Orte `Vector`.

| Knoten | C++-Aufruf mit Beispielwerten |
| --- | --- |
| City Material | `actor_city_material(Actor{}, "road", 0)` |
| Set City Material | `actor_set_city_material(Actor{}, "road", 0, "plastic_yellow")` |
| Create Weather Field | `game_weather_field(actor_location(Actor{}), 12.0, 0.22, 0.02, 0.8, 0.45, 0.2)` |
| Set Weather | `game_weather_set(Vector{3.0, 1.0, 0.0}, 12.0, 0.0, -3.0, 0.0, 0.0)` |
| Sample Weather Surface | `game_weather_sample(Vector{0.0, 0.0, 0.0}).depth` |
| Remove Weather Field | `game_weather_clear()` |

Bei einer Stadt bezeichnet der Text `building`, `road`, `pavement` oder `tree` die Art des Objekts,
der Index (`i64`) seine Nummer ab null im Generator. Leerer Preset-Text löscht die Zuweisung.
Die Abfrage liefert die gespeicherte Kennung, bei fehlender Zuweisung leeren Text. Ohne passendes
Objekt bleibt ein Eintrag unsichtbar. Materialwechsel gehen über die Komponenteneigenschaft der Stadt.

Die Fläche erhält Basismitte, Seitenlänge (3–48 m), Grashöhe (0–1 m), Randanstieg (0–0,25 m)
und die drei Reibwerte trocken, nass und auf Schnee (0–3). Die Wetterwerte sind horizontaler Wind
(m/s, je Achse ±40), Regen und Schneewasseräquivalent (je 0–1000 mm/h), Temperatur des Neuschnees
(−80 bis 0 °C), Wärmezufuhr (0–5000 W/m²) und Verdunstung (0–100 mm/h). Ohne Fläche ist Set Weather
wirkungslos. Sample Weather Surface liest an der XY-Position `.valid`, `.water` (mm), `.snow` (kg/m²),
`.depth` (m), `.friction`, `.bend` (Spitzenauslenkung in m) und `.sheltered`. Außerhalb sind die
beiden Wahrheitswerte falsch und alle Zahlen null.

**Eingänge und Zufall.** Jeder Eingang eines Knotens wird genau einmal ausgewertet, ob der Knoten
ihn dann benutzt oder nicht – wie die Argumente eines Aufrufs (Select liest beide Seiten). In
welcher Reihenfolge C++ die Argumente auswertet, legt der Compiler fest; damit das nichts ändert,
rechnen Werte nur (Regel für Pure-Funktionen), und **jeder Random-Knoten hat seine eigene
Folge** (`logic::random`, in seinem Member `kern::Node<id>`): Sie beginnt beim Seed des
Blueprints (einmal aus den Zufallszahlen der Welt gezogen, sobald ein Random-Knoten zum ersten
Mal fragt – deterministisch je Welt) und der Id des Knotens. Was ein Random-Knoten liefert, hängt
also nicht davon ab, welcher andere vor ihm dran war.

**Events.** Welches Event welchen Handler erreicht, entscheidet die Laufzeit (`Runtime::fire`:
Typ, Name, Ziel, die Reihenfolge nach Knoten-Id) – für Interpreter, JIT und Klasse dieselbe
Stelle. Die Klasse hat den Handler als Methode `on<id>`; der Kleber ruft sie mit den Werten des
Events. `KERN_EVENT(on5, event_custom<"Hit">)` sagt dem Leser und dem Editor, welcher Knoten die
Methode ist. Die Welt der Klasse (`kern_world`: Host, Laufzeit, Instanz) setzt die Engine; Print,
Game Time und Call Event gehen darüber. Ein Event, das selbst entscheidet, ob es fällig ist
(Every N Seconds zählt seine Zeit), tut das auf der Seite der Laufzeit – derselbe Code für jede
Stufe –, dann läuft der Handler.

**Warten.** `flow_delay(n8, 0.5, [this] { ... });` – was folgt, ist ein Lambda, das der Knoten in
seinem Member behält (`kern::Node::later`). Die Wartezeiten aller Stufen führt die Laufzeit an
einer Stelle (`Runtime::wait`); ist eine um, läuft der Knoten über den Kleber weiter
(`flow_delay_resume`). Was Delay, Retriggerable Delay und Tween dabei rechnen (läuft schon?
welches Alpha?), sind dieselben Funktionen wie im Interpreter (`logic::flow::delay_start`,
`tween_step` …) auf den vier Zahlen des Knotens.

**State Machines.** `kern::Machine machine3 = machine("Door").state(...).on_event(...)` schreibt
die Maschine hin; geführt wird sie von der Laufzeit (Timer, Bedingungen, Events – derselbe Code
für jede Stufe) für den Graphen, aus dem die Klasse geschrieben wurde. Die Klasse fragt und setzt
Zustände darüber (`state_set`, `state_get`, `state_is`) und hat die State-Events als Handler.

**Zahlen.** `Float` ist `double`. Aus einer Kommazahl wird eine ganze Zahl überall gleich
(`kern::logic::whole`): zur Null hin abgeschnitten; „keine Zahl“ und unendlich ergeben 0; was
nicht mehr hineinpasst, das nächste Ende. Round und Floor benutzen dieselbe Regel.

`Int` ist eine ganze Zahl, **wie ein Blueprint sie hält** (`kern::logic::Whole`, `logic::normal`):
Unter jeder Zahl eines Blueprints liegt ein `double` (die Variablen des Interpreters, der JIT).
Ganze Zahlen sind deshalb bis 2^53 exakt; eine größere ist die nächste, die ein `double` hält,
und keine geht über die Enden hinaus: 2^63 − 1 und dasselbe negativ (gleich weit von 0, damit
sich jeder `Int` in C++ hinschreiben lässt). Das gilt für jeden `Int`, den es gibt – einen
Wert an einem Pin, eine Variable der Klasse –, also in jeder Stufe gleich. `Count += 1` addiert,
wie der Graph addiert: als Zahl, für jeden Wert definiert (eine Variable, die sich 70-mal
verdoppelt, bleibt am oberen Ende stehen; die Arithmetik von `i64` wäre dort undefiniert). Für
jede Funktion, die ein `i64` nimmt, ist ein `Int` eins.

**Im Spiel.** `tools/blueprint_cpp.sh level.klevel out.cpp` schreibt für jeden Blueprint des
Levels, der so laufen kann, seinen Text und dahinter den Kleber (`logic::native_glue`): eine
Klasse `Name_Native`, über die die Engine Funktionen und Variablen beim Namen erreicht
(`Instance::call`, `get`, `set`), angemeldet unter dem Hash des Graphen
(`register_native_blueprint`). Ein Spiel, das `out.cpp` einbindet, führt diese Blueprints als
kompilierten Code aus; `Instance::tier()` sagt dann „native C++“. Beim Namen wird nur an dieser
Grenze nachgesehen – in der Klasse ist jeder Aufruf ein direkter Aufruf.

An dieser Grenze baut der Kleber zuerst die Argumente, ruft dann die Funktion und gibt danach
zurück, was sie gab; ein Eingang per Wert wird der Funktion übergeben, nicht kopiert. Wer messen
will, was die Funktion selbst kostet, setzt `logic::native_probe`: Der Kleber meldet dort, wann
die Funktion beginnt und wann sie zurück ist – Umwandeln von Argumenten und Ergebnissen liegt
außerhalb. (Ein Test zählt so, wie oft die Klasse Speicher anfordert, und vergleicht das mit dem
C++, aus dem der Blueprint stammt.) Ohne Zuhörer ist es ein Vergleich mit null.

**Aus C++ direkt.** Ein Programm, dessen eigenes C++ einen Blueprint des Levels ruft (eine Datei
des Programms, die zu einem Blueprint geworden ist), ruft ihn als seine Klasse – typisiert, ohne
Nachschlagen beim Namen, ohne verpackte Werte (`kern/logic/blueprint_class.h`):
`tools/blueprint_cpp.sh --project spiel.kproject level.klevel out.cpp out.h` schreibt die Klassen der Blueprints
des Projekts (des Programms – welche es sind, sagt der Ort, nie ein Ordnername; `kern/docs/project.md` 1.) und der
Bibliotheken, die sie benutzen, in den Header `out.h` (je einmal,
unter ihren Namen im Namensraum `blueprints`). Jede dieser Klassen steht in einem Header für sich
(`out/<Namensraum>.h`, er bindet die Header der Bibliotheken ein, die sie benutzt), mit dem, wie ihre
Strukturen als Werte gehalten werden (`kern::logic::detail::Held`): jede Datei des Programms, die die
Klasse einbindet, übersetzt ihre Funktionen auch dort, wo sie einem Knoten der Engine eine Struktur
geben. Ihr Kleber steht in einer Quelle für sich (`out_<Namensraum>.cpp`, mit dem Binden der Klasse);
`out.h` bindet alle Header ein, `out.cpp` hält die übrigen Blueprints und `blueprints::bind`. So
übersetzt jede Datei nur, was ihre Klasse braucht – nebeneinander, mit wenig Speicher je Datei (alle
Blueprints eines großen Spiels in einer Datei brauchen mehr als 7 GB). Header und Quellen von Klassen,
die das Level nicht mehr hat, löscht das Werkzeug.
Das Programm nimmt die Typen der Klasse (`blueprints::qr_code::qr_Code`): ein Typ, eine Referenz
bindet. Es bindet jede Klasse einmal, wenn die Logik des Levels läuft, an das Objekt, als das die
Laufzeit den Blueprint ausführt – `kern::logic::bind_blueprint<T>(runtime)` sucht die Instanz,
die als `T` läuft (`Instance::native_object<T>`, `NativeBlueprint::object` mit dem Schlüssel der
Klasse, `class_key<T>`); `blueprints::bind(runtime)` tut es für alle des Headers. Danach ist
`kern::logic::blueprint<T>()` dieses Objekt und ein Aufruf ein Aufruf einer Methode:
`kern::logic::blueprint<blueprints::qr_code_cpp>().encode(text, code)`. Die Klasse läuft in der Welt
der Laufzeit – mit ihrer Schleifengrenze (`Runtime::budget`), wie in jeder Stufe. Ein Objekt gilt,
bis die Laufzeit endet oder neu gebunden wird.

**Als fertiges Spiel.** `tools/export_game.sh level.klevel spiel.html` macht beides in einem
Zug: die Klassen schreiben, die Engine mit ihnen bauen (`kern/build.sh --studio`, ThinLTO – der
Compiler sieht Blueprint und Engine zusammen), die Seite schreiben. Der Editor im Browser kann
kein C++ kompilieren; sein „Package Game“ legt das Level neben das Modul des Editors, und der
Browser übersetzt die Blueprints beim Start (JIT). Der native Export ist derselbe Inhalt,
vorab kompiliert. Der Browser-Test `kern/tests/e2e/export_e2e.mjs` spielt ein so exportiertes
Level und prüft, dass seine Blueprints als Klassen laufen.

Das Level bleibt die eine Quelle. Die Klasse führt nur genau den Graphen aus, aus dem sie
geschrieben wurde: Der Hash lässt Positionen und Kommentare aus, alles andere ändert ihn. Ein
Blueprint, der seit dem Build geändert wurde, läuft im Interpreter, bis der Build die Datei neu
schreibt – nie als veralteter Code. `Runtime::native = false` lässt den Interpreter laufen, auch
wenn es die Klasse gibt (so vergleichen die Tests beide).

**Endlosschleifen.** Schleifen sind das Einzige in einem Blueprint ohne festes Ende (Wege zurück,
Selbstaufrufe und ein Tween aus seinem eigenen Update sind Regelverstöße). Die Laufzeit zählt die
Schleifendurchläufe eines Schritts für alle Stufen an einer Stelle (`Runtime::pass`,
`Runtime::budget` = 200 000); `while (loop(...))` und `it.next()` fragen dort nach. Ist die Grenze
überschritten, enden die Schleifen der Kette sofort, der Rest der Kette läuft zu Ende, dann ist
der Blueprint gestoppt und es wird gemeldet. Das ist für Graph und Text dasselbe – der Text kann
eine Kette nicht mittendrin abbrechen, also tut es auch der Interpreter nicht mehr.

**Was eine Schleife in der Klasse kostet.** `it.next()` ruft nichts auf außer auf dem Weg hinaus:
Zählen in ganzen Zahlen (bis 2^53) und der seltene Weg des f64 darüber stehen beide in `next()`
selbst, die Grenze ruft die Laufzeit erst, wenn sie die Schleife beendet. So sieht der Compiler,
dass ein Durchlauf keinen Speicher außer dem der Schleife ändert: Er legt die beiden Wege als zwei
Schleifen an und liest, was der Körper in jedem Durchlauf gleich liest
(`self.corridors_[at].items[0].grid[it]`), einmal vor der Schleife. Gemessen (callgrind,
`tests/tempo`, Kachel mit 4671 Häusern): Ein Aufruf für den f64-Weg mitten in `next()` kostete
SpawnCity 40 Mio. Befehle (2,6 %), `Terrain_elevation` 33 statt 4 Befehle je Aufruf.

## Der Beweis (Tests)

`kern/tests/run.sh logic_notation` – für jeden Graphen `g`:

1. `to_cpp(g)` gelingt, `from_cpp` liest den Text.
2. `same_blueprint(g, gelesen)`.
3. Der Text ist ein Fixpunkt: `to_cpp(gelesen)` ist Zeichen für Zeichen derselbe Text.
4. Der Graph ist ein Fixpunkt: nochmal gelesen ist es derselbe Graph (`==`); `canonical` ändert
   ihn nicht mehr.
5. Der gelesene Blueprint spielt das Szenario der Tier-Tests mit demselben Ergebnis.

Geprüft werden: alle Tier-Fälle (`logic_cases.h`), ein Graph mit **jedem Knotentyp der
Bibliothek** (jeder Eingang mit einem Wert, der nicht die Vorgabe ist; einmal alle Ausgänge
verdrahtet, einmal keiner), von Hand geschriebene Texte mit allen Formen, die Ablehnungen mit
ihren Stellen und die Regeln. In SpawnCity prüft `rules_wanted_blueprint_is_its_cpp` dasselbe
für den Blueprint „Wanted“ des Levels.

Für die native Ausführung: `kern/tests/run.sh` schreibt die Texte von acht Blueprints genau so,
wie `to_cpp` sie liefert (`kern_tests --emit-native`), kompiliert sie mit dem Compiler des
Systems (die Schalter der Engine: `-Wall -Wextra -Werror`, ASan, UBSan) und vergleicht **jeden
Aufruf Zeichen für Zeichen mit dem Interpreter** – Ergebnisse und alle Variablen
(`blueprint_native_test`, über 4500 Aufrufe). Jeder Aufruf läuft zweimal: direkt auf der Klasse
und beim Namen durch eine `logic::Instance`, die den Graphen als diese Klasse ausführt. Dazu
spielen die Tier-Fälle (`logic_cases.h`), die ein Compiler schon ausführt, als Klassen dasselbe
Szenario wie Interpreter und JIT – Begin Play, Events, Ticks, Wartezeiten, State Machines – mit
demselben Ergebnis: alle 28, auch Aufrufe auf einem Blueprint (`call_on`: eine Funktion, die sich
so selbst aufruft, eine erklärte Funktion, die niemand hat, und Aufrufe ohne Ende), lokale Variablen (`locals`: Zahlen und ein Text, zwei
Funktionen mit einer gleichnamigen, eine Pure-Funktion, die ihre eigene setzt, und ein Aufruf, den
ein zweiter Aufruf derselben Funktion unterbricht), Übergeben (`handing_over`: ein Return, das eine
lokale Variable und Eingänge weiterreicht, ein Set und ein Aufruf, die nehmen, was der Schritt davor
gab – und daneben dieselben Werte dort, wo sie noch gebraucht und also kopiert werden; Take an einer
Variablen, einem Feld, einem Listeneintrag, neben einer Liste und in einer lokalen Variablen), Listen in
einem Zug (`lists_at_once`: Set Length kürzt und füllt, Append und Insert List vorn, mittendrin, hinter dem
Ende und in sich selbst, Reserve), Maps und Sets (`maps`: Schlüssel vom Typ Int,
Text, Aufzählung, Int64 und Bool, Werte als Zahlen, Texte, Listen und Strukturen, jeder Knoten beider,
ein Wert einer Map als Platz – `Cells[i].Count += 1`, eine Liste darin, ein Platz neben der Map –,
Herausnehmen mitten aus der Reihenfolge und ein Schlüssel, der danach wieder ans Ende kommt), Int64
(`int64`: jeder Knoten, Werte über 2^53, Division durch 0 und das kleinste `i64` durch −1, Shifts um
mehr als 63, Floats jenseits der Enden, Texte, die keine Zahl sind), Listen fester Länge (`fixed_lists`: Variable, Feld – auch von Strukturen in
einer festen Liste –, Ein- und Ausgang, lokale Variable, Referenz; gesetzt mit längeren und kürzeren Listen,
über Make und Take), Listen (`lists`: jeder Schritt, For Each über eine Liste, die
ihr Rumpf ändert, und eine Schleife, deren Rumpf sie selbst wieder startet), Aufzählungen
(`enums`: eine Variable und eine Liste vom Typ einer Aufzählung, Switch on Enum, der Weg zu Index
und Name und zurück, alle Werte in einem For Each), Strukturen (`structs`: eine Variable und eine
Liste vom Typ einer Struktur mit einer Aufzählung, einer Struktur und Listen als Feldern; Make,
Break und Set Field, Vergleich Feld für Feld, ein Eintrag jenseits der Liste), die Endlosschleife (`infinite_loop`: der Wächter stoppt sie in
jeder Stufe beim selben Durchlauf), ein Handler, der sein eigenes Event auslöst
(`event_reentry`), eine Funktion, die über ein Event wieder aufgerufen wird, und Events, die
tiefer als 64 ineinander liegen (`function_reentry`), Funktionen, die sich selbst rufen
(`recursion_direct`: Fib(15) = 610, eine Schleife über den inneren Aufruf; `recursion_through`: über eine
andere; `recursion_deep`: 5.000 tief; `recursion_endless`: der 65.537. Aufruf stoppt, in Interpreter und JIT
gleich – die Klasse rechnet ihn nicht, `Case::cpp_leaves_open`), ganze Zahlen an ihren Enden
(`whole_numbers`), das Vorzeichen von −0 (`signed_zero`: Copy Sign und `copysign` der Formel), die Bytes einer Struktur (`bytes`), Tweens und Timer (`waits`), Zustände (`states`) und Zufall (`random`).
Die Blueprints: alle Ablaufformen (`Flow`), Funktionen als Wert und als Schritt (`Calls`), jeder
Draht zwischen verschiedenen Typen (`Casts`), Listen jedes Typs mit jedem Index, auch weit
jenseits der Liste (`Lists`), Aufzählungen als Variablen, in Listen und durch Funktionen, Switch
on Enum, der Weg zu Index und Name und zurück (`Enums`), Strukturen als Variablen, in Listen und
durch Funktionen, eine Struktur in einer Struktur, Make, Break und Set Field, die Listen-Schritte
auf einer Liste von Strukturen – und Werte von außen, die keine Struktur des verlangten Typs
sind (`Structs`) –, Return in einer Sequence (`Functions`) und **jeder
Wert-Knoten in jeder Einstellung als eigene Funktion** (`Nodes`, dazu 20 Formeln), jeweils mit
vielen Werten samt 0, −0, 1e19, unendlich und „keine Zahl“. `logic_native_blueprints` stellt
sicher, dass `native_ready` keinen Knoten durchlässt, der in diesen Fällen (und denen des Spiels,
siehe unten) nicht vorkommt – und dass das inzwischen jeder Knoten der Bibliothek ist.
Für die Gameplay-Knoten: zwei Levels (`game_cases.h`) – die **Arena**, deren sieben Blueprints
jeden Actor-, Physik-, Kampf- und Effekt-Knoten und jedes Event des Spiels benutzen, und der
Raum des **Roboters** mit allen Robots-Knoten. `kern_tests --emit-game-native` schreibt sie als
Level-Dateien, `tools/blueprint_cpp` – das Werkzeug, das auch der Build eines Spiels benutzt –
ihre Blueprints als Klassen; `game_native_test` bindet sie mit der ganzen Engine und spielt jedes
Szenario zweimal, im Interpreter und als Klassen (`GameWorld::logic_native`): Überlappungen,
Treffer, Pickup, Trigger, Schaden, Tod und Respawn, Eingaben, ein zweiter Spieler, Spielende; der
Roboter liest Kamera und ToF und wird gefahren. Verglichen wird alles, was man sehen kann – jede
Variable jedes Blueprints, Ort und Gesundheit jedes Actors, das HUD, die Meldungen des Spiels –,
Zeile für Zeile, an vielen Stellen des Szenarios. `game_blueprints_as_classes` stellt sicher,
dass die Szenarien wirklich auslösen, was sie sollen, und dass kein Gameplay-Knoten fehlt.
SpawnCitys Tests machen dasselbe mit dem Blueprint „Wanted“ des Levels (`wanted_native_test`);
dort laufen außerdem alle Regel-Tests auf der Klasse, wie im Spiel, und ein Level, dessen
Blueprint ohne neuen Build geändert wurde, fiele auf (`rules_wanted_blueprint` prüft die Stufe).

Für die Ansicht: `logic_notation_apply_keeps_ids_and_places` (der Code ohne Layout, auf seinen
Blueprint angewendet, ändert nichts; eine eingefügte, geänderte oder gelöschte Zeile lässt alle
übrigen Knoten, wo sie sind), `studio_logic_cpp_view` (ein Blueprint, im Editor als C++ aus dem
Nichts geschrieben, gespielt, im Text geändert, Undo) und im Browser `kern/tests/e2e/blueprint_e2e.mjs`
(Schritt 1b: mit Maus und Tastatur).

### Quelle gegen Blueprint: die Vergleichstests des Konverters

`tools/cpp_to_blueprint.py --convert <namespace> … --test <ordner>` schreibt zu jeder umgewandelten Quelldatei einen
Test, der jede geschriebene Funktion mit ihrer Quelle vergleicht – Bit für Bit, im Interpreter und als kompilierte
Klasse, gegen die Quelle, wie C++ sie rechnet (ihre eigenen Zahlen: `f32` bleibt `f32`, ein `u32` bricht bei 2^32 um). Der Namensraum ist der des Spiels; der Konverter kennt keinen Spiel­namen
(`tools/converter_cases/names.sh` prüft es im CI-Job `converter-cases`). Der Rahmen gehört der Engine:

| Datei | was |
|---|---|
| `kern/test/test.h` | die Testliste: `KERN_TEST(name) { … }`, `KERN_CHECK(bedingung, "printf-Text", …)`, `kern::test::cases()` |
| `kern/test/blueprint.h` | ein Blueprint, wie ein Test ihn laufen lässt (`kern::test::BlueprintRun`, `blueprint_of(name)`): aus dem **eingebetteten Projekt** (`kern/tools/embed_project.py`) – die des Programms aus dem Projekt, die einer Welt aus dem Level, das sie hält (ein Name in zwei Levels ist ein Fehler mit beiden Pfaden); die Schleifenwache ist `loopBudget` des Projekts |
| `kern/test/converted.h` | der Vergleich (`namespace kern::converted`: Ziehen der Argumente, Vergleich der Werte je Zahl-Typ – `Lang<T>`, der Zahl-Typ eines C++-Typs –, der Aufrufe der Engine und der Kosten; Wächter für das, was C++ offenlässt) |
| `kern/test/cost.h` | wie oft ein Aufruf Speicher verlangt (die Klasse nicht öfter als ihre Quelle) |
| `kern/tools/test_memory.cpp` | der Allokator eines Testprogramms: zählt und gibt genullten Speicher – genau einmal in jedes Testprogramm linken |
| `kern/tools/test_main.cpp` | ein Läufer für alle registrierten Tests (`--name <test> …`); ein Spiel mit eigenem Läufer nimmt `kern::test::cases()` |

Was das Spiel gibt, ist nur sein eingebettetes Projekt (mit seinen Levels) und die Klassen seiner Blueprints
(`tools/blueprint_cpp.sh`) – kein Header aus einem Spielordner. Ein Testprogramm: die Tests, Engine, Projekt, Klassen,
`test_memory.cpp` und ein Läufer. Umgebung: `KERN_TEST_ENGINE=real` lässt die Engine selbst die Aufrufe der Engine
beantworten (sonst der Stellvertreter, der jeden Aufruf aufschreibt); `KERN_COST_WHERE=<funktion>` zeigt, wo Quelle und
Klasse Speicher verlangen. Beispiel eines zweiten Spiels: `kern/games/murmel/tests/convert.sh` (wandelt die App um, baut
die Vergleichstests und fährt sie gegen Stellvertreter und Engine).

#### Ein Weg: gegen die Quelle, wie C++ sie rechnet, unter UBSan

Der Test hält die Quelle so, wie sie ist: `f32` bleibt `f32`, `1.0f` bleibt `1.0f`, die Typen sind die der Engine
(`kern::Vec3` …), `std::sin` ist die Mathematik der Engine (musl unter den Standardnamen). Es gibt keinen zweiten Durchgang
und keine umgeschriebene Quelle mehr (`widen`, `KERN_TEST_SOURCE_NUMBERS` sind entfallen). Was C++ offenlässt, setzt der
Test nicht fort: ein Überlauf einer Zahl mit Vorzeichen, eine ganze Zahl durch 0, ein Shift um die Breite oder mehr, ein
Eintrag neben einer Liste, eine Fließkommazahl jenseits der Enden eines ganzen Typs – solche Aufrufe gehen über die
Wächter von `converted.h` (`plus`, `quot`, `fits` …), werden gezählt und nicht verglichen. Gebaut werden Tests und Quellen
unter UBSan (`-fsanitize=undefined`, `tools/converter_cases/compare.sh`): was dennoch durchkommt, steht als
„runtime error:“ im Protokoll und macht den Vergleich rot. Eine Fließkomma-Division durch 0, ein NaN, ±inf: IEEE 754 legt
sie fest – verglichen wie jeder Wert (zwei NaN sind gleich, −0 ≠ 0). Jede Funktion, die abweicht, bekommt eine Zeile
`off: <funktion>: n of m calls differ; the largest difference d (Aufruf: Stelle: Quelle, Blueprint)`;
`tools/source_numbers.py <testordner> <ausgabe der tests> [--right]` sagt je Funktion: gleich, abweichend in n von m
Aufrufen oder nicht verglichen, mit den Summen (`--right`: alle gleich, UBSan still). Fälle: `numbers_*` und `hyperbolic`
in `tools/converter_cases/run.sh`.

## Zahlen (der Entwurf von 26.11.2026 – gebaut: „Zahl-Typen“, „Formeln“, der Test oben)

Bitgenau heißt: Der Blueprint rechnet, was C++ rechnet. Nichts wird umgedeutet oder gerundet, was die Quelle nicht selbst
tut. Die Sprache bekommt dafür die Zahl-Typen des Teilsatzes (bool, i8 … i64, u8 … u64, f32, f64) als Pin-Typen. Jede
Umwandlung, die clang in der Quelle hat (ImplicitCastExpr), wird ein sichtbarer Knoten. Der ganze Weg in Stufen steht im
Entwurf des Besitzers. Hier stehen die Regeln, die für jede Stufe gelten.

### Verhalten, das C++ nicht festlegt, ist ein Fehler des Konverters

Wo die Quelle etwas tut, dessen Ergebnis C++ offenlässt (undefiniertes Verhalten), schreibt der Konverter keinen Blueprint
mit einem stillen Ersatzwert. Er meldet einen Fehler mit Datei, Zeile und Grund. Die Quelle wird dann richtig gemacht
(ein eigener Commit mit Test), oder sie sagt ausdrücklich, was sie will (`wrap_add`, `std::clamp` vor der Umwandlung …).
Das gilt für:
- Überlauf vorzeichenbehafteter Ganzzahlen (`i32`/`i64` `+ - *`, `-INT_MIN`, `INT_MIN / -1`). Vorzeichenlose brechen
  definiert um, die bleiben.
- Float → Int außerhalb des Bereichs des Zieltyps, und NaN → Int. Heute legt `logic::whole` 0 und die Enden fest; das
  bleibt das Verhalten des Knotens, aber eine Quelle, die dorthin kommen kann, ist zu melden.
- Ganzzahl-Division und Modulo durch 0. Heute gibt der Knoten 0 (`math::div`), und der Test vergleicht einen solchen
  Aufruf nicht (`g_open`).
- Schieben um die Breite oder mehr, um eine negative Zahl, und Linksschieben einer negativen Zahl.
- Zugriff außerhalb einer Liste (heute: der Test vergleicht den Aufruf nicht, `g_open`).
Was sich nicht vorher ausschließen lässt (ein Wert aus einer Eingabe), meldet der Konverter als Warnung mit Ort, und der
Vergleichstest zählt die Aufrufe, die dorthin kommen („in n the source left what C++ defines“), statt sie still auszulassen.
Float-Division durch 0 ist kein solcher Fall: IEEE 754 legt Inf/NaN fest, und clang hält sich daran.

### Determinismus der Fließkomma-Rechnung

Eine Rechnung muss in allen Stufen dieselben Bits geben: nativ, im Interpreter, im JIT (Wasm im Browser), in der Klasse,
nativ und in Wasm gebaut. Stand 26.11.2026, jeweils mit Beleg:

| Regel | heute | Beleg |
|---|---|---|
| Zwischenwerte ohne höhere Genauigkeit (FLT_EVAL_METHOD 0) | gilt: x86-64 (SSE) und wasm32 rechnen `float` in 32 und `double` in 64 Bit. Aber: die Sprache rechnet jede Zahl in f64. Ein `f32`-Ausdruck der Quelle wird also in 64 Bit gerechnet und erst am Platz gerundet: das ist ein anderes Ergebnis | Fall `numbers_f32` (175 von 300 Aufrufen), Murmel `punkte` |
| Keine FMA-Kontraktion (`-ffp-contract=off`) | gilt in jedem Bau, der Code erzeugt: `kern/build.sh` (C und C++, nativ und Wasm), `kern/tools/build_native.sh`, `kern/tests/run.sh`, `kern/games/spawncity/tests/run_tests.sh`, `kern/games/murmel/tests/engine.sh`, `tools/blueprint_cpp.sh`, `kern/tools/lehrer.sh`, `tools/converter_cases/compare.sh`, die Prüfung des Konverters (`-fsyntax-only`). Der JIT schreibt einzelne `f64.mul`/`f64.add`, und Wasm hat kein FMA ohne relaxed-simd | `grep -rn ffp-contract` |
| Auswertungsreihenfolge wie die Quelle | die Formel-Knoten bilden den Baum von clang nach. Zu prüfen ist, wo der Konverter zusammenfasst (Formel-Lambdas, `math_compare`) | – |
| sin, cos, tan, asin, acos, atan, atan2, exp, expm1, log, log10, pow, hypot: dieselbe Funktion überall | **die Sprache: ja** (`kern::dm` = musl_math, auch die f-Varianten, gleich gebaut für alle Ziele; Knoten in `nodes.h` `math::sin` … rufen `dm::` in f64). **Die Quelle: nein** – SpawnCity ruft `std::sin` (197-mal), `std::atan2` (123), `std::hypot` (239) …, `kern::dm` nie. Nativ ist das die libm des Systems (glibc), in Wasm die von wasi-libc. Quelle und Blueprint rufen also verschiedene Funktionen, und nativ und Wasm geben im letzten Bit verschiedene Werte | `grep -c "std::sin(" kern/games/spawncity/src/*` ; `kern/include/kern/core/dmath.h` |
| Fehlende Funktionen in musl_math | acosh, atanh, log2, exp2 (nur Tabelle `exp2f_data.c`), log1p, cbrt, ldexp – jeweils f und d. Der Konverter schreibt log2/log10/cbrt heute als Formeln aus exp/log/pow (`converted::wide::log2_bp` …): das ist eine andere Funktion als `std::log2`. sinh, cosh, tanh, asinh hat die Engine seit 26.11.2026 selbst (unten) | `ls kern/third_party/musl_math/src` |
| sqrt, fabs, floor, ceil, trunc, fmod, remainder, copysign | IEEE-genau, überall gleich (`std::`). Der JIT schreibt Modulo, Round, Min, Max, Clamp und Square Root nicht selbst (bis 26.11.2026 tat er es: `a - trunc(a/b)*b` statt `fmod`, `copysign(floor(abs(a)+0.5), a)` statt `std::round`); er ruft für sie die Funktion des Knotens (`Instance::inline_pure`). Selbst schreibt er nur, was Wasm Bit für Bit wie der Knoten rechnet (Add, Sub, Mul, Div, Abs, Negate, Copy Sign, Lerp, Floor, Compare); eine Ganzzahl hat dabei kein −0 | Fall `number_edges` in `kern/tests/logic_cases.h` (Interpreter, JIT im Job build, Klasse), `kern/src/logic/codegen.cpp` |
| NaN und −0 | der Knoten nimmt `min_of/max_of` (`b < a ? b : a`), `f64.min/f64.max` von Wasm gäben anderes (NaN gewinnt, −0 < +0): darum ruft der JIT für Min, Max, Clamp und Square Root die Funktion des Knotens (s. o.). Der Vergleichstest vergleicht NaN, ±Inf und −0 nach ihren Bits (B5) | Fall `number_edges`, `kern/core/base.h` `min_of` |
| f32-Knoten | fehlen (Stufe 3): ein f32-Knoten rechnet in f32 und ruft die f-Funktion von musl (`sinf` …), nicht f64 mit Rundung am Ende | – |

#### Mathe-Funktionen: eine Funktion für Quelle, Engine und Blueprint (Entwurf)

Regel: Eine Quelle im Teilsatz rechnet sin, cos, tan, asin, acos, atan, atan2, exp, expm1, log, log10, pow, hypot, sinh, tanh …
mit DENSELBEN Funktionen wie die Engine und der Blueprint. Das sind die musl-Fassungen der Engine (`kern::dm`), für f32 die
f-Varianten (`sinf` …), auf jeder Plattform, nativ wie in Wasm. Exakte IEEE-Funktionen (sqrt, fabs, floor, ceil, trunc, round,
fmod, remainder, copysign) dürfen die des Compilers bleiben.

Heute (26.11.2026):
- Die Quelle von SpawnCity bindet `<cmath>` direkt (46 Dateien) und ruft `std::`: sin 197, cos 147, tan 12, asin 9, acos 15,
  atan 5, atan2 123, exp 27, log 2, pow 28, hypot 239, sinh 1, tanh 2. Das sind **807 Stellen in 56 Dateien** von `src/`, dazu
  einige ohne `std::` (sin 3, cos 1, tan 2, exp 2). `kern::dm` ruft sie nie. Die Firmware (`firmware/*.hpp`, nicht änderbar) ruft
  16-mal std::atan2/cos/sin.
- Nativ (`kern/tools/build_native.sh`, die Tests `run_tests.sh`) kommt `std::sin` aus der libm des Systems (`-lm`, glibc). In Wasm
  (`kern/build.sh`, `kern/games/spawncity/build.sh`) kommt es aus der libm von wasi-libc. Die musl der Engine ist umbenannt
  (`kern_musl_sinf` …, `third_party/musl_math/src/kmath.h`) und wird nur über `kern::dm` gerufen. Eine nativ gebaute Quelle ist
  deshalb nicht plattformfest, und sie rechnet anders als ihr Blueprint (Ursache 4 der Messung, z. B. slerp, heading_of).
- Dazu kann clang Aufrufe selbst ändern: Konstanten falten (mit seiner eigenen, korrekt gerundeten Rechnung), `sin`+`cos` zu
  `sincos` zusammenlegen, `pow(x, 2)` zu `x*x` machen. Das hängt vom Compiler ab, nicht von der Quelle.
- In musl_math fehlen sinh und tanh (die die Quelle ruft) sowie asinh, acosh, atanh, log2, exp2, log1p und cbrt (seit 26.11. alle
  eigene der Engine, siehe unten).

Vorschlag für den einen Weg: **Der Bau bindet die musl-Mathe der Engine unter den Namen der Standardbibliothek, für jedes Ziel.**
- Ein zweiter Satz der musl-Objekte ohne Umbenennung (oder dünne Hüllen `extern "C" float sinf(float x) { return
  kern_musl_sinf(x); }` …), gelinkt vor der libm. Nativ gewinnt die Definition im Programm über glibc, in Wasm das Objekt über das
  Archiv von wasi-libc. Dazu `-fno-builtin-<name>` für genau diese Funktionen (kein Falten, kein sincos, kein pow→Produkt). So
  rufen `std::sin`, `kern::dm::sin` und der Knoten dieselbe Funktion. Die Quelle und die Firmware bleiben, wie sie sind.
- Der Konverter bildet `std::sin` (auf float: `sinf`) auf diese Funktion ab, wie heute `kern::dm`. Eine Mathe-Funktion, die musl_math
  nicht hat, ist ein Fehler des Konverters mit Ort („std::cbrt: the engine has no cbrt - kern/third_party/musl_math“), keine Formel
  aus exp/log (heute `converted::wide::tanh_bp` …).
- Aufwand: die Hüllen (eine Datei, 26 Namen); in die Bauten eintragen (kern/build.sh, kern/tools/build_native.sh, kern/tests/run.sh,
  run_tests.sh, murmel/tests/engine.sh, tools/blueprint_cpp.sh, tools/converter_cases/compare.sh, all_program.sh,
  level_templates.sh, lehrer.sh, blueprint_bench.sh: ~11 Skripte); sinh/tanh (+f) aus musl nachziehen; ein Engine-Test (std::sin ==
  kern::dm::sin, Bit für Bit, nativ und in Wasm). Klein bis mittel, kein Umschreiben der Quelle.
- Compiler: Quellen des Teilsatzes und die Engine werden mit clang gebaut (das Spiel: E13). Die Engine-Tests laufen in der CI auch mit
  GCC 13 (Job `native`); dort gilt dieselbe Mathe nur mit zwei Schaltern mehr (in `flags.sh`, erkannt an `__GNUC__` ohne `__clang__`,
  nicht am Namen - `c++`/`cc` sind oft GCC): `-frounding-math` (sonst faltet GCC `__builtin_atan2f(1.5f, -2.f)`, was libstdc++s
  `std::atan2(float, float)` ist, korrekt gerundet und 1 ULP neben musl - voller Lauf Kandidat 9 mit `c++` = GCC 13.3) und
  `-fdisable-tree-powcabs` (sonst macht GCC aus `__builtin_powf(x, 2)` trotz aller Schalter `x*x`; das rundet einen Gleichstand
  auf gerade, musls powf nicht: 90.109375f², 663 von 2 Mio. Werten). Jede GCC-Übersetzung sagt dazu eine Zeile „note: disable
  pass tree-powcabs“. Ein GCC ohne diesen Pass bricht den Bau ab („unknown pass“). Der Test vergleicht auch auf GCC alles, auch
  `pow(x, 2)`. Auch clang braucht `-fmath-errno`: ohne es macht es aus `__builtin_pow(x, 2)` (libc++, Wasm) `x*x` (CI 45810300304).
- Gebaut (fbf8eee2): `kern/third_party/musl_math/src/std_names.c` (Hüllen) und `kern/third_party/musl_math/flags.sh` (`kern_math_flags`).
  Engine-Test `math_of_the_standard_library_is_the_engines` (nativ) und `kern/tests/math_names_wasm_test.mjs` (Wasm).
- **Welche aus musl, welche eigene der Engine** (26.11.2026): sin, cos, tan, asin, acos, atan, atan2, exp, expm1, log, log10, pow,
  hypot (je f und d) sind musl (`kern/third_party/musl_math`, MIT). **sinh, cosh, tanh, asinh** (je f und d) sind eigener Code der
  Engine (`kern/src/math/hyperbolic.c`, Lizenz der Engine): aus den Definitionen geschrieben, nur mit + − * / und musls exp, expm1,
  log sowie sqrt (IEEE-genau), mit den Fallunterscheidungen für kleine und große Argumente (kleines x: x bzw. 1; expm1 gegen die
  Auslöschung nahe 0; über 709 `exp(a/2)²/2` gegen den frühen Überlauf; asinh über ein log1p mit zurückgegebenem Rundungsfehler, über
  2^28 `log(a) + ln 2`). Die f-Varianten rechnen in f64 und runden einmal auf f32. Jeder Bau nimmt `kern/src/math/*.c`, wo er
  musl_math nimmt (dieselben Schalter), die Hüllen unter den Standardnamen (std::sinh …) stehen in derselben Datei, `flags.sh` hält
  `-fno-builtin-sinh` …. `kern::dm::sinh` …, die Knoten und Formel-Funktionen `sinh cosh tanh asinh` (Blueprint, `num::sinh` in `numbers.h`)
  und `std::sinh` eines Programms rufen dieselbe Funktion; der Konverter schreibt `std::sinh` als die Formel `sinh(x)` (Fall
  `tools/converter_cases` hyperbolic). Genauigkeit gegen 200-stellige Werte (`kern/tests/hyperbolic_reference.py` → `.h`):
  Schranke f64 2 ULP (gemessen: tanh 1,95, asinh 1,66, sinh 1,64, cosh 0,98), f32 1 ULP (gemessen 0,50); Ränder und Identitäten
  (±0, ±Inf, NaN, Überlaufschwelle 710,4758…/89,4159…, sinh x = x für kleine x, ungerade/gerade bitgleich, asinh(sinh x) = x
  auf 4 ULP): Engine-Test `hyperbolic_functions_of_the_engine_are_accurate_and_exact_at_their_edges`; bitgleich nativ und Wasm:
  `math_of_the_standard_library_is_the_engines` (Digest erweitert).
- **acosh, atanh, log2, log1p, exp2, cbrt, ldexp, remainder** (je f und d, 26.11.2026) sind ebenfalls eigener Code der Engine
  (musl_math hat keine davon): acosh/atanh in `kern/src/math/hyperbolic.c`, die übrigen in `kern/src/math/elementary.c`. Exakt
  (0 ULP, wie IEEE sie definiert): **ldexp** auf den Bits (Exponent verschoben; im Subnormalen einmal gerundet, Gleichstand auf
  gerade; Überlauf ±Inf, unter der halben kleinsten Subnormalen ±0) und **remainder** (Langdivision der Mantissen: Rest und ob der
  Quotient ungerade ist; Null mit dem Vorzeichen von x). Genau: log2 = k + log(m)/ln 2 (Produkt mit 1/ln 2 als hi + lo exakt nach
  Dekker, log2(2^k) = k exakt), log1p = log(u) + (y − (u − 1))/u (Fehler der Summe exakt, Fast2Sum; |y| < 2^-29 Reihe), exp2 =
  exp(f·ln 2)·2^k mit dem exakten ldexp (exp2(k) = 2^k exakt), cbrt = exp(log(m)/3) und ein Newton-Schritt mit exaktem Rest
  y³ − m (Dekker), acosh nahe 1 mit mitgeführten Fehlern von Wurzel und Summe, atanh über log1p. f-Varianten in f64, einmal gerundet.
  In der Sprache sind sie getypte Knoten (`f32`/`f64`, `numbers.h`: `num::acosh` … `num::remainder`, `num::ldexp(x, i32 n)`;
  Knoten Acosh, Atanh, Log 2, Log 1 Plus, Exp 2, Cube Root, IEEE Remainder, Ldexp; in der Formel `acosh atanh log2 log1p exp2
  cbrt remainder`, ldexp als Knoten `math_ldexp<T>(x, n)`): jeder ruft die `kern::dm`-Funktion, außerhalb des Definitionsbereichs
  mit dem, was C++ gibt (IEEE: `log2(0)` = −Inf, `log2(-1)` = NaN, `acosh(0.5)` = NaN, `atanh(1)` = Inf, `remainder(x, 0)` = NaN –
  keine 0 an ihrer Stelle; Test `numbers_against_cpp`, Knoten == `numbers.h` in `numbers_nodes_interpreter` und als Klasse).
  Der Konverter schreibt `std::log2` … `std::remainder` (und ihre f-Varianten) als diese Funktionen – kein „the engine has no X
  yet“ mehr –, Konstanten aus ihnen rechnet die Engine (`engine_formula`); Fall `tools/converter_cases/elementary` (f64 und f32,
  mit den Rändern) gegen die echte Quelle. (Die f64-Funktionen `kern::math::sinh` … `ldexp`, `remainder` aus `nodes.h` – außerhalb des Bereichs 0 wie log – sind
  entfernt: je Funktion eine Implementierung, `kern::dm`.) Genauigkeit gegen 200 Stellen bzw. exakt (`kern/tests/elementary_reference.py` → `.h`, Python
  decimal/Fraction mit ausgeschriebener IEEE-Rundung): f64 ≤ 2 ULP (gemessen acosh 1,24, log2 1,19, atanh 1,17, log1p 0,86,
  exp2 0,66, cbrt 0,50), f32 ≤ 1 ULP (gemessen 0,50), ldexp/remainder 0 ULP; Ränder (±0, ±Inf, NaN, Definitionsgrenzen,
  Überlauf/Unterlauf von exp2 und ldexp, Subnormale) und Identitäten (log2(2^k) = k und exp2(k) = 2^k für alle k, cbrt(m³) = m,
  ungerade bitgleich, ldexp hebt sich auf, remainder ungerade/gerade/skaliert): Engine-Test
  `elementary_functions_of_the_engine_are_accurate_exact_and_right_at_their_edges`; nativ == Wasm über den math_names-Digest.
- Die Alternative (die Quelle ruft `kern::dm::`, `std::sin` ist ein Fehler des Konverters mit dem richtigen Namen) heißt 807 Stellen
  umschreiben, und sie lässt die Firmware (16 Stellen, nicht änderbar) und jede fremde Bibliothek aus. Darum nicht.

Daraus folgt für die Stufen: (1) Die Quelle eines Programms ruft die Mathematik der Engine (`kern::dm`/`kern::math`) oder
der Konverter bildet `std::sin` auf genau die musl-Funktion ab. Und nativ wie in Wasm wird dieselbe musl gelinkt, nicht
die libm des Systems. (2) musl_math bekommt die fehlenden Funktionen (aus musl, gleich gebaut). (3) Der JIT nimmt für mod,
round, min und max dieselbe Rechnung wie Interpreter und Klasse (oder ruft deren C++-Funktion). Ein Engine-Test vergleicht
die Stufen an den Rändern: ±0, NaN, ±Inf, 0.5-Grenzen, 2^52 und große Quotienten. (4) Der Vergleichstest vergleicht auch NaN
und Inf bitgenau, statt solche Aufrufe auszulassen.
