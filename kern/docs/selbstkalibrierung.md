# Selbstkalibrierung: Die Ente findet ihre Nullpunkte und die Einbaulage ihrer IMU selbst

Stand: 24.12.2026 – **in Arbeit**. Das Verfahren steht als Studie im Lehrer; es ist noch nicht auf einer Ente
gelaufen, und die Nullpunkte findet es noch nicht alle (Zahlen unten).

## Worum es geht

Eine Ente, die nicht kalibriert ist, hat zwei Dinge falsch: den Nullpunkt jedes Gelenks (der Servo meldet den
Winkel plus einen Fehler und fährt ein Ziel abzüglich dieses Fehlers an) und die Einbaulage der IMU. Bisher stellt
man beides von Hand ein: die Ente in die Null-Pose halten, fünf Kippschritte für die IMU. Chris, 24.12.2026: „Es
ist sowas von unmenschlich, das hinzukriegen“ – und: „Es ist auch nur Lernen. … Wir müssen nur herausfinden, wie
wir die Fehleinstellung der Winkel detekten können, anhand der Differenz zu dem gewünschten Bewegungsmuster.“

Die Servos allein verraten den Fehler nicht: Sie melden gegen ihren eigenen Nullpunkt. Was ihn verrät, ist, wohin
der Körper kommt. Die Ente liegt am Boden und fährt eine feste Folge von Haltungen; Beine und Kopf stützen sich ab,
und wie der Rumpf dann liegt (die Schwerkraft, wie die IMU sie liest), hängt von den Winkeln ab, die die Gelenke
wirklich haben. Der Lehrer spielt dieselbe Folge auf der simulierten Ente – dem Modell, auf dem das Laufnetz
trainiert ist – und sucht die 17 Zahlen (14 Nullpunkt-Fehler, 3 für die Einbaulage), mit denen die Simulation misst,
was die Ente gemessen hat (CMA-ES, `kern/src/lehrer/cmaes.cpp`: die Simulation ist die Funktion). Was er findet,
ist die Kalibrierung.

## Was steht

- `kern/include/kern/lehrer/nullpunkte.h`, `kern/src/lehrer/nullpunkte.cpp`: die Folge (`zero_run_goal`: vier
  Lagen – Rücken, Bauch, Sitz, Seite –, je sechs Haltungen um die Grundstellung, jede in 0,3 s angefahren und 0,3 s
  gehalten; nichts daran hängt davon ab, wie die Ente vorher lag), die Aufzeichnung auf der simulierten Ente
  (`simulate_zero_run`), der Abstand zweier Aufzeichnungen (Schwerkraft und Gelenkmeldungen in den gehaltenen
  Takten) und die Suche (`fit_zero_error`).
- `kern_lehrer --nullpunkte-studie [--fehler GRAD] [--seed N] [--generationen N] [--echt-profil NAME]`: Eine
  simulierte Ente bekommt Fehler bis `--fehler` Grad, wird „hingelegt“ (ihre Gelenke stehen irgendwo, die Suche
  weiß nicht wo), fährt die Folge mit dem Rauschen ihrer Sensoren, und die Suche muss die Fehler allein aus der
  Aufzeichnung finden. Ausgabe je Gelenk: was falsch war, was gefunden wurde, was bleibt. Exit 0 nur, wenn kein
  Gelenk und die Einbaulage mehr als 2° danebenliegen.

## Gemessen

`kern_lehrer --nullpunkte-studie --fehler 10 --generationen 100 --seed 3` (zwei Kerne, 1201 Simulationen, 1233 s;
Modell und Ente mit demselben Servoprofil `hd1910`):

| | übrig |
|---|---|
| IMU-Einbaulage | 1,1° (je Achse 0,4 / 0,9 / 0,5) |
| head_yaw, head_roll, right_knee | 0,2° / 0,5° / 0,2° |
| left_hip_roll, right_hip_roll | 1,1° / 1,4° |
| neck_pitch, left_hip_yaw, right_hip_yaw | 2,1° / 3,2° / 3,3° |
| right_hip_pitch, head_pitch | 4,8° / 6,7° |
| left_ankle, left_hip_pitch, left_knee, right_ankle | 7,2° / 7,9° / 8,2° / 10,5° |

Gelenke gesamt: RMS 5,3°, schlechtestes 10,5°. Der Abstand zur Aufzeichnung fiel von 0,049 (unkalibriert) auf
0,0055; das Rauschen der Sensoren allein läge bei etwa 0,0001.

**Was das heißt:** Die Einbaulage der IMU findet das Verfahren. Die Nullpunkte findet es mit dieser Folge nur zum
Teil: sechs von vierzehn auf 2°, vier schlechter als 7° – so darf es auf keine Ente. Warum, ist nicht gemessen.
Zwei Möglichkeiten, die die nächsten Läufe trennen: Die Suche ist nach 100 Generationen nicht am Ziel (der Abstand
liegt noch beim Fünfzigfachen des Rauschens), oder die Haltungen der Folge legen Knöchel, Knie und Hüft-Nicken
nicht fest (die Beine drücken darin zu selten gegen den Boden).

Eine erste Fassung der Studie fand die Fehler scheinbar sofort: Dort begann die Folge bei der Stellung, die die
Gelenke beim Hinlegen meldeten, und die simulierte Ente lag immer gleich – der gemeldete Anfang verriet den Fehler
direkt. Eine echte Ente legt jemand irgendwie hin; die Folge fährt darum feste Haltungen an, und die Ente der
Studie steht vorher irgendwo.

## Als Nächstes

1. Dieselbe Aufzeichnung mit mehr Generationen und mehreren Startwerten der Suche: fällt der Abstand weiter und
   werden die Gelenke besser, lag es an der Suche.
2. Die Folge so bauen, dass jedes Gelenk den Boden trifft (nacheinander ein Gelenk durch seinen Bereich fahren,
   statt zufälliger Haltungen), und messen, welches Gelenk welche Haltung festlegt.
3. Mehr vergleichen als die Schwerkraft: wo ein Gelenk sein Ziel nicht erreicht (es steht am Boden an), und die
   Drehrate beim Anfahren.
4. Eine Ente, die nicht ihr Modell ist (`--echt-profil hd1910-b`, anderes Gewicht, andere Reibung): Wie viel bleibt?
5. Erst dann auf die Ente: ein Vorgang des Daemons, der die Folge fährt und aufzeichnet, und der Knopf im Panel.
   Die Suche läuft im Lehrer (auf mag oder im Browser), das Ergebnis geht als Kalibrierdatei auf die Ente; im Panel
   steht, wie gut es passt (der übrige Abstand), und unter einer Grenze läuft sie nicht los.
