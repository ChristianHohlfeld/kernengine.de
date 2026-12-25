# Selbstkalibrierung: Die Ente findet ihre Nullpunkte und die Einbaulage ihrer IMU selbst

Stand: 25.12.2026. Eingebaut in Lehrer (Simulation), Daemon und Panel, geprüft an der simulierten und der virtuellen
Ente. **Auf einer echten Ente ist es nie gelaufen und seit dem 25.12.2026 gesperrt.**

## Gesperrt

Chris fragte, ob sich der Kopf über sein Kabel hinausdrehen kann. Er kann: `StopProbe` dreht ein Gelenk, bis es stehen
bleibt, bis zu 1¾ Umdrehungen weit, und der Daemon gibt dem Servo dafür unterwegs eine andere Mitte. Die Drehung des
Kopfs hat an den gedruckten Teilen keinen Anschlag. Der Daemon lehnt Kalibrieren an einer echten Ente darum ab
(`self_calib_ready`), das Panel zeigt den Knopf nicht, auch nicht an einer Ente, deren Daemon es noch täte.

Am 25.12.2026 lief es an Chris' Ente, bevor die Sperre fertig war: Alle 14 Gelenke wurden abgelehnt, die Kalibrierdatei
blieb, wie sie war, und der Kopf hatte sein Kabel aufgewickelt.

Gemessen an Pollens Teilen (Dreiecksnetze des Modells ohne Akku, die anderen Gelenke auf null, auf ein Viertel Grad;
`tools/referenz/anschlaege.py`):

| Gelenk (links) | Grenze im Modell | die Teile berühren sich bei |
|---|---|---|
| Kopf drehen | ±170° | **nirgends** |
| Hüfte vor/zurück | ±90° | **nirgends** |
| Hüfte drehen | −25° bis 30° | −23,75° (Akkuhalter); oben nirgends |
| Hüfte seitlich | ±22° | −23,5°; 25,75° |
| Knie | ±90° | −110,25°; 70,75° (Fuß an Hüfte, hängt am Fußgelenk) |
| Fußgelenk | ±90° | −79,25°; 73,5° |
| Hals | −90° bis 60° | unten nirgends; 66,75° |
| Kopf nicken | ±90° | −65,75°; 96° |
| Kopf neigen | ±25° | −7,5°; 13,75° (Servogehäuse des Modells, nicht die einer HD-1910) |

Die Enden in `kStopTable` sind also zum Teil die Grenzen des Modells, die in der Simulation wie Anschläge wirken, an der
Ente aber nicht da sind. Was unten in der Simulation gemessen ist, sagt darum nichts über eine echte Ente. Gebaute Enten
haben außerdem andere Servos und einen anderen Akku als diese Teile.

**Die Schwerkraft ersetzt die Anschläge nicht.** Auf dem Rücken zieht sie an Beinen, Hals und Kopf, und ein Servo zeigt
ein Moment als Regelfehler. Gerechnet mit den Massen des Modells und 1,03 N·m/rad Steifigkeit:

| Gelenk | größtes Moment | ein Schritt des Gebers | Schwerpunkt 3 mm anders | Kabel mit 5 mN·m |
|---|---|---|---|---|
| Hals | 0,218 N·m | 0,4° | 2,2° | 1,3° |
| Kopf nicken | 0,092 N·m | 1,0° | 4,4° | 3,1° |
| Hüfte vor/zurück | 0,046 N·m | 2,0° | 3,6° | 6,2° |
| Hüfte drehen | 0,045 N·m | 2,0° | 4,8° | 6,4° |
| Kopf drehen | 0,027 N·m | 3,4° | 14,6° | 10,7° |
| Knie | 0,023 N·m | 3,9° | 3,7° | 12,4° |
| Fußgelenk | 0,004 N·m | 20° | 11,3° | – |

Die Ente fällt bei 8° Fehler an Knie oder Knöchel, 4° hält sie aus. Die 3 mm und 5 mN·m sind angenommen, nicht gemessen.

**Der Weg, der bleibt**, und was vor dem Entsperren gelten muss:

1. Die Kalibrierdatei sagt ungefähr, wo ein Gelenk steht. Kein Ziel liegt weiter als wenige Grad außerhalb der Grenzen des
   Modells, danach gerechnet; der Daemon erzwingt es, und ein Servo bekommt keine andere Mitte.
2. Enden nur, wo Teile sich berühren: Hüfte seitlich, Fußgelenk, Kopf nicken (beide Enden), Knie und Hals (eines).
3. Hüfte vor/zurück aus dem Stand: Steht die Sohle flach, sind Rumpf, Hüfte, Knie und Fußgelenk zusammen null. Den Rumpf
   sagt die IMU; ein Fehler ihrer Einbaulage geht in beide Hüften gleich ein und ist so nicht zu trennen.
4. Kopf und Hüfte drehen: bleiben, wie die Kalibrierdatei sie hat.
5. Die Simulation rechnet mit den Berührungen der Teile statt mit den Grenzen des Modells.
6. Zuerst an einer echten Ente nur messen und nichts schreiben: Ob ihre Teile enden wie Pollens, weiß bisher niemand.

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
