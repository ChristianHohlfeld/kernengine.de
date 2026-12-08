# Physik in Kern: Box3D richtig benutzen

Kern simuliert mit [Box3D](https://github.com/erincatto/box3d), Erin Cattos 3D-Nachfolger von Box2D v3
(eingebunden unter `third_party/box3d`). Diese Seite ist verbindlich für jeden Code in Kern, der
Bodies, Shapes, Joints oder Motoren anlegt.

Grundlage sind drei Quellen:
- Erins eigene Dokumentation (`docs/*.md` im Box3D-Repo) und seine Samples;
- seine Blogposts und GDC-Vorträge auf box2d.org;
- Messungen in Kern.

**Lesen, bevor man `src/physics` oder `src/game/runtime.cpp` ändert oder einen Roboter, ein Fahrzeug oder
einen Ragdoll-Preset baut.**

Quellen sind als `box3d:datei:zeile` (Repo im eingebundenen Stand) oder als URL angegeben.
Punkte mit *[gemessen]* sind mit einem Kern-Test belegt.

---

## 1. Einheiten und Größen

- **Kern rechnet durchgehend in MKS: Meter, Kilogramm, Sekunden.** Winkel sind in der Physikschicht
  Radiant, nur in Leveldateien und im Details-Panel Grad.
- **Bewegte Körper gehören zwischen 0,1 m und 10 m, nie unter 1 cm** (`box3d:docs/loose_ends.md:56-58`,
  `docs/overview.md:171-181`). Die Toleranzen des Solvers sind in Metern festgelegt:

  | Toleranz | Wert |
  |---|---|
  | Linear Slop | 5 mm |
  | Speculative Distance | 20 mm |
  | AABB-Margin | bis 50 mm |
  | Contact Recycling | 50 mm |

  Quelle: `box3d:include/box3d/constants.h:47-97`.
- **Einheiten an genau einer Stelle umrechnen, an der Grenze zu Box3D** (`box3d:docs/loose_ends.md:59-61`),
  nie verstreut im Simulationscode.
  - Kerns Regel für kleine reale Modelle: das ganze Modell mit einem Faktor S skalieren. Längen ×S,
    Massen ×S³, Momente ×S⁴, Geschwindigkeiten und Zeiten ×√S (Froude-Ähnlichkeit: Posen und Gangart
    bleiben gleich).
  - Siehe `kDuckScale` in `src/game/walker.cpp`.
- `b3SetLengthUnitsPerMeter` verstellt die Toleranzen für die **ganze** Welt (und den ganzen Prozess).
  Kern nutzt das nicht, um den Roboter passend zu machen, weil in einem Level Autos und Roboter
  zusammen vorkommen. Bei S = 4 bleibt Box3D, wie es kommt. Nur der Beweis, dass S nichts ändert,
  baut den Roboter in anderer Skala und stellt Box3Ds Längeneinheit dazu passend ein
  (`physics::set_length_units`, siehe unten).

*[gemessen]* Micro Duck in echter Größe (2–4 cm große Glieder): Der Rumpf sank innerhalb von 10 Frames
9 cm durch die Beine, selbst mit verschweißten Gelenken. In 4-facher Größe halten die Gelenke.

### Ist die 4-fache Ente noch der echte Roboter?

Ja. Die Skalierung ist ein Wechsel der Einheiten, kein größerer Roboter: Wenn jede Größe mit ihrer
Dimension skaliert wird, rechnet Box3D dieselbe Bewegung. Was nach außen geht, ist in echten
Einheiten: `walker_probe`, die Beobachtungen der Netze, Logs und Kalibrierung (`docs/lehrer.md`).

| Größe | Faktor bei S = 4 | Beispiel |
|---|---|---|
| Länge | ×4 | |
| Zeit | ×2 (√S) | 1 echte Sekunde = 2 Sekunden der Welt |
| Masse | ×64 (S³, gleiche Dichte) | |
| Moment, Steifigkeit (N·m/rad) | ×256 (S⁴) | |
| Dämpfung (N·m·s/rad) | ×512 (S^4,5) | |
| Geschwindigkeit | ×2 (√S) | |
| Beschleunigung, Schwerkraft | ×1 | g bleibt 9,81 m/s² |
| Frequenzen (Federn, Kontakt- und Gelenkweichheit) | ×½ (1/√S) | |

Test `physics_scale_is_a_unit_system` baut ein kleines Servo-Bein (72 g Rumpf, zwei 5-cm-Glieder,
Federservos mit Reibung) in 1-, 4- und 8-facher Größe:

- **Frei hängend** (Gelenke, Federn, Reibung, Schwerkraft): 1× und 4× laufen **Bit für Bit gleich**
  (Faktoren sind Zweierpotenzen, Gleitkomma rundet identisch).
- **Auf dem Boden, in die Knie gehend:** Hier wirken Box3Ds feste Längen (Linear Slop 5 mm,
  Speculative Distance 20 mm), die von selbst nicht mitskalieren. 4× und 8× liegen 0,23 mm auseinander,
  1× und 4× 0,29 mm. Bei 4× sind die Toleranzen 1,25 mm bzw. 5 mm des echten Roboters, also feiner als
  bei echter Größe.
- **Auf dem Boden, Box3Ds Längeneinheit folgt der Skala** (`physics::set_length_units(S / 4)`): Dann
  sind auch die Toleranzen an jeder Skala dieselben echten Längen. 1×, 4× und 16× laufen **Bit für
  Bit gleich**, mit Kontakt, Reibung und Gelenken.

### Die Skala ändert nichts: der Beweis am ganzen Roboter

*[gemessen, CI-Job „skala"]* `KERN_WALKER_SCALE=1|4|16` baut die Ente in anderer Skala
(`kern/tools/lehrer.sh`). Der vollständige Referenzlauf (`kern_lehrer --referenz`: Modell,
Motorprüfstand, Stehen, Laufen, Drehen, Rollschuhe, Sohlenprüfstand, jeder Tick in echten Einheiten)
ist bei allen drei Skalen **Bit für Bit gleich**. `tools/referenz/skala.py` vergleicht jeden Wert und
bricht bei der ersten Abweichung ab. Der Deploy hängt an diesem Job.

Dafür wird jede Größe umgerechnet, auch die des Lösers:

| Größe | wo | echter Wert | in der Welt bei S = 4 |
|---|---|---|---|
| Körper, Gelenke, Servos | `scaled()` in `walker.cpp` | aus dem MJCF | Tabelle oben |
| Kontaktweichheit (starre Kontakte) | `add_micro_duck` | 60 Hz, höchstens 1,5 m/s | 30 Hz, 3 m/s |
| Steifigkeit der Gelenkbindung | `JointComponent::constraint_hertz` | Servos 480 Hz, Radlager 120 Hz | 240 Hz, 60 Hz |
| Box3Ds feste Längen (Slop, Speculative Distance, Margins) | `kWalkerLengthUnits` = S / 4 | 1,25 mm, 5 mm | 5 mm, 20 mm |
| Schrittweite | `kWalkerStepHz` = 200 Hz / √S | 5 ms | 10 ms |

Drei Stellen in Box3D rechneten mit einem festen Epsilon ohne Einheit und sind im Patch behoben
(`third_party/box3d/README.md`, „units"): die Begrenzung der Reibung und des Rollwiderstands
(`FLT_EPSILON` als Impuls) und die Schwelle „Formen berühren sich" (`100 · FLT_EPSILON` als Länge).
Ohne diese Korrekturen laufen die Skalen nur bis zum ersten Gleiten eines Fußes gleich und danach
in der letzten Stelle auseinander, was ein laufender Roboter in Sekunden zu sichtbar anderen Bahnen
verstärkt. Ohne die Umrechnung der Lösergrößen unterscheiden sich die Skalen grob: Mit nachgiebigen
Sohlen gemessen (2.12.2026) kamen die Rollschuhe in 8 s bei Skala 4 0,07 m weit und bei Skala 16
1,04 m, und bei Skala 1 fiel die Ente beim Drehen um.

Was in echten Einheiten fest eingestellt ist (und deshalb kalibriert wird, nicht skaliert):

| Wert in der Welt | im echten Roboter |
|---|---|
| Kontaktsteifigkeit 30 Hz, Dämpfung 10 | 60 Hz, Dämpfung 10 |
| Gelenkweichheit der Radlager (Rollschuhe) 60 Hz, Dämpfung 2 | 120 Hz, Dämpfung 2 |
| Kontakt-Ausdrückgeschwindigkeit 3 m/s | 1,5 m/s |
| Restitutionsschwelle 1 m/s | 0,5 m/s |
| Gelenkweichheit der Servo-Gelenke 240 Hz, Dämpfung 2 | 480 Hz, Dämpfung 2 |

Die Abweichung zum echten Roboter kommt also nicht aus der Skalierung, sondern aus den Modellen
(Servo, Kontakt, Massen). Die werden mit Messungen am echten Gerät abgeglichen und über Logs
nachkorrigiert (`docs/lehrer.md`, digitaler Zwilling). Ein Roboter mit anderer Größe bekommt einfach
ein anderes S.

## 2. Massenverhältnisse

- **Schwere Körper nicht an leichten aufhängen.** Ab etwa 10:1 leidet die Stabilität.
  - Quellen: Box2D v2.4 `docs/loose_ends.md` und `box3d:docs/loose_ends.md:133-134` („extreme mass
    ratios … joint stretching").
  - Erins Lösung für einen Panzer mit 467:1: leichte Teile schwerer machen, schwere leichter
    ([Diskussion #132](https://github.com/erincatto/box3d/discussions/132)).
- **Ein starres Teil ist ein Body mit mehreren Shapes.** Keine Bodies zusammenschweißen: „the
  approximate solver cannot hold many bodies together rigidly" (`box3d:docs/simulation.md:1523-1526`).
  - Kern schweißt Kinder, die nur ein Mesh haben, in den nächsten Vorfahren mit Body ein. Sie werden
    also Shapes, keine Bodies.
- Leichten Gliedern eine Mindestmasse geben, statt den Solver zu verstellen.
  - Die 5-g-Hüftbügel der Ente wiegen in echter Größe mindestens 20 g (×64 bei S = 4).

## 3. Zeitschritt und Sub-Steps

- **Fester Zeitschritt:** Standard 60 Hz (`WorldSettings.step_hz`), nie gröber als 30 Hz. Box3D bekommt
  nie ein variables dt.
- **Akkumulator nach Glenn Fiedler** ([Fix Your Timestep](https://gafferongames.com/post/fix_your_timestep/),
  `GameWorld::step`):
  - Der Frame liefert Zeit, die Simulation verbraucht sie in festen Schritten h.
  - Der Rest bleibt im Akkumulator.
  - Kern rendert zwischen den beiden letzten Physikständen (alpha = Rest / h).
  - Ein langer Frame wird auf 0,25 s begrenzt, höchstens 0,1 s Simulation pro Frame
    („Spiral of Death"). Ist man trotzdem im Rückstand, fallen ganze Schritte weg; die Phase
    bleibt erhalten.
  - Die Simulationszeit zählt Schritte (`step_count_`) statt Gleitkommazeit aufzusummieren.
  - Eingaben gelten pro festem Schritt. Steuerungen, die seltener rechnen (eine Policy mit
    50 Hz), zählen Schritte, nicht Sekunden.
  - Gleiche Eingaben ergeben damit Bit für Bit denselben Ablauf
    ([Deterministic Lockstep](https://gafferongames.com/post/deterministic_lockstep/); gilt für
    gleiche Maschine und gleichen Build).
  - Die Play-Kamera folgt der **interpolierten** Pose (`presented_player_`). Mit der rohen
    Physik-Pose wackelten schnelle Autos und Kugeln im Bild; `studio_fast_player_does_not_shake_on_screen`
    sichert das ab.
- **Sub-Steps:** Standard 4 (`WorldSettings.substeps`). Lange Gelenkketten brauchen mehr: „long joint
  chains will stretch less with more sub-steps" (`box3d:docs/simulation.md:155-159`).
  - *[gemessen]* Hüfte der Ente bei 4 Sub-Steps: Die Gelenklücke wuchs unter Last auf 5 cm und federte
    zurück. Bei 16 Sub-Steps bleibt sie unter 1 mm.
  - Studio stellt beim Einfügen eines Roboters 16 Sub-Steps und dessen Schrittrate ein (Micro Duck:
    100 Hz, `kWalkerStepHz`) und meldet das.
- Die Gelenksteifigkeit ist **durch die Sub-Step-Rate gedeckelt**: `constraintHertz` wird auf 0,25 ×
  Sub-Step-Rate begrenzt, Kontakt-Hertz auf 0,125 × (`box3d:src/joint.c:1484-1486`,
  `src/physics_world.c:1127-1129`).
  - `constraintHertz` zu erhöhen hilft also nur zusammen mit mehr Sub-Steps.
- Federn bleiben **unter der halben Sub-Step-Frequenz** (Nyquist): `max_hertz = 0,5 × step_hz ×
  substeps` in `create_joints`.

## 4. Gelenke

- Jeden Preset mit Gelenken **in seiner Ruhepose bauen**: Der Nullwinkel liegt dort, wo die beiden
  lokalen Frames übereinstimmen, und Limits müssen die Null enthalten (`box3d:docs/simulation.md:1414-1417`).
- Revolute-Gelenke drehen um die **z-Achse** des Frames. Kern baut den Frame aus der Achse im Actor
  (`physics::frame_from_axis`).
- Eigenkollision:
  - Verbundene Bodies kollidieren nicht, solange `collideConnected` nicht gesetzt ist.
  - Den Rest mit einer negativen Kollisionsgruppe pro Roboter filtern, oder mit Filter-Joints für
    einzelne Paare (`box3d:shared/human.c:399-410`).
- Die Standardwerte `constraintHertz = 60` und Dämpfung 2 nicht anfassen (`box3d:src/joint.c:30-31`).
  Kern erhöht sie nur für Servogelenke, zusammen mit der Sub-Step-Grenze oben.

## 5. Motoren, Servos und Reibung

- **Immer ein endliches maximales Motormoment bzw. eine maximale Motorkraft setzen**
  (`box3d:docs/simulation.md:1419-1429`).
- **Positionsservos sind die Gelenkfeder des Revolute-Joints** mit Zielwinkel
  (`b3RevoluteJoint_SetTargetAngle`, Feder implizit gelöst, bei jeder Steifigkeit stabil).
  - In Kern: `JointComponent::servo` → `GameWorld::drive_servos`.
  - Steifigkeit (N·m/rad) und Dämpfung (N·m·s/rad) sind physikalische Servowerte.
    `World::set_joint_spring` rechnet sie mit der axialen effektiven Masse in Box3Ds Hertz und
    Dämpfungsgrad um, genau wie `revolute_joint.c` (eine Umrechnung an der Grenze).
  - Das Haltemoment entsteht durch Begrenzen des Fehlers auf Moment / Steifigkeit, wie die
    sättigende PWM eines Dynamixel.
  - Erins anderes Rezept, `motorSpeed = gain × Fehler` mit Maximalmoment
    (`box3d:docs/simulation.md:1240-1243`), ist eine starre Geschwindigkeitsregelung ohne
    Nachgiebigkeit. Für Roboter mit trainierter Policy passt es nicht, denn die Policy hat einen
    nachgiebigen PD-Servo gelernt.
- **Die Physik nicht umgehen.** Keine Zusatzmomente, die etwas „nachbilden" sollen. Keine gesetzten
  Geschwindigkeiten an Bodies mit Gelenken oder Kontakten. Keine Gyros, Sperren oder Stützkräfte für
  Roboter. In der echten Welt gibt es sie auch nicht.
  - Die Rotorträgheit eines Getriebes (MuJoCo „armature") ist eine Masse-Eigenschaft: eine
    Scheibe auf der Gelenkachse, die das Glied trägt (`docs/walker.md` Abschnitt 6). Was Box3D
    gar nicht abbilden kann, wird dokumentiert und nicht vorgetäuscht.
- **Gelenkreibung** ist ein Motor mit Geschwindigkeit 0 und kleinem Maximalmoment
  (`box3d:docs/simulation.md:1431-1434`); an Getriebegelenken eines Roboters ein Zustand, siehe 5a. Erins Ragdoll nutzt 5 N·m × einen Faktor pro Gelenk
  (`box3d:shared/human.c:347-393`).
- **Kontaktreibung** ist pro Shape eingestellt (`ColliderComponent::friction`, Standard 0,6).
  - Im Editor: Details › Mesh › **Physics** (Reibung, Restitution, Rollwiderstand des automatisch
    erzeugten Colliders, direkt über dem Render-Material) oder Details › Collider bei eigenen
    Collidern. Der endlose Boden: World Settings › Physics › Ground friction / Ground bounciness.
  - Zwei Materialien kombiniert Box3D als √(a · b) (Reibung) und max (Restitution).
  - Kontakt-Weichheit (Box3D World Definition): World Settings › Contact stiffness (30 Hz),
    Contact damping ratio (10), Contact push-out speed (3 m/s).
  - Rollwiderstand wirkt auf Kugeln und Kapseln (Radius) und auf konvexe Hüllen (ein Viertel ihres
    Innenradius, Box3D `contact.c`; auch Quader sind dort Hüllen).
  - Roboterfüße sind breite flache Quader mit hoher Reibung.
- Einen Körper weich aufrecht halten: Erin nimmt dafür einen **Parallel-Joint** (Hertz, Dämpfung,
  Maximalmoment), keine überschriebenen Geschwindigkeiten (`box3d:shared/human.c:526-605`).

### 5a. Der Roboter wird gerechnet wie in seinem Trainingssimulator

Eine Policy ist auf die Gleichungen ihres Simulators trainiert, bei der Micro Duck auf MuJoCo mit
BAM-Servos. Kern rechnet deshalb für Körper, die das verlangen, dieselben Gleichungen. Das ist
keine zweite Physik-Engine: Es läuft in Box3Ds Solver, in dessen Welt, mit dessen Kollisionserkennung;
alles steht in der einen Patch-Datei (`KERN: tree`, `KERN: soft contact`, `KERN: contact points`).
Was es ist, und woher jede Zahl kommt:

- **Baum statt Zeile für Zeile.** Gelenke mit Getriebe (`armature > 0`) und ihre Körper bilden einen
  Baum. Er wird in einem Stück exakt gelöst (6 × 6 je Gelenk, in `double`), nicht wie Box3Ds übrige
  Gelenke Zeile für Zeile. Ein 30-g-Fuß an einem 1,3-kg-Roboter spürt so die Trägheit des ganzen
  Roboters, wie in MuJoCos gelenkigen Koordinaten.
- **Weicher Kontakt** (`ColliderComponent::soft_mass` > 0, JSON `softMass`, `softStiffness`,
  `softDamping`, `softImpedance`): MuJoCos Kontaktgesetz. Je Kontaktpunkt eine Reibungspyramide aus
  vier Kanten; jede Kante trägt eine Kraft f ≥ 0 mit R f = aref − a. Die Steifigkeit kommt aus
  `solref`, die Impedanz aus `solimp`, die Punktmasse aus `body_invweight0` des Modells
  (`walker.cpp`, `kSole*`, mit Quelle). Die Zeilen werden in die Trägheit des Baums gefaltet
  (M + Σ JᵀJ / R) und mit ihm zusammen gelöst; welche Kanten tragen, wird durch Probieren bestimmt.
  Ein Kontaktpunkt, der am Schrittanfang nicht im Boden steckt, trägt in diesem Schritt nichts.
  Das Gesetz gilt gegen die ruhende (statische oder kinematische) Welt und zwischen zwei weichen
  Formen. Gegen einen beweglichen Körper ohne es - ein leichtes Ding, das der Roboter schiebt oder
  greift und das sich in Box3Ds Teilschritten bewegt - gilt Box3Ds eigener Kontakt. *[gemessen]* Mit
  dem weichen Gesetz ging der Kieferrahmen der Ente durch die Socke, die er greifen soll; gegen den
  Boden braucht es das Gesetz (der liegende Kopf: Rumpfdrehung 0,0245 rad/s mit ihm, 0,101 ohne,
  im SOLL 0,0277).
- **Kontaktpunkte** (`ColliderComponent::contact_model`): die Regel für Netz gegen Ebene, siehe
  `docs/referenzvergleich.md`. Die Micro Duck hat sie an den Sohlen und an den Reifen der Rollschuhe.
  Die Sohlen stehen auf den Punkten, die **MuJoCo Warp** findet, der Simulator, in dem Pollen trainiert
  (bis zu vier Punkte, die tiefsten innerhalb 1 mm); die Reifen auf denen, die MuJoCo selbst findet
  (höchstens drei Nachbarn), bis ein Prüfstand in Warp sie prüft. Der Referenzvergleich gegen Pollens
  CPU-Simulator nimmt für den ganzen Roboter MuJoCos Regel (`game::use_cpu_mujoco_contacts`).
- **Reibung mit Vorrang** (`ColliderComponent::priority`, MuJoCos `priority`): Berühren sich zwei
  Formen mit verschiedenem Vorrang, gilt die Reibung der mit dem höheren allein. Bei gleichem Vorrang
  nimmt eine Welt mit der Ente die größere der beiden wie MuJoCo (`WorldSettings::mujoco_friction`),
  jede andere Box3Ds Wurzel aus dem Produkt (Box3Ds `frictionCallback`, `docs/walker.md`). Die Sohlen haben 1
  (Pollens `FULL_COLLISION`): Ihre Reibung ist die des Kontakts, der Boden hat nichts zu sagen, und
  der Zufallswert des Trainings (0,7 bis 1,3) ist die Reibung selbst – vorher die Wurzel aus Sohle mal
  Boden, also nur 0,84 bis 1,14.
- **Jede Form des Roboters** hat das weiche Gesetz, nicht nur die Sohlen: Ein Körper, dessen
  Geschwindigkeit einmal je Schritt gesetzt wird, verträgt sich nicht mit Box3Ds harten Kontakten in
  Teilschritten. *[gemessen]* Mit harten Kontakten an Rumpf und Kopf rutschte die umgefallene Ente
  mit 1,5 cm/s über den Boden; mit dem weichen Gesetz liegt sie still (0,4 mm in 2 s, im SOLL 0,5).
- **Gelenkreibung als Zustand** (`World::set_joint_friction`): Haften oder Gleiten je Gelenk, in
  derselben Lösung wie die Kontakte (MuJoCos `frictionloss`). Beim Haften zieht eine weiche Zeile
  die Gelenkgeschwindigkeit auf (1 − B dt) q̇; beim Gleiten wirkt das volle Reibmoment gegen die
  Bewegung. Die Zahlen stehen an `ServoMotor` (`friction_rate`, `friction_impedance`) und am Gelenk
  (`JointComponent::servo_invweight`, MuJoCos `dof_invweight0`).
  Ein freies Gelenk mit Getriebeträgheit (das Lager eines Rads) hat dieselbe Zeile mit festem
  Reibmoment: `JointComponent::friction`, `friction_rate`, `friction_softness`.
- **Der Antrieb sitzt am Rotor** (`World::set_joint_drive`): das Moment des Motors und seine
  viskose Dämpfung. Die Dämpfung wird integriert wie in MuJoCos Euler-Schritt: ihre Kraft aus der
  Geschwindigkeit am Schrittanfang geht in die Lösung ein, und danach rechnet ein letzter Durchgang
  die Geschwindigkeiten mit (M + h D) neu, die Impulse von Reibung, Anschlägen und Kontakten
  bleiben dabei, wie die Lösung sie gefunden hat.
- **Getriebespiel** (`World::set_joint_play`, `JointComponent::play`): MuJoCo-Modelle bilden es als
  zweites Scharnier in Reihe mit dem Servogelenk ab („backlash“). In Kern sind Rotor und Glied
  dann zwei Geschwindigkeiten eines Gelenks. Dazwischen liegt das Spiel mit eigener Trägheit und
  Dämpfung; jenseits eines Endes seines Bereichs schiebt eine weiche Zeile zurück wie MuJoCos
  Gelenkgrenze (`solreflimit`, `solimplimit`, die inverse Trägheit des Spielgelenks). Rotor,
  Reibung, Spiel und Anschlag sind eine Kette hinter der einen Achszeile des Gelenks
  (`b3KernDriveRow`); der Baum wird gelöst wie ohne Spiel.
  - Der Antrieb muss auf der Rotorseite des Spiels sitzen: ein Servo mit Motormodell (`servo.h`)
    oder keiner (freies Scharnier mit Lager). Ein Servo nach dem Federgesetz dreht das Glied selbst;
    an ihm gibt es kein Spiel aufzunehmen, das Level meldet es und läuft ohne.
  - Auf der Posierbühne des Studios ist das Spiel herausgenommen: Eine Pose sind die Winkel der
    Servos, die Hand stellt den Servo selbst (`set_walker_pose_edit`).
  - `joint_angle` und `joint_speed` bleiben die des Glieds: Dort sitzt der Encoder eines Servos, und
    so sieht es das Training (Regelkreis und Beobachtung lesen durch das Spiel). Gegen-EMK und
    Reibung gehören dem Rotor (`joint_rotor_speed`).
  - Die Micro Duck: ±1° an jedem der 14 Policy-Gelenke, `micro_duck_actors(rollers, play)`. So sind
    Pollens Policies trainiert; Pollens Testszene und Kerns Katalog-Ente haben kein Spiel.
- **Gelenkanschlag** (`World::set_joint_soft_limit`, `JointComponent::limit_softness`): Die Grenzen
  eines Getriebegelenks sind eine weiche Zeile desselben Schritts, wie MuJoCos Gelenkgrenze. Liegt
  der Rotor am Schrittanfang jenseits eines Endes seines Bereichs, schiebt die Zeile zurück:
  R f = aref − a mit aref = −B v + K d x (x die Tiefe hinter dem Anschlag, K und B aus `solreflimit`,
  d aus `solimplimit`, R = (1 − d) / d × die inverse Trägheit des Gelenks, `dof_invweight0`). Sie
  drückt nur, und sie wird **zusammen mit den Kontakten** gelöst.
  - Warum: Box3Ds eigene Grenze ist eine Zeile der Sub-Steps, also *nach* der Lösung des Schritts.
    Drückte ein Servo sein Gelenk in den Anschlag, rechnete der Schritt mit dem Motormoment, aber
    ohne den Anschlag: Die Bodenreibung an den Sohlen antwortete auf den Schub, erst danach nahm der
    Anschlag ihn zurück. Übrig blieb in jedem Schritt ein kleiner Schub am Boden, den es am Roboter
    nicht gibt. Gemessen an der stehenden Micro Duck (Pollens Laufnetz, Nacken 0,15 rad hinter den
    Anschlag kommandiert): 14,6 mm/s Weg, je stärker der Druck, desto schneller; kurz vor dem
    Anschlag 0,1 mm/s. In Pollens Simulator steht sie. Mit der weichen Zeile: 0,1 mm/s.
  - Das Gelenk sitzt im Anschlag ein wenig hinter seinem Bereich (bei der Ente 1,6 mrad unter dem
    Druck oben), wie in MuJoCo. Mit Getriebespiel gilt der Bereich für die Rotorseite: In MuJoCo
    trägt ihn das Servogelenk, nicht das Spielgelenk.
  - Die Micro Duck: `solreflimit` 0,02 1 und `solimplimit` 0,9 0,95 0,001 an allen 14 Servogelenken
    (`mujoco_constants.json`, „gelenkanschlag“). Ein Gelenk ohne `limit_softness` behält Box3Ds harte
    Grenze.
- **Ein Schritt.** Für diese Körper werden Schwerkraft, Motor, Gelenke, Kontakte und Reibung einmal
  je Physikschritt aus dem Zustand am Schrittanfang gelöst, und die Geschwindigkeit ändert sich
  einmal (halbimplizites Euler, wie MuJoCo). Die Sub-Steps halten danach nur noch die Gelenke
  zusammen. Alles andere in der Welt (Bälle, Kisten, Fahrzeuge) integriert Box3D wie immer in
  Sub-Steps.
- **Keine kontinuierliche Kollision für diese Körper.** MuJoCo hat keine; Box3Ds Sweep hielt den
  dünnen Fuß im kleinsten Maßstab fest (2 mm Weg je Schritt) und machte die Maßstäbe ungleich.
- Das äußere Moment, das der Servo für seine Reibung braucht, ist jetzt die Impulsbilanz des
  Teilbaums hinter dem Gelenk (`World::joint_inertial_torque`), wie BAM es aus MuJoCo liest
  (`qfrc_bias`, `qfrc_constraint`). Gelenke, die nur eine Kollision abschalten, gehören nicht zum
  Baum.
- Woher die Zahlen kommen: `kern/third_party/microduck/mujoco_constants.json` (aus dem
  festgenagelten Simulator, in der CI gegen ihn geprüft) → `tools/micro_duck_import.py` →
  `micro_duck_model.inc`.

Die Regel aus Abschnitt 5 bleibt: keine Hilfskräfte, keine gesetzten Geschwindigkeiten von außen.
Gelöst wird im Solver, mit Kräften, die es am Roboter gibt.

## 6. Kräfte, Geschwindigkeiten, Dämpfung

- Dauerlasten als **Kräfte, jeden Schritt** anwenden; Kräfte werden nach jedem Schritt zurückgesetzt
  (`box3d:docs/simulation.md:1966`).
- Geschwindigkeiten direkt zu setzen übergeht den Solver. Ein Sprung ist deshalb ein Impuls
  (`apply_linear_impulse_to_center`, m · Δv), keine gesetzte Geschwindigkeit.
  - Für Charaktere (alle Drehachsen gesperrt) und kinematische Bodies ist das in Ordnung.
  - An Bodies mit Gelenken oder Kontakten kämpft es gegen die Constraints und pumpt Energie hinein.
  - *[gemessen]* Ein „Gyro" auf Geschwindigkeitsebene ließ den Rumpf der Ente springen.
- Die eingebaute Dämpfung nutzen (implizit, `box3d:src/solver.c:93-94`). Selbst gebautes
  `F = −c·v` mit großem c ist explizit und wird an leichten Bodies instabil.

## 7. Bodies, Charaktere, Kinematik

- **Bodies an ihrer Endpose erzeugen.** Am Ursprung erzeugen und danach verschieben kostet doppelt;
  im Spiel nicht per `SetTransform` teleportieren (`box3d:include/box3d/box3d.h:551-554`).
- Den Body-Typ beim Erzeugen festlegen, `SetType` ist teuer.
- Kinematische Bodies bewegt man über die Geschwindigkeit oder `SetTargetTransform`. Ein Ziel, das
  langsamer als die Schlafschwelle ist, wird übersprungen (`box3d:include/box3d/box3d.h:580-584`).
- Kerns Charaktere und Soldaten nutzen Box3Ds experimentellen Character Mover (`box3d:docs/character.md`):
  - die Geschwindigkeit jeden Schritt an den Ebenen beschneiden;
  - einen sinnvollen Kapselradius verwenden;
  - kein schnelles Drehen.
- Bewegungssperren sind weiche Constraints. Kern sperrt Nicken und Rollen nur bei eigenen Controllern
  (Fahrzeuge, Charaktere, Flieger), nie bei Walkern.
- Importierte Roboter bekommen ihre Masseneigenschaften aus der Beschreibung (MJCF/URDF): Masse,
  Schwerpunkt und vollen Trägheitstensor (`BodyComponent::center_of_mass`, `inertia`,
  `World::set_mass_data`). Die Kollisionsformen bestimmen dann nur noch den Kontakt.
- Gelenke, die in einer anderen als ihrer Nullstellung gebaut werden, tragen den Winkel dieser Pose als
  `JointComponent::reference`. Der Joint liest dann den Winkel der Beschreibung.

## 8. Continuous Collision, Events, Schlaf

- Continuous Collision eingeschaltet lassen. Sie deckt nur dynamisch gegen statisch ab, Bullets
  zusätzlich dynamische Bodies. Kern macht schnelle Spielerfahrzeuge zu Bullets. Ausnahme: Körper,
  die wie im Trainingssimulator integriert werden (5a).
- Events sind standardmäßig aus und werden pro Shape eingeschaltet. Kern schaltet Kontakt-, Sensor-
  und Hit-Events nur an den Shapes ein, deren Events das Spiel liest (`create_body`).
- Schlaf: Spieler und Roboter schlafen nie. Eine langsame Gangart liegt unter der Schlafschwelle von
  5 cm/s.

## 9. Checkliste für einen neuen gelenkigen Preset (Roboter, Ragdoll, Fahrzeug)

1. Jedes bewegte Teil ist in echter Größe ≥ 10 cm. Sonst das Modell mit einem Faktor skalieren (§1).
2. Ein Body pro starrem Segment; Kinder, die nur ein Mesh haben, werden als Shapes eingeschweißt.
3. Nachbarmassen innerhalb von etwa 10:1 halten und eine Mindestmasse pro Glied setzen (§2).
4. In der Ruhepose bauen, mit Limits um 0 und Achsen im Frame des Actors (§4).
5. Servos als Gelenkfeder mit physikalischer Steifigkeit, Dämpfung und Haltemoment; Gelenkreibung als
   Motor mit Geschwindigkeit 0 (§5). Keine Hilfskräfte.
6. Für das Level 8–16 Sub-Steps einstellen, oder sie beim Einfügen des Presets erhöhen (§3).
7. Eigenkollision mit einer negativen Gruppe filtern (§4).
8. Einen nativen Test schreiben: Der Preset steht, seine Gelenke halten (Lücke < 1 % der Gliedlänge)
   und er erfüllt seine Aufgabe (läuft, fährt, schwingt), deterministisch.
