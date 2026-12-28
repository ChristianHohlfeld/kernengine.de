# Walker: die Micro Duck mit ihrer echten Policy

Die Micro Duck ist Pollen Robotics' zweibeiniger Roboter: 25 cm groß, 0,74 kg, 14 Servos
(XL330) in der Policy, dazu ein Mundservo. Kern lässt sie mit genau dem neuronalen Netz laufen,
mit dem der echte Roboter läuft: `velstand` v7, Pollens offizielles Laufnetz (auf dem Hub als v9
unverändert neu veröffentlicht; v8 lief auf dem Roboter schlechter und wurde zurückgenommen). Das Netz
steht, läuft, dreht und steht nach einem Sturz wieder auf. Dieses Dokument beschreibt den Vertrag zwischen Netz und Simulation. Wer daran
etwas ändert, liest vorher auch `docs/physics.md`.

Code: `src/game/walker.cpp`. Daten: `src/game/micro_duck_model.inc` und
`src/game/micro_duck_velstand.inc`, beide von `tools/micro_duck_import.py` erzeugt. Quellen und
Lizenzen stehen in `third_party/microduck/README.md`.

## 1. Grundsatz: die Physik nicht umgehen

Die Policy wurde in MuJoCo auf einem physikalischen Modell trainiert. Sie funktioniert nur, wenn
Kern dieselbe Physik rechnet. Deshalb gilt:

- **Keine Hilfskräfte, keine gesetzten Geschwindigkeiten.** Es gibt keinen Gyro, keine
  Rumpfsperre und keine Zusatzmomente. Der Roboter steht allein durch seine Servos und Kontakte,
  wie in der echten Welt.
- **Gerechnet wird wie im Trainingssimulator.** Gelenke, Kontakte und Gelenkreibung des Roboters
  löst Kern einmal je 5-ms-Schritt mit MuJoCos Gleichungen, in Box3Ds Solver
  (`docs/physics.md` Abschnitt 5a); die Servos sind BAMs Motormodell (Abschnitt 4). Jede Zahl
  darin kommt aus Pollens Modell oder aus dem festgenagelten Simulator, und die CI vergleicht
  das Ergebnis mit ihm (`docs/referenzvergleich.md`).
- **Fester Zeitschritt nach Glenn Fiedler („Fix Your Timestep").** Die Policy rechnet alle N
  Physikschritte, gezählt in Schritten statt in Wanduhrzeit. Der Lauf ist deterministisch: gleiche
  Eingaben ergeben Bit für Bit denselben Gang (Test
  `micro_duck_stands_walks_and_turns_on_its_policy`).

## 2. Modell

| Training (MuJoCo) | Kern (Box3D) |
|---|---|
| `robot_allcollisions_backlash.xml`: 15 Bodies, 14 Gelenke | dieselben Bodies und Gelenke, aufgebaut in der Home-Pose (STAND-Keyframe) |
| Masse, Schwerpunkt, voller Trägheitstensor pro Body | übernommen: `BodyComponent::center_of_mass` und `inertia`, gesetzt mit `set_mass_data` |
| Gelenkwinkel relativ zur MJCF-Nullstellung | `JointComponent::reference` = Home-Winkel, damit ein Gelenk genau den MJCF-Winkel liest |
| Kollision: zwei Sohlen (condim 3, Reibung 1) und alle XL330-Gehäuse (condim 1, reibungsfrei) | dieselben Teile als orientierte Quader auf den Mesh-Maßen; Sohlen Reibung 1, Gehäuse 0 |
| Spiel im Getriebe ±1° (passives Gelenk) | nicht nachgebildet (siehe Abschnitt 6) |

**Maßstab 4.** Box3D ist für Körper von 0,1 bis 10 m ausgelegt, die Glieder der Ente sind 2 bis
4 cm groß. Kern baut sie deshalb 4-fach groß und rechnet an genau einer Stelle um
(`scaled()`), nach Froude-Ähnlichkeit:

| Größe | Faktor |
|---|---|
| Länge | 4 |
| Masse | 64 |
| Trägheit | 1024 |
| Moment und Servosteifigkeit | 256 |
| Dämpfung | 512 |
| Zeit | 2 |
| Geschwindigkeit | 2 |
| Winkelgeschwindigkeit | 1/2 |

Die Policy sieht immer echte Einheiten: Kern multipliziert Winkelgeschwindigkeiten mit √4 = 2,
bevor sie ins Netz gehen.

**Skala.** Der Maßstab ist ein Einheitensystem und ändert die Simulation nicht: in keinem Gelenk,
keiner Bewegung und keinem Motor. Der CI-Job „skala" baut die Ente in Skala 1, 4 und 16
(`KERN_WALKER_SCALE`) und verlangt, dass der ganze Referenzlauf Bit für Bit gleich ist
(`docs/physics.md`, „Die Skala ändert nichts"). Dafür sind auch die Größen des Lösers in echten
Einheiten festgelegt und werden umgerechnet: Kontaktweichheit 60 Hz und 1,5 m/s, Gelenkbindung
480 Hz (Radlager 120 Hz), Box3Ds Toleranzen 1,25 mm und 5 mm (`kWalkerLengthUnits`).

## 3. Zeitschritt und Takt

- Training: Physik alle 5 ms (200 Hz), Policy alle 4 Schritte (50 Hz), Kommandolatenz 15–30 ms.
- In Kern läuft die Zeit 2× langsamer: Physik 10 ms (`kWalkerStepHz` = 100 Hz, 16 Sub-Steps),
  Policy alle 4 Physikschritte, Latenz 4 Schritte (entspricht 20 ms echt).
- Damit sie sich auf dem Bildschirm so schnell bewegt wie die echte Ente, laufen das Micro-Duck-Level
  und die Lehrer-Bühne mit dem Zeitfaktor 2 (World Settings „Time scale“, `time_scale` =
  `kWalkerSlow`): Jede echte Sekunde rechnet Kern 2 s Simulation, 200 Physikschritte. Die Physik
  ist dieselbe, nur die Wiedergabe folgt der Uhr der echten Ente. Ohne ihn sieht man die Ente in
  halber Geschwindigkeit, als Zeitlupe. Was am Takt hängt, folgt ihm: Blueprints, Stimme und
  Schritte laufen in Simulationszeit, das Servo-Surren rechnet schon in echten Einheiten, und im
  Mehrspieler rechnen die Clients ihre Uhr mit demselben Faktor in die Zeit des Servers um
  (Test `net_game_follows_a_world_with_its_own_time_scale`).
- Fügt Studio eine Ente ein, stellt es die World Settings auf 100 Hz und 16 Sub-Steps und meldet
  das. Bei einer anderen Schrittrate rundet Kern den Takt auf ganze Schritte und meldet die
  Abweichung.
- `GameWorld::step` folgt „Fix Your Timestep":
  - Der Frame liefert Zeit, die Simulation verbraucht sie in festen Schritten.
  - Der Rest bleibt im Akkumulator.
  - Gerendert wird zwischen den letzten beiden Zuständen (alpha = Rest / h).
  - Lange Frames werden begrenzt.
  - Die Simulationszeit ist ein Schrittzähler und keine aufsummierte Gleitkommazahl.

## 4. Servo (XL330)

Gelernt hat die Policy das BAM-Modell „m6" des XL330 bei 7,4 V:

| Parameter | Wert |
|---|---|
| Steifigkeit K = V · kt/R · 0,5755 | 0,554 N·m/rad |
| Dämpfung (Gegen-EMK kt²/R plus viskose Reibung) | 0,053 N·m·s/rad |
| Coulomb-Reibung | 0,0048 N·m |
| Moment bei voller Aussteuerung (V · kt/R) | 0,963 N·m |

In Box3D (`GameWorld::drive_servos`, in jedem Physikschritt):

- **Feder:** Die Gelenkfeder zieht zu `angle + clamp(Ziel − angle, ±Moment/K)`.
  - `set_joint_spring` rechnet N·m/rad mit der axialen effektiven Masse des Gelenks in Box3Ds
    Hertz und Dämpfungsgrad um. So rechnet Box3D seine Feder auch intern.
  - Die Feder ist implizit und bei jeder Steifigkeit stabil.
  - Die Begrenzung des Fehlers ergibt das Haltemoment, wie die sättigende PWM des Servos.
- **Reibung:** ein Motor mit Geschwindigkeit 0, dessen maximales Moment die Reibung ist. An den
  Getriebegelenken der Ente (Motormodell) ist sie eine Zeile wie MuJoCos `frictionloss`, mit
  Haften und Gleiten (`docs/physics.md` 5a).

**Strombegrenzung.** Mit der 1,75-A-Grenze der Firmware (0,64 N·m) kommt die Ente nicht mehr vom
Rücken hoch. Das Trainings-Repo schreibt in `scripts/infer_policy.py` ausdrücklich, dass ohne diese
Grenze trainiert wurde. Kern folgt dem.

## 5. Beobachtung und Aktion (velstand, 61 → 14)

| Index | Inhalt |
|---|---|
| 0–2 | Winkelgeschwindigkeit des Rumpfs im Rumpf-Frame (x vorn, y links, z oben), rad/s |
| 3–5 | Schwerkraft im Rumpf-Frame, aufrecht (0, 0, −1) |
| 6–19 | Gelenkwinkel − Home-Pose, in der Policy-Reihenfolge: linkes Bein, Hals/Kopf, rechtes Bein |
| 20–33 | Gelenkgeschwindigkeiten, einen Policy-Takt alt (so im Training) |
| 34–47 | letzte Aktion, roh |
| 48–50 | Kommando vx, vy, ωz: ±0,4 m/s, ±0,3 m/s, ±1 rad/s; EMA 0,2 pro Takt wie auf dem Roboter |
| 51–54 | Kopfkommando (Hals-, Kopfnicken, Kopf gieren, rollen), Delta zur Home-Pose; Quaken nickt |
| 55–60 | Körperpose, 0 |

- **Aktion:** Ziel = Home + Aktion. Skalierung 1 und kein Filter, wie im Training.
- **Netz:** (obs − mean) / Divisor, dann Schichten mit 512, 256 und 128 ELU-Neuronen, dann
  linear 14. Die Gewichte sind exakte float32-Hex-Literale.
  - `micro_duck_policy_matches_the_onnx_reference` prüft das Netz gegen eine float64-Referenz bis
    2·10⁻⁵.
- **Steuerung:**
  - W/S: vx
  - A/D: ωz
  - Leertaste: Quaken
  - Ohne Spieler (Simulate) steht die Ente bei Kommando 0.

## 6. Gemessen (Test `micro_duck_stands_walks_and_turns_on_its_policy`)

Mit velstand v7, gefüttert wie im Spiel und auf dem Roboter (Kommando durch `cmd_alpha` 0,2,
Gelenkgeschwindigkeiten einen Takt alt); Pollens Spalte ist Pollens eigener Lauf unter denselben
Bedingungen (Pollen-Referenz, Läufe `vor_0.4_studio`, `drehen_1.0_studio`; Kerns Lauf dort 0,2052 m/s
und 0,0122 rad/s):

| Fall | Kern (Spiel, 8.12.2026) | Pollen (MuJoCo, v7) |
|---|---|---|
| Kommando 0 | steht 8 s, driftet unter 2 mm | steht |
| W: vx = 0,4 m/s | 0,19 m/s echt (3,72 m Welt in 10 s, Start eingeschlossen) | 0,205 m/s |
| A: ωz = 1 rad/s im Stand | dreht nicht (0,134 rad in 6 s, das Setzen nach dem Spawn eingeschlossen) | 0,0126 rad/s |
| Zappeln beim Laufen (Effektivwert der Winkelgeschwindigkeit, Test `micro_duck_holds_itself_steady`) | Rumpf 1,0 rad/s, Kopf 1,9 rad/s (ohne Armatur 3,6 und 6,7) | – |
| liegt auf Bauch oder Rücken | steht nach höchstens 12 s wieder | steht auf |

**Was fehlt, und warum:**

- **Armatur (Rotorträgheit, 0,0018 kg·m² pro Gelenk, MJCF `chosen_actuator`).** MuJoCo addiert
  sie in reduzierten Koordinaten auf die Gelenkachse. Box3D rechnet in maximalen Koordinaten und
  kennt keinen Getriebe-Joint.
  - Kern gibt sie dem Glied als Masse-Eigenschaft: eine dünne Scheibe auf der Gelenkachse, die das
    Glied trägt. Das sind 0,0018 um die Achse und je die Hälfte quer dazu. Das ist ein gültiger
    starrer Körper; ein rein axialer Tensor ist keiner, und Box3D gewinnt damit Energie.
  - Es gibt keine Zusatzmomente und keine gesetzten Geschwindigkeiten. Die Trägheit wirkt durch
    Box3Ds Löser.
  - Unterschied zu MuJoCo: Der echte Rotor dreht mit Übersetzung (288:1) relativ zum Gehäuse.
    Kerns Scheibe dreht mit dem Glied, also auch mit der Bewegung des Elternglieds um dieselbe
    Achse. Dreht sich das Elternglied, ist die Trägheit dadurch etwas zu groß.
  - Gemessen: Sie läuft und dreht näher am Training (Tabelle) und zappelt viel weniger.
- **Getriebespiel ±1°:** Das Trainingsmodell hat es an jedem Servo (ein zweites Scharnier in
  Reihe, `robot_*_backlash.xml`). Kern kann es jetzt genauso: `micro_duck_actors(rollers, play)`,
  `docs/physics.md` 5a; gegen Pollens Simulator mit `scene_backlash.xml` geprüft
  (`docs/referenzvergleich.md`). Die Ente des Katalogs und der Tests läuft ohne Spiel, wie Pollens
  Szene, in der es seine Netze ausprobiert; der Lehrer trainiert mit Spiel, wie Pollen
  (`docs/lehrer.md`). Mit Spiel läuft sie bei 0,4 m/s Kommando 0,18 statt 0,17 m/s und der Schnabel
  kommt beim Aufheben 6 mm tiefer.
- **Drei Kollisionsmodelle, wie Pollen sie hat** (`micro_duck_actors(rollers, play, collisions)`,
  `game::DuckCollisions`):
  - `scene` – die ganze Ente, wie sie die Welt berührt: Sohlen, Servogehäuse, Schnabelpolster und die
    gedruckten Teile, auf denen eine gestürzte Ente liegt; Rumpf, Kopf und Schnabel berühren ihren
    eigenen Roboter nie. Kerns eigenes Modell (in Pollens `robot_groundcontact.xml` sind die Gehäuse nur
    sichtbar, contype 0). Die Ente des Studios, des Roboters und der Lehrer-Bühne.
  - `standup` – Pollens Aufstehrezept (`MICRODUCK_STANDUP_ROBOT_CFG`: `robot_groundcontact.xml`, durch
    mjlabs `FULL_COLLISION`): Die beiden Sohlen und acht gedruckte Teile – Akku (`np_f970`), beide Hüften,
    beide Beine, die beiden Kopfschalen und der Kieferrahmen – berühren den Boden und einander, außer an
    Eltern und Kind (MuJoCos Regel; das Modell schließt nichts aus); Reibung 1, `condim` 3, die Sohlen mit
    Priorität 1. Gehäuse und Schnabelpolster berühren nichts. `tools/referenz/kollisionen.py --standup`
    hält Kerns Satz Teil für Teil dagegen (CI, wie bei velstand): 10 Teile am Boden, 40 Paare. Bis
    15.12.2026 trainierte das Aufstehrezept auf `scene`: 11 Teile mehr am Boden (Gehäuse, Polster), 27
    von Pollens Paaren gingen durcheinander (die Beine durch Rumpf und Kopf), 64 kollidierten zusätzlich.
  - `walking` – Pollens Laufrezept (`robot_walk.xml`): Den Boden berühren nur die beiden Sohlen,
    Gehäuse und Schalen nicht. Was sie von sich selbst berührt, steht unten („Selbstkollision“). Das
    Laufen nach Pollens Rezept trainiert so (`docs/lehrer.md` Abschnitt 10); seine Episoden enden bei 70°
    Neigung, bevor der Körper aufkäme. Sonst nirgends: Die Lehrer-Bühne, das Spiel und der echte Roboter
    haben die ganze Ente am Boden (bis 14.12.2026 hatte die Bühne den Trainingssatz, und eine umgestoßene
    Ente fiel durch den Boden).
  - `all` – Pollens velstand-Rezept (`robot_allcollisions.xml`, das eine Netz, `docs/lehrer.md`
    Abschnitt 12): Jedes gedruckte Teil, jedes Gehäuse und beide Sohlen berühren den Boden und jedes
    andere Teil des Roboters, außer an Eltern und Kind (MuJoCos Regel) und dem einen Paar, das Pollens
    Modell ausschließt (Hals-Halter / Kopf); Reibung 1, die Sohlen mit Priorität 1, die 15 Gehäuse mit
    `condim` 1 wie bei Pollen (`name_servo_collision_geoms` und `FULL_COLLISION`): Am Boden und an einem
    gedruckten Teil haften sie (MuJoCo nimmt das größere `condim`, 3), aneinander gleiten sie. Der
    Akkuhalter (Klasse `self_collision_only`) berührt dort nichts – kein anderes Geom hat sein Bit.
    `tools/referenz/kollisionen.py --velstand` hält Kerns Satz Teil für Teil gegen Pollens Modell, wie
    mjlab es baut: dieselben Teile am Boden, dieselben Paare, je mit MuJoCos Reibung und `condim` –
    nichts mehr, nichts weniger. Kerns Schnabelpolster sind zwei Hüllen auf den zwei Schnabelhälften
    (Kerns Mund öffnet sich), Pollens eines; ihre Vereinigung liegt in Pollens Hülle.
- **`condim` 1 (`physics::ShapeMaterial::condim`):** MuJoCos Kontaktdimension eines Geoms; ein Paar
  berührt reibungsfrei, wenn sein `condim` 1 ist – das der höheren Priorität, bei gleicher das größere.
  Kern kennt 1 und 3 (Test `physics_friction_of_two_surfaces_mixes_as_box3d_or_as_mujoco`). Kerns
  `scene`-Ente gibt ihren Gehäusen `condim` 3: Zwei Gehäuse träfen sich dort mit Reibung statt ohne
  (nur Gehäuse an Gehäuse, Beine übereinander; am Boden ist es gleich). Kein Rezept trainiert darauf.
- **Was der Boden drückt** (`GameWorld::walker_ground_forces`): die Summe der Kontaktkräfte mit allem,
  was nicht der Roboter ist, auf die Gehäuse zusammen, auf die Glieder des Kopfes (Pollens
  `HEAD_BODY_NAMES`: Hals, Hals-Nicken, Kopf-Gieren, Kopf mit unterer Schnabelhälfte – und
  `bearing_roll`, das in Pollens Modell das Gier-Glied der rechten Hüfte ist; der Name steht so in
  Pollens Liste und wird so übernommen) und auf den Rumpf: was mjlabs Kontaktsensoren mit `reduce
  netforce` gegen das Gelände geben. Die Servoschutz-Kosten des velstand-Rezepts lesen es.
- **Reibung, wenn zwei Flächen sich berühren:** Jeder Kontakt hat zwei Flächen mit je einer
  Reibungszahl. Box3D (Erin Catto, `github.com/erincatto/box3d`, eingebunden ist der aktuelle Stand
  `c49bcc6`) lässt das die Anwendung entscheiden: `b3WorldDef::frictionCallback` bekommt beide Zahlen
  und die Material-Kennungen; ohne eigene Funktion nimmt Box3D die Wurzel aus dem Produkt (die
  Rückprallzahl: das Maximum; den Rollwiderstand: das Maximum mal dem größeren Radius). Kern setzt
  diese Funktion (`pair_friction`, `src/physics/physics.cpp`). In einer Welt mit der Micro Duck
  rechnet sie wie MuJoCo und MuJoCo Warp, die Simulatoren, in denen Pollen trainiert und prüft
  (`mj_contactParam` in MuJoCo, `contact_params` in MuJoCo Warp 3.8.1, `fricmix` Standard „max“):
  - verschiedene Priorität: allein die Reibung der Fläche mit der höheren;
  - gleiche Priorität: die größere der beiden (und das größere `condim`).
  Kern-Spiele ohne Ente behalten Box3Ds Wurzel (`physics::WorldSettings::mujoco_friction`; die
  `GameWorld` schaltet es ein, sobald ein Level eine Ente hat).
  - **Sohle auf Boden:** Priorität 1, Reibung 1,0, im Training gezogen aus 0,7 bis 1,3
    (`microduck_constants.py`, `FULL_COLLISION`): Die Reibung des Bodens spielt keine Rolle.
  - **Servogehäuse auf Boden:** `condim` 1 und MJCF-Standardreibung 1 bei Priorität 0, der Boden
    `condim` 3 und Reibung 1: MuJoCo nimmt `condim` 3 und Reibung 1, ein Gehäuse auf dem Boden haftet.
    Bis 8.12.2026 waren Kerns Gehäuse reibungslos (aus „`condim` 1“ geschlossen, ohne die Mischung).
    Untereinander gleiten sie (`condim` 1 auf beiden Seiten). In Kerns Trainingsente gleiten alle
    Teile aneinander, die Pollens Lauftraining nicht kollidieren lässt (Kerns eigene, Reibung 0);
    Akkuhalter und Unterschenkel haben Pollens Reibung 1 (unten, „Selbstkollision“).
  - **Ball:** Pollens Ball (`ball.xml`: 0,5) auf dem Boden (1,0) hat im Kick-Training 1,0; Kern mischt
    für Ball und Boden jetzt ebenso.
  - **Socke, Schnabelpolster:** nicht in Pollens Modell. Für Stoffpaare gelten Kerns gemessene Werte
    (`surface_friction`: Baumwolle auf Baumwolle 0,5, TPU auf Baumwolle 0,8, Baumwolle auf Holz 0,4).

## 7. Neu importieren

Siehe `third_party/microduck/README.md`. Der Import prüft:

- Gelenknamen und -reihenfolge;
- Home-Pose gegen `default_joint_pos`;
- Beobachtungsreihenfolge;
- `action_scale`;
- die Graphstruktur (Sub, Div, 4× Gemm, ELU).

Weicht etwas ab, bricht er ab.

## 8. Sensoren

Die Ente sieht nur, was der echte Roboter sieht. Alle Sensoren sitzen an den Stellen, die das MJCF
festlegt (Sites `head_camera`, `tof`, `imu`, vom Import übernommen).

### Kopf-ToF

Wie der VL53L8CX des Roboters (Quellen: `kinematics/src/tof.rs`, `tof/` im microduck-Repo):

| Eigenschaft | Wert |
|---|---|
| Zonen | 8 × 8 |
| Sichtfeld | 45° × 45° |
| Reichweite | bis 4 m |
| Bildrate | 15 Hz echt |

- **Messung:** Jede Zone ist ein Box3D-Ray-Cast, der die eigenen Glieder überspringt
  (`World::cast_ray_ignoring`).
- **Klassifikation** wie im Roboter:
  - **Boden:** Ein abwärts gerichteter Strahl, der mindestens 85 % der Sensorhöhe überwindet.
  - **Zu nah:** horizontal unter 10 cm (Rauschband).
  - **Hindernis:** alles andere, mit horizontaler Entfernung, Richtung und der Belegung der linken
    und rechten Hälfte.

### Kopfkamera

- IMX219 hinter M12-Optik: 62° über die lange Seite des 16:9-Bildes (`mediad/src/camera.rs`).
- Eingebaut um eine Vierteldrehung gedreht (`mediad` `rotate = 90`). Aufrecht ist das Bild daher
  hochkant, 9:16: 62° hoch und 37,4° breit (die Kalibrierung mit fy = 1062 ergibt dieselben 37,4°).
  Kern rendert es genau so, und **Robot Camera Sees** prüft gegen dieses Sichtfeld.
- Studio zeigt sie beim Spielen oben rechts im Viewport (Show-Flag **Robot Camera**), daneben das
  ToF-Gitter: rot = Hindernis, heller = näher; grün = Boden; gelb = zu nah.
- Logic fragt sie mit **Robot Camera Sees** ab: im Bild und nicht verdeckt (Ray-Cast).

### IMU

Gravitation im Rumpf-Frame. „Gefallen“ heißt wie im Daemon gz > −0,5, und zwar 200 ms lang
(`robotd-params`: `fall_gravity_z`, `fall_debounce_ms`). Ein kurzes Kippen beim Stolpern zählt
nicht.

## 9. Autonomes Verhalten

Fährt niemand die Ente, entscheidet sie selbst (`src/game/walker_brain.cpp`). Die Zustände geben
dieselben Kommandos wie ein Gamepad: Twist, Kopfpose (mit eigener Glättungsrate), Körperpose, Mund
und Laute.

**Quelle:** Pollens eigener Port von `autonomous.rs`, der Daemon `autod`
(github.com/pollen-robotics/microduck, Branch `autonomous-mode`, Commit `df9a750` vom 01.10.2026,
Apache-2.0; `autod/src/brain.rs`, `obstacle.rs`, `docs/design/autonomous.md`). Kern übernimmt ihn
originalgetreu, mit seinen Zahlen:

| Zustand | Was die Ente tut (Dauer) |
|---|---|
| Chill | steht, kleine langsame Kopfdrifts, atmender Schnabel (3–7 s) |
| LookAround | große Blicke, schief gelegter Kopf (3,5–7 s) |
| Wander | läuft zu einem Ziel 1–3 m entfernt (16 Richtungen), dorthin, wo sie am wenigsten war; dreht erst, wenn das Ziel über 0,7 rad daneben liegt; bremst unter 0,4 m; Ende bei 0,25 m oder nach 8 s ohne 10 cm Fortschritt (höchstens 90 s); kurze Seitenblicke |
| TurnInPlace | dreht mit 80–100 % von 1,5 rad/s, meist zur unbesuchtesten Richtung, der Kopf voraus |
| Zoomies | volle Geschwindigkeit, ruckige Kurven, das Wheee (2,5–5 s); nur mit frischem ToF und über 1,2 m frei |
| Stretch | streckt sich nach oben und hinten, gähnt, gurrt, schüttelt den Kopf (5,5–6,5 s) |
| Ruffle | schnelles Federschütteln mit 4,5 Hz (1,4–2 s) |
| Dance | Groove mit der Körperpose, der Kopf tanzt mit (5–8 s) |
| Sneeze | einatmen, stocken, HATSCHI mit Chirp, benommen umschauen (2,6–3,2 s) |
| GroundPick | die Ground-Pick-Bewegung, danach ein fröhlicher Quak (Gewicht 5 %) |
| Nap | setzt sich: döst (Kopf sinkt, schreckt hoch, Traumzucken) oder ruht sitzend (12–40 s), steht danach meist mit Stretch auf |
| Petted | gestreichelt: zerfließt, wackelt aufgeregt mit Chirps oder schmilzt schläfrig bis zum Nap, je nach Energie |

Darüber, wie im Original:

- **Energie 0–1:** Laufen und Zoomies verbrauchen, Chill, Nap und Streicheln füllen auf. Sie gewichtet
  den nächsten Zustand, das Tempo und wie gesprächig die Ente ist.
- **Neuheitsraster:** Verweildauer je 0,5-m-Zelle der Odometrie, nach etwa 15 min vergessen.
- **Quak-Salven:** 1–4 Chirps (45/30/18/7 %), alle 6–20 s × (1,8 − Energie), mit Schnabel und
  Kopfwurf. Beim Laufen wippt der Kopf.
- **Hören:** Eine Stimme bekommt ein aufmerksames Aufhorchen und nach 0,35–0,8 s eine Antwort. Ein
  Geräusch weckt eine dösende Ente kurz, ohne sie aufzuwecken. Eigene Laute zählen 1,5 s lang nicht.
- **Hindernisse** (`obstacle.rs`): bestätigte ToF-Treffer (ein zweiter innerhalb 8 cm), bis 0,35 m
  hoch und 1,5 m weit, im Odometrie-Rahmen 1,5 s gemerkt. Gefragt wird der Korridor voraus
  (halbe Breite 0,12 m), gemessen ab dem Schnabel (0,18 m vor dem Rumpf):

  | Weg voraus | Folge |
  |---|---|
  | frisch gesehen (≤ 0,9 s) | volle Geschwindigkeit |
  | älter, unter 1,5 s | halbe Geschwindigkeit |
  | nicht gesehen | nicht vorwärts, nur drehen |
  | Treffer unter 0,45 m | langsamer, ausweichen |
  | Treffer unter 0,15 m | wegdrehen; die Stelle ist 5 min für Ziele gesperrt |
  | drei harte Stopps kurz hintereinander | eingekesselt: Quak-Salve und schnelle Drehung |

- **Mindesttempo:** nie unter 0,15 m/s vorwärts, jeder Start 0,6 s mit vollem Tempo. Darunter
  bleibt die Gangart stehen.

**Was Kern anders hat:** Kern hat kein Mikrofon und keinen Berührungssensor. Hören und Streicheln
kommen deshalb über `walker_hear` und `walker_pet`. Die Odometrie ist die Rumpfpose; `autod` hält
seine Odometrie ebenfalls für perfekt.

**BallPlay und Fußball, portiert aus `pollen-robotics/microduck` @ `600d123`.** Seit Pollen das
Ballspiel selbst veröffentlicht hat, ist es kein Nachbau mehr: `autod` (`brain.rs`, Zustand BallPlay)
entscheidet, wann die Ente Lust auf den Ball hat (Gewicht 0,08 × (1 − Langeweile) × Energie, 60–180 s,
Langeweile klingt ab), und schaltet `robot.soccer` ein; `robotd` (`soccer.rs`) spielt
(`src/game/soccer.h`, Zeile für Zeile, mit den `[soccer]`-Vorgaben aus `params.rs`):

- **Suchen:** kein Ball bekannt → auf der Stelle drehen mit 0,5 rad/s, der Kopf schaut im Takt von
  5 Hz umher (`HeadFk::look_at`, `src/game/walker.cpp` `micro_duck_look_at`).
- **Sehen:** ein Treffer im Kamerabild wird auf den Boden projiziert (`laser::floor_z`), 3 s gemerkt,
  ein naher Ball (unter `approach_m` 0,45 m) 10 s. Kern sieht geometrisch (`walker_sees`: Sichtfeld
  der IMX219-Optik, nicht verdeckt) statt mit einem Detektor im Bild.
- **Anlaufen:** erst zum Ball drehen (bis `align_rad` 0,25), dann gehen; Regler 1,2 / 1,5 / 1,5,
  höchstens 0,2 m/s, 0,1 m/s, 0,8 rad/s.
- **Ausrichten:** den Fuß auf der Seite des Balls wählen und behalten, den Ball 15 cm vor und 5 cm
  neben die Mitte bringen (±4 / ±2,5 cm), 0,3 s ruhig; nach 1,5 s Stillstand nahe genug kickt sie
  trotzdem.
- **Kicken:** 0,6 s still mit Kopf in Grundstellung, dann `kick_left` oder `kick_right`; während des
  Kicks schaut der Kopf dorthin, wo der Ball lag; 2,5 s Pause, dann wieder suchen. Ohne Policy
  („waiting for the policy“) kein Kick; ein abgelehnter Kick behält den Ball und versucht es erneut.

Die eigenen Tests von `soccer.rs` sind portiert (`soccer_*` in `tests/test_main.cpp`) und grün.
`walker_soccer` schaltet das Spiel wie `robot.soccer` von außen ein.

*[gemessen, velstand v7]* Mit v7 und Pollens unveränderten `[soccer]`-Werten bewegt sich die saubere
Ente nicht zum Ball: Ausrichten und Anlaufen aus dem Stand verlangen wenige cm/s und Zehntel rad/s,
v7 setzt sich aus dem Stand erst ab etwa 0,25 m/s vorwärts in Gang und dreht aus dem Stand gar nicht
(1,0 rad/s: 0,0126 rad/s in Pollens eigenem Lauf unter demselben Futter, Kern 0,0122;
`docs/referenzvergleich.md`; `kern_lehrer --huelle-messen`). Pollen hat `soccer.rs` für v7
nicht angepasst (keine Änderung bis `7e967da`); Kern stimmt es nicht um. Test
`micro_duck_plays_ball_as_pollens_brain_does` hält das als Messung fest: steht, fällt nicht, kickt
nicht, Ball bleibt liegen. Ändert Pollen das Netz oder die Werte, ändert sich diese Messung.

**Kern-Verhalten, nicht im Original** (Details › Controller › „Kern extras“, `kernExtras`): Kerns
gelerntes Spielnetz (`kern/policies/play.onnx`, 25 Hz, 23 Beobachtungen, 9 Aktionen, vom Lehrer
trainiert: `docs/lehrer.md`, „Spielen“) spielt mit Ball und Socke und übernimmt dann statt BallPlay
(`src/game/walker_play.cpp`). Es übernimmt, solange die Ente ein Objekt kennt, etwas im Schnabel hat
oder eine von ihm gestartete Bewegung läuft: Es gibt Twist, Kopf und Schnabel vor und startet Pollens
Kick und Ground Pick. Steuert jemand die Ente (Stick, Telefon, Taste) oder ein Logic-Kommando, wartet
das Netz. Es hat auf Pollens Ente gelernt. Auf der gebauten mit ihrem schweren Kopf ist es im Beispiel-Level **aus** (seit
28.12.2026): Es führt Lauf und gebeugten Kopf zugleich, und sie fällt darunter – gemessen in 40 Minuten Beispiel-Level
26-mal, ohne das Netz nie. Die echte Ente hat es ohnehin nicht. Wieder an kommt es, wenn es auf ihr gelernt hat.

*[gemessen]* Tests `micro_duck_roams_on_its_own_with_its_tof`, `micro_duck_plays_ball_as_pollens_brain_does`
(nur Pollens Software, mit v7: steht vor dem Ball, siehe oben),
`micro_duck_plays_with_a_ball_on_its_own` und `micro_duck_goes_for_a_sock_and_bites` (Spielnetz).

### Blick in die Runde (Idle-Look-around)

Zeile für Zeile portiert aus `robotd/src/idle_head.rs`, mit den Standardwerten aus `[idle]`
(`robotd-params`). Er läuft, wenn die Ente still steht, gleich ob autonom, per Logic oder per
Stick:

- **Start:** Kein Twist ist angefordert, der geglättete Twist ist unter 10⁻³, und seit 2 s hat
  niemand den Kopf gesteuert. Dann noch einmal 2 s (`after_s`). Er blendet über 1,5 s ein und aus.
- **Blicke:** Sie schaut irgendwohin, bis ±0,6 rad Gieren, ±0,2 Nicken und ±0,15 Hals. Mit 25 %
  geht der Blick zur Mitte, mit 25 % kippt sie den Kopf neugierig um 0,3 rad. Ein neuer Blick
  liegt mindestens 0,2 rad vom alten entfernt.
- **Bewegung:** Jeder Blick folgt einer Minimum-Jerk-Kurve und dauert 0,3 s plus 1 s pro rad.
  Gehalten wird er 1–3 s. Währenddessen springt der Blick alle 0,4–1,2 s um bis zu 0,08 / 0,05 rad.
- **Lebendigkeit:** Eine langsame Drift von 0,04 rad bei 0,15 Hz liegt auf allen Achsen.
- **Dösen:** Mit der Zeit wird sie ruhiger (Zeitkonstante 90 s, Untergrenze 0,5). Nach 45 s gähnt
  sie etwa alle 90 s: Der Kopf hebt sich 3 s lang um 0,15 rad.
- **Nicht übernommen:** Schnabel und Atmen. Kerns Ente hat keinen Mund-Servo, und das Atmen gilt
  nur für das Steh-Netz. Beides wird wie im Original berechnet, aber nicht angewendet.

*[gemessen]* Test `micro_duck_looks_around_when_left_alone`: In den ersten Sekunden steht der Kopf
still. Danach schwenkt der Blick der Kamera um über 0,2 rad (gemessen 1,1 rad), und die Ente bleibt
stehen.

### Wer fährt

In dieser Reihenfolge, wie beim echten Roboter:

1. Der Stick des Spielers. Die Autonomie pausiert, bis 2 s lang keine Eingabe kam.
2. Ein Logic-Kommando (**Walk**, **Look**).
3. Das autonome Verhalten (an/aus: Details › Walker › Autonomous oder der Knoten
   **Set Autonomous**). Wie `autod` hält es still, solange eine Bewegung läuft, die Ente sich
   setzt oder aufsteht oder gestürzt ist.

Zufall kommt aus einem Generator mit dem Actor als Seed, daher läuft die Ente deterministisch.

### In der Hand (robotd: Pick-up-Erkennung)

Wie robotd (`[pickup]`, seit dem v2-Modell standardmäßig an; duck-control `pickup.rs`, robotd
`pickup.rs`, robotd-design §2.4.2). Pollens Klassifikator `pickup_detector.onnx` (temporales CNN,
8k Parameter) liest jede Regelperiode die letzte Sekunde (50 Zeilen à 63 Merkmale: Gyro,
Schwerkraft, Gelenke minus Home, Gelenkgeschwindigkeiten, Sollwert des vorigen Ticks minus Home,
Ströme, Pause-Flag) und gibt p(gehalten). Kern rechnet das Netz selbst (`parse_onnx_pickup`,
deterministisch, `kern::dm`); Abweichung zu onnxruntime auf Pollens Fixture-Fenstern unter 1e-5
(Test `micro_duck_pickup_detector_matches_onnxruntime`).

- Pause: p > 0,8 für 5 Ticks. Dann läuft kein Netz, die Sollwerte rampen in 300 ms vom letzten
  Sollwert auf `PAUSE_POSE` (die mittlere Standhaltung der Lauf-Policy). `walker_driving` meldet
  `held`.
- Weiter: p < 0,35 für 4 Ticks, frühestens nach 300 ms Pause. Die Netze starten frisch (letzte
  Aktion 0, Tiefpass ohne Anker), wie robotd nach einer Pause.
- Beobachtet wird nur, solange Lauf- oder Stand-Netz die Ente haben: Eine Bewegung, Sitzen,
  Rollschuhe (das Modell kennt keine Räder) oder der Lernende des Lehrers beenden eine Pause und
  leeren das Fenster.
- Ströme: Kern hat keine Servoströme; das ausgelieferte Modell liest diese Spalten nicht (der
  Graph verwirft sie per Gather), Kern füllt 0.

Hochheben in Kern Studio (Play, Ente am Rumpf greifen): Der Griff hält den Rumpf in seiner
Ausrichtung wie eine Hand, statt ihn am Punkt pendeln zu lassen.

**Einstellung** (robotds `[pickup] enabled`): Details › Controller › „Pause when lifted“, im Level
`"pickup"`: `"auto"` (Voreinstellung), `"on"`, `"off"`; am Roboter das Feld „Pause beim Hochheben“ im
Panel (Operation `pickup`). `auto` heißt: an, solange ein Netz von Pollen oder das Stand-Netz der Gangart
alpha die Ente hat, **aus, solange ein Laufnetz von Kerns Lehrer läuft**. In der Gangart alpha mit einem
Lehrer-Netz also: an im Stand (ohne Laufbefehl hat das Stand-Netz die Ente – Pollens `alpha_stand` oder
Kerns `standup_hd1910.onnx`, für beide gemessen), aus unter einem Laufbefehl. Unter der Gangart velstand
mit dem Lehrer-Netz für die HD-1910 ist sie auf `auto` **immer an**: Sie hielt dort keinen von 40 Läufen an,
und ohne sie schwingen die Beine der hochgehobenen Ente 1,37 rad (Abschnitt „velstand für die HD-1910“). Grund: Der Klassifikator ist
auf Pollens Roboter unter Pollens Netzen trainiert. Eine andere Gangart auf einem anderen Servo hält er
gelegentlich für ein Hochheben – und eine laufende Ente, die pausiert wird, fällt um. *[gemessen
13.12.2026]* 40 Läufe von 10 s mit 0,3 m/s nach Pollens Würfen (unten, „Eigenes Laufnetz“): Lehrer-Netz
auf HD-1910 mit Erkennung an: 3 von 40 fälschlich pausiert (Würfe 14, 17, 31), alle drei am Boden;
Pollens Netze auf XL330: 0 von 40. Eine laufende Ente, die hochgehoben wird, läuft deshalb in der Luft
weiter, bis der Laufbefehl endet – das kleinere Übel.

Im Stand muss die Erkennung an sein: *[gemessen 13.12.2026, HD-1910, 0,82 kg]* Am Rumpf in der Luft
gehalten, ohne Laufbefehl, wirft `alpha_stand` ohne sie die Beine umher (jedes Beingelenk 0,5 bis 1 rad,
die Hüftdrehung bis an den Anschlag) – ein Netz, das Boden sucht. Mit ihr gilt die Ente nach 1,1 s als
gehalten, und die Beine stehen (unter 0,09 rad). Nach einem Laufbefehl in der Luft beginnt die Erkennung
neu und braucht länger, gemessen 10,5 s (dauerhaft nach 12,2 s): So lange bewegt `alpha_stand` die Beine
noch. Mit Kerns Aufsteh-Netz für den HD-1910 an Pollens Stelle *[gemessen 17.12.2026]*: ohne Erkennung
1,24 rad, mit ihr nach 1,1 s gehalten und still (0,088 rad), nach einem Laufbefehl in der Luft nach 1,1 s
wieder gehalten. Am Boden pausiert sie den Stand nicht
fälschlich: 30 s Stehen und zehn Wechsel zwischen Stehen und Laufen ohne eine Pause, und alle 40 Würfe
kommen mit ihr hoch (Tests `micro_duck_held_in_the_air_is_held_and_its_legs_are_still`,
`micro_duck_stands_quietly_and_changes_between_standing_and_walking`).

*[gemessen]* Test `micro_duck_pauses_in_the_hand_and_walks_when_put_down`: 20 s autonom ohne eine
falsche Pause; 15 cm hochgehoben pausiert sie nach etwa 0,5 s und bleibt pausiert; abgesetzt
läuft sie weiter und fällt nicht.

*[gemessen]* Test `micro_duck_roams_on_its_own_with_its_tof`: In einem 1,5 × 1,5 m großen Raum
(echte Größe) mit einer Kiste erkundet die Ente in 45 s die Fläche. Sie wendet vor den Wänden und
fällt nie.

### Eigenes Laufnetz: Lehrer-Netz läuft, das Aufsteh-Netz steht auf

Ein Laufnetz aus Pollens Laufrezept (`velocity`, docs/lehrer.md) lernt kein Aufstehen: Seine Episoden
beginnen stehend und enden beim Sturz. Auf der Ente läuft es deshalb als **`alpha_walking.onnx` der
Gangart `alpha`**: Unter einem Laufbefehl hat das Lehrer-Netz die Ente, ohne Befehl (Twist ≤ 0,05)
`alpha_stand.onnx` – das Netz aus Pollens Aufsteh-Rezept (docs/lehrer.md, Abschnitt 11), das sie
aus jeder Lage aufrichtet: auf Pollens Ente Pollens eigenes, auf der HD-1910-Ente seit 17.12.2026 das vom
Lehrer ab Pollens Netz für sie weitertrainierte (`kern/policies/standup_hd1910.onnx`). Die Sturzbehandlung
des Daemons (unten) hält den Laufbefehl während Fall, Landung und Aufstehen auf null, also bei `alpha_stand`.

Auf der echten Ente ist das die Voreinstellung (seit 27.12.2026 wieder, wie bei der simulierten: „Eine Ente, überall“):
`kern_robotd` startet in der Gangart `alpha` und trägt beide Netze in sich (docs/roboter.md, „Laufen“: Vorrang einer Datei unter `--policies`, Herkunft im
`hello`).

### velstand für die HD-1910: ein Netz läuft, steht und steht auf

*[gemessen 18.12.2026]* Seit 18.12.2026 hat die HD-1910-Ente ein velstand des Lehrers
(`kern/policies/velstand_hd1910.onnx`): Lauf `d8e78f8d`, Runde 3500, nach Pollens velstand-Rezept, vom
Läufer der Ente aus und mit Pollens `alpha_stand` als Aufsteh-Lehrer (docs/lehrer.md, Abschnitt 12). Es ist
das Netz der Gangart `velstand`, in `kern_robotd` wie im Studio und im Spiel (`kRobotNetworks`; bis 27.12.2026 die
Voreinstellung des Daemons – mit dem schweren Kopf der gebauten Ente kippt es nach hinten, docs/eigene-ente.md). mags Prüfung (`kern_lehrer --eval … --task velstand --profil
hd1910 --masse 0,82`, hier nachgerechnet, Zahl für Zahl gleich): steht still, 0,219 m/s bei 0,3, 1,43 rad/s
bei 0,8, 0 Stürze in 32 gestreuten Episoden; aus Bauch-, Rücken-, Sitz-, Stand- und Seitenlage auf
(Rücken nach 1,1 s), 64 von 64 gestreuten Episoden.

Unter dem Regler des Daemons (Aktionsskala und Filter des Roboters, Motormodell HD-1910, 0,82 kg; Tests
`micro_duck_walks_stands_and_gets_up_on_the_lehrers_velstand` und
`micro_duck_on_the_lehrers_velstand_stands_quietly_and_is_held_in_the_air`):

| | gemessen |
|---|---|
| 40 Würfe wie Pollens Stresstest: oben | 40 von 40 (meist binnen 1,1 s, höchstens 4,1 s) |
| danach 0,3 m/s Befehl, 8 s | 40 von 40 aufrecht, 0,217–0,219 m/s |
| Pause beim Hochheben unter dem Laufen | 0 von 40 Läufen angehalten (mit `auto` wie mit `on`) |
| nach einem Stoß (fünfmal das Training) wieder oben | 40 von 40 (höchstens 4,8 s) |
| 30 s Stehen ohne Befehl | aufrecht (1,000), 2 mm Drift, Beine höchstens 0,035 rad |
| zehnmal Stehen ↔ 0,3 m/s | aufrecht nie unter 0,996 |
| in der Hand, ohne Befehl, Pause an | gehalten nach 4,4 s, Beine 0,113 rad; unter 0,1 m/s Befehl gehalten (0,033) |
| in der Hand, Pause aus | Beine 1,37 rad |

Andere Gewichte, dieselbe Prüfung (`--masse`, gemessen 19.12.2026): 0,75 kg PASS (1 Sturz von 32,
63 von 64 auf), 0,82 kg PASS (0 von 32), 0,90 kg PASS (2 von 32, 63 von 64), 1,00 kg **FAIL** (3 von 32
Stürzen beim Laufen; Aufstehen weiter aus allen Lagen). Wiegt die gebaute Ente über 0,9 kg, braucht sie ein
Nachtraining mit ihrem Gewicht (docs/eigene-ente.md, Schritt 6).

Der Regler, wie `kern_robotd` ihn mit Sensoren füttert (`set_walker_feed`), gibt mit diesen Netzen
dieselben Ziele wie ungefüttert, unter velstand wie unter alpha (Test
`micro_duck_controller_fed_as_kern_robotd_on_the_hd1910_duck_commands_the_same`: 300 Takte, Unterschied 0).

Darum ist die Pause beim Hochheben auf `auto` unter velstand an (unter alpha nur im Stand, siehe „In der
Hand“). Pollens velstand auf derselben HD-1910-Ente lief unter diesem Regler 0,118–0,133 m/s. An echter
Hardware ist das alles ungeprüft.

### Eine Ente, überall

Die Ente im Beispiel-Level „Micro Duck“, die aus dem Content Drawer und die echte sind **dieselbe**: die gebaute
(`game::kBuiltDuck`, `hd1910-heavy`): HD-1910-Servos, 0,782 kg gewogen, der Kopf 380 g mit dem Schwerpunkt 5 mm hinter und
5 mm über dem des Modells (geschätzt, bis er gewogen ist; dieselben Zahlen wie im Training, `kern/servos/hd1910-chris.json`,
ein Test hält beide gleich). Sie läuft auf denselben Netzdateien, in derselben Gangart (alpha) und mit derselben
Aktionsverarbeitung (`actions: robot`) wie unter `kern_robotd`:

| Rolle | Datei in `kern/policies` |
|---|---|
| Laufen (`alpha_walking`) | `velocity_hd1910.onnx` |
| Aufstehen und Stehen (`alpha_stand`) | `standup_hd1910_heavy.onnx` |
| ein Netz (`velstand`, wählbar) | `velstand_hd1910.onnx` |

Welche Datei welche Rolle hat, steht an einer Stelle: `kRobotNetworks` in `walker_policy.cpp`.
`tools/microduck_netze.py --check` (CI) bricht den Bau ab, wenn der Daemon andere Dateien trägt oder das Studio eine davon nicht
lädt. Besteht ein besseres Netz seine Prüfung, wird es dort eingesetzt und die simulierte und die echte Ente haben es mit
derselben Version. Was nur die echte hat: ein Netz, das jemand aus einer Datei auf sie spielt (es gilt auf dieser Ente vor
dem eingebauten).

*[gemessen 27.12.2026, simuliert]* Tests `the_built_duck_is_the_same_one_everywhere`, `the_built_duck_gets_up_stands_and_walks`
(40 Würfe in beliebiger Lage: 40 von 40 oben, 40 von 40 laufen mit 0,246 m/s bei 0,3, nach dem Stoß 40 von 40 wieder oben)
und `the_example_levels_duck_lives_on_its_own_networks` (40 Minuten Beispiel-Level ohne Sturz; ohne die Spielschicht
`play.onnx`, unter der sie fällt); Pollens Bewegungen (Sitzen, Aufheben, Schüsse, Rolle) enden auf ihr
alle stehend. An der echten Ente ist es nicht geprüft.

Das Studio trägt die zwei Netze, auf denen sie läuft, in seiner Seite (`tools/build_studio.sh`), ein gepacktes Spiel die
seiner Enten (`packageText`, `networks`): Beide laufen auch als Datei ohne Server.

Ein gespeichertes Level behält die Ente, mit der es gespeichert wurde; ein Level ohne Angabe hat Pollens (`xl330`). Umstellen:
Details › Player Controller › Robot. Die Ente mit Rollschuhen ist Pollens (deren Netz ist für XL330).

### Der Roboter eines Levels (`ControllerComponent::servos`)

Welche Ente ein Level hat, legt **ein** Feld fest: Details › Player Controller › **Robot** (`components.controller.servos`
im Level). `hd1910-heavy` ist die gebaute Ente (oben), `hd1910` eine mit Feetech-HD-1910-Servos und dem Kopf des
Modells, `xl330` Pollens Micro Duck. Die Wahl setzt alles, was zu diesem Roboter gehört, auf einmal
(`set_duck_robot`): das Servomodell an jedem Gelenk (`hd1910-m6`), Gewicht und
Trägheit dort, wo die Servos sitzen (0,82 kg, solange die Ente nicht gewogen ist), die Verzögerung des
Busses, die Gangart. Zurück bleibt nichts davon übrig. Der Roboter läuft auf den Netzen, die für ihn
trainiert sind (`walker_policy_of`, `kRobotNetworks` in `walker_policy.cpp`; das Studio lädt sie aus
`kern/policies`):

| Rolle | `xl330` | `hd1910` |
|---|---|---|
| ein Netz (`velstand`) | Pollens `velstand.onnx` | Kerns `velstand_hd1910.onnx` |
| Laufen (`alpha_walking`) | Pollens | Kerns `velocity_hd1910.onnx` |
| Aufstehen und Stehen (`alpha_stand`) | Pollens | Kerns `standup_hd1910.onnx` (solange seine Datei nicht geladen ist: Pollens) |

Ein neues bestandenes Netz für einen Roboter kommt in `kern/policies` und in diese Tabelle; Studio, Spiel und
`kern_robotd` nehmen dann dasselbe. Test `studio_a_duck_becomes_the_robot_with_its_servos_and_networks`.

### Das Gehirn einer Ente (Details › Walker › Brain)

Voreingestellt läuft eine Ente auf den Netzen ihres Roboters (Tabelle oben): für die gebaute Ente die zuletzt bestandenen,
dieselben, die `kern_robotd` auf der echten Ente fährt. Unter Details › Walker lässt sich je Rolle ihrer Gangart ein
anderes Netz wählen:
- Gangart alpha: „Brain: walking“ und „Brain: standing and getting up“
- Gangart velstand: „Brain: the one network“

Zur Wahl stehen die Netze, die Kern für diese Rolle trägt (`walker_network_choices` in `walker_policy.cpp`: Kerns
bestandene und Pollens). Die erste Wahl ist immer die des Roboters und nennt ihre Datei. Ein gewähltes Netz steht im Level
(`walkingNetwork`, `standupNetwork`, `velstandNetwork` am Controller). Es fährt die Ente in der Welt
(`walker_policy_chosen`; `GameWorld::walker_network_file` sagt, welches sie gerade fährt), und die Seite lädt seine Datei.
Ein anderer Roboter setzt die Wahl zurück. Das letzte Netz eines Laufs auf mag probiert der Lehrer aus („Earlier runs“ →
„Try the network on the duck“). Test `studio_a_duck_walks_on_the_brain_chosen`.

### Gewicht und Schwerpunkt einer Ente (Details › Weight and centre of mass)

Ist eine Ente ausgewählt (auch nur ein Bein von ihr), zeigt Details einen Abschnitt mit vier Reglern:

- ihr ganzes Gewicht (g)
- was davon der Kopf mit Hals und Schnabel wiegt (g)
- wo dessen Schwerpunkt sitzt, nach vorn und nach oben (mm vom Modell)

Darunter steht, wo der Schwerpunkt der ganzen Ente im Stand liegt. Jeder Regler hat den Wert ihres Roboters als
Zurücksetzen. Ein eigener Wert steht im Level (`robotMass`, `robotHead`, `robotHeadForward`, `robotHeadUp` am Controller),
und zwar nur, wo er vom Roboter abweicht. Ein anderer Roboter setzt die Werte zurück.

Die Werte gehen über `set_duck_build` auf die Körper, nach demselben Gesetz, mit dem das Training eine Ente baut
(`set_micro_duck_servos`): Masse, Schwerpunkt und Trägheit jedes Glieds. Box3D rechnet damit wie mit jedem Körper.
Was mehr in den Kopf geht, fehlt dem Rumpf. Einen Kopf, den die Ente nicht tragen kann, weist der Editor ab
(`duck_head_fits`).

Im Viewport zeichnet der Editor den Schwerpunkt der ausgewählten Ente über sie: eine magentafarbene Kugel für die ganze
Ente, mit einem Lot auf den Boden (über den Sohlen steht sie, daneben fällt sie), und eine weiße für den Kopf. Beide sind aus
den Körpern berechnet, wie sie gerade liegen, also auch in Simulate und Play. So zeigt sich mit Play, ob die Ente mit
diesen Werten steht oder fällt. Test `studio_a_duck_gets_its_own_weights`.

„Train a fresh network for this duck on mag“ unten im Abschnitt öffnet den Lehrer, eingestellt auf diese Ente:
- ihre Servos (die gebaute Ente ist auf mag das Profil `hd1910-chris`)
- Gewicht, Kopf und dessen Schwerpunkt, wie sie hier stehen (`robotMass`, `robotHead`, `robotHeadForward`, `robotHeadUp`)
- das Rezept ihrer Gangart: alpha Laufen, velstand das eine Netz
- frisch, nicht von einem früheren Lauf weiter

Start drückt man selbst. Geprüft wird wie jedes Training (`kern_lehrer --eval`). Ein bestandenes Netz kommt über
`kern/policies` und `kRobotNetworks` auf die echte Ente. Der Browsertest `studio_e2e` geht diesen Weg bis zum Auftrag
an mag.

*[gemessen 13.12.2026]* Pollens Stresstest (40 Würfe aus 0,5 m, beliebige Lage, ein Seed), Regler wie am
Roboter (`actions: robot`), danach 10 s Laufbefehl 0,3 m/s, dann ein Stoß von 1,5 / 0,8 m/s (fünfmal der
des Trainings):

| | Lehrer-Netz + `alpha_stand`, HD-1910, 0,82 kg | Pollens `alpha_walking` + `alpha_stand`, XL330 |
|---|---|---|
| oben nach dem Wurf (2 s aufrecht, binnen 40 s) | 40 von 40 | 40 von 40 |
| läuft 8 s aufrecht | 40 von 40 mit 0,237–0,240 m/s (Erkennung „in der Hand“ auf `auto`; an: 37) | 40 von 40 mit 0,13 m/s |
| nach dem Stoß wieder oben, ohne Laufbefehl | 40 von 40 | 40 von 40 |
| nach dem Stoß wieder oben, Laufbefehl gehalten | 0 von 40 | 0 von 40 |

*[gemessen 17.12.2026]* Derselbe Test mit Kerns Aufsteh-Netz an Pollens Stelle (`standup_hd1910.onnx`, so
trägt es `kern_robotd`): oben nach dem Wurf 40 von 40, läuft 8 s aufrecht 40 von 40 mit 0,238–0,241 m/s
(`auto`), nach dem Stoß wieder oben 40 von 40. Mit der Erkennung „in der Hand“ fest an pausiert sie die
laufende Ente in 8 der 40 Läufe (Würfe 6, 7, 8, 9, 10, 18, 20, 28; mit Pollens `alpha_stand` waren es 3) –
`auto` bleibt die Voreinstellung. In der Hand gehalten, ohne Befehl: nach 1,1 s gehalten, die Beine still
(weiteste Bewegung eines Beingelenks 0,088 rad; ohne Erkennung 1,24 rad) – die Erkennung beobachtet auf
`auto` weiter, solange das Stand-Netz die Ente hat, auch Kerns eigenes (`walker.cpp`; Test
`micro_duck_held_in_the_air_is_held_and_its_legs_are_still`). Nach einem Laufbefehl in der Luft ist sie nach
1,1 s wieder gehalten (mit Pollens `alpha_stand`: 10,5 s). Pollens Bewegungen danach (Sitzen, Aufheben,
Schüsse, Rolle) enden alle stehend (`micro_duck_moves_of_pollens_set_on_the_hd1910`). Die Zeile „Laufbefehl
gehalten“ ist mit dem neuen Netz nicht neu gemessen.

**Das Tempo.** Bei 0,3 m/s Befehl läuft das Lehrer-Netz 0,24 m/s, Pollens `alpha_walking` in Kern
0,13 m/s. Das ist kein Fehler des Trainings und keiner von Kern: Pollens eigene Auswertung nennt für
`alpha_walking` in ihrem Simulator „0.4 m/s → 0.17 achieved“ (`microduck_rl/docs/velstand_policy.md`,
v8 sim eval) – 43 % des Befehls, bei 0,3 also 0,128 m/s, was Kern für dasselbe Netz misst (0,125 bis
0,133). Das Rezept belohnt das Tempo, erzwingt es nicht; das Lehrer-Netz hält 80 % des Befehls.

Die letzte Zeile der Tabelle ist Pollens Regler, nicht das Netz: `control.rs` gibt die Ente dem Stand-Netz nur
unter der Befehlsschwelle. Wer die Ente mit gehaltenem Knüppel umwirft, lässt los – dann steht sie auf.
Die Netze sind `kern/policies/velocity_hd1910.onnx` (Runde 19 500 des Laufs auf mag) und
`standup_hd1910.onnx` (Runde 5000 des Laufs `c921d396`); Test
`micro_duck_walks_and_gets_up_on_the_lehrers_networks`. An echter Hardware ungeprüft.

### Start im Liegen

*[gemessen 26.12.2026, simuliert]* Der Daemon führt eine aufrechte Ente beim Start eine Sekunde lang in die Grundpose. Eine
liegende presste das mit Beinen und Kopf gegen den Boden. Das velstand der HD-1910 braucht es nicht: Es steht aus Bauch-,
Rücken-, Sitz- und Seitenlage direkt auf. Ab 37° Neigung hält der Daemon die Gelenke darum nur, wo sie sind, bis die IMU
bereit ist (`driving`: `lying`), dann hat das Netz die Ente.

Er hält außerdem jedes Ziel im Bereich des Modells, wenn die Kalibrierdatei keinen nennt. Den Netzen schadet das nicht
(`kern_lehrer --eval`, HD-1910, ohne und mit): velstand 0,219 m/s und 1,43 rad/s, 0 von 32 Stürzen, auf 64 und 63 von 64;
Laufen 0,241 m/s, 0 von 32; Aufstehen 64 von 64.

### Sturz (robotd: `limp_fall` und der Aufsteh-Wächter)

Das Aufstehen selbst ist Pollens Laufnetz, unverändert. Es ist ein guter Aufsteher aus der Ruhe und
ein schlechter aus dem Sturz, und aus der Rückenlage bleibt es manchmal auf halbem Weg in einer Pose
stehen, aus der es nicht mehr herauskommt – am echten Roboter wie in Kern. Pollens Antwort darauf
steht nicht im Netz, sondern im Daemon des Roboters; Kern hat sie von dort, Zeile für Zeile:
`pollen-robotics/microduck` @ `600d1236` (`tools/referenz/quelle.json`), `robotd/src/main.rs`
(`LimpFall`, `Landing`, `StandUp`, `Parked`), `duck-control/src/fall.rs` (`FallPredictor`), Werte aus
`robotd-params/src/lib.rs` und `deploy/robotd.toml`. Code: `src/game/walker.cpp`, im 50-Hz-Takt.

1. **Fallen sehen, bevor sie liegt** (`FallPredictor`). Scharf, sobald die Ente 200 ms innerhalb von
   26° Neigung gestanden hat (Schwerkraft z ≤ −0,90). Löst aus, wenn sie über diese Neigung hinaus
   ist, weiter kippt (Rate von Schwerkraft-z aus dem Gyro) und die Hochrechnung über 300 ms die
   Sturzgrenze −0,5 überschreitet – 60 ms lang. Nicht während einer Bewegung, im Sitzen oder wenn sie
   schon liegt.
2. **Weich landen** (`limp_fall`). Die Servos bekommen als Ziel, wo sie gerade stehen, bei einem
   Viertel der Verstärkung (P-Gain 50 statt 200). Das endet, wenn das Gyro 200 ms unter 1 rad/s
   bleibt, spätestens nach 1,5 s.
3. **Zurück in die Stehpose** (`limp_pose`). Von dort, wo sie liegt, in 0,6 s linear in die
   Grundpose, bei Verstärkung 160. Dann bekommt das Netz die Ente zurück, frisch angesetzt
   (keine alte Aktion in der Beobachtung, kein alter Tiefpass-Anker).
4. **Aufsteh-Wächter** (`StandUp`). Immer wenn das Netz die Ente übernimmt, hat es 3 s, sie
   aufzurichten (200 ms innerhalb von 26°). Sonst: noch einmal Schritt 3, bis zu dreimal.
5. **Geparkt** (`Parked`). Danach hält die Ente steif die Grundpose, das Netz ist aus – bis jemand
   sie auf die Füße stellt (aufrecht und still, 1 s).

Während 2, 3 und 5 ist das Laufkommando null, und die „In der Hand“-Erkennung ruht. Der Lernende des
Lehrers und Pollens Simulator-Skript (Referenzvergleich) haben den Roboter ohne Daemon: Für sie gibt
es nichts davon, der Trainer rechnet wie zuvor (Fingerabdruck unverändert).

*[gemessen]* Test `micro_duck_thrown_down_any_way_gets_up_again`: 40 Würfe aus 0,5 m in zufälliger
Lage, fester Startwert, je bis zu 20 s (echt). Vor der Portierung blieben 3 liegen (zweimal hing das
Laufnetz, einmal hielt die „In der Hand“-Erkennung die liegende Ente für gehalten), danach 1.
Test `micro_duck_falls_limp_and_is_posed_back_to_standing`: am Kopf umgestoßen wird sie weich,
bevor der Daemon „gestürzt“ meldet, wird in die Stehpose gefahren und steht 2 s (echt) nach dem Stoß
wieder; Laufen löst nichts aus.

**Was liegen bleibt, und warum es so bleibt** (beides ist Verhalten des Originals):
- Hält die „In der Hand“-Erkennung eine liegende Ente für gehalten, pausiert das Netz, bis der
  Detektor selbst loslässt. So auch bei Pollen: Die Erkennung läuft, während das Netz die Ente
  aufstellt, und nichts anderes beendet eine Pause. Modell und Logik sind dieselben (die Modelldatei
  ist bitgleich; die Servoströme liest das Modell nicht – nachgerechnet). Ob der echte Roboter im
  Liegen ebenso oft „gehalten“ meldet, kann nur er zeigen.
- Fällt die Ente im Sitzen um, fährt das Sitz-Netz weiter, bis jemand Sitzen/Aufstehen drückt.
  robotd nimmt den sitzenden Roboter ausdrücklich aus Fall-Ablauf und Wächter aus. Auf ebenem Boden
  kippt die sitzende Ente nicht von selbst (60 s gemessen).

**Nicht portiert:** autods eigener Wächter (`autod/src/getup.rs`: nach 5 s das Netz 2 s abschalten,
einmal neu versuchen, dann Drehmoment aus und um Hilfe rufen). robotds Wächter greift vorher und
gilt für jede Ente, nicht nur die autonome.

### Der Körper von außen: eine Ente in den Zustand einer anderen setzen

Für den Zwilling der echten Ente (`docs/roboter.md`) lässt sich eine simulierte Ente dorthin setzen, wo eine andere
ist, und mit deren Befehlen weiterrechnen:

- `GameWorld::WalkerBody`: Rumpf (Ort, Lage, Geschwindigkeit seines Ursprungs, Drehrate) und die 14 Gelenke mit ihren
  Geschwindigkeiten, in den Einheiten von `WalkerProbe`. `walker_body` liest ihn, `set_walker_body` setzt ihn: jedes
  Glied dorthin, wo die Gelenkwinkel es haben, bewegt, wie der Rumpf und die Gelenke es sagen; die Rotoren der Servos
  übernehmen die Gelenkgeschwindigkeit (`physics::World::restart_joint` – die Geschwindigkeit des Rotors ist ein
  eigener Zustand des Gelenks). Was den Servos befohlen wurde, bleibt: Der Körper ist ein anderer, nicht die
  Vergangenheit.
- `set_walker_targets`: Die Servos nehmen die gegebenen Ziele (wie `WalkerOutput::target`) durch ihre Verzögerung,
  mit dem P der Firmware als Anteil des laufenden; kein Netz rechnet, nichts vom Daemon.
- `walker_support`: worauf die Ente ruht – der tiefste Punkt von allem, was den Boden berührt, allein aus Lage und
  Gelenken, und wie er sich gegen den Rumpf bewegt. Eine Ente, die nur IMU und Encoder kennt, ist dort, wo ihr
  Auflagepunkt war, plus wie er sich unter ihr bewegt hat.
- `set_walker_figure`: eine Ente, die nur gezeigt wird (kinematische Körper, keine Gelenke, kein Regler), in einen
  solchen Körper gestellt.

Gemessen (Tests `micro_duck_twin_*`, HD-1910-Ente, 0,82 kg, Kerns velstand): In den Körper einer laufenden Ente
gesetzt, liest eine zweite Ente dasselbe (Gelenke auf 2e-5 rad, Geschwindigkeiten auf 1e-6 rad/s). Alle 25 Takte neu
gesetzt und mit denselben Zielen gefahren, weicht sie höchstens 8,8 mrad in den Gelenken und 12,9 mrad in der Lage ab
(nach einem Takt 2,3 mrad) – so viel trägt der nicht übernommene Zustand der Servos und der Kontakte bei. Der Ort aus
dem Auflagepunkt allein: im Stand 0,33 mm in der Höhe, im Lauf höchstens 2,1 mm; nach 0,55 m Laufen und Drehen 9 mm
daneben (1,6 %).

## 10. Blueprint-Knoten (Kategorie Robots)

| Knoten | Wirkung |
|---|---|
| Walk | Twist wie das Gamepad (vorwärts bis 0,4 m/s, seitwärts 0,3 m/s, drehen 57 °/s); Dauer 0 = bis zum nächsten Walk |
| Look | Kopf gieren / nicken (Kamera und ToF schauen mit) |
| Set Autonomous | eigenes Verhalten an / aus |
| Quack | Quaken mit Nicken |
| Robot ToF | Hindernis gesehen, Entfernung, Richtung, freie linke / rechte Hälfte |
| Robot Camera Sees | ein Actor im Bild: sichtbar, Richtung, Entfernung |
| Robot State | Verhalten (Chill, Wander … Driven, Logic), gefallen, Geschwindigkeit |
| Robot Move | eine Bewegung des Sets: sit, pick, kick_left, kick_right, roulade, Kerns jump – oder eine Bewegung, die der Lehrer dem Level beigebracht hat, unter ihrem Namen (`docs/keyframe-lehrer.md`) |
| Robot Beak | Schnabel auf (1) / zu (0) |
| Pet Robot | eine Hand auf der Ente für n Sekunden (Petted) |
| Robot Hears | eine Stimme (sie antwortet) oder ein Geräusch (sie schreckt aus dem Dösen) |
| Robot Holds Something | der Mund-Encoder: etwas steckt im Schnabel |

Vorlage **Robot: walk and turn away with its ToF** (Templates im Blueprint-Editor): Die Ente
läuft per Logic und dreht weg, sobald der ToF etwas näher als 1,6 m sieht.

## 11. Aussehen und Kollision

- **Meshes:** Pollens STL-Modelle aus microduck_rl, von `tools/micro_duck_import.py` vereinfacht,
  pro Glied zusammengeführt und quantisiert (`third_party/microduck/micro_duck_meshes.inc`,
  CC BY-NC-SA 4.0, nicht kommerziell).
- **Mund:** Der Unterschnabel (Kiefer und weiches Polster) ist ein eigenes Glied am Mund-Servo.
  - Bereich wie im Daemon: −5° (gegen das Polster gedrückt) bis 30°.
  - Die Drehachse geht durch die Augen des Kiefer-Meshes.
  - Masse und Trägheit stammen aus den Meshes (PLA 1,24, TPU 1,21 g/cm³) und sind vom Kopf
    abgezogen.
- **Kollision wie in MuJoCo:** jedes kollidierende Teil eine konvexe Hülle, aus dem Import
  (`src/game/micro_duck_model.inc`).
  - Sohlen: Reibung 1, Priorität 1 (Training, `FULL_COLLISION`).
  - XL330-Gehäuse: wie im Training (`condim` 1, Reibung 1; MuJoCo mischt mit dem Boden: es haftet).
  - Schnabelpolster: Reibung 1. Sie greifen.
  - Was in Pollens Testszene (`scene.xml`, `robot_groundcontact.xml`) außer den Sohlen den Boden
    berührt: Akku (`np_f970`), Hüften, Beine, die beiden Kopfschalen und der Kieferrahmen (auf dem
    Mund-Glied) - jedes Teil seine eigene Hülle, Reibung 1 (MJCF). Darauf liegt eine gestürzte
    Ente. In Kerns `scene`-Ente berühren Rumpf, Kopf und Mund die Ente selbst nie (sie umschließen
    die Servos ihrer Nachbarn), die Hüften und Beine schon; in Pollens Testszene stoßen alle acht
    einander an (wie Kerns `standup`-Ente, oben).
  - Alle diese Teile berühren nach MuJoCos Kontaktgesetz, jedes Glied mit seiner Punktmasse
    (`body_invweight0`), gegen den Boden und gegeneinander. Gegen ein bewegliches Ding ohne dieses
    Gesetz (Socke, Ball) ist es Box3Ds eigener Kontakt: Kern löst die weichen Zeilen nicht mit dem
    leichten Ding zusammen, und der Kieferrahmen ging durch die Socke (Box3D-Patch, `KERN: soft
    contact`).
  - Auf flachem Boden stehen Sohlen, Reifen und die Teile der Testszene auf den Punkten, die MuJoCo
    findet (`kern/third_party/microduck/mujoco_constants.json`): meist einem, auf dem ein liegender
    Kopf kippeln kann.
- **Selbstkollision (Lauftraining, `micro_duck_actors(…, soles_only)`).** Was Pollens
  Laufrezept kollidieren lässt, gerechnet (`tools/referenz/kollisionen.py`: Pollens
  `microduck_constants.py` und mjlabs `CollisionCfg.edit_spec` laufen selbst, MuJoCo 3.10.0 übersetzt
  das Modell, die CI rechnet es bei jedem Lauf):
  - Das Rezept nimmt `MICRODUCK_WALK_ROBOT_CFG`, also `robot_walk.xml`: 75 Geome, 73 ohne Namen.
    Fünf kollidieren: die zwei Sohlen (`contype` 1) und drei Druckteile der Klasse
    `self_collision_only` (`contype` und `conaffinity` 2) – der Akkuhalter am Rumpf (`power_support`)
    und die beiden Unterschenkel (`leg`).
  - mjlabs `FULL_COLLISION` ändert daran nur die Priorität der Sohlen (0 → 1). Sein
    `disable_other_geoms` soll jedes andere Geom abschalten, aber die anderen haben keinen Namen, und
    `spec.geom("")` findet genau eines: ein Lager am Rumpf, das ohnehin nicht kollidiert.
  - Den Boden berühren also die beiden Sohlen und sonst nichts. Von den eigenen Teilen stoßen
    aneinander: Akkuhalter und linker Unterschenkel, Akkuhalter und rechter Unterschenkel, die beiden
    Unterschenkel, die beiden Sohlen – jedes Paar mit Reibung 1, `condim` 3. Alles andere geht
    durcheinander: ein Fuß durch die Hüfte, ein Oberschenkel durch den Rumpf.
  - Bis 14.12.2026 stand hier, im Laufrezept berührten nur die zwei Sohlen etwas. Das war aus
    `disable_other_geoms` gelesen, nicht gerechnet.

  Kerns Trainingsente hat diese Paare, wie Pollen sie hat (Reibung 1; der Akkuhalter berührt wie bei
  Pollen nur die Unterschenkel), und sie hat mehr: ihre übrigen gedruckten Teile und Servogehäuse als
  Hüllen, die einander und die Sohlen berühren, nie den Boden – der echte Roboter kann einen Fuß nicht
  durch die Hüfte führen (`src/game/micro_duck_self.inc`, aus Pollens Modell
  `robot_allcollisions_backlash.xml` und `robot_walk.xml` mit `tools/micro_duck_self_collision.py`):
  66 Hüllen auf allen 15 Gliedern, Kopf und Hals eingeschlossen, nur die untere Schnabelhälfte nicht
  (Pollens Modell gibt ihr keine); MuJoCos Kontaktgesetz. Kerns eigene 63 Hüllen sind reibungsfrei;
  trifft eine davon einen Unterschenkel, gilt dessen Reibung (MuJoCos Mischung, die größere).
  - Box3D nimmt nur Hüllen an, deren jede Fläche mindestens 5 mm (Box3D-Einheiten, Ente ×4) breit
    ist: echte 1,25 mm. Dünnere Teile (Versteifungsplatten, Platinen) werden quer zu ihrer
    dünnsten Richtung in 0,1-mm-Schritten aufgedickt, bis jede Fläche 1,6 mm hat - um höchstens
    0,8 mm (die Platine des Hats); der Test
    `micro_duck_in_training_does_not_go_through_itself` prüft, dass keine Hülle verworfen wird.
  - Nie gegeneinander: Eltern und Kind (MuJoCos Regel), Pollens eigene Ausnahme (Hals / Kiefer), und
    Glieder, deren Teile sich in der Home-Pose bis auf 1 mm nähern - gerechnet: keine.
  - Der Akkuhalter kam am 14.12.2026 dazu. Bis dahin fehlte er Kern, und die Unterschenkel waren
    reibungsfrei: Der Import nahm nur Geome der Klasse `collision`. Gemessen, was das ausmachte
    (`kollisionen.py --raum`, 3000 zufällige Posen eines Beins über seine ganzen Gelenkbereiche): In
    7,1 % steckt der Unterschenkel in der Hülle des Akkuhalters. In keiner davon war der Weg in Kern
    frei – dort überlappen schon Rumpfschale oder Akku mit dem Unterschenkel (121 und 38 von 213
    Posen), und in den Posen, die Kerns übrige Teile zulassen, bleibt der Unterschenkel dem Halter
    mindestens 0,77 mm fern. Der Halter hält das Bein also dort auf, wo Kerns Schale und Akku es
    schon aufhielten; neu ist die Reibung zwischen Akkuhalter, Unterschenkeln und was sie berühren.
  - Was der Boden sieht, bleibt Pollens: nur die Sohlen. Die Belohnung `self_collisions` zählt die
    Paare eigener Glieder, die sich berühren, mit allen ihren Hüllen – Sohlen und gedruckte Teile.
    Pollens Sensor zählt die Kontakte zwischen den kollidierenden Geomen seines Modells (Teilbaum
    `trunk_base` gegen sich selbst): Akkuhalter, Unterschenkel und Sohlen. Kern zählt dieselben
    Paare und dazu seine eigenen. Gemessen
    (8.12.2026, `kern_lehrer --eval`, 32 gestreute Episoden): Netz 2076 des Laufs ohne diese Strafe
    berührte sich in 506 Ticks, 429 davon aufrecht beim Gehen (Pollens velstand: 168, 127 aufrecht).
  - Die Teile kosten auf mag etwa 6 % Rechenzeit beim Sammeln (9,7 statt 9,1 s je Runde mit
    4096 Enten, 41 Hüllen).
  - Kerns eigene Hüllen sind eine Abweichung von Pollens Rezept mit Absicht: Ein Netz, das nur
    läuft, weil seine Beine durch Hüfte oder Rumpf gehen, liefe auf dem echten Roboter nicht.
- *[gemessen]* Die Sohlen stehen 0,3–0,4 mm im Boden, im Stand wie in Pollens Simulator (mit der
  Kraft gewichtet 0,36 / 0,31 gegen 0,38 / 0,32 mm). Früher waren die Sohlen Quader aus den
  Mesh-Maßen und standen 2,8 mm (echt) zu tief, deshalb schwebte die sichtbare Sohle.

## 12. Alle Bewegungen (Policy-Set, `manifest.json`)

Kern lädt dieselben `.onnx`-Dateien wie der Roboter (`third_party/microduck/`, Apache-2.0).
`velstand.onnx` ist eingebaut, die anderen lädt der Editor aus `editor/microduck/`.
`WalkerPolicy` liest das ONNX-Format selbst (rsl_rl-Actor: Normalisierer, dann Gemm und ELU). Ein Netz, dessen
Attribute etwas anderes verlangen (Gemm ohne `transB`, ELU mit anderem `alpha`), lehnt es ab. Gegen onnxruntime 1.24 an je
500 zufälligen Beobachtungen: höchstens 6·10⁻⁵ Unterschied bei Ausgaben bis 123 (elf Netze, 26.12.2026).

Die Ablaufsteuerung folgt `robotd/src/control.rs`:

- Vorrang: Skill > Ground Pick > Sitzen/Aufstehen > Laufen.
- Ein Move zur Zeit, aus dem Sitzen keiner.
- Die Fenster laufen vor der Inferenz ab.
- Die Rückmeldung der letzten Aktion teilen sich alle Netze.

| Move | Netz | Kommando | Taste | Pad | Touch |
|---|---|---|---|---|---|
| Laufen | `velstand.onnx` (oder `alpha_walking` + `alpha_stand` unter Twist 0,05: Details › Walking network) | Twist, Kopf | W A S D | linker Stick | MOVE |
| Sitzen / Aufstehen | `alpha_sitstand.onnx` | Posture-Flag in vx (1 sitzen, 0 stehen); 2 s Sitzen, 1 s Aufstehen | 1 | B | SIT |
| Socke aufheben | `alpha_ground_pick.onnx` | Phase cos/sin(2π·φ), Periode 4 s, Ende bei φ = 0,7 | 2 | Y | PICK |
| Kick links / rechts | `ball_kick_left/right.onnx` | null, 0,5 s | 3 / 4 | | KICK L / R |
| Rolle | `roulade.onnx` | null, 1 s; gehalten rollt sie weiter (Chain-Fenster 0,15 s) | 5 | X | ROLL |
| Sprung (Kern) | derzeit nicht ausgeliefert: `kern/policies/jump.onnx` ist auf der Physik vor dem Referenzvergleich trainiert und kippt in der richtigen bei der Landung um; wird neu trainiert (`kern/policies/README.md`) | | | | |
| Rollschuh fahren | `roller.onnx` (Satz v10: Pollens „Swizzle“, Action-Scale 0,8) | Twist (vx −0,5 bis 0,6, kein Seitwärts, Drehen ±0,3), Kopf | W A S D | | |
| Ducken auf Rollen | `roller_crouch.onnx` (0,8) | Phase, Periode 5 s | 2 | Y | PICK |
| Schnabel auf / zu | Mund-Servo | | 6 | | BEAK |

- **Schnabel beim Aufheben:** Auf dem Roboter öffnet ihn der Mensch mit dem Trigger. Mit Kern extras
  und Spiel-Netz entscheidet das Netz (es hat es gelernt); ohne Netz öffnet Kern ihn beim Absenken
  bei φ = 0,04 und beißt bei φ = 0,30 zu (`kPickBeakOpen`, `kPickBeakClose`; das Vorbild des
  Spielnetzes nimmt dieselben Zahlen).
- **Was der Schnabel greifen kann (gemessen):** Am tiefsten Punkt von Pollens Aufheben stehen die
  beiden TPU-Polster senkrecht, ihre Spitzen 30 bis 33 mm über dem Boden, und schließen waagrecht;
  der Mund-Servo drückt bei 8° Öffnung mit etwa 0,08 N·m (rund 1,5 N an den Polstern). Zwischen die
  Polster kommt nur, was höher als etwa 33 mm steht. Die Socke ist deshalb ein Knäuel von 5,9 cm
  (neun Stofffalten von 12,5 mm, die oberen drei stehen übereinander) und ihre Falten sind Würfel:
  Eine Kugel rollt aus dem schließenden Schnabel, Stoff nicht. Die Polster berühren, was sie
  greifen, mit Box3Ds eigenem Kontakt, ebenso der Kieferrahmen: Gegen ein leichtes bewegliches
  Ding gilt das Kontaktgesetz des Simulators in Kern nicht (mit ihm führe der Kiefer durch die 3 g
  leichte Falte hindurch), gegen den Boden schon.
  `kern_lehrer --biss-fenster` (8.12.2026, mit dem Kieferrahmen als Kollider): Der Biss hält an 53
  von 176 Orten, von 5,3 bis 7,3 cm vor dem Rumpf und 2 cm rechts bis 3 cm links davon; an 46
  davon noch nach 3 s Tragen (vorher, ohne Kieferrahmen: 33 und 29).
- **Action-Scale und Filter:** Der Daemon fährt den echten Roboter mit Scale 0,9 und einem
  Tiefpass auf den Sollwerten (Kopf 0,5, Beine 0,7). Das ist Sim-to-Real-Tuning für die Hardware.
  - Kern simuliert die Trainingsphysik und fährt deshalb jedes Netz wie trainiert: Scale 1, kein
    Filter. Nur das Action-Scale aus dem Set gilt (Rollen 0,8).
  - *[gemessen]* Mit 0,9 und Tiefpass kippen die Kicks um, mit 1,0 ohne Filter stehen sie.
  - Umschaltbar pro Ente: Details › Controller › „Actions to servo goals“ (`actions`:
    `training` oder `robot` = Scale 0,9, Tiefpass Kopf 0,5 / Beine 0,7 wie `robotd-params`).
    Test `micro_duck_walks_with_the_robot_daemons_action_profile`: auch so steht und geht sie.
- **Rollschuhe:** Katalogeintrag „Micro Duck (Rollers)“ (Rollen-MJCF
  `robot_groundcontact_rollers_backlash.xml`).
  - Die Knöchel tragen Kufen statt Füßen.
  - Je zwei freie Räder sind Scharniere ohne Antrieb, mit Lagerträgheit 0,0001 kg·m² und der
    Lagerreibung, mit der Pollens Skript sie fährt (0,003 N·m, `JointComponent::friction`).
  - Die Reifen berühren den Boden als Mesh-Hülle, Reibung 1, nach MuJoCos Kontaktgesetz und auf
    dem Punkt, den MuJoCo findet (der tiefste der 2952 Hüllenpunkte).
  - *[gemessen]* Bei 0,6 m/s Kommando (voller Stick auf Rollen) rollt sie in 8 s 2,24 m, in Pollens
    Simulator 2,23 m (Tempo ab 2 s 0,333 gegen 0,335 m/s). Bei 0,4 und 0,2 m/s fährt das Netz aus
    Satz v10 auf den Lagern von Pollens Skript (0,003 N·m) nicht an, in beiden Simulatoren
    (8.12.2026; trainiert ist es mit höchstens 0,0015 N·m).
  - Die Ente steht 23,5 mm (echt) höher.
  - Das Netz ist seit Satz v10 Pollens „Swizzle“ (`microduck_rl` `Mjlab-Velocity-Swizzle-MicroDuck`):
    beide Kufen bleiben am Boden, die Beine öffnen und schließen sich gleichzeitig. Ein negatives vx
    heißt rückwärts (vorher: bremsen); das Netz sieht das Kopfkommando (im Training ein eigenes
    Kommando) und dreht mit dem Twist.
  - Gefahren wird es, wie robotd es im Rollen-Modus fährt (pollen-robotics/microduck `600d123`):
    dieselbe Beobachtung wie beim Laufen, Kopf- und Körperkommando eingeschlossen (`obs.rs`); der
    Stick auf `[pad_roller]` (vorwärts bis 0,6, rückwärts bis 0,5 m/s, kein Seitwärts, Drehen bis
    0,3 rad/s); das Vorwärtskommando nach dem EMA höchstens 1 m/s² schnell (`twist_accel`: von voll
    vorwärts auf voll rückwärts im Viertelsekunden-EMA fiel der Roller um); kein Umsehen im Stand
    (`IdleParams::enabled_in`: das Netz knickt unter einem Kopfkommando ein, mit dem es nicht trainiert
    ist); A (Sitzen) und X (Rolle gehalten) frei (`ROLLER_UNBOUND`). Test
    `micro_duck_on_skates_is_driven_as_robotd_drives_roller_onnx`.
- **Gelenkgrenzen:** Alle 15 Servo-Gelenke haben harte Box3D-Grenzen aus dem MJCF.
  - *[gemessen]* Test `micro_duck_runs_every_move_of_its_set`: Bei allen Moves überschreitet kein
    Gelenk seine Grenze um mehr als 0,004 rad.

*[gemessen]* Test `micro_duck_runs_every_move_of_its_set`:

| Move | Ergebnis |
|---|---|
| Sitzen und Aufstehen | ok |
| Socke aufheben | ok, tiefste Neigung 0,78 |
| Kick links | ok, der Ball fliegt 4 m (echt) |
| Kick rechts | kippt manchmal und steht wieder auf |
| Rolle | dreht sich ganz und steht wieder |
| Ducken auf Rollen | ok |

## 13. Abweichungen von Pollens Runtime (geprüft 23.10.2026)

Pollens Laufzeit hat sich seit dem 23.10. weiterentwickelt (der Fall-Ablauf unten kam danach). Neu
abgeglichen wurde am 4.12.2026 nur, was die Zeile „Antwort auf den Sturz“ nennt; die übrigen Zeilen
sind der Stand vom 23.10.

Verglichen mit `pollen-robotics/microduck` (robotd, duck-control, robotd-params, autod im Branch
`autonomous-mode`). Kern ist eine eigene Engine auf Box3D; Pollens MJCF und Trainingswerte dienen
nur als Referenz für die Werte.

| Bereich | Original | Kern |
|---|---|---|
| Observation (61) | duck-control obs.rs | gleich; Inferenz = onnxruntime bis 1e-6 |
| Gelenkreihenfolge, Default-Pose | model.rs | gleich |
| Gelenkgrenzen | MJCF `range`, als weiche Zeile gelöst (`solreflimit`, `solimplimit`) | gleich: eine weiche Zeile im selben Schritt wie die Kontakte (`docs/physics.md`, Gelenkanschlag) |
| Sollwert-Klemmung | safety.rs ±π | gleich |
| Regeltakt | 50 Hz, Befehl 1 Tick verzögert | gleich (Physik 4× größer, Zeit √4 langsamer) |
| Action-Scale / Tiefpass | 0,9 und 0,5 / 0,7 | Standard wie trainiert (1,0, kein Filter); `robot` wählbar |
| Rollen, Ground Pick | Scale 0,8 / Phasen aus dem Manifest | gleich |
| Kopf-Kommando | ±1,10 / ±1,10 / ±1,40 / ±0,31 rad | gleich |
| Twist | robot.move unbegrenzt, Pad 0,4 / 0,3 / 1,0 | auf 0,4 / 0,3 / 1,0 begrenzt |
| Sturz | Schwerkraft z > −0,5 für 200 ms | gleich |
| Antwort auf den Sturz | robotd `limp_fall`, Aufsteh-Wächter, Parken (Stand `600d123`, 4.12.2026) | portiert am 4.12.2026 (Abschnitt 9, „Sturz“); autods `getup.rs` nicht |
| In der Hand | robotd `[pickup]`: pickup_detector.onnx, Latch 0,8×5 / 0,35×4, 300 ms | gleich; Ströme 0 (vom Modell nicht gelesen) |
| Mund | −5° … 30°, nicht Teil der Policy | gleich |
| Idle-Look-around, Stimme | idle_head.rs, sounds | portiert |
| Autonomie | autod mit BallPlay, robotd `soccer.rs` | autod und robotd `soccer.rs` portiert (`600d123`, Abschnitt 9); ToF über Kerns Raycast, Hören/Streicheln per API |
| Policy umgangen? | – | nein: kein Pose-Setzen, kein Teleport, keine Zusatzkräfte, kein Blending |

**Kern-eigen (nicht im Original, nur mit „Kern extras“):** das Spielnetz für Ball und Socke
(Abschnitt 9), Schnabel-Timing beim Ground Pick. Immer an, weil reiner Klang: Kunststoff- und Schritt-Geräusche, Servo-Geräusch aus der Last.

**Kopf nach unten:** Nacken negativ und Kopf-Pitch positiv neigen nach unten. Nur Kopf 1,1: Kamera
56° nach unten, sieht 10–30 cm vor dem Rumpf. Nacken −1,1 und Kopf 1,1: 87°, sieht 6–15 cm, also
die Socke an der Greifstelle (Test `micro_duck_camera_sees_the_floor_in_front_when_looking_down`).
Beim Anlauf auf die Socke senkt sie den Nacken nicht: Das verlagert das Gewicht nach vorn, die
Füße setzen nach, und die Greifstelle ist verloren.

## 14. Stimme

Die Stimme der Ente ist der Synthesizer des Roboters (`src/audio/duck_voice.cpp`). Er ist eine
Portierung von `sounds/` aus pollen-robotics/microduck (Apache-2.0), das selbst
apirrone/microduck_sounds portiert. Es gibt keine Samples und kein Netz.

- **Eigene Stimme pro Ente:** Seed = die ersten 4 Bytes von sha256(Kennung). Der Roboter nimmt dafür
  seine Seriennummer, Kern den Namen und die Actor-Id. Aus dem Seed folgt die Persönlichkeit:
  Tonlage, Obertöne, Nasalität, Vibrato, Atem, Quakigkeit und Tempo.
- **Laute:** greet, chirp (je 12 Varianten), wheee (6, in Start, Schleife und Ende), alarm, inquire,
  peck und coo (je 10). Gespielt wird eine zufällige Variante.
  - Die Synthese ist bitgenau zum Original: Ein Vergleich aller 328 Puffer gegen das Rust-Crate
    ergibt dieselbe Länge und eine maximale Abweichung von 0.
  - Wie auf dem Roboter liegt jeder Laut als 48-kHz-Puffer mit 16 Bit vor (`to_wav`: × 32767,
    begrenzt, abgeschnitten). Erst danach wird er kubisch auf die Rate des Mixers gebracht.
  - Zu hören ist sie durch den Lautsprecher des Roboters, also mit einem Hochpass bei 300 Hz
    (`SPEAKER_ROLLOFF_HZ`). robotd spielt die WAVs trocken über aplay, und den Abfall macht dort der
    kleine Lautsprecher selbst; Kern bildet ihn mit diesem Filter nach.
  - Ein neuer Laut schneidet den laufenden ab. Während wheee werden andere Laute verworfen.
- **Wann sie ruft** (`robotd/src/sound.rs`, Pad-Belegung des Roboters):

| Anlass | Laut |
|---|---|
| Sie wird lebendig (Play, Simulate) und das Gamepad kommt zurück | greet |
| Das Gamepad ist weg | inquire |
| Neuer Druck auf RT, Leertaste, QUACK oder den Knoten **Chirp** | chirp, der Schnabel öffnet sich |
| LT, V oder WHEEE gehalten | wheee: Start, Schleife solange gehalten, Ende |
| Sie setzt sich | peck |

- **Wann nicht:** Im Leerlauf, beim Gehen, beim Umschauen und beim Anblick des Balls ruft sie
  nicht. Im Beispiel-Level ruft sie beim Ball nur, weil das der Level-Blueprint ausdrücklich so
  vorführt.
- **Servos:** Der Roboter und sein Training modellieren keine Servogeräusche, es gibt also keine
  Referenz. Kern leitet den Servo-Loop aus der Physik ab (`walker_servo_load`, jeden Regeltakt):
  - Drehmoment jedes Servos nach dem Servo-Gesetz, das Box3D löst (Steifigkeit × Fehler bis zum
    Haltemoment, minus Dämpfung × Drehzahl), als Anteil am Haltemoment: die Last, gegen die er arbeitet.
  - Lautstärke folgt der Arbeit (Last × Drehzahl) und leise der Haltelast, die Tonhöhe der Drehzahl
    der Motoren und etwas der Last. Gemessen: stehend Last 0,02 und Arbeit 0, gehend Last 0,06 und
    Arbeit 1,2 (Test `micro_duck_servo_load_drives_its_sound`). Leise, unter Schritten und Stimme.
- **Berührungen:** Die Gehäuse und Servo-Housings klingen bei jeder Berührung kurz und massiv nach Kunststoff
  (`builtin:plastic`), mit dem Boden wie miteinander. Die Sohlen klingen als leiser, kleiner
  Schritt (`builtin:plastic_step`, als Impact Sound ihrer Collider): dumpf und leise, ein Schritt
  pro Fuß höchstens alle 0,5 s (Simulationszeit), weil eine Sohle von der Ferse zur Spitze abrollt
  und dabei mehrere Treffer meldet - das waren die hörbaren Doppelschritte.
  - Schon ab 0,12 m/s Annäherung gibt es einen Ton (`kDuckImpactThreshold`), weil die Ente klein
    und leicht ist.
  - Beim Gehen sind es etwa zwei bis drei Schritte pro Sekunde. Ein Tappen kommt erst, wenn sie
    fällt, rollt oder sich selbst berührt.
  - Gemessen im Test `micro_duck_steps_and_taps_sound`.
