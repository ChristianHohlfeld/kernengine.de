# Die Ente kalibrieren

Im Roboter-Panel oben auf **Kalibrieren**, Schritt für Schritt, mit einem Bild zu jedem Gelenk. Es dauert so lange, wie
das Einstellen von 15 Gelenken dauert; geschrieben wird erst ganz am Ende.

## Ablauf

1. **Kalibrierung starten** drücken, die Ente am Kopf in die Luft halten, die Beine hängen lassen. Nach zehn Sekunden
   friert jedes Gelenk ein, wie es hängt. Dafür ist nichts zu drücken.
2. Ein Gelenk ist frei, alle anderen sind steif. Das Bild zeigt, wie es stehen muss: orange ist das Teil, das man
   einstellt, zwei grüne Linien sind parallel oder im rechten Winkel. **Festmachen** drücken; drei Sekunden später ist es
   steif. Mit − und + lässt es sich um je ein Viertelgrad nachstellen, höchstens fünf Grad. **Passt, weiter** nimmt den
   Nullpunkt und gibt das nächste Gelenk frei.
3. Sind alle 15 bestätigt, die Ente auf den Tisch stellen und leicht am Kopf halten (in der Nullstellung liegt ihr
   Schwerpunkt an der Vorderkante der Sohlen, allein kippt sie nach vorn). Beide Sohlen müssen flach aufliegen. Passt
   etwas nicht, das Gelenk in der Liste antippen: Nur dieses wird wieder frei.
4. Die IMU: still stehen, dann nach vorn, hinten, links und rechts kippen und jeweils kurz still halten.

Danach schreibt der Daemon Nullpunkte, Einbaulage und die Freigabe zum Laufen. Die Kalibrierung davor lässt sich
zurückholen.

## Ein Gelenk nachstellen

Passt in der Nullstellung nur ein Gelenk nicht, muss nicht die ganze Kalibrierung noch einmal sein: „Nullstellung halten“,
dann **Ein Gelenk nachstellen** unter der Karte, die Ente am Kopf halten und das Gelenk antippen. Nur dieses wird frei, wird
wie oben eingestellt und mit **Speichern** geschrieben; mehrere nacheinander gehen auch. Die anderen Gelenke, die IMU und die
Freigabe bleiben, wie sie sind (die IMU sitzt am Rumpf, ein Gelenk ändert an ihr nichts). „Vorherige Kalibrierung
zurückholen“ nimmt danach nur dieses Nachstellen zurück, die Kalibrierung vor der ganzen gibt es dann nicht mehr.

Die Reihenfolge geht vom Rumpf nach außen (Hüfte, Oberschenkel, Knie, Fuß; Hals, Kopf, Schnabel): So steht jedes Gelenk
neben einem Teil, das schon stimmt.

## Was dabei gilt

- **Nichts bewegt sich von selbst.** Ein Gelenk wird dort gehalten, wo es steht. Die einzige Bewegung ist das
  Viertelgrad auf Knopfdruck.
- **Beim Festmachen bewegt sich nichts.** Der Servo meldet seine Lage über ganze Umdrehungen, nimmt ein Ziel aber nur
  innerhalb einer an (0 bis 4095). Von Hand darüber hinaus gedreht, liefe er beim Einschalten zurück – ein Bein stößt vor, der
  Kopf dreht sich einmal herum (an Chris' Ente am 26.12.2026 so berichtet). Darum vergisst er vorher seine Umdrehungen (Befehl
  0x0A). Steht er auch dann außerhalb, wird er nicht fest, und die Seite nennt ihn. Bewegt sich ein Gelenk beim Einschalten
  trotzdem um mehr als 9°, lässt die Ente es nach spätestens einer Zehntelsekunde los.
- **Zu drehen ist nur, was losgelassen hat.** Der Servo muss es zurückmelden. Tut er es nicht, endet die Kalibrierung und
  nennt ihn.
- **Vor dem Ende wird nichts geschrieben.** Stopp, „Alle loslassen“, ein Servo ab 65 °C, 20 Sekunden ohne das Gerät, das
  sie führt, oder 15 Minuten ohne Druck beenden es: Alles wird losgelassen, die alte Kalibrierung gilt weiter. Ebenso,
  was für jede steife Ente gilt (leerer Akku, ein Servo antwortet nicht oder meldet einen Fehler: `roboter.md`, „Schutz“).
- **Das Schreiben ist eine Sache.** Die Mitten der Servos und die Kalibrierdatei gehören zusammen. Bricht es dazwischen
  ab – auch durch Stromausfall –, kommen beim nächsten Start beide zurück; so lange bewegt sich nichts.
- **Den Strom der Servos schaltet dabei nur die Führung**, dazu „Alle loslassen“.
- **Den Schritt hat die Ente.** Lädt die Seite neu oder schaut ein anderes Gerät zu, geht es dort weiter.
- Eine echte Ente, an der nicht alle 15 Nullpunkte gesetzt sind, steht nicht auf, auch wenn ihre Datei es erlaubt.

Ein Nullpunkt wird aus zwölf Ablesungen in einer halben Sekunde genommen. Sie dürfen an den Beinen um 3 Schritte (0,26°)
auseinanderliegen, sonst um 6, und der Servo höchstens 1,5° neben seinem Ziel stehen (Hals, Kopf und Schnabel: 2°).
Geschrieben gilt er erst, wenn der zurückgelesene Offset ihn auf 5 Schritte (0,44°) genau ergibt; sonst bekommt der Servo
seinen alten Offset zurück und die Kalibrierung endet. Am Tisch muss jedes Gelenk noch auf 1,5 Grad dort stehen, wo es bestätigt wurde. Die
IMU rechnet `solve_imu_mount` mit ihren Grenzen (`ImuRules`).

## Wie genau

Das laufende Netz verträgt laut Simulation 1° je Gelenk ohne Wirkung; ab 2° wird es langsamer, ab 3° kommt es manchmal
nicht mehr voran. Hüfte (nicken), Knie und Knöchel zählen am meisten. Wie genau eine Hand mit Bild und Viertelgrad-Tasten
trifft, ist an der echten Ente nicht gemessen.

## Wo es steht

`kern/tools/kern_robotd.cpp` (Op `guide`, `struct Guide`), `kern/web/studio/robot.mjs` (`calibShown`). Die Bilder zeichnet
`tools/referenz/kalibrierbilder.py` aus Pollens Modell nach `kern/web/studio/calib_pictures.mjs`. Geprüft an der
virtuellen Ente: `robot_daemon_test.py` (`guided_calibration`) und `robot_panel_e2e.mjs`.

## Warum nicht automatisch

Bis zum 25.12.2026 gab es eine Selbstkalibrierung, die jedes Gelenk gegen seine Enden drückte. Sie ist entfernt: Die
Enden der Simulation sind die Grenzen des Modells, nicht Anschläge der gedruckten Teile, und die Kopfdrehung hat gar
keinen; auf der echten Ente verdrehte sie das Kabel. Eine Kalibrierung mit Kamera wurde untersucht und verworfen.
