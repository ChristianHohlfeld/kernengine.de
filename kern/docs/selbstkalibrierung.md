# Selbstkalibrierung: Die Ente findet ihre Nullpunkte und die Einbaulage ihrer IMU selbst

Stand: 25.12.2026. Eingebaut in Lehrer (Simulation), Daemon und Panel, geprüft an der simulierten und der virtuellen
Ente. **Auf einer echten Ente ist es nie gelaufen und seit dem 25.12.2026 gesperrt.**

## Gesperrt

Chris fragte, ob sich der Kopf über sein Kabel hinausdrehen kann. Er kann: `StopProbe` dreht ein Gelenk, bis es stehen
bleibt, bis zu 1¾ Umdrehungen weit, und der Daemon gibt dem Servo dafür unterwegs eine andere Mitte. Die Drehung des
Kopfs hat an den gedruckten Teilen keinen Anschlag. Der Daemon lehnt Kalibrieren an einer echten Ente darum ab
(`self_calib_ready`), das Panel zeigt den Knopf nicht, auch nicht an einer Ente, deren Daemon es noch täte.

Gemessen an Pollens Teilen (Dreiecksnetze des Modells, ein Gelenk eine ganze Umdrehung in Schritten von 10°, die anderen
auf null; womit die bewegte Seite die feste neu berührt):

| Gelenk | Grenze im Modell | erste Berührung der Teile |
|---|---|---|
| Kopf drehen | ±170° | **keine** |
| Hüfte vor/zurück | ±90° | **keine** |
| Knie | ±90° | zwischen −110° und −120°; zwischen 70° und 80° |
| Fußgelenk | ±90° | zwischen −70° und −80°; zwischen 70° und 80° |
| Kopf nicken | ±90° | zwischen −60° und −70°; zwischen 90° und 100° |
| Hals | −90° bis 60° | zwischen −140° und −150°; zwischen 60° und 70° |

Die Enden in `kStopTable` sind also zum Teil die Grenzen des Modells, die in der Simulation wie Anschläge wirken, an der
Ente aber nicht da sind. Was unten in der Simulation gemessen ist, sagt darum nichts über eine echte Ente. Gebaute Enten
haben außerdem andere Servos und einen anderen Akku als diese Teile.

Bevor es wiederkommt: kein Gelenk weiter drehen, als sein Kabel trägt (der Weg ab einer bekannten Lage begrenzt, ohne
andere Mitte über diesen Weg hinaus); Enden nur dort, wo Teile sich berühren, und mit deren Winkeln; für Kopfdrehung und
Hüfte ein anderes Maß; die Simulation ohne die Grenzen des Modells als Anschläge.

## Für den Menschen

Roboter-Panel, **Kalibrieren**: Ente auf den Rücken legen, Knopf drücken. Sie bewegt etwa fünf Minuten lang ein Gelenk
nach dem anderen. Dann steht im Panel groß, dass man sie auf die Füße stellen soll (der Bildschirm des Telefons bleibt so lange an); sie merkt selbst, dass sie steht, und ist fertig.
*Stopp* oder *Alle loslassen* beendet es jederzeit; danach lässt sich die Kalibrierung davor zurückholen. Nach einer
nachgezogenen Schraube oder einem neu angesetzten Bein: noch einmal.

## Wie es geht (`kern/include/kern/robot/self_calib.h`)

Die Servos melden gegen ihren eigenen Nullpunkt, sie verraten den Fehler nicht. Zwei Dinge sind ohne sie bekannt: wo
der Weg eines Gelenks endet (sein Anschlag, oder der eigene Körper im Weg) und wo unten ist.

1. **Gelenke** (`StopProbe`): Auf dem Rücken drückt ein Gelenk nach dem anderen gegen beide Enden. Der Unterschied zu
   den Enden des Modells (`kStopTable`) ist der Nullpunktfehler. Die zwei Enden prüfen einander: Widersprechen sie
   sich um mehr als 2°, gilt der Wert nicht. Zwei Durchgänge, der zweite aus der Ruhelage des Modells.
2. **Kraft**: Der Servo drückt so stark, wie sein Ziel dem Gelenk vorauseilt; dieser Vorsprung ist begrenzt, was
   auch immer im Weg steht. Jedes Gelenk beginnt mit 0,35 rad (rund 38 % der Haltekraft); nur eines, dessen Enden sich
   widersprechen, bekommt bis 0,65 rad (rund 71 %). Gemessen: mit 0,10 bis 0,15 bleiben Gelenke in der Reibung hängen,
   der Nacken hebt den Kopf erst ab etwa 0,40 sicher.
3. **IMU** (`mount_from_gravity`): Schwerkraft auf dem Rücken und im Stand geben die Einbaulage, wie falsch sie auch
   war. Der Winkel zwischen beiden hängt nicht von ihr ab; weicht er über 3° vom Modell ab, wird nichts geschrieben.
   **Völlig verdreht montiert** (bis eine halbe Umdrehung): Ein Servo zählt nur eine Umdrehung und nimmt kein Ziel
   außerhalb. Liegt ein Ende dort, bekommt er unterwegs eine andere Mitte (Offset-Register, `recentre` im Daemon). Die
   alten Mitten liegen vorher in `self-calibration-offsets.json` und kommen zurück, wenn der Vorgang ohne Ergebnis
   endet – nach einem Stromausfall beim nächsten Start.
4. **Geschrieben** wird nur, wenn alles stimmt, und nur in die Kalibrierdatei (`zero_raw`, `calibrated`,
   `imu_mount_quat`, die beiden Freigaben). In die Servos nur die Mitte der Gelenke, die sonst über ihre Umdrehung hinauskämen. Beides kommt mit *Zurückholen* zurück.

Dieselbe `StopProbe` bewegt die simulierte Ente (`kern/src/lehrer/nullpunkte.cpp`), daher stammt die Tabelle:
`kern_lehrer --nullpunkte-tabelle > kern/src/robot/self_calib_table.inc`, neu zu schreiben, wenn sich das Modell ändert
(`lehrer_self_calibration_finds_its_errors` merkt es).

## Gemessen in der Simulation

`kern_lehrer --nullpunkte-studie --fehler GRAD --seed N [--echt-profil hd1910-b]`: zufällige Fehler, irgendwie
hingelegt, Sensoren mit Rauschen.

| Ente | Gelenke, schlechtestes | IMU |
|---|---|---|
| Seeds 3, 8; bis 10°, die zweite mit anderen Servos (`hd1910-b`) | 0,11° | 0,14° |
| Seed 9; bis 30°, `hd1910-b` | 0,34° | 0,22° |
| Seeds 15, 13; bis 60° und 170° | 0,03° | 0,14° |
| Seeds 21, 22, 23; bis 179° – völlig verdreht, eine mit `hd1910-b` | 0,06° | 0,19° |

Alle 14 Gelenke der Beine, des Halses und des Kopfs, auch das Drehen des Kopfs.

An der virtuellen Ente (`calibrates_itself`), deren Servos wie echte nur eine Umdrehung zählen: Gelenke bis 179°, IMU
170° verdreht, danach liest jedes Gelenk auf 0,07° richtig; mittendrin gestoppt, liest jedes wie vorher.

## Was es nicht tut

- **Der Schnabel** wird mit eingemessen, hält aber nichts auf: Kein Netz benutzt ihn. Seine Enden sind die Anschläge
  des Modells, in der Simulation ist er nicht mitgefahren.
- **Kabel**: Der Kopf dreht einmal bis an beide Anschläge (170° je Seite, der Weg des Modells), mit derselben
  Kraftleiter wie alle Gelenke. Hält ihn vorher etwas auf, widersprechen sich die Enden, und nichts wird geschrieben.
- **Ein schiefer Boden** geht in die Einbaulage ein. Von einer ruhigen Hand unterscheidet es den Stand daran, dass die
  Schwerkraft drei Sekunden lang auf ein halbes Grad stillsteht.
- **Eine falsche Richtung** (`direction`) sieht es nicht: Beide Enden tauschen dann nur.
- **Ob die gedruckten Anschläge die des Modells sind**, ist nicht gemessen. Sind beide Enden eines Gelenks gleich weit
  verschoben, fällt es nicht auf.

## Was nicht reichte

Eine Folge von Haltungen am Boden und die Suche nach den Fehlern, mit denen die Simulation dasselbe misst (der Weg
des Lernens): 5,3° im Mittel mit CMA-ES, 3,5° mit kleinsten Quadraten. Es lag nicht an der Rechenzeit – der gefundene
Stand passte besser zur Aufzeichnung als die wahren Fehler; verschiedene Fehler sehen am Boden gleich aus.
