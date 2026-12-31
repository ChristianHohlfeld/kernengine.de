# Die eigene Ente: bauen, einrichten, trainieren, laufen

Der ganze Weg für eine Micro Duck mit **Feetech HD-1910-C001** (die Replik,
[fanhao375/microduck-replica](https://github.com/fanhao375/microduck-replica)), von den Teilen bis zum
Laufen auf einem selbst trainierten Netz. Jeder Schritt nennt, wo die Einzelheiten stehen.

| Schritt | Womit | Fertig, wenn |
|---|---|---|
| 1. Teile | Replik-CAD (HD-1910-Version), 15 Servos, Radxa Zero 3W, IMU-Platine, Akku | alles da |
| 2. Servos nummerieren | Kern Studio → Roboter → „Neue Servos (IDs)“ | 15 IDs vergeben |
| 3. Zusammenbauen | Anleitung der Replik | steht |
| 4. Kern auf die Ente | ein Befehl auf der Radxa | Panel verbindet |
| 5. Einrichten | Panel: Richtung, Nullpunkte, IMU | Start-Checkliste grün |
| 6. Wiegen, ganz und an den Zehen | Küchenwaage, Panel → „Gewogen“ | Schwerpunkt passt zum Netz |
| 7. Servo nachmessen (empfohlen) | `kern_robotd --messfahrt` | Urteil `FITS` |
| 8. Trainieren | Kern Studio → Lehrer, auf mag | ein Netz besteht mags Prüfung |
| 9. Netz auf die Ente | Panel oder Datei | Daemon meldet das Netz |
| 10. Laufen | Panel, Gamepad: aufgehängt, stehen, gehen | läuft |

## 1. Teile

- Druckteile und Stückliste: [fanhao375/microduck-replica-cad](https://github.com/fanhao375/microduck-replica-cad),
  **HD-1910-Version** (die Teile am Servohorn sind andere als beim XL330 und nicht mischbar).
- 15 × Feetech **HD-1910-C001**. „9 kg“ und „12 kg“ sind derselbe Servo bei 4,8 V und 6 V; das
  Datenblatt nennt 15 kg·cm bei 7,4 V.
- Elektronik wie beim Original: Radxa Zero 3W, IMU-Platine am Servo-Bus (ID 200), Akku mit zwei Zellen.

## 2. Servos nummerieren – vor dem Einbau

Jeder Servo kommt mit ID 1. Eingebaut lassen sie sich nicht mehr einzeln ansprechen, also vorher:

1. Die Radxa mit Kern (Schritt 4 geht auch ohne zusammengebaute Ente) oder ein Rechner mit
   USB-Servoadapter: `kern_robotd --port /dev/ttyUSB0 --web kern/web --policies kern/third_party/microduck`.
2. **Genau einen** Servo an den Bus hängen, 7,4 V an.
3. Panel → „Neue Servos (IDs)“ → „Servos suchen (0–253)“: Er meldet sich mit ID 1.
4. Die ID seines Platzes eintragen → „ID setzen“. Den Servo sofort beschriften.
5. Abstecken, den nächsten anstecken.

| Platz | ID | Platz | ID | Platz | ID |
|---|---|---|---|---|---|
| rechts Hüfte Gier (`right_hip_yaw`) | 10 | links Hüfte Gier (`left_hip_yaw`) | 20 | Hals (`neck_pitch`) | 30 |
| rechts Hüfte Rollen (`right_hip_roll`) | 11 | links Hüfte Rollen (`left_hip_roll`) | 21 | Kopf Nicken (`head_pitch`) | 31 |
| rechts Hüfte Nicken (`right_hip_pitch`) | 12 | links Hüfte Nicken (`left_hip_pitch`) | 22 | Kopf Drehen (`head_yaw`) | 32 |
| rechts Knie (`right_knee`) | 13 | links Knie (`left_knee`) | 23 | Kopf Neigen (`head_roll`) | 33 |
| rechts Knöchel (`right_ankle`) | 14 | links Knöchel (`left_ankle`) | 24 | Schnabel (`mouth`) | 34 |

200 ist die IMU-Platine und wird nie vergeben; eine schon belegte ID lehnt das Panel ab. Am Ende einmal
alle 15 zusammen an den Bus: „Scannen“ zeigt 15 Servos, keine ID doppelt, keine fehlt.

## 3. Zusammenbauen

Nach der Anleitung der Replik (PDF und Videos im CAD-Repository).

## 4. Kern auf die Ente

Auf der Radxa, als root:

```
curl -fsSL https://kernengine.de/robot/install.sh | sudo bash -s -- --replace
```

Am Ende gibt der Installer **einen Link** aus. Den am Telefon oder Rechner öffnen: Es ist das Kern Studio der Ente
selbst, das Roboter-Panel geht auf und ist verbunden – nichts einzutragen, kein Zertifikat zu bestätigen. Läuft
Tailscale auf dem Board (oder mit `--tailscale` hinter dem Befehl: installiert es und meldet das Board an), gilt der
Link von überall für die Geräte des eigenen Tailnets; sonst im selben Netzwerk, mit dem Schlüssel der Ente im Link.
`sudo kern-duck` auf der Ente zeigt den Link wieder und ob sie läuft (docs/roboter.md, „Zugang“).

Die Ente wird nie von Hand gestartet: Ihr Daemon startet mit dem Board, und es gibt genau einen
(`sudo kern-duck restart` startet ihn neu). Im Panel oben steht die Karte der Ente mit **Start**, **Stopp** und
**Alle loslassen** (Not-Aus).

## 5. Einrichten

Im Panel, in dieser Reihenfolge (docs/roboter.md, „Das Panel“). Die Ente liegt dabei auf dem Tisch oder
hängt; nichts hier lässt sie laufen.

1. **Scannen**: 15 Servos und die IMU-Platine (ID 200) antworten. Fehlt einer: Stecker, ID (Schritt 2).
   Steht im Abschnitt Servos „IMU-Platine: keine Antwort“, obwohl „Servos suchen“ die ID 200 findet, antwortet
   die Platine nur an einem bestimmten Platz der Sammelabfrage; den findet der Daemon beim Start selbst und nennt
   ihn in seinem Protokoll („the IMU board answers first/last in the sync read“).
2. **Richtung** je Gelenk: „Alle halten“, dann je Zeile ±20 Schritte. Die Tabelle zeigt Modell-Grad;
   das Gelenk muss sich so bewegen wie die Puppe im Lehrer („Puppe folgt der Ente“). Läuft eines
   verkehrt, „Richtung ±“ in seiner Zeile.
3. **Nullpunkt-Kalibrierung**: „Alle loslassen“, die Ente von Hand gerade hinstellen – Beine gestreckt,
   Füße flach und parallel, Rumpf aufrecht, Kopf geradeaus, Schnabel zu. Dann „Alle halten“: Sie hält
   genau diese Stellung, und erst gehalten nimmt die Ente das Kalibrieren an (losgelassen lehnt sie es
   ab: „alles wurde losgelassen: erst wieder halten (Drehmoment an)“). Alle Gelenke auswählen →
   Vorschau ansehen (über 30° fragt das Panel nach: dann sitzt meist ein Servohorn einen Zahn versetzt –
   umstecken statt wegkalibrieren) → „Ausgewählte kalibrieren“. „Letzte rückgängig“ nimmt es zurück.
   Danach „Alle halten“ und die Pose „Null“ anfahren: Die Ente steht so gerade wie eben von Hand.
4. **IMU-Einbaulage**: die fünf Schritte (ruhig, vor, zurück, links, rechts kippen), die Rückfragen
   abhaken. Danach zeigt die Übersicht „2 IMU-Einbaulage: verifiziert“.
5. **Freigeben**: im Schritt „Bewegung freigegeben“ des ersten Starts auf „Bewegung freigeben“ drücken (das
   schreibt `motion_enabled = true` in die Kalibrierdatei). Das ist die bewusste Unterschrift unter 1–4; ohne sie
   und ohne `imu_mount_verified = true` nimmt der Regler die Ente nicht („3 Bewegung
   freigegeben“).
6. **Not-Aus ausprobieren**, vor dem ersten Start: die Ente am Kopf halten, „Alle halten“, dann „Alle loslassen“ – alle
   Servos werden sofort weich und bleiben es, bis wieder gehalten wird („5 Not-Aus ausprobiert“). Diesen Knopf ab jetzt
   blind finden. Dann dasselbe mit dem Schalter in der Akkuleitung (Schritt 10): Er wirkt auch, wenn das WLAN weg ist.

## 6. Wiegen: wie schwer, und wo das Gewicht sitzt

Beides mit einer Küchenwaage, im Roboter-Panel unter „Erster Start“ → **Gewogen**. Zu zerlegen ist nichts, und einzutragen
ist es nur dort: Panel und Lehrer nehmen dieselben zwei Zahlen.

1. **Das Ganze:** die fertige Ente mit Akku auf die Waage, die Gramm eintragen.
2. **Wo es sitzt:** „Stehposition halten“ – die Ente bleibt steif. Neben die Waage ein gleich hohes Buch, auf beide quer
   einen Stift, die Waage auf 0. Die Ente auf beide Stifte stellen: vorn die Fußspitzen auf den Stift der Waage, hinten das
   Fußende auf den Stift des Buchs. Nicht berühren, ablesen, eintragen, „Speichern“, solange sie dort steht.

Daraus rechnet Kern den Schwerpunkt (`game::duck_balance`): Die Sohle ist 54 mm lang, 1 mm sind 14,5 g. Wie schief die
Ente dabei steht, nimmt der Daemon aus ihrem Lagesensor und rechnet es heraus (1° macht 35 g). Er nimmt die Zahl nur an, wenn
sie steif in der Stehposition ist, höchstens 5° schief und der Schwerpunkt höchstens 2,5 cm neben dem des Modells. Auf
etwa 3 mm genau ist das, geschätzt: Die Stifte liegen auf 1–2 mm richtig, der Lagesensor auf rund 1°. Gemessen wird nur vorn
und hinten; wie hoch das Gewicht sitzt und ob es links oder rechts mehr ist, nicht. Der Unterschied zum Modell wird ganz dem
Rumpf zugeschrieben, weil dort Akku und Board sitzen.

**Darauf kommt es an** *[gemessen 26.12.2026, simuliert, 0,782 kg, `kern_lehrer --eval … --task velstand --masse 0.782 --zehen …`]*:

| Schwerpunkt gegen das Modell | eingebautes velstand |
|---|---|
| 12 bis 8 mm weiter hinten | läuft höchstens 0,12 m/s bei 0,3, 9 bis 3 von 32 Stürzen, kommt aus Rücken- und Seitenlage nicht hoch |
| 6 und 4 mm weiter hinten | läuft 0,06 und 0,08 m/s, steht in 56 und 57 von 64 auf |
| **2 mm weiter hinten bis 6 mm weiter vorn** | **besteht**: 0,17 bis 0,25 m/s, höchstens 2 von 32 Stürzen |
| 8 und 10 mm weiter vorn | 4 und 5 von 32 Stürzen |
| 12 und 15 mm weiter vorn | 15 und 26 von 32 Stürzen |

Ein Akku von 100 g, 3 cm weiter hinten, macht knapp 4 mm. Liegt der Schwerpunkt außerhalb, sagt das Panel, um wie viel 100 g
in der Ente zu verschieben sind. Das ist der schnellste Weg. Geht es nicht: **„Für diese Ente trainieren“** (Schritt 8). Ob ein
Training einen weit verschobenen Schwerpunkt ausgleicht, ist nicht gemessen.

> **Überholt (29.12.2026):** Der Kopf der gebauten Ente ist gewogen und wiegt 275 g, nicht 380 g (docs/kalibrierung.md,
> „Gewogen“). Die Messungen hier gelten für die geratenen Köpfe; `hd1910-chris` meint darin den Stand vom 27.12.2026.

**Der Kopf** *[gemessen 27.12.2026, simuliert, 0,782 kg; im Modell 295 g mit Hals und Schnabel]*: Nicht nur sein Gewicht zählt,
auch wo sein Schwerpunkt sitzt. Beides steht im Profil des Roboters (`robotHead`, `robotHeadForward`, `robotHeadUp`; auf der
Kommandozeile `--kopf` in kg, `--kopf-vor`, `--kopf-hoch` in mm gegen das Modell). Gemessen wird er am abgenommenen Kopf: auf
der Waage, und auf einem Stift ausbalanciert, einmal aufrecht und einmal auf dem Schnabel. Eine Eingabe im Panel gibt es dafür
noch nicht.

| Kopf | eingebautes velstand |
|---|---|
| 340 g | **besteht**: 0,24 m/s, 2 von 32 Stürzen, 63 von 64 auf |
| 360 g | 5 von 32 Stürzen, 62 von 64 auf |
| 360 g, Schwerpunkt 15 mm höher | 16 von 32 Stürzen, 40 von 64 auf |
| 360 g, 15 mm weiter hinten | 11 von 32 Stürzen, 45 von 64 auf |
| 380 g | 15 von 32 Stürzen |
| 410 g | 21 von 32 Stürzen, kommt nicht hoch |

Das reine Aufsteh-Netz (`standup_hd1910`, Gangart alpha) trägt mehr: mit 320 bis 400 g, der Schwerpunkt um 5 mm
hinter und 5 mm über dem des Modells, je Richtung um 10 mm gestreut (`hd1910-chris`), steht es in 62 von 64 Episoden auf; mit
400 g und 15 mm höher in 32 von 64, dazu 15 mm weiter hinten in 40 von 64. Der Läufer derselben Gangart fällt auf dieser Ente
in 14 von 32. 

**Der Schwung nach hinten** *[gemessen 27.12.2026, simuliert]*: Der schwere Kopf schwingt beim Aufstehen weiter und schlägt auf
den Boden. `kern_lehrer --eval` zählt das jetzt, denn `up` fragt nur, wie es endet („head on the floor again after it had been
up“). Mit dem Kopf des Modells (295 g): velstand 2 von 64, der Aufsteher (alpha) 0 von 64. Mit dem von `hd1910-chris`: velstand
16 von 64 (auf in 48 von 64), der Aufsteher 6 von 64 (auf in 62 von 64). Die Trägheit des Kopfes wächst im Training mit seinem
Gewicht und der Lage seines Schwerpunkts mit (`set_micro_duck_servo`).

Die gebaute Ente blieb nach dem Aufstehen nie stehen und fiel immer nach hinten (Chris, 27.12.2026). Der ganze Regler von
`kern_robotd` (Netze, Antwort auf einen Sturz, „in der Hand“) auf der Ente mit 0,782 kg, der Schwerpunkt des Kopfes 5 mm hinter
und 5 mm über dem des Modells, 24 Würfe in beliebiger Lage, 12 s:

| Kopf | velstand: am Ende oben | nach hinten gekippt | alpha: am Ende oben | nach hinten gekippt |
|---|---|---|---|---|
| 295 g (Modell) | 24 | 2 | 24 | 2 |
| 360 g | 24 | 3 | 24 | 1 |
| 380 g | 17 | 15 | – | – |
| 390 g | 10 | 16 | – | – |
| 400 g | 2 | 19 | 24 | 4 |
| 420 g | – | – | 24 | 4 |
| 400 g, Messwerte 2 Takte später, Gyro-Median | – | – | 24 | 4 |

Danach 12 s Laufen (16 Würfe, 400 g): alpha ohne Sturz 16 von 16 mit 0,21 m/s, velstand 2 von 16. **Mit schwerem Kopf also die
Gangart „alpha“ wählen** (Roboter-Panel). Verspätete Messwerte allein (2 Takte, Kopf 360 g) werfen unter diesem Regler keine
der beiden um; im strengeren Zufall des Trainings (Stöße, Nullpunkte, IMU schief montiert) kosten sie viel, darum trainiert das
Profil mit bis zu 0,04 s (`sensorDelayMax`) und dem Median des Daemons (`sensorFilter`). Dieser Median wirkt wie im Daemon auf
den Kreisel, den das Netz bekommt. Seit dem 28.12.2026 gilt er auch auf der sauberen Ente der Prüfung und im Studio (docs/lehrer.md,
„Anlaufen aus dem Stand“). An der gebauten Ente ist beides nicht gemessen: weder ihr Kopf noch die Verspätung.

„Für diese Ente trainieren“ (velstand) lernt von einem Läufer
und einem Aufsteher und braucht erst einen Läufer für diese Ente (`mag-auftrag.json`, `hd1910-chris`).

Das Gesamtgewicht verzeiht mehr: Das eingebaute velstand besteht von 0,75 bis 0,90 kg, bei 1,00 kg nicht (docs/walker.md).

## 7. Servo nachmessen (empfohlen, vor dem ersten Lauf auf dem Boden)

Das Servomodell ist ein Fit aus dem XgoDuck-Projekt. Ob die eigenen Servos dazu passen, zeigt eine
Messfahrt an **einem** Servo (einem der 15 vor dem Einbau, oder einem sechzehnten) mit Pendelarm und
bekanntem Gewicht (docs/roboter.md, „Messfahrt“):

- Aufbau: Servo fest eingespannt, Achse waagerecht, ein steifer Arm am Horn, am Ende ein Gewicht.
  Gewicht (kg) und Abstand Achse–Gewicht (m) messen, den Arm selbst wiegen. Der Arm hängt senkrecht
  nach unten, wenn der Servo in der Mitte steht (Rohwert 2048), und braucht rundum Platz.
- Fahren, auf der Radxa (oder am Rechner mit USB-Adapter):

```
systemctl stop kern-robotd
kern_robotd --messfahrt --id 1 --masse 0.2 --laenge 0.1 --armmasse 0.01 --logs messfahrten --trajektorie alle
systemctl start kern-robotd
```

Das sind 20 Fahrten von je etwa zehn Sekunden (vier davon mit einem harten Viertelkreis-Sprung: Der Arm
schlägt aus, Platz lassen). Am Ende steht das **Urteil**: jede Fahrt gegen das
Modell nachgerechnet, die mittlere Abweichung in mrad, ein mitgeschätzter Nullpunkt-Versatz des Arms und
`FITS` (bis 20 mrad), `BORDERLINE` (bis 50 mrad) oder `DIFFERS` (docs/roboter.md, „Messfahrt“). Für
schon gefahrene Protokolle: `kern_robotd --messfahrt-pruefen messfahrten` (auf mag:
`kern_lehrer --messfahrt-pruefen messfahrten`).

- **`FITS`**: nichts zu tun, das Training gilt für diese Servos.
- **`BORDERLINE`**: erst Masse, Länge und Akku der Messfahrt prüfen und noch einmal fahren. Bleibt es
  dabei, die Protokolle aufheben und Claude geben.
- **`DIFFERS`**: nicht auf dem Boden laufen lassen. Das Urteil nennt, ob der zweite Fit (`hd1910-b`)
  passt; dann genügt `"servo": "hd1910-b"` im Dauerauftrag. Passt keiner, wird aus denselben Protokollen
  der eigene Servo: `kern/tools/servo_fit.sh messfahrten hd1910-chris` (auf einem Rechner mit dem
  Repository; es rechnet Stunden) schreibt `kern/servos/hd1910-chris.json` und sagt selbst, ob das
  Modell auch die Fahrten trifft, die es nie gesehen hat. Die Datei und `"servo": "hd1910-chris"` im
  Dauerauftrag einchecken – mag trainiert darauf. Einzelheiten: docs/kalibrierung.md, „Der eigene Fit“.

Die Prüfung selbst hat eine Grundabweichung: Gegen MuJoCo mit BAM (den Simulator, in dem trainiert
wird) rechnet Kern die 20 Fahrten auf 0,2 mrad gleich, gegen BAMs eigenen Simulator (mit dem der Fit
entstand) auf 8 mrad, fast alles beim frei fallenden Arm. Von den 20 mrad gehören also bis zu 8 der
Prüfung, nicht dem Servo.

## 8. Trainieren

**Das Laufnetz für die gebaute Ente ist fertig:** `kern/policies/velocity_hd1910-chris.onnx` (mags Lauf `5939d1b2`, Runde
8000, auf der gewogenen Ente trainiert; geprüft: steht, läuft 0,218 m/s bei 0,3, dreht 0,789 rad/s bei 0,8, fällt in 1 von 32 gestreuten
Episoden). mag trainiert zurzeit nicht (docs/lehrer-mag.md, „Der Dauerauftrag“).

Neu trainiert wird nur, wenn Schritt 6 oder 7 es verlangt – **im Studio**:

- **Der Schwerpunkt passt nicht (Schritt 6):** im Roboter-Panel „Für diese Ente trainieren“. Der Lehrer öffnet sich fertig
  eingestellt: auf mag, „Das eine Netz: läuft, steht, steht auf“ (velstand, darauf läuft die Ente), HD-1910, das Gewicht und
  was davon an den Fußspitzen steht. Prüfen, **Start.** Hat das Netz bestanden, schickt es „Auf die echte Ente“
  dorthin.
- **Das Servomodell passt nicht (Schritt 7):** dieselben Felder von Hand. Unter „Was“ das Netz, unter „Servos“ das passende
  Modell (`hd1910-b` oder das eigene, `kern/servos/<name>.json`; es steht zur Wahl, sobald sein Profil eingecheckt und auf mag
  angekommen ist).

mags Adresse trägt man einmal ein. „Endet, wenn seine Netze mags Prüfung bestehen“ (3 in Folge) und „Geht von mags weitestem
Training … weiter“ bleiben angehakt: Die Iterationen sind nur die Obergrenze, und das Training beginnt nicht von null, wenn
mag schon eines derselben Aufgabe und Servos hat. Es läuft auf mag weiter, auch wenn das Studio geschlossen wird; beim nächsten
Öffnen findet der Lehrer es wieder.

Was das Panel im Einzelnen anbietet: docs/studio.md, „Der Lehrer“; was der Job trägt: docs/lehrer-mag.md,
„Aus dem Studio“. Der Dauerauftrag (`kern/tools/mag-auftrag.json`) bleibt der Weg für Folgen, die ohne
Zutun nacheinander laufen sollen (Lauf-Lehrer, dann Aufsteh-Lehrer: docs/lehrer-mag.md, „Stufen“).

mag prüft alle 500 Runden das neueste Netz auf dem Roboter, für den es trainiert ist
(Stehen, vorwärts 0,3 m/s, Drehen 0,8 rad/s je 20 s, dann 32 gestreute Episoden: Gewicht, Akku, Reibung,
Verzögerung, Stöße wie im Training), und legt es als Zweig `netz/velocity-<Lauf>-<Runde>` ab, mit
`pruefung.txt` daneben (letzte Zeile: `verdict: PASS` oder `FAIL` mit dem Grund). Das neueste bestandene
ist der Zweig `netz/velocity-<servo>-bestanden`:

```
git fetch origin netz/velocity-hd1910-bestanden
git show FETCH_HEAD:pruefung.txt            # was die Prüfung gemessen hat
git show FETCH_HEAD:n.onnx > alpha_walking.onnx  # das Netz
```

Von Hand prüfen: `kern_lehrer --eval n.onnx --task velocity --profil hd1910 [--masse 0.812]`.

## 9. Netz auf die Ente

**Zu kopieren ist nichts.** `kern_robotd` trägt die Netze für diese Ente in sich und läuft ohne Zutun
in der **Gangart alpha** (seit 27.12.2026), auf denselben Dateien wie die simulierte Ente (docs/walker.md, „Eine Ente,
überall“): das Laufnetz (`velocity_hd1910-chris.onnx`, auf der gewogenen Ente trainiert) und das Aufsteh-Netz (`standup_hd1910.onnx`), beide vom Lehrer für
HD-1910 trainiert. Im
Panel steht unter „Laufen (Kern-Regler)“ die Gangart **alpha**; „Pause beim Hochheben“ bleibt auf „automatisch“: an im
Stand, aus, solange das Laufnetz läuft.

Die andere Gangart, **velstand**, ist ebenso eingebaut: ein Netz für alles (`velstand_hd1910.onnx`). Mit einem Kopf ab
etwa 380 g kippt es in der Simulation nach hinten (Schritt 8). Dort ist die Pause beim Hochheben immer an.

**Ein neueres Netz** (Schritt 8) kommt unter dem Namen seiner Rolle auf die Ente (`velstand.onnx`,
`alpha_walking.onnx` oder `alpha_stand.onnx`) und hat dann Vorrang vor dem eingebauten, zum Beispiel:

- Als Datei:

```
scp alpha_walking.onnx root@<ente>.local:/opt/kern-robot/policies/alpha_walking.onnx
ssh root@<ente>.local systemctl restart kern-robotd
```

- Aus dem Roboter-Panel, „Laufen (Kern-Regler)“ → **„Netz aus Datei“**: die `.onnx`-Datei wählen, auch am Telefon. Das Netz
  sagt selbst, wofür es trainiert ist, kommt an diese Stelle, und die Ente nimmt die Gangart, die es nutzt.
- Oder aus dem Lehrer nach einem Training (oder unter „Frühere Läufe“ → „Testen“): **„Auf die echte Ente“**, für Laufen,
  Aufstehen und velstand; das Roboter-Panel muss mit der Ente verbunden sein und fragt vor dem Ersetzen nach. Ein Netz des
  Levels geht im Roboter-Panel unter „Lehrer“ mit „Als Laufnetz“ denselben Weg.

Die gewählte Gangart merkt sich die Ente über einen Neustart hinweg.

Vorrang hat dort nur ein Netz, das Kerns Lehrer trainiert hat. Pollens `velstand.onnx`, `alpha_walking.onnx`
und `alpha_stand.onnx` (für XL330, Teil von Pollens Satz) übergeht der Daemon, und `install.sh` legt es gar nicht erst in
`/opt/kern-robot/policies`: Ein Update lässt ein dort abgelegtes Lehrer-Netz stehen. Es hat dann auch
Vorrang vor dem Netz, das ein neuerer Daemon mitbringt – wer das eingebaute will, löscht die Datei. Welches Netz läuft, sagt `hello` (`alpha_walking`: `file`
oder `builtin`, ebenso `velstand` und `alpha_stand`) und das Protokoll beim Start des Reglers.

**Die übrigen Netze** des Satzes – Hinsetzen, Aufheben vom Boden, Schuss links und rechts, Rolle – sind
Pollens, für XL330 trainiert. In der Simulation tun sie mit den HD-1910 (beide Fits, 0,82 kg, so wie der
Roboter sie fährt), was sie sollen, und die Ente steht drei Sekunden danach: Sitzen senkt den Rumpf auf
0,53 seiner Höhe, der Schuss treibt den Ball so weit wie mit Pollens Servos, die Rolle geht über den
Kopf – auf dem ersten Fit nicht ganz herum (Aufrichtung bis −0,72 statt −1,0), sie endet trotzdem auf den
Füßen. Das ist je ein Lauf ohne Variation (Test `micro_duck_moves_of_pollens_set_on_the_hd1910`): dass sie
gehen, nicht wie robust. Ein eigenes Training dieser Netze gibt es noch nicht.

Beim Start des Reglers meldet der Daemon im Protokoll, welches Netz läuft, woher es kommt und für welche
Servos es trainiert ist („velstand.onnx (built in): trained by Kern for this duck's HD-1910 servos …
it runs as trained“). Ein Netz von Kerns Lehrer läuft auf der Ente so, wie es trainiert wurde
(docs/roboter.md, „Laufen“). Ein Netz für XL330-Servos auf dieser Ente meldet er als Warnung – dann nicht
laufen lassen. (Bis zum 18.12.2026 trug der Daemon als `velstand.onnx` Pollens Netz für XL330 und warnte,
wer die Gangart velstand wählte; seitdem trägt er das des Lehrers für diese Ente.) Die Meldung steht im Panel unter „Protokoll“, nicht im Journal.

## 10. Laufen: aufgehängt, stehen, gehen

Jede Stufe erst, wenn die davor ruhig war. Eine Hand bleibt am Not-Aus („Alle loslassen“), der Akku
ist voll (über 7,6 V in der Anzeige; unter 6,6 V startet der Regler nicht, und unter 6,0 V beim Laufen hört
er auf – dann laden, nicht weiter versuchen), die Start-Checkliste in der Übersicht ist bis Punkt 5 grün.

**Vorher, Pflicht:**

- Ein **Schalter in der Akkuleitung**, mit einer Hand zu erreichen. „Alle loslassen“ braucht WLAN, Board und Bus; der Schalter
  nicht.
- Ein Akku aus zwei Zellen ohne Schutzschaltung (BMS): **jede Zelle einzeln messen**. Der Daemon sieht nur die Summe, eine
  leere Zelle neben einer vollen sieht er nicht. Richtwerte für Lithium-Zellen: jede 3,7 bis 4,2 V, höchstens 0,05 V
  auseinander. Ein Akku, der schon unter 3 V je Zelle lag (6 V zusammen), ist tiefentladen: nicht mehr laden, ersetzen.
- Der **Not-Aus ist ausprobiert** (Schritt 5.6).
- Das **Gewicht** sitzt, wo das Netz es kennt (Schritt 6, im Panel „Gewogen“). Für das Kalibrieren und die steifen Stellungen
  braucht es das nicht, für Stehen, Gehen und Aufstehen aus eigener Kraft schon.
- Die Ente ist **gegen Umfallen gesichert** (Schlaufe am Rumpf, weicher Untergrund). Eine Hand am Schalter, keine an den
  Gelenken.

**A. Aufgehängt** (Füße 2–3 cm über dem Tisch; am Rumpf gehalten oder an einer Schlaufe):

1. Panel → „Roboter-Log“ → „Aufnehmen“.
2. **Start** auf der Karte oben (dasselbe wie „Laufen (Kern-Regler)“ → „Laufen“ mit allen Schiebereglern auf 0;
   Gangart alpha ist die Voreinstellung, Schritt 9). Die Ente richtet sich eine Sekunde lang in die Grundpose auf; ohne Boden unter den Füßen
   bewegt das Netz die Beine, dann erkennt der Regler, dass sie gehalten wird (unter den Reglern steht
   „held“, in der Simulation nach 1,1 s; unter velstand nach 4,4 s), und die Beine gehen in die
   Haltepose und stehen still. Erwartet: danach kein Zittern, kein Brummen, kein Servo über 50 °C, die
   Füße parallel. Zittert ein Gelenk: „Alle loslassen“, Nullpunkt und Richtung dieses Gelenks prüfen
   (Schritt 5). Bleibt „held“ aus und die Beine suchen weiter: Regler stoppen – ob eine aufgehängte
   echte Ente als gehalten gilt, ist nur in der Simulation erprobt.
3. Vorwärts langsam auf 0,1, dann 0,2 m/s: Die Beine schreiten abwechselnd in der Luft, etwa vier
   Aufsetzer je Sekunde (unter einem Laufbefehl ruht die Erkennung, „walk“ steht da). Drehen
   ±0,5 rad/s: Die Schritte drehen in die befohlene Richtung. Regler auf 0: Das Stand-Netz bewegt die
   Beine noch, bis die Erkennung wieder sicher ist (in der Simulation zehn bis zwölf Sekunden), dann „held“.
   Wer nicht warten will, stoppt den Regler.
4. Die Ente von Hand 20° nach vorn, hinten, links, rechts kippen: Die Füße arbeiten **gegen** das
   Kippen. Arbeiten sie mit dem Kippen, ist die IMU-Einbaulage falsch (Schritt 5.4) – nicht auf den Boden.
5. „Laufen stoppen“, Log „Stopp“ → „CSV herunterladen“. Die Datei aufheben (`aufgehaengt.csv`).

**B. Stehen** (auf dem Boden, griffiger Untergrund, kein Teppich mit Schlingen; die Schlaufe am Rumpf lose, sodass sie nur
einen Sturz auffängt; eine Hand am Schalter, keine an den Gelenken):

1. Die Ente in der Grundpose hinstellen und festhalten, **Start**, loslassen.
2. Sie steht 30 Sekunden, ohne zu wandern. Leicht antippen (vorn, hinten, seitlich): Sie fängt sich mit
   kleinen Schritten. Fällt sie: Der Regler lässt sie weich fallen und parkt; „Alle loslassen“,
   aufheben, Ursache suchen (Log), nicht einfach wiederholen.
3. Übersicht: „6 Gestanden“ ist grün.

**C. Gehen**:

1. Vorwärts 0,1 m/s, zwei Meter. Dann 0,2, dann 0,3. Dann Drehen ±0,5 und ±0,8 rad/s auf der Stelle.
2. Mit dem Gamepad dasselbe (Start-Checkliste „4 Gamepad“).
3. Dabei wieder das Roboter-Log aufnehmen: 30 s stehen, 30 s vorwärts 0,2, 30 s drehen
   (`boden.csv`).

**Danach** die beiden CSV-Dateien nach mag kopieren und vergleichen – je Takt 61 Beobachtungen und 14
Aktionen der echten Ente gegen dieselben Aktionen in der Simulation:

```
kern_lehrer --abgleich boden.csv --profil hd1910
```

Die Abweichung je Sensor (Gyro, Schwerkraft, Gelenkwinkel, je Gelenk) zeigt, wo Ente und Zwilling
auseinanderliegen (docs/kalibrierung.md, „Abgleich“). Große Abweichung an einem Gelenk: dessen Nullpunkt;
an allen: Servomodell (Schritt 7) oder Gewicht (Schritt 6).

## Was offen ist, solange die Hardware fehlt

- **Gewicht**: bis zum Wiegen ein Bereich (Schritt 6); danach ein Befehl.
- **Servomodell**: richtig gerechnet (geprüft gegen MuJoCo mit BAM), aber an den eigenen Servos noch
  nicht gemessen (Schritt 7). Die Schwellen der Messfahrt-Prüfung (20 und 50 mrad) sind gesetzt, nicht
  an echten Servos geeicht.
- **Auf echter Hardware** ist dieser Weg noch nicht gegangen worden. Daemon, Bus und Panel sind gegen
  die aufgezeichneten Bytes der Replik und auf der virtuellen Ente geprüft (docs/roboter.md).
