# Eigene Servos

Hier liegt, je Datei `<name>.json`, das Servoprofil eines selbst vermessenen Servos – der ganze Servo, wie
`kern_lehrer --profil` und `kern_robotd --profil` ihn laden, mit dem BAM-Fit darin (`"fit"`).

Eine Datei entsteht nicht von Hand, sondern aus den Messfahrten des eigenen Servos:

```
kern_robotd --messfahrt --id 1 --masse 0.2 --laenge 0.1 --armmasse 0.01 --logs messfahrten --trajektorie alle
kern/tools/servo_fit.sh messfahrten hd1910-chris
```

Trainiert wird darauf im Studio (Lehrer → „Roboter des Trainings“: der Servo steht zur Wahl, sobald die
Datei eingecheckt und auf mag angekommen ist) oder mit `"servo": "hd1910-chris"` im Dauerauftrag
(`kern/tools/mag-auftrag.json`); dort gehört die Datei zum Auftrag: Ein neu vermessener Servo unter
demselben Namen ist ein neuer Auftrag.

Der Weg, was das Skript prüft und was es nicht beweist: `kern/docs/kalibrierung.md`, „Der eigene Fit“.
