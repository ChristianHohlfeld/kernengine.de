# Der Lehrer: eigene Netze für die Micro Duck

Kern trainiert Policies für die Micro Duck selbst. Alles läuft in C++ auf Kerns eigener Engine und
Box3D: Simulation, Lernverfahren, Export. Es gibt keine Python- oder PyTorch-Abhängigkeit. Gelernt
wird beim Nutzer: nativ auf allen Kernen (auch headless auf einem Server) und im Browser auf Desktop
und Handy – dort direkt in Kern Studio, im Arbeitsbereich „Lehrer“ (`docs/studio.md`,
`docs/keyframe-lehrer.md`). Was die Ente im Studio lernt, wird mit dem Level gespeichert.

Die Ente im Lehrer ist dieselbe wie im Studio: dieselbe GameWorld, dieselben Servos (Gerätemodell,
`docs/kalibrierung.md`), dieselben Sensoren, derselbe 50-Hz-Regler, dieselbe Physik (16 Sub-Steps, `docs/physics.md` 5a).
Ein Netz, das hier lernt, läuft deshalb unverändert im Studio. Es wird im Format von Pollens Netzen
exportiert (61 Beobachtungen, 14 Aktionen) und kann wie diese auf den Roboter.

## Stand

| Schritt | Stand |
|---|---|
| 1. Headless-Simulation: Ente ohne GPU, extern gesteuert, Episoden | fertig |
| 2. MLP mit Backprop und Adam | fertig |
| 3. PPO (wie rsl_rl: GAE, Clip, adaptive Lernrate, asymmetrischer Critic) | fertig |
| 4. ONNX-Export im Format von Pollens Netzen | fertig |
| 5. Variation (Domain Randomization) wie Pollens Rezepte, nativ auf allen Kernen | fertig |
| 6. Lernen im Browser (Web Worker, Desktop und Handy) als Arbeitsbereich von Kern Studio; Gelerntes gehört zum Level | fertig |
| 7. Der Sprung: Vorbild → Nachahmen → Üben; als Bewegung im Studio | fertig |
| 8. Determinismus: Bit für Bit auf jeder Plattform und mit jeder Zahl Worker | fertig |
| 9. Digitaler Zwilling: Gerätemodelle, Kalibrierung, Abgleich (`docs/kalibrierung.md`) | fertig (ohne echte Messdaten) |
| 10. Spielen: Ball kicken, Socke aufheben, wegtragen, ausspucken – ein gelerntes Netz (Abschnitt 8) | Ball fertig (auf velstand v7); Socke gelernt, jede dritte |
| 11. Laufen nach Pollens Rezept: Aufgabe `velocity`, Term für Term (Abschnitt 10) | Aufgabe fertig; Training von null steht aus |
| 12. Aufstehen nach Pollens Rezept: Aufgabe `standup`, Term für Term (Abschnitt 11) | Aufgabe und Prüfung fertig; Pollens Netz steht darin auf; eigenes Training steht aus |

## 1. Die Umgebung (`src/lehrer`)

- **`DuckEnv`:** eine Ente auf ebenem Boden in einer eigenen GameWorld.
  - Der Renderer bleibt headless (`Renderer::set_headless`): Meshes bleiben auf der CPU, GL wird nie
    angefasst.
  - `reset()`, dann im Takt `observation()` / `step(action)`.
  - Ein `step` ist ein Regeltakt: 20 ms Roboterzeit, 4 feste Schritte der Welt.
- **Externe Steuerung:** `set_walker_external` und `set_walker_action`. Der Regler nimmt die Aktion
  des Lehrers statt eines Netzes. Die Servos bekommen sie wie trainiert: Grundstellung + Aktion,
  Skalierung 1, kein Tiefpass, mit der Totzeit des Servoprofils.
- **Beobachtung:** `walker_observation` liefert zwischen zwei Takten genau, was der Regler beim
  nächsten Takt sieht (Test `micro_duck_observation_between_ticks_is_what_its_controller_sees`).
  Die Befehlsplätze 48–60 schreibt die Aufgabe (einheitliches Layout, wie Pollens Fertigkeiten).
- **Messwerte für Belohnung und Critic:** `walker_probe`, in Robotereinheiten (nicht in der
  4-fachen Weltgröße): Rumpf-Lage und -Geschwindigkeit, Sohlen am Boden, Fußhöhe, Eigenkontakt,
  Bodenkontakt anderer Teile.
- **Prüfung:** Pollens velstand-Netz hält die Ente über diesen Weg stehend; gleicher Seed, gleiche
  Episode, Bit für Bit (Test `lehrer_duck_env_runs_episodes_headless`).

### Variation: was jede Episode anders ist

Wie Pollens Training (`microduck_rl`: `microduck_velocity_env_cfg.py`, `microduck_constants.py`,
`tasks/backlash.py`), in `DuckEnv::reset` und `DuckEnv::observe`, abschaltbar mit
`Task::randomize`:

| Was | Kern | Pollens Training |
|---|---|---|
| Getriebespiel | ±1° an jedem Servo (das Modell selbst, `docs/physics.md` 5a; ohne Variation ist die Ente die des Studios, ohne Spiel); Regelkreis und Beobachtung lesen am Glied | Backlash-Modell, Encoder durch das Spiel |
| Totzeit des Busses | 3–6 Physikschritte zu 5 ms (15–30 ms; HD-1910: 0–6, unten „Die Verspätung der Befehle“), in jedem Physikschritt neu gezogen; nie weiter zurück als die seit dem Start gesendeten Kommandos | `delay_min_lag`, `delay_max_lag`: mjlabs Verzögerungspuffer zieht die Verzögerung in jedem Physikschritt neu (`delay_update_period` 0) |
| Batterie | je Ente fest: 6,5–8,2 V, Einbruch 0–0,2 V je N·m aller Servos, nie unter 6 V | `vin_range`, `vin_drop_gain_range`, `vin_min` (BAMs `vin_tensor`: einmal je Umgebung) |
| Getriebereibung | Faktor 0,9–1,1 auf BAMs Reibungsbudget, einer je Roboter | `FrictionDRBamActuator` |
| Rotorträgheit | ±10 % je Servo | `ARMATURE_RANDOMIZATION_RANGE` |
| Rumpfmasse und -trägheit | je Ente fest: 0,95–1,05, gleichverteilt im Logarithmus | `MASS_INERTIA_RANDOMIZATION_RANGE` (`pseudo_inertia`, `startup`) |
| Schwerpunkt Rumpf, Kopf | ±3 mm je Achse (Lehrpläne weiten das); beim Kopf jedes Teil für sich: Hals, Halsgelenk, Gierteil, Kopf – und das rechte Hüftgier-Teil, das Pollen dort versehentlich führt und behält | `COM_RANDOMIZATION_RANGE`, `HEAD_BODY_NAMES` |
| Sohlenreibung | je Ente fest: 0,7–1,3 | `foot_friction` (`startup`) |
| Stöße | ±0,3 m/s alle 3–6 s | `VELOCITY_PUSH_RANGE` |
| Encoder-Versatz | je Ente fest: ±0,015 rad je Gelenk, in der Beobachtung und im Ziel des Servos (mjlab `JointPositionAction`: Ziel minus Versatz; bis 26.12.2026 nur in der Beobachtung – die eingebauten Netze bestehen die Prüfung mit beidem) | `ENCODER_BIAS_RANGE` |
| Rauschen der Beobachtung | Gyro ±0,03, Schwerkraft ±0,01, Winkel ±0,001, Gelenkgeschwindigkeit ±0,25 | dieselben `Unoise` |
| Einbau der IMU | je Ente fest: bis 6° um eine zufällige Achse | `IMU_ORIENTATION_RANDOMIZATION_ANGLE` |
| Latenz der IMU | Gyro und Schwerkraft jede für sich 0 oder 1 Takt, mit dem Rauschen, mit dem gelesen wurde; die Episode beginnt ohne Verspätung, neu gezogen wird alle 64 Takte ab einer zufälligen Phase | `delay_min_lag` 0, `delay_max_lag` 1, `delay_update_period` 64 (mjlabs `DelayBuffer`) |
| Saubere Episoden | ein Anteil ohne jede Variation, wenn das Rezept ihn verlangt (`--sauber-anteil`, auf mag `cleanShare`; „Anlaufen aus dem Stand“, unten) | (Kern) |

„Je Ente fest“ heißt: einmal gezogen, für alle Episoden dieser Ente (Pollens Ereignisse mit `mode="startup"`;
`Task::one_robot`, bis 29.12.2026 zog Kern je Episode neu). Kerns eigene Aufgaben (Sprung, Bewegungen, Szenarien) lernen mit
wenigen Enten und haben weiter jede Episode eine neue. Der Kritiker sieht alles ohne Rauschen, Versatz und Verspätung, auch die
Gelenkgeschwindigkeiten von jetzt; der Akteur hat sie einen Takt alt.

Nicht variiert werden, wie bei Pollen, Servo-Steifigkeit und -Dämpfung (dort abgeschaltet).

Kein Motor gibt mehr als sein Haltemoment beim höchsten gezogenen Akku (mjlabs `forcerange` aus
`max(vin_range)`, `bam/mjlab.py`); der Akku sackt um das, was die Motoren verlangen.

**Die HD-1910-Ente** (`--profil hd1910`, auf mag `"servo": "hd1910"`): dasselbe Rezept mit dem Servo,
dem Getriebespiel, der Getriebereibung und der Bus-Verzögerung des HD-1910 und mit dem Gewicht der
gebauten Ente – die Tabelle dazu steht in docs/kalibrierung.md („Der zweite Servo“).

## 2. Netze, PPO, Nachahmung (`nn.cpp`, `ppo.cpp`)

- **`Mlp`:** ELU zwischen den Schichten, lineare Ausgabe, wie rsl_rls Actor und Critic. Gewichte
  eingangsweise, Initialisierung wie PyTorchs `nn.Linear`. Test: Gradient gegen finite Differenzen.
- **`Adam`** mit PyTorchs Standardwerten, Gradient vorher auf Norm 1 begrenzt.
- **`Normalizer`** wie rsl_rls EmpiricalNormalization; der Export schreibt ihn als Sub/Div ins ONNX.
- **PPO wie rsl_rl:** Gauß-Actor mit lernbarer Standardabweichung, asymmetrischer Critic, GAE
  (γ 0,99, λ 0,95), geclippter Surrogate und Wertverlust, Entropie, adaptive Lernrate über die KL.
  Wahrscheinlichkeiten, Mittelwerte und Werte des Kritikers gehören zu den Normalisierern, mit denen gesammelt wurde;
  erst danach lernen diese die neuen Beobachtungen (bis 26.12.2026 umgekehrt: Das Verhältnis neu zu alt begann dann
  immer bei 1, auch wenn sich das Netz durch den Normalisierer schon verändert hatte). rsl_rl merkt sie sich beim
  Handeln (`PPO.act`), Test `lehrer_ppo_compares_with_the_policy_that_acted`.
- **Versetzter Beginn (`Env::stagger`):** Ein Training beginnt jede Ente an einer zufälligen Stelle ihrer
  ersten Episode (gleichverteilt über die Länge; sie läuft entsprechend früher ab), wie rsl_rls
  `init_at_random_ep_len`, mit dem mjlabs `train.py` (1.3.0, Pollens `uv.lock`) jedes Rezept startet. Ohne
  das enden in einem Rezept ohne vorzeitiges Ende (Aufstehen) alle Episoden für immer im selben Tick, und
  jede Lernrunde sieht nur einen Ausschnitt der Episode. Die Episode wird mit ihrem Versatz gespeichert und
  nachgespielt; Prüfungen (`--eval`) versetzen nicht. Test:
  `lehrer_a_training_starts_its_robots_at_random_moments_of_their_episodes`.
- **Nachahmung (`Ppo::imitate`):** Verhaltensklonen des Actors (mittlerer quadratischer Fehler,
  Adam, Minibatches in fester Reihenfolge).
- **Kritiker zuerst (`set_actor_frozen`):** Nach der Nachahmung lernt in den ersten 30 Iterationen
  nur der Critic. Sonst steuern Vorteile eines Critics, der die Erträge noch nicht kennt, einen Actor,
  der schon gut handelt, und zerstören ihn.
- **Warmstart:** Der Actor beginnt als Pollens velstand-Netz (Gewichte und eingefrorener
  Normalisierer). Die Plätze des Sprung-Phasensignals bekommen Gewicht 0.

## 3. Der Sprung

> **Stand 3.12.2026:** Das Sprungnetz `kern/policies/jump.onnx` ist auf der Physik vor dem
> Referenzvergleich mit Pollens Simulator trainiert. In der richtigen Physik hebt die Ente damit ab
> (6,5 bis 11 mm, 60 ms Flug) und kippt bei der Landung um. Es wird deshalb nicht ausgeliefert
> (keine Sprungtaste, das Studio lädt es nicht) und neu trainiert. Was heute versucht ist: sieben
> Vorbild-Suchen (vom alten Vorbild und aus dem Stand) und acht Übungsläufe vom alten Netz aus,
> alle auf der CI (Zweig `versuch/training`); die Suchen finden nur ein Anziehen der Beine statt
> eines Sprungs, beim Üben verlernt das Netz den Sprung. In der Hocke berühren jetzt die Gehäuse der
> Oberschenkel den Boden (sie kollidieren wie in Pollens Trainingsmodell), was die Aufgabe als Sturz
> wertet; das ist der Punkt, an dem das Neutrainieren ansetzt. Der Rest dieses Abschnitts beschreibt
> den Weg, auf dem das alte Netz entstand.

Pollen hat kein Sprung-Netz; dies ist das erste eigene. Die Aufgabe: auf das Kommando aus dem Stand
mit dem ganzen Körper abheben, landen und wieder stehen.

### Das Phasensignal

Der Sprung ist ein Befehl in den Beobachtungs-Befehlsplätzen, wie Pollens Ground-Pick: cos und sin
der Phase t / 2 s in den Plätzen 55 und 56 (`kJumpPhaseSlot`), die Pollens Netze nie nutzen. Sonst
nichts:

- kein Regler, keine Rückkopplung, kein Skript, keine IK, keine Posen-Vorgabe zur Laufzeit,
- keine Kräfte, Impulse oder Physik-Eingriffe.

Die Bewegung erzeugt allein das Netz über die 14 Servoziele, wie bei jeder anderen Fertigkeit.

### Was als echter Sprung zählt (`JumpMeter`)

- **Flug:** alle Teile der Ente mindestens 60 ms ohne Bodenkontakt.
- **Abheben:** Der Rumpf steigt in der Luft mindestens 5 mm über die Höhe beim Abheben. Nur die
  Füße anziehen ist kein Sprung.
- **Aufrecht:** nie mehr als 30° Neigung.
- **Landen:** kein Sturz (über 60° oder ein anderes Teil als die Sohlen am Boden), am Ende auf beiden
  Sohlen stehend.

Die erste, lockerere Messung (Rumpf irgendwann 15 mm über Standhöhe, 60 ms ohne Bodenkontakt) ließ
eine „Sprung“-Variante durch, bei der die Ente sich aufrichtete und dann die Füße anzog, mit 45°
Kippen. Das war kein Sprung; seitdem gilt die strenge Messung.

### Warum PPO allein nicht reicht

Die ersten Läufe (PPO, auch mit Lehrplan für den Sturz-Malus, Phasensignal, Warmstart von velstand,
Referenzhöhe in der Belohnung, verschiedenen Netzgrößen und Lernraten) fanden den Absprung nicht:

- Der Absprung braucht alle Beinservos gleichzeitig am Anschlag. Die Servos sind weich (0,554 N·m/rad,
  Höchstmoment bei 1,7 rad Abweichung): Das Netz muss Ziele weit hinter den Gelenkgrenzen setzen.
  Zufälliges Erkunden um eine stehende Policy erzeugt das praktisch nie.
- Stehen ist sicher und bringt Belohnung; ein missglückter Versuch kostet den Sturz.
- Mit wenigen Dutzend Enten sind die Minibatches klein und der Gradient verrauscht; die KL-Grenze
  hält die Lernrate unten.

### Vorbild → Nachahmen → Üben (`vorbild.h`)

1. **Vorbild suchen** (`--vorbild-suchen`): CMA-ES sucht in derselben Physik einen Sprung, den die
   Ente kann. Gesucht werden die Servoziele des linken Beins (Hüfte, Knie, Knöchel; das rechte
   spiegelt) zu fünf Zeitpunkten (Hocke, Abdruck, Anziehen, Landen, Abfedern). Vor der Hocke und ab
   der Hälfte der Phase hält Pollens velstand die Balance.
   Bewertet wird Steigen in der Luft, Flugzeit, Neigung, Sturz und Stehen, auf dem sauberen und auf
   variierten Robotern, jede Generation auf anderen. Nichts ist von Hand gesetzt: Die Physik
   entscheidet, was geht. Das Ergebnis ist eingebaut (`builtin_jump_demo`).
2. **Nachahmen** (DAgger, 8 Runden à 96 Episoden): In Runde 0 führt das Vorbild, danach das Netz
   selbst; das Vorbild sagt in jedem Takt, was es getan hätte. Das Netz lernt aus allen Beispielen.
   Die Episoden einer Runde lassen sich auf Threads oder Web Worker verteilen (`dagger_episodes`),
   in Episodenfolge zusammengefügt ergibt das dieselbe Runde.
3. **Üben** (PPO): mit der Sprung-Belohnung, einer Nachahmungs-Belohnung (Nähe zur Aktion des
   Vorbilds), kleinem Aktionsrauschen (0,1), vorsichtiger Lernrate und der vollen Variation, bis der
   Sprung robust ist.

Zur Laufzeit gibt es nur das Netz. Das Vorbild existiert nur, während es lernt.

### Belohnung (Übungsphase)

| Term | Gewicht | Was |
|---|---|---|
| airborne | 20 × aufrecht | im Flugfenster in der Luft und steigend (Rumpf über Abhebehöhe oder Steiggeschwindigkeit > 0) |
| lift | 20 × aufrecht | Steiggeschwindigkeit des Rumpfs im Absprungfenster (0–1 m/s) |
| landed | 6 × aufrecht | nach dem Sprung wieder auf beiden Sohlen |
| extra_hop | −4 | ein zweiter Hüpfer |
| imitate | 10 | exp(−mittlerer quadratischer Abstand zur Aktion des Vorbilds / 0,3²) |
| upright / tilt | 2 / −30 | aufrecht (exp(−g_xy²/0,05)); Neigung g_xy² kostet |
| pose_legs / pose_neck | 1 / 1 | vor und nach dem Sprung in Grundstellung |
| drift | −2 | horizontale Geschwindigkeit |
| action_rate | −0,1 → −0,5 | Änderung der Aktion (Lehrplan ab Iteration 200) |
| body_ang_vel, self_collisions | −0,05, −1 | wie Pollens Rezepte |
| fall | −2 → −20 (einmalig) | Lehrplan über 300 Iterationen; Sturz oder Bodenkontakt eines anderen Teils beendet die Episode |

Ohne Vorbild folgt der Rumpf zusätzlich einer Referenzhöhe (nur in der Belohnung).

### Ergebnis

`kern/policies/play.onnx` (8.12.2026, auf velstand v7 und der Physik mit MuJoCos Reibungsmischung:
12 Runden Nachahmen mit je 32 Episoden zu 60 s, halb sauberer Roboter, halb volle Variation mit
Getriebespiel; ausgewählt ist Runde 4 von 12 nach Prüfung über 32 Episoden, unter den Runden 4, 5, 6
und 9, die alle die festen Tests mit Ball und Socke bestehen; rund 50 min auf 2 Kernen). Gemessen
über 32 Episoden je Zeile; Ball und Socke 0,12–1,2 m entfernt, oft beide dicht beieinander:

| | Ball weggekickt | Socke aufgehoben | aufgehoben, weggetragen, ausgespuckt | Griffe, die hielten | Stürze |
|---|---|---|---|---|---|
| Vorbild, sauberer Roboter | 10 von 11 (im Mittel nach 18 s) | 14 von 21 | 10 von 21 | 14 von 24 | 0 von 32 |
| Vorbild, volle Variation | 10 von 11 | 8 von 21 | 6 von 21 | 8 von 32 | 0 von 32 |
| Netz, sauberer Roboter | 11 von 11 (im Mittel nach 15 s) | 13 von 21 | 13 von 21 | 13 von 14 | 0 von 32 |
| Netz, volle Variation | 10 von 11 | 14 von 21 | 10 von 21 | 15 von 17 | 0 von 32 |

Neu gemessen am 8.12.2026 abends, nach zwei Änderungen der Physik am selben Tag: Der Kopf berührt den
Boden mit den Teilen aus Pollens Testszene (der Kieferrahmen kollidiert jetzt), und gegen leichte
bewegliche Dinge (Ball, Socke) gilt Box3Ds eigener Kontakt statt MuJoCos Gesetz. Das Netz ist
unverändert; es hält jetzt fast jeden Griff. Vorher, auf derselben Ente: sauber Ball 11, Socke
aufgehoben 10, weggetragen 6, Griffe 10 von 21; variiert Ball 9, Socke 9 und 7, Griffe 9 von 18.

(Das Netz auf velstand v8, vor dem 8.12.2026: Ball 9 und 4 von 11, Socke weggetragen 8 und 5 von 21.
Auf der Physik vor dem Referenzvergleich: Ball 9 und 7 von 11, Socke 1 und 0 von 21.)

**Was velstand v7 dem Spielen abverlangt** (`kern_lehrer --huelle-messen`, im Futter des Spiels): Aus
dem Stand geht v7 nur vorwärts und erst ab 0,25 m/s los; auf der Stelle dreht es nicht, seitwärts und
rückwärts tritt es aus dem Stand nicht. Im Gehen dreht es (etwa halb so schnell wie verlangt), tritt
seitwärts und geht bis 0,1 m/s weiter. Deshalb:

- **Das Vorbild** dreht nie auf der Stelle, sondern in Bögen von etwa einem Viertelmeter, zielt von
  weitem neben das Objekt (wo der Punkt es hinlegt), macht die Seite im Gehen mit Seitschritten gut
  und bremst auf einer Rampe ab, die genau am Ausrollweg unter die Totzone fällt (ein Sprung von
  „langsam“ auf „halt“ wird beim Nachahmen zu einer Rampe, die nie ganz 0 erreicht). Am Punkt hält
  es nur an; steht es nicht richtig, geht es erst nach dem Stehen im Bogen herum und kommt neu
  (stehend gilt eine halbe Toleranz mehr noch als richtig). Beides nebeneinander im Gehen verwischte
  das Netz zu „durch den Ball laufen“.
- **Die Spielschicht** (`src/game/walker_play.cpp`): vorwärts eine Totzone von 0,35 (0,105 m/s), unter
  dem langsamsten Gang des Vorbilds (0,15 m/s); und autods Anstoß: Soll sie vorwärts gehen und stehen
  nach 0,3 s noch beide Sohlen, gibt die Schicht volles Tempo, bis sie losgeht.
- **Üben mit Belohnung** (`--spielen-ueben`) half nicht: nach 80 Iterationen Ball 6 → 2 von 6, Socke
  5 → 0 von 10; abgebrochen.

- **Ball:** gelernt. Das Netz geht zum näheren Objekt, stellt den linken Fuß hinter den Ball und
  startet Pollens Kick. Passt es nicht, geht es im Bogen herum und kommt neu.
- **Socke:** Das Netz geht hin, stellt sich hin, startet das Aufheben und beißt. Wo der Schnabel
  die Socke trifft, hält der Biss (13 von 14 Griffen auf dem sauberen Roboter), und was gehoben
  ist, wird meist auch weggetragen und ausgespuckt. Der Engpass ist das Hinstellen: Der Biss hält nur in einem Fenster von
  2 cm Länge vor dem Rumpf (`kern_lehrer --biss-fenster`, `docs/walker.md` Abschnitt 12; seit der
  Kieferrahmen kollidiert, 5,3 bis 7,3 cm vor dem Rumpf).
- **Variation:** Kein Sturz in 64 Episoden. Auf dem variierten Roboter kickt das Netz den Ball in 10
  von 11 (das Vorbild ebenso) und trägt die Socke öfter weg als das Vorbild (10 gegen 6 von 21).
- Tests: `micro_duck_plays_with_a_ball_on_its_own` (Ball 30 cm vor der Ente: gekickt, rollt weg) und
  `micro_duck_goes_for_a_sock_and_bites` (geht zur Socke, steht, hebt auf, beißt) – Studio-Physik,
  Bild für Bild, nur das Netz entscheidet.

Befehle:

```
kern_lehrer --spielen [--nachahmen 12] [--episoden 32] [--out play.onnx]
kern_lehrer --spielen-pruefen vorbild|play.onnx [--episodes 32]
kern_lehrer --spielen-spur --seed 3 [--randomized] [--netz play.onnx]
kern_lehrer --spielen-ueben play.onnx [--iterations 300]   # danach üben, nur mit Belohnung
kern_lehrer --demo-spur [--netz play.onnx] [--seed SEKUNDEN]   # das Beispiel-Level wie im Studio
kern_lehrer --biss-fenster      # wo der Schnabel eine Socke greift
kern_lehrer --halt-messen       # wie weit die Ente nach „Stopp“ noch geht
```

## 9. Die Läufe bis hierher

- **PPO allein** (Läufe 1–9): erst Ausnutzen der Belohnung (auf dem Schwanz sitzen, Hechtsprung,
  sich abstützen; jeweils durch strengere Regeln beseitigt), dann stabiles Stehen ohne Sprung; mit
  großem Rauschen und ohne Warmstart lernte die Ente zu stehen, nicht zu springen.
- **Erstes Vorbild:** Die Ente richtete sich auf und zog die Füße an (45° Kippen) – bestand die
  lockere Messung, ist aber kein Sprung. Daraus entstand die strenge Messung.
- **Vorbild mit strenger Bewertung, Nachahmen, Üben** (Lauf 15): das Netz in `kern/policies/`.

## 10. Laufen nach Pollens Rezept (`velocity`, `velocity.cpp`)

Die Aufgabe `velocity` ist Pollens Laufrezept: `make_microduck_velocity_env_cfg` aus
`microduck_rl` (`microduck_velocity_env_cfg.py`, `mdp.py`) auf mjlabs Geschwindigkeitsaufgabe
(mjlab 1.3.0: `tasks/velocity/velocity_env_cfg.py`, `mdp/rewards.py`, `mdp/velocity_command.py`),
ebener Boden. Jeder Term mit mjlabs Formel und Pollens Gewicht und Parametern; Belohnung je Takt
`Gewicht × Term × 0,02 s`.

| Term | Gewicht | Formel (Kern-Größe) |
|---|---|---|
| `track_linear_velocity` | 2 | exp(−(Fehler vx² + vy² + vz²)/0,1), Rumpfursprung im Rumpfrahmen (`walker_motion`) |
| `track_angular_velocity` | 2 | exp(−(Fehler wz² + wx² + wy²)/0,5) |
| `upright` | 2 | exp(−(gx² + gy²)/0,05) |
| `pose` | 1 | exp(−mittel(Fehler²/std²)) über die 10 Beingelenke; std stehend 0,1/0,05/0,15/0,15/0,1, gehend 0,3/0,05/0,4/0,4/0,25 (Hüfte gieren/rollen/nicken, Knie, Knöchel); stehend unter Befehl 0,01 |
| `body_ang_vel` | −0,05 | Drehung des Rumpfs um die Welt-x- und -y-Achse, quadriert |
| `angular_momentum` | −0,02 | Drehimpuls des ganzen Roboters um seinen Schwerpunkt, quadriert (`subtreeangmom`) |
| `dof_pos_limits` | −1 | wie weit jedes Gelenk über seine weichen Grenzen hinaus ist (Bereich × 0,9 um die Mitte) |
| `action_rate_l2` | −0,1 → −1,0 | Σ(Aktion − vorige)²; Lehrplan: −0,2/−0,4/−0,6/−0,8/−1,0 ab Iteration 500/750/1000/1250/1500 |
| `air_time` | 3 | je Fuß 1, solange seine Luftzeit in (0,125; 0,300) s liegt; nur mit Befehl > 0,01 |
| `foot_clearance` | −2 | Σ \|Höhe − 0,02 m\| × Fußgeschwindigkeit über Grund; nur mit Befehl |
| `foot_swing_height` | −0,25 | bei der Landung (Kontakt im letzten Takt neu) (Gipfel/0,02 − 1)²; nur mit Befehl |
| `foot_slip` | −0,1 | Σ Fußgeschwindigkeit² über Grund bei Kontakt; nur mit Befehl |
| `self_collisions` | −1 | Paare eigener Teile, die sich berühren |
| `head_pose_tracking` | 2 | mittel über Hals und Kopf von exp(−(Fehler/0,5)²) gegen den Kopfbefehl |
| `head_pose_bias` | 0 → 3 | −mittel \|EMA(Fehler)\|, τ 1 s; Lehrplan 1/2/3 ab Iteration 600/1000/1500 |

Ende: gekippt über 70° (`fell_over`), sonst nach 20 s. `body_pose_tracking` wiegt bei Pollen 0 und
fehlt deshalb.

**Befehle** (Plätze 48–60, wie Pollens Laufzeit sie liest: Twist 3, Kopf 4, Körper 6):

- Twist: vx ±0,4, vy ±0,3, wz ±1,0 m/s bzw. rad/s, neu alle 3–8 s. Stehende Umgebungen (Befehl 0):
  2 % → 5/10/15/20/25 % ab Iteration 500/750/1000/1500/2000. 20 % nur vorwärts (vx ≥ 0,3, sonst 0;
  `rel_forward_envs` der Grundaufgabe, das Microduck-Rezept behält es). 15 % drehen auf der Stelle
  (wz ±0,4–1,0, sonst 0).
- Kopf (Hals nicken, Kopf nicken, gieren, rollen): gleichverteilt, neu alle 2–5 s; Bereiche
  ±0,05/0,05/0,07/0,015 rad, ab Iteration 500/1000/1500/2000 weiter bis ±1,10/1,10/1,40/0,31.
- Körper: ±5 mm, ±0,05 rad, neu alle 2–5 s (bei Pollen nur, damit die Eingänge leben).

**Messung wie mjlab:** Kontakt und Luftzeit werden in jedem Physikschritt (5 ms) gezählt
(`Task::physics_step`), nicht nur im Takt. Die Belohnung liest den Zustand, den die Aktion
hinterlassen hat; der Stoß kommt danach (mjlabs Reihenfolge). Die Lehrpläne zählen Umgebungsschritte
wie mjlab (Iteration × 24); Kern stellt sie zu Beginn jeder Iteration, mjlab bei jedem Reset – die
Bereichs-Lehrpläne (`>=`) springen dadurch einen Schritt später.

**Der Roboter** ist der von `robot_walk.xml`: ohne Getriebespiel (`Task::gear_play`), und den Boden
berühren nur die beiden Sohlen (`Task::soles_only`). Von den eigenen Teilen lässt Pollens Lauftraining
den Akkuhalter am Rumpf und die beiden Unterschenkel aneinander stoßen (Reibung 1), dazu die Sohlen
aneinander; mjlabs `FULL_COLLISION` ändert an dem Modell nur die Priorität der Sohlen
(`tools/referenz/kollisionen.py` rechnet es mit Pollens und mjlabs eigenem Code nach, die CI hält Kerns
Ente dagegen). Kerns Ente hat diese Paare genauso und dazu ihre übrigen Druckteile und Gehäuse
gegeneinander (`docs/walker.md`, „Selbstkollision“). Bis 6.12.2026 berührten in Kern auch Gehäuse
(reibungsfrei) und Schalen den Boden: Ein Netz lernte,
auf der Seite bei etwa 65° zu liegen und zu rutschen – in Pollens Simulator sinkt eine liegende Ente
weiter, kippt über 70° und die Episode endet. Start mit dem
Rumpfursprung auf 0,12–0,13 m, Gierwinkel beliebig, Sohlenreibung 0,7–1,3. Stöße ±0,3 m/s alle
3–6 s von Anfang an (`Recipe::push_ramp` aus), Schwerpunkt Rumpf ±3 → 5/10/15 mm ab Iteration
500/1000/1500, Kopf ±3 → 5/10 mm ab 500/1000; sonst die Variation aus Abschnitt 1.

**Lernen:** von null, Actor und Critic 512/256/128, PPO wie `MicroduckRlCfg` (init_std 1, 24
Schritte je Umgebung, Lernrate 1e-3 adaptiv, KL 0,01, Entropie 0,01). Der Critic sieht zusätzlich,
was mjlabs Critic sieht: Rumpfgeschwindigkeit, Fußhöhen, Luftzeiten, Kontakte und Kontaktkräfte
(sign · log1p|F|). Pollen lernt mit 4096 Enten je Iteration, bis zu 50 000 Iterationen
(`MicroduckRlCfg`, `hf_jobs.py`). Das ist Teil des Rezepts: Der Lehrplan zählt Iterationen, nicht
Erfahrung. Mit 256 Enten (CI, 6.12.2026) blieb das Netz nach 2100 und 3100 Iterationen beim Stehen –
in Kern und in Pollens Simulator gleich (aufrecht 39,8 von 40, Luftzeit 0, Spurhalten vor 0,2 26,8 von
40), auf jeden Befehl nur mit leicht anderer Haltung; jeder Zwischenstand ebenso. Trainiert wird
deshalb auf mag mit 4096 Enten (73 je Worker, 4088 in allen): mags Dauerauftrag
`kern/tools/mag-auftrag.json` (`docs/lehrer-mag.md`). Jede Ente hat eine eigene Box3D-Welt; `lehrer.sh` baut den Trainer für bis zu 8192
(`B3_MAX_WORLDS`, sonst 128), mehr Enten lehnt er ab (`kern/tests/lehrer_viele_enten_test.sh`).
Bis 5.12.2026 bekam jede Ente über der 128. keine Welt: ihre Episoden endeten im ersten Takt.

**Gegenprobe:** Pollens velstand-Netz in dieser Aufgabe (`kern_lehrer --trace velstand.onnx --task
velocity [--randomized]`, je 20 s): sauberer Roboter Ertrag 154–160 (Spurhalten linear 19–22 von 40,
Drehung 21–25 von 40, aufrecht 36–38 von 40, Kopf 38–39 von 40, Luftzeit 22–27), volle Variation 142
und 144, einmal nach 12 s gestürzt. Nur mit Sohlen (6.12.2026): sauber 160, volle Variation 142, beide
20 s ohne Sturz. Das Netz folgt also auch den Kopfbefehlen dieses Layouts.

**Läuft es? Die Prüfung eines Laufnetzes** (`evaluate_walking`, `evaluate.cpp`): Die Rückgabe allein
trennt Laufen nicht von Stehen – eine Ente, die nur steht, bekommt Aufrecht, Kopf und bei Befehl 0 das
Spurhalten voll. Bei jedem gesicherten Netz (alle 25 Iterationen, auf mag wie im Browser) hält deshalb
die saubere Ente, gestartet wie in Pollens `infer_policy.py`, je 10 s drei Befehle: stehen (0), vorwärts
0,3 m/s, auf der Stelle drehen 0,8 rad/s. Gemessen ab der 2. Sekunde aus dem Weg des Rumpfs: Geschwindigkeit
entlang der Startrichtung, Gierrate, Aufsetzer der Sohlen je Sekunde, Sturz. Der Lehrer zeigt Vorwärts,
Drehen, Schritte je Sekunde beim Laufen und Stürze als Kennzahlen.

| Netz (7.12.2026) | vorwärts (0,3 m/s verlangt) | drehen (0,8 rad/s verlangt) | Stehen | Stürze |
|---|---|---|---|---|
| Pollens velstand (v7, das Netz des Roboters) | 0,123 m/s, 4,1 Aufsetzer/s | 0,001 rad/s (dreht nicht) | still, 0 Aufsetzer | 0 |
| (zuvor v8, zurückgenommen) | 0,121 m/s, 4,0 Aufsetzer/s | 0,791 rad/s, 3,9 Aufsetzer/s | still, 0 Aufsetzer | 0 |
| Pollens alpha_walking | 0,147 m/s, 4,0 Aufsetzer/s | 0,001 rad/s (dreht nicht) | still | 0 |
| Pollens alpha_stand (steht nur) | 0,000 m/s, 0 Aufsetzer | 0,001 rad/s | still | 0 |

v7 dreht auf der Stelle aus dem Stand nicht, wenn es so gefüttert wird wie im Training (Gelenk-
geschwindigkeiten einen Takt alt): Pollens eigener Lauf unter diesem Futter dreht auf 1,0 rad/s
0,0126 rad/s (Pollen-Referenz, `drehen_1.0_studio`). Im Gehen dreht es (`kern_lehrer --huelle-messen`).
Test `lehrer_checks_whether_a_walking_network_walks`.

**Laufen lernt hier kein Aufstehen.** Jede Episode beginnt stehend und endet bei 70° Neigung; liegend
kommt die Ente im Training nicht vor. Pollens velstand, das auf dem Roboter läuft, kommt aus einem
anderen Rezept (`microduck_velstand_env_cfg.py`, Aufgabe `Mjlab-VelStand-*-MicroDuck`: Warmstart vom
Laufnetz, Starts liegend und in der Hocke, Umstoß-Stöße, Kosten für Aufschläge, alle Kollisionskörper,
Getriebespiel). Das steht noch aus. Ein hier trainiertes Laufnetz auf der echten Ente steht nach einem
Sturz nicht auf: Der Daemon legt es dreimal in die Stehpose und parkt dann (`docs/walker.md`, „Sturz“).
Das Aufstehen selbst ist ein eigenes Netz aus einem eigenen Rezept: Abschnitt 11, Aufgabe `standup`.

```
kern_lehrer --task velocity --iterations 3000 --envs 256 --out velocity.onnx
kern_lehrer --trace velocity.onnx --task velocity [--randomized]
kern_lehrer --eval velocity.onnx --task velocity     # läuft es? (stehen, vorwärts, drehen; dann gestreut)
```

`--eval` eines Laufnetzes prüft zweierlei:

- Auf der sauberen Ente hält es jeden Befehl 20 s: Stehen, vorwärts 0,3 m/s, drehen 0,8 rad/s. Gemessen ab
  der zweiten Sekunde werden Geschwindigkeit, Drehrate, Schritte pro Sekunde, ob es fällt und die Ticks, in
  denen sich zwei eigene Teile oder Sohlen berühren (`WalkerProbe::part_contact`, die Selbstkollision).
- Gestreut wie am Ende des Trainings (Bauteile, Servos, Sensoren, Start, Stöße, alle Kurrikula am Ende) mit
  den eigenen Befehlen des Rezepts: 32 Episoden zu je 20 s (`--episodes` mehr). Ausgegeben werden Stürze,
  wie lange es stand, Selbstkontakt-Ticks und wie gut es den Befehlen folgt: mittlerer Fehler der
  Geschwindigkeit (in seiner Blickrichtung) und der Drehrate, jeweils neben dem mittleren Befehl.

### Die Verspätung der Befehle: 0–30 ms für den HD-1910

*[gemessen 29.12.2026, nur Simulation]* Der Lauf `9369f92d` trainierte `hd1910-chris` mit Pollens 15–30 ms. Die Prüfung läuft auf
der Ente ohne Streuung, mit 6 ms (dem Fit des Servos, ein Physikschritt): auf keiner, die das Training gezogen hat. Vorwärts bei
0,3 m/s verlangt, und die ungewollte Drehung, je Netz mit fester 5-ms-Verspätung, mit 15–30 und mit 0–30 ms (je Physikschritt neu
gezogen, Mittel aus sechs Folgen):

| Netz | 5 ms (Prüfung) | 15–30 ms | 0–30 ms |
|---|---|---|---|
| Runde 1500 | 0,179 m/s, +0,035 rad/s | 0,113, +0,089 | 0,150, +0,061 |
| Runde 2000 | 0,199, −0,031 | 0,205, +0,031 | 0,205, +0,036 |
| Runde 2500 | 0,023, −0,128 | 0,220, −0,023 | 0,150, −0,071 |
| Runde 3000 | −0,078, −0,197 | 0,131, −0,080 | 0,000, −0,137 |
| `velocity_hd1910` (mit 0–30 ms trainiert) | 0,204, 0,000 | 0,193, −0,020 | 0,200, −0,008 |

Die Verspätung verstärkt den Drall, sie ist nicht seine ganze Ursache: Runde 3000 besteht auch mit 15–30 ms nicht, Runde 1500 zieht
damit stärker. Der Drall sitzt im Netz: Gespiegelt dreht es gleich stark zur anderen Seite, und in der Umgebung des Trainings
bekommen Netz und Spiegelbild dieselbe Belohnung (je 270 Episoden). Die echte Ente: rund 6 ms des Servos, dazu gerechnet (nicht
gemessen) 4–5 ms für Lesen und Senden am Bus – eher unter Pollens 15. Seither zieht das Training 0–6 Schritte, wie xgoduck_rl für
diesen Servo; `kern/tools/pollen_pruefen.py` lässt kein Profil mehr starten, dessen Ente ohne Streuung außerhalb liegt. Ob der
Drall damit ausbleibt, zeigt erst der Lauf.

### Anlaufen aus dem Stand

Die saubere Ente der Prüfung ist dieselbe wie im Studio und die virtuelle Ente des Daemons: Sie steht still, ohne
Streuung, ohne Stoß. Im Training kam sie bis 28.12.2026 nie vor – jede Episode war gestreut. Der Lauf `3b8c5827`
(`hd1910-chris`, ab `velocity_hd1910`, Lehrpläne ab 2000) zeigt, was daraus werden kann. Gemessen wurde mit mags
sauberen Berichten und mit Sonden auf den Netzen der Runden 500, 1000 und 1500:

- **Drehen aus dem Stand verlor das Netz bei Runde 125 und bekam es nicht wieder.** Das gilt auf der sauberen Ente
  bei jedem Kopf von 295 bis 425 g und ±15 mm, mit und ohne Median und mit einem Stoß von 0,02 m/s. Nach 2 s Laufen
  dreht Runde 1500 dagegen mit 0,66 rad/s, und auf den gestreuten Enten des Trainings dreht sie in 18 bis 22 von
  32 Episoden. An der Belohnung liegt es nicht: Bei Befehl Drehen bringt Drehen 8,8 je Sekunde, Stehen 7,4.
- **Vorwärts aus dem Stand flackerte:** In den Berichten war es abwechselnd da und weg, in den Prüfungen 500, 1000
  und 1500 jeweils weg. Ein Anstoß genügt dafür: Rauschen der Gelenkgeschwindigkeit wie im Training (±0,25), ein
  Stoß von 0,02 m/s oder der Median des Kreisels. Je mit 15 oder 16 von 16 sauberen Würfen lief Runde 1500 dann 0,17
  bis 0,20 m/s. `velocity_hd1910` läuft und dreht in jedem dieser Fälle.

Das Netz setzt sich also nur in Gang, wenn die Ente gestreut ist; den stillen, sauberen Zustand hat das Training
nie gezeigt. Dazu kommen die übersprungenen Lehrpläne (`curriculumFrom` 2000): Kopf- und Ruckstrafe wirken ab der
ersten Runde voll. Pollen beschreibt in `microduck_velocity_env_cfg.py` (b02fdea), wie ein zu strenger Kopfterm ein Netz
bis Runde 300 ganz zum Stehen brachte („Standing still scored higher, so it stood still“). Darum kommen diese Terme
dort erst mit den Lehrplänen. Seit dem 28.12.2026:

1. Der Median des Kreisels gehört zur Ente (`ServoProfile::sensor_filter`, `game::median_of_three`), so wie
   `kern_robotd` dem Netz den Kreisel gibt. Die Schwerkraft gibt er ungefiltert: Er reicht dem Regler die Lage
   (`ImuData::quat`), und der Regler rechnet die Schwerkraft daraus. Der Median wirkt im Training, auf der sauberen
   Ente der Prüfung und im Studio (`WalkerBrain::imu_median`). Bis dahin glättete nur das Training, und nur gestreut.
   Die Prüfung behält Ablauf und Grenzen. Ihre Ente bekommt die Sensorkette der echten, nur bei einem Profil mit
   `sensorFilter` (`hd1910-chris`).
2. Ein Anteil der Trainings-Episoden läuft auf der sauberen Ente (`Recipe::clean_share`, `kern_lehrer
   --sauber-anteil`, auf mag `cleanShare`). `DuckEnv::reset` zieht ihn je Episode.

Der Median allein macht Runde 1500 nicht gangbar, drehen tut sie damit nicht. Was trägt, zeigen die Vergleichsläufe
des Dauerauftrags (`mag-auftrag.json`):
- A: Lehrpläne von vorn, ein Fünftel sauber.
- C: Lehrpläne von vorn, ohne saubere Episoden.
- B: Lehrpläne ab 2000, ein Fünftel sauber.
- D: Pollens Weg von null.

## 11. Aufstehen nach Pollens Rezept (`standup`, `standup.cpp`)

Das Netz, das Pollens Laufzeit `alpha_stand` nennt: aus dem Liegen (Bauch, Rücken, Seite), aus dem Sitzen
und aus dem Stand in die Stehpose, sanft, und danach hält es den Rumpf, wie der Körperbefehl es verlangt.
Die Aufgabe ist `make_microduck_standup_env_cfg` (microduck_rl b02fdea, `Mjlab-StandUp-Flat-MicroDuck`,
mjlab 1.3.0), Term für Term: Formel, Gewicht und Parameter jeder Belohnung, die Starts, die Befehle, die
Lehrpläne. Quelle und Zuordnung stehen im Kopf von `kern/src/lehrer/standup.cpp`.

| | |
|---|---|
| Episode | 6 s, **kein vorzeitiges Ende** (das Rezept streicht `fell_over`) |
| Starts (`set_random_ground_state`) | auf dem Bauch (Rumpf 5–9 cm hoch, +90° geneigt), auf dem Rücken (−90°, bis 90° zur Seite gerollt), sitzend (Sitz-Keyframe, je Gelenk ±0,12 rad Streuung, bis 10° gekippt), stehend (11–12 cm) |
| Mischung der Starts | erst stehend/sitzend 40/40 % und Bauch 20 %; Rücken ab Runde 600; ab 2500: Bauch 30, Rücken 35, sitzend 20, stehend 15 % |
| Aufgaben-Belohnungen | Beinpose (Gauß und L1), Rumpfhöhe 0,115 m (weit, scharf, L1), Aufwärtsgeschwindigkeit, aufrecht (linear und scharf), `standing_composite` (Höhe × aufrecht × Pose) |
| Sanftheit | `gentle_rise` (Vertikalbeschleunigung), `action_rate_l2` (−0,1 → −1,0 bis Runde 1500), ab Runde 3000: `arrival_damping`, `joint_torque_rate_l2`, `head_pose_bias` |
| Befehle | Kopf wie beim Laufen; Körper (z, Rollen, Nicken) ab Runde 2500 bis ±15° und −4/+3 cm, 30 % der Befehle sind null; Twist winzig (20 % der Envs bekommen mjlabs „vorwärts 0,3 m/s“ – keine Belohnung liest ihn) |
| Stöße | keine → ±0,08 m/s ab Runde 500 → ±0,3 m/s ab 1000 |
| Lerner | wie `velocity`: von null, 512/256/128, PPO-Voreinstellungen; Pollen trainiert 15 000 Runden |

**Der Roboter** ist der des Rezepts (`game::DuckCollisions::standup`): `robot_groundcontact.xml`, wie
mjlabs `FULL_COLLISION` es baut – die Sohlen und acht Druckteile berühren den Boden und einander, die
Servogehäuse sind nur sichtbar. `tools/referenz/kollisionen.py --standup` prüft das in der CI Teil für Teil
(`docs/walker.md`). Bis 15.12.2026 trainierte Kern hier auf seiner eigenen Ente (`scene`: zusätzlich
Gehäuse und Polster am Boden, Rumpf und Kopf ohne Kontakt zu den Beinen) – gemessen 11 Teile am Boden und
91 Paare anders als Pollens Modell. Das erste Training auf HD-1910 blieb darauf bei 9 von 64 gestreuten
Episoden stehen (Runde 2000 bis 4500); es wurde abgebrochen und beginnt auf Pollens Roboter von vorn.
Die Prüfung (`--eval --task standup`) misst auf demselben Roboter, wie Pollen in `scene.xml` prüft.
Kein Getriebespiel (`Flat`, nicht `Flat-Backlash`): für den HD-1910 ist keines gemessen.

**Der Start in einer Pose** ist neu in der Engine: `game::pose_micro_duck` legt die Ente vor dem Weltstart in
Gelenkwinkeln aus (Vorwärtskinematik über `kDuckLinks`; jedes Gelenk liest seinen Winkel, jeder Servo hält
ihn) – das, was ein Simulator beim Reset mit `qpos` tut. `Task::Start::posed` trägt Rumpflage und Gelenke.

**Prüfung** (`kern_lehrer --eval netz.onnx --task standup [--profil hd1910] [--masse kg]`): die saubere
Ente aus jedem der fünf Starts (Bauch, Rücken, sitzend, stehend, Seite), eine Episode, alle Befehle null;
dann die variierte Ente aus der Mischung des Rezepts. **Oben** ist sie, wenn der Rumpf ab einem Zeitpunkt
bis zum Episodenende mindestens 0,10 m hoch und höchstens 15° geneigt ist, mindestens die letzte Sekunde.
Die Schwellen sind hier gesetzt (das Rezept hat keine Bestehensgrenze). Urteil `PASS`: aus allen fünf
Starts oben und in neun von zehn variierten Episoden.

Gemessen am 13.12.2026 mit **Pollens eigenem `alpha_stand.onnx`** (in MuJoCo auf dem XL330 trainiert):

| Ente | sauber | variiert (128 Episoden) | Zeit bis oben (Bauch / Rücken / sitzend / Seite) |
|---|---|---|---|
| XL330 | 5 von 5 | 128 von 128 | 0,4 / 0,7 / 0,2 / 0,6 s |
| HD-1910 (`hd1910`, 0,82 kg) | 5 von 5 | 126 von 128 | 0,4 / 0,7 / 0,2 / 0,6 s |
| HD-1910, zweiter Fit (`hd1910-b`, 0,82 kg) | 4 von 5 (Rücken nicht) | 128 von 128 | 0,4 / – / 0,2 / 0,6 s |

Das sagt zweierlei. Der Nachbau trägt: Pollens Netz tut in Kerns Starts, wofür es trainiert ist. Und es
steht in der Simulation auch mit den HD-1910 auf – ein Aufsteh-Netz für die eigene Ente gibt es damit
schon vor einem eigenen Training (an echter Hardware ungeprüft; der Aufstieg ist schnell: der Rumpf dreht
mit bis zu 10 rad/s). Ein eigenes Training für den HD-1910 läuft mit
`kern_lehrer --task standup --profil hd1910 --masse 0.82`; auf mag nimmt der Dienst die Aufgabe an.
Tests: `walker_is_laid_out_in_a_pose_before_the_world_starts`,
`lehrer_standup_starts_as_pollens_recipe_does`, `lehrer_checks_whether_a_standup_network_gets_up`.

**Die Belohnungen sind gegen Pollens Simulator geprüft** (`tools/referenz/aufstehen_soll.py`, in jedem
Lauf des Workflows `Pollen-Referenz`; Zahlen und Grenzen in `docs/referenzvergleich.md`, „Die Belohnungen
des Aufstehrezepts“). Gemessen am 13.12.2026 mit `alpha_stand.onnx`:

- **Formeln, Gewichte, Tore, gestufte Gewichte:** Das Skript liest das Rezept aus Pollens Datei und rechnet
  Pollens Formeln auf den Zuständen nach, die Kerns Aufgabe selbst liest (`kern_lehrer --trace … --start S
  [--befehle] --runde N --zustand F`). Alle 20 Terme stimmen Tick für Tick auf Rundung, in 18 Läufen: aus
  allen fünf Starts ab Runde 4000, schlicht und mit den Befehlen des Rezepts, und in jeder Runde, in der
  ein Gewicht wechselt. Von den 62 Zahlen des Rezepts, an denen eine Belohnung hängt, merkt die Prüfung
  bei 61 eine Änderung um 5 %; nicht bei `max_height` von `com_upward_velocity` (der Rumpf kommt beim
  Aufsteigen nie über 0,125 m). **Kein Fehler in `standup.cpp` gefunden; an der Aufgabe ist nichts
  geändert** (die Kennung des Trainers ist dieselbe).
- **Beide Simulatoren, letzte Lehrplanstufe:** Aus demselben Start unter denselben Befehlen liegt die
  Summe jedes Terms über die Episode innerhalb von 15 % oder 0,5 (größte Abweichung: 0,32 der Grenze).
  Summe aller Terme, Pollens Simulator mit dem Roboter des Rezepts gegen Kern: Bauch 64,50 / 64,58, Rücken
  61,01 / 59,98, sitzend 65,67 / 65,58, stehend 67,53 / 67,57, Seite 63,30 / 61,26.
- **Nicht gedeckt:** frühere Lehrplanstufen als Läufe in Pollens Simulator (dort sind nur die Gewichte
  geprüft), die variierte Ente und gezogene Starts, die Lehrpläne der Starts, Stöße, Schwerpunkte und
  Befehlsbereiche (gegen Pollens Datei gelesen: gleich), die Verteilung der Befehle, die Beobachtungen
  des Kritikers, MuJoCo Warp. In der ersten Sekunde aus Rücken- und Seitenlage gehen die Bahnen über die
  Grenze auseinander (Kern zwischen Pollens beiden Robotermodellen); dort trägt die Prüfung der Formeln.

**Wie lange Pollen trainiert:** `max_iterations` 15 000 im Rezept, `save_interval` 250; das ausgelieferte
`alpha_stand` ist nach Pollens `docs/velstand_policy.md` Checkpoint 9750 des Laufs `69u48n8l`. Der letzte Lehrplan
endet in Runde 4000.

### Aufstehen: von null und vom Vorbild

**Von null findet das Rezept in Kern den Weg aus dem Liegen nicht.** Der Lauf `d19e217c` (HD-1910, 0,82 kg,
Pollens Roboter des Rezepts, 4088 Enten) kam ab Runde 1500 nie über 8 von 64 gestreuten Episoden hinaus –
die 8, die schon stehend beginnen – und wurde bei Runde 4674 beendet. Gemessen, was das Netz tut und wie
es dahin kam (16.12.2026):

- **Was es tut** (`kern_lehrer --trace` des Netzes von Runde 4500, Bauchlage, `--gelenke`): Nach 0,3 s steht
  es auf beiden Füßen und **stützt sich auf den Kopf** – `neck_pitch` −1,93 rad, an seiner Grenze
  (`dof_pos_limits` zahlt), die Beine nahe der Stehpose, der Rumpf 34° vorgeneigt. So bleibt es bis zum
  Ende der Episode, aus Bauch-, Sitz- und Seitenlage gleich (Rumpf 0,114 m, 33–34°). Aus der Rückenlage
  dreht es sich nicht um (Rumpf 63° geneigt, liegend). Auf dem XL330 hält es dieselbe Stütze (0,84 statt
  0,83 aufrecht): Es liegt nicht am Servo.
- **Der Weg existiert in Kerns Simulation:** Pollens `alpha_stand` stützt sich aus der Bauchlage ebenfalls
  auf den Kopf (`neck_pitch` bis −1,59 rad, `head_pitch` bis +1,15), verlagert dann das Gewicht nach hinten,
  hebt den Kopf und steht nach 0,4 s aufrecht. Die Summe der Belohnung über die Episode: 63,0 gegen 46,6
  des gelernten Netzes – die Stütze ist ein lokales Optimum, nicht das, was die Belohnung will.
- **Wie es dahin kam:** Die Streuung der Aktionen (`meanStd` in mags Bericht) fiel von 1,0 auf 0,54 bis
  Runde 49, 0,21 bis Runde 132, **0,11 bis Runde 299** und blieb danach bei 0,12–0,16. Die Rückenlage
  kommt erst ab Runde 600 in die Mischung der Starts, mit Gewicht ab 1500. Der Lauf davor (`402baa6f`)
  fiel genauso (0,10 bis Runde 351). Kerns Läufe des Laufrezepts hielten zum Vergleich 0,42–0,48 bis
  Runde 400. Pollen schreibt selbst, warum das zählt (`microduck_velstand_env_cfg.py`, Lehre aus
  Lauf 2): Ein Netz mit Streuung um 0,2 findet aus dem Liegen keinen Ansatz zum Aufstehen; die Läufe
  von null fanden ihn mit Streuung 1,0.
- **Nicht gemessen:** wie schnell die Streuung in Pollens eigenem Aufsteh-Training fällt (Pollen
  veröffentlicht die Kurve nicht; mjlab läuft hier nicht ohne GPU). Ob Kern dort von Pollen abweicht
  oder dieselbe Kurve hat, ist offen. Kerns PPO folgt rsl_rl 5.0.1 (der Version aus Pollens `uv.lock`) in
  Streuung als Parameter, Entropie, KL-Anpassung, Normierung der Vorteile und getrenntem Gradientenschnitt
  von Akteur und Kritiker.
- **Eine Abweichung, die beide Läufe von null hatten** (gefunden 16.12.2026 am Lauf ab `alpha_stand`: Episoden
  endeten nur in jeder zwölften bis dreizehnten Runde, dann alle 4088 zugleich): Kern begann alle Enten im
  Gleichtakt, Pollens Training versetzt sie (`init_at_random_ep_len`, Abschnitt 3). Behoben (`Env::stagger`).
  Ob der Gleichtakt die Streuung so schnell fallen ließ, ist nicht gemessen.
- **Seither angeglichen** (29.12.2026, beide Läufe von null hatten es noch anders): Normierung nach jedem Schritt, die
  Gelenkgeschwindigkeiten des Kritikers, Verspätung und Rauschen der IMU, was je Ente gleich bleibt, die Lehrpläne (eine Runde
  zu früh). Die Zahlen des Aufstehrezepts selbst sind Pollens (`tools/referenz/rezept_soll.py --task standup`), Stand heute.
  Ob eine dieser Stellen die Ursache war, zeigt erst ein neuer Lauf von null.
- **Auch bei Pollen gelang es nicht immer:** Vor dem Rollen der Rückenlage fand das Aufstehen aus ihr ein Lauf von vier,
  bei gleichwertigen Belohnungen (`mdp.py`, `set_random_ground_state`: „seed-lucky“). Dieses Rollen hat Kern von Anfang an.

**Darum beginnt das Aufsteh-Training für den HD-1910 als `alpha_stand`** – so, wie Pollen Aufstehen dort
holt, wo es fehlt: velstand ahmt `alpha_stand` nach. `kern_lehrer --task standup --warmstart-von
alpha_stand.onnx --init-std 0.2` lädt Pollens Netz und seinen Normierer (der bleibt fest), der Kritiker
beginnt neu, und **der Akteur wartet 30 Runden auf ihn** (`Recipe::critic_warmup`, wie nach der
Nachahmung; auch nach einem Fortsetzen, dem der Dienst das Netz wieder gibt). Die Streuung 0,2 ist die
der warm gestarteten Netze in Pollens Notiz. Die Runden zählen von 0: Das Rezept läuft mit allen
Lehrplänen wie von null, nur der Anfang ist Pollens Netz. Gemessen auf zwei Kernen (64 Enten, 36 Runden):
die Streuung bleibt 30 Runden bei 0,200, das Netz danach besteht die Prüfung auf der HD-1910-Ente
(5 von 5, 64 von 64). Auf mag ist es die erste Stufe des Dauerauftrags (`"startFrom": "alpha_stand"`,
`docs/lehrer-mag.md`), gezählt ab Runde 4000. Test: `kern/tests/lehrer_native_checkpoint_test.py`
(das Netz bleibt, solange der Kritiker lernt; fortgesetzt ist der Lauf derselbe).

## 12. Das eine Netz nach Pollens Rezept (`velstand`, `velstand.cpp`)

Pollens Netz für den echten Roboter ist **eines**: `velstand` läuft, steht, fällt schützend und steht
wieder auf (`microduck_rl` b02fdea, `docs/velstand_policy.md`, Konfiguration
`tasks/microduck_velstand_env_cfg.py`, Nachahmen `tasks/distill.py`). Es entsteht nicht von null:

1. **Lauf-Lehrer** – das Laufrezept (Abschnitt 10); Pollens ausgeliefertes `alpha_walking` ist Runde 3750.
2. **Aufsteh-Lehrer** – das Aufstehrezept (Abschnitt 11); Pollens `alpha_stand` ist Runde 9750.
3. **velstand** – beginnt als der Lauf-Lehrer (Warmstart: Gewichte, Normalisierer, Optimierer; Zähler
   und Runde auf 0, damit die eigenen Lehrpläne von vorn laufen; die geerbten Lehrpläne des Laufrezepts
   stehen auf ihrer letzten Stufe) und lernt mit PPO **und** nach jedem PPO-Schritt durch Nachahmen von
   zwei eingefrorenen Netzen: Gefallene Bilder (über 35° gekippt) lehrt der Aufsteh-Lehrer, aufrechte
   (unter 25°) der Lauf-Lehrer als Anker, das Band dazwischen gehört PPO. Pollens Serien-Netz v8 ist
   über mehrere solche Läufe entstanden (v1 bis v8b), jeder mit dem vorigen Stand als Start.

**Was es zum Laufrezept dazu hat** (Stand b02fdea, alle Schalter an außer `ENABLE_YAW_FIX`):

- Roboter `robot_allcollisions.xml` (in der Serie die Variante mit Getriebespiel): jedes Teil kollidiert
  mit dem Boden und miteinander; Kraftsensoren zwischen Boden und Servogehäusen, Kopf, Rumpfschale.
- Belohnungen: Aufrichten und Höhe als Potential (`upright_progress` 5, `height_progress` 30),
  Steiggeschwindigkeit (2 ab Runde 600), Liegesteuer mit Hysterese (−0,5 ab 600), Prämie für ein
  vollendetes Aufstehen (+10 ab 600), Servoschutz (Aufprall auf Gehäuse über 2 N, Kopf über 15 N, Rumpf
  über 20 N; Gelenkbeschleunigung über 300 rad/s²; blockierter Servo über 0,4 N·m bei unter 0,5 rad/s;
  sanftes Aufsteigen – je ein Viertel, voll ab Runde 1000), Glätte (Aktionsrate, Momentenrate) im Liegen
  nur zu einem Zehntel, Luftzeit nur aufrecht, feines Gierfolgen (2, std 0,35).
- Starts: liegend auf Bauch, Rücken, Seite, mit zufälligen Gelenken (50 %), in beliebiger Lage (25 %),
  gehockt, sitzend – in Stufen ab Runde 150 bis 1400; Umwerf-Stöße alle 4 bis 8 s, ±0,3 bis ±1,2 m/s.
- Ende: Umfallen beendet nach Runde 100 nicht mehr; liegt sie 8 s, ist die Episode vorbei.
- Körpersteuerung im Stand: Neigung bis 12°, Hocke −2,5 bis +1 cm, nur bei stehendem Laufbefehl.

**In Kern** (alles aus Pollens Dateien bei b02fdea gelesen, nichts geschätzt):

- **Das Nachahmen** nach jedem PPO-Schritt (`distill.h`, `Ppo::set_distiller`): Zuordnung jedes Bildes wie
  `distill.py` (gekippt, aufrecht, Körperbefehl, Gelenkmaske ab 75°, Gier-Umrechnung des Ankers), eigener
  Adam im Checkpoint (`KERNPPO3`), Warmstart mit Zähler auf 0 (`Ppo::restart_count`). Ein Lerner, der nie
  nachahmt, rechnet und speichert wie bisher.
- **Der Roboter** `game::DuckCollisions::all` (`docs/walker.md`): jedes Teil am Boden und am Roboter, mit
  Getriebespiel. `tools/referenz/kollisionen.py --velstand` hält ihn Teil für Teil gegen Pollens Modell,
  wie mjlab es baut: dieselben Teile am Boden, dieselben 1440 Paare, Reibung und `condim` je – gemessen
  gleich, in beide Richtungen.
- **Die Aufgabe** (`velstand.cpp`, auf `velocity_task.h`): das Laufrezept mit jedem seiner Lehrpläne auf
  der letzten Stufe, darauf Körpersteuerung im Stand, Gier-Eimer (20 %, ab 0,2 rad/s) und `track_yaw_fine`,
  die Aufsteh-Schicht, der Servoschutz (die Bodenkräfte: `GameWorld::walker_ground_forces`), die Starts
  liegend / in beliebiger Lage / mit Gelenken irgendwo / gehockt / sitzend, die Umwerf-Stöße
  (`Task::interval_events`, nach der Belohnung wie mjlabs Intervall-Ereignisse), `fell_over` aus ab Runde
  100, `fallen_too_long` 8 s.
  `tools/referenz/velstand_soll.py` liest das Rezept aus Pollens Dateien (Laufrezept, Zusammenlegen der
  Lehrpläne, velstand-Schicht) und rechnet Pollens Formeln auf Kerns Zuständen nach: Pollens velstand-Netz
  auf Kerns Aufgabe, wie das Training sie variiert, an jeder Stufe der Lehrpläne (0, 100, 150, 300, 400,
  600, 700, 800, 1000, 1400; je 10 Läufe, an der letzten 40). Gemessen 14.12.2026: alle 18 Terme (die 14
  der Schicht und die vier, die sie am Laufrezept ändert) und das Tor von `air_time` stimmen in jedem Tick
  aller 210 Läufe; jede der 75 Zahlen der Schicht, um ±5 % verstellt, bemerkt die Prüfung – bis auf
  `walking_threshold` (aus dem Laufrezept: ein Befehl trifft das Band um 0,01 m/s etwa einmal in einer
  Million Ziehungen), das gelesen, nicht durchlaufen wird.
- **Prüfen** (`kern_lehrer --eval NETZ --task velstand`): Es muss laufen wie ein Laufnetz (das Urteil des
  Laufrezepts, auf diesem Roboter, aufrecht gestartet, ohne Umwerf-Stöße; Fallen = über 70° gekippt) und
  aufstehen wie ein Aufstehnetz (das Urteil des Aufstehrezepts, auf diesem Roboter). Beides: PASS.
- **Trainieren**: `kern_lehrer --task velstand --warmstart-von LAUF.ckpt|LAUF.onnx --lehrer-stand
  AUFSTEHEN.onnx --lehrer-lauf LAUF.onnx`. Ein Lerner als Warmstart bringt Gewichte, Normalisierer und
  Adam mit (Pollens `MICRODUCK_WARM_START`), ein Netz allein Akteur und Normalisierer – Kritiker und Adam
  beginnen dann frisch, und der Akteur wartet 30 Runden auf den Kritiker (`Recipe::critic_warmup`; die
  Nachahmung der Lehrer läuft von der ersten Runde an). Die Lehrer sind Netze für diesen Roboter: der
  bestandene Läufer dieses Servos mit dem Lerner seiner Runde (`build-hip/bestanden/` auf mag) – oder, wo mag
  keinen solchen hält, der Läufer, den der Roboter fährt (`kern/policies/velocity_<servo>.onnx`, bestanden;
  für den HD-1910 Runde 19 500), der dann auch der Start ist; mag hielt bis 13.12.2026 21:26 keine bestandenen
  Netze als Datei, der bestandene HD-1910-Läufer liegt nur als Zweig vor. Als Aufsteh-Lehrer ein Netz, das
  aufsteht, **wie velstand es ihm zeigt**: Ab 75° Neigung sieht der Lehrer keine Gelenke (Pollens
  `ENABLE_JOINT_MASKED_TEACHER`, `ExpertBcConfig::expert_mask_cols`), er muss sich aus der Lage allein
  aufrichten. Geprüft mit `kern_lehrer --eval <netz> --task velstand --als-lehrer [--profil <servo>]` (gleiche
  Starts und Urteil wie die Aufsteh-Prüfung, die Eingabe aus `expert_input` wie in der Nachahmung). Lehrer
  ist der bestandene Aufsteher dieses Servos, wenn er auch diese Prüfung bestanden hat (mag prüft jeden
  bestandenen Aufsteher so, das Urteil liegt als `als-lehrer.txt` daneben), sonst Pollens `alpha_stand`, wo der
  beide Prüfungen besteht (`POLLENS_STAND_PASSES` in `tools/lehrer_remote.py`: `xl330`, `hd1910`; die CI hält
  beides in `pollen-referenz.yml`). *[gemessen 18.12.2026]* So geprüft: `alpha_stand` auf der HD-1910-Ente
  63 von 64, aus der Rückenlage 27 von 28 (PASS), auf XL330 59 von 64 (PASS); der bestandene HD-1910-Aufsteher
  (`c921d396`, Runde 5000), der ohne Maske 64 von 64 schafft, aus der Rückenlage nur 10 von 28 (FAIL). Der
  velstand-Lauf `56b2f8ad` hatte ihn als Lehrer und lernte genau das: von Runde 500 bis 2500 nie aus der
  Rückenlage, 36 bis 42 von 64 gestreuten Episoden, und das Laufen ging von 0,215 auf 0,069 m/s zurück
  (gestoppt bei Runde 2866). Pollen beschreibt dieselbe Falle für v7 (`velstand_policy.md`, „Stage v8a“:
  der Schüler übernimmt das „Liegenbleiben“ seines Lehrers). Gemessen 16.12.2026: `alpha_stand` auf der HD-1910-Ente mit 0,82 kg steht aus
  Bauch-, Rücken-, Sitz-, Stand- und Seitenlage auf (0,4 / 0,8 / 0,2 / 0,0 / 0,5 s) und in 64 von 64
  gestreuten Episoden. Kerns Aufsteh-Training von null auf Pollens Roboter (Lauf `d19e217c`) blieb von
  Runde 1500 bis 4500 bei 8 von 64, aus dem Liegen nie (Abschnitt 11, „Aufstehen: von null und vom Vorbild“).
- **Fortsetzen**: Was eine Aufgabe über das Ende einer Episode trägt (`Task::carried`: die Momente davor
  für `joint_torque_rate_l2`, wie Pollens Term), speichert jede Episode in ihrem Checkpoint und setzt es
  vor dem Nachspielen wieder; ohne das spielte eine zweite Episode anders nach, und ein Checkpoint ging
  nicht weiter (mag, 16.12.2026: das Aufstehtraining ab Runde 3000, wo der Term zählt; velstand ab der
  ersten Episode). Test `lehrer_a_checkpoint_continues_with_what_the_task_carries_over_a_reset`; die
  Kennung spielt eine zweite Episode am Ende der Lehrpläne nach.
- **Wie lange**: Pollens Rezept nennt 6000 Runden als Höchstwert; ausgeliefert hat Pollen v7 nach Runde
  1250 eines Laufs (`docs/velstand_policy.md`). Auf mag endet es nach bestandenen Prüfungen, nicht am
  Höchstwert (Abschnitt 9, `endAfterPasses`).

**Abweichung, die bleibt:** Pollen trainiert die Serie auf unebenem Boden; Kern kennt nur flachen. Der
Lauf-Lehrer ist Kerns für die HD-1910-Ente; der Aufsteh-Lehrer ist Pollens `alpha_stand`, gemessen auf
der HD-1910-Ente bestanden (oben), bis ein eigener besteht.
