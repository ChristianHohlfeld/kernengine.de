# Lehrer: MAG als optionaler Trainingsrechner

Im Lehrer unter **Training → Rechenbackend** ist **Lokal** für neue Trainings vorausgewählt. Bei hinterlegter MAG-Adresse wird beim Öffnen geprüft, ob ein bestehender Trainingslauf übernommen werden muss.
Das lokale WASM-Training, die Keyframes, die Aufgaben, das Level und der ONNX-Import bleiben unverändert.
Nur bei MAG wird eine private HTTPS-Verbindung benutzt. Die Adresse wird einmalig auf dem Gerät gespeichert; danach bleiben die Verbindungseinstellungen eingeklappt. Kein Anwendungstoken; die Zugriffsberechtigung liegt vollständig bei Tailscale. Keine automatische Umleitung eines neuen lokalen Trainings auf MAG und kein CPU-Fallback bei einem HIP-Fehler.

## Installation auf MAG (Ubuntu, Benutzer chris)

Voraussetzungen: der bestehende MAG-Stack mit seiner GPU-Sperre, ein funktionierendes ROCm/HIP
für alle MI50-Karten (gfx906), die Kern-Build-Voraussetzungen und Tailscale. Die native HIP-Variante
muss auf **demselben Git-Commit** gebaut werden wie das veröffentlichte Studio. Auf dem Server
wird kein Kernel, Treiber oder bestehendes MAG-Deployment geändert.

Einmalig ein eigenes Checkout anlegen (nicht in MAGs bestehendem Repo):

~~~bash
sudo install -d -o chris -g chris /opt/kern-lehrer
git clone https://github.com/ChristianHohlfeld/kernengine.de.git /opt/kern-lehrer
cd /opt/kern-lehrer
# Nach Freigabe den vollständigen SHA des Studio-Builds aus editor/build.json auschecken:
STUDIO_SHA="$(curl -fsS https://kernengine.de/editor/build.json | python3 -c 'import json,sys; print(json.load(sys.stdin)["sha"])')"
git checkout --detach "$STUDIO_SHA"
# HIPCC bzw. PATH/LD_LIBRARY_PATH auf MAGs tatsächlich funktionierendes ROCm setzen.
KERN_LEHRER_HIP=1 KERN_HIP_ARCH=gfx906 kern/tools/lehrer.sh /opt/kern-lehrer/build-hip
~~~

Vor dem Dienststart prüfen, dass beide Sperrdateien des bestehenden MAG-Stacks vorhanden und
für chris zugänglich sind: /var/lib/mag-idol/gpu.lock und /var/lib/mag-idol/gpu.lock.idol.
Sie **nicht** ersetzen oder neu erzeugen, solange MAG läuft.

~~~bash
sudo install -d -m 755 /usr/local/lib/kern-lehrer
sudo install -o root -g root -m 755 kern/tools/mag-exclusive.py /usr/local/lib/kern-lehrer/mag-exclusive.py
sudo install -o root -g root -m 644 kern/tools/mag-lehrer.service /etc/systemd/system/mag-lehrer.service
printf '%s\n' 'chris ALL=(root) NOPASSWD: /usr/local/lib/kern-lehrer/mag-exclusive.py enter, /usr/local/lib/kern-lehrer/mag-exclusive.py leave' | sudo tee /etc/sudoers.d/kern-lehrer >/dev/null
sudo chmod 440 /etc/sudoers.d/kern-lehrer
sudo visudo -cf /etc/sudoers.d/kern-lehrer
# Die Umgebungsdatei des Dienstes muss es geben (sie darf leer sein). Seinen Build liest der Dienst
# aus build-hip/BUILD; alte KERN_LEHRER_BUILD- und KERN_LEHRER_TOKEN-Zeilen sind ohne Wirkung.
if ! sudo test -e /etc/kern-lehrer.env; then
  sudo install -m 600 /dev/null /etc/kern-lehrer.env
fi
sudo systemctl enable mag-lehrer.service
# Bauen, Dienst, GPU-Sperrskript und Timer einrichten, starten (nächster Abschnitt):
HIPCC=/pfad/zu/hipcc kern/tools/mag-lehrer-update.sh
~~~

## Nach jedem Release des Studios: mag zieht selbst nach

Studio und Dienst sprechen nur miteinander, wenn sie derselbe Build sind (das Studio schickt seine
Build-ID mit, der Dienst lehnt eine andere ab): Physik und Aufgaben müssen auf beiden Seiten dieselben
sein. mag hält sich deshalb selbst aktuell:

- Der Timer `mag-lehrer-update.timer` startet alle fünf Minuten `mag-lehrer-update.sh --auto`
  (als `chris`, ohne sudo, 14 Compiler bei niedriger Priorität).
- Ist auf kernengine.de ein anderer Build live als der, mit dem der Dienst antwortet, und läuft
  **kein** Training: Stand holen, `kern_lehrer` (HIP) bauen, `build-hip/BUILD` schreiben, den
  eigenen Dienstprozess beenden – systemd startet ihn neu (`Restart=always`), und er liest seinen
  Build aus `build-hip/BUILD`.
- Läuft ein Training, wartet das Update, bis es fertig ist; es wird nie unterbrochen. Auch ein
  pausiertes Training gilt als laufend: erst fortsetzen und beenden lassen oder stoppen. In dieser
  Zeit nimmt mag vom neuen Studio keinen neuen Auftrag an.
- Ändert ein Release eine der Dateien, die root installiert hat (`mag-lehrer.service`,
  `mag-exclusive.py`, die beiden Update-Units), rührt `--auto` nichts an, schreibt das ins Journal
  (`journalctl -u mag-lehrer-update.service`) und endet mit 3. Dann einmal von Hand, mit sudo:

~~~bash
/opt/kern-lehrer/kern/tools/mag-lehrer-update.sh            # der Build, der auf kernengine.de live ist
/opt/kern-lehrer/kern/tools/mag-lehrer-update.sh <commit>   # oder ein bestimmter Stand
~~~

Nachsehen, was der Timer getan hat:

~~~bash
systemctl list-timers mag-lehrer-update.timer              # letzter und nächster Lauf
journalctl -u mag-lehrer-update.service -n 20 --no-pager   # was die letzten Läufe gesagt haben
curl -fsS -H 'X-Kern-Lehrer: 1' http://127.0.0.1:8799/v1/info   # der Build, mit dem der Dienst antwortet
~~~

Ein Lauf, der nichts zu tun hatte (mag ist aktuell), sagt nichts. Ein Update schreibt
`building … with …/hipcc` und `running build …`; `waiting for the running training to finish` und
`Run once by hand` erklären sich selbst.

Derselbe Befehl richtet das Ganze auch zum ersten Mal ein (Dienst, GPU-Sperrskript, Timer). Von Hand
gestartet hält er ein laufendes Training an und sichert es (das tut der Dienst beim Stoppen).

Den ROCm-Compiler nimmt das Skript aus `HIPCC`, sonst den des letzten Baus (`build-hip/.hipcc`),
sonst aus dem PATH, sonst den neuesten unter `/opt/rocm*/bin/hipcc`; findet es keinen, sagt es das
und ändert nichts. Einmal mit `HIPCC=/pfad/zu/hipcc …/mag-lehrer-update.sh` genannt, merkt es sich
den Ort (auf mag: `/home/chris/idol-mi50/rocm-6.3.4/root/opt/rocm-6.3.4/bin/hipcc`). Liegt der
Compiler in einem eigenen ROCm-Verzeichnis, setzt das Skript `ROCM_PATH`, `HIP_PATH`, `PATH` und
`LD_LIBRARY_PATH` für den Bau selbst. „running build …“ meldet es erst, wenn der Dienst auf
`127.0.0.1:8799/v1/info` mit genau diesem Build antwortet.

Geprüft wird der Ablauf ohne mag in `kern/tests/mag_update_test.sh` (CI): eigener Checkout, der echte
Dienst, ein „Live“-`build.json`, ein echter CPU-Bau – gleicher Build, Seite nicht erreichbar, Training
läuft, Datei von root geändert, Update, zwei Updates zugleich. Der HIP-Bau und systemd selbst sind
nur auf mag zu prüfen.

Falls das ROCm-Setup eine eigene Bibliothek benötigt, ergänze im EnvironmentFile
den tatsächlichen LD_LIBRARY_PATH. Kein HIP_VISIBLE_DEVICES setzen; alle für den Dienst
sichtbaren GPUs werden erkannt und einzeln geprüft.

HTTP bindet nur an 127.0.0.1:8799. Verwende **Tailscale Serve**, nicht Funnel. Prüfe
zuerst mit "tailscale serve status", ob Port 8443 frei ist; nichts Bestehendes überschreiben.
Für einen freien Port beispielsweise:

~~~bash
sudo tailscale serve --bg --https=8443 http://127.0.0.1:8799
tailscale serve status
~~~

Nur ausdrücklich berechtigte Geräte dürfen über Tailscale-ACLs/Grants auf den Lehrer-Port zugreifen. Kein Funnel und keine weitere Weiterleitung des Loopback-Ports. Jeder berechtigte Client kann Trainingsaufträge steuern; der feste X-Kern-Lehrer-Header ist kein Geheimnis, sondern verhindert einfache browserbasierte Cross-Origin-Schreibanfragen zusammen mit der Origin-Prüfung. Der Dienst muss ausdrücklich mit --tailnet-only gestartet werden. Im Editor die HTTPS-Adresse aus der Ausgabe (inkl. Port) einmalig in den Verbindungseinstellungen eintragen. Im Browser ggf. den lokalen Netzwerkzugriff erlauben. Die private Adresse bleibt auf dem Gerät und wird nicht in die öffentliche Website eingebaut. HTTP-Status und Methode (ohne Nutzdaten, Header oder Job-IDs) erscheinen im Journal.


## Lauf und Ressourcen

Der Dienst akzeptiert eine Aufgabe, Seed, Enten pro Worker, Iterationen und die beiden
bestehenden PPO-Einstellungen. Alle CPUs im Affinitätsbereich des Dienstes werden verwendet,
keine CPU-Quote. Die GPU-Prioritätssperre wird exklusiv gehalten. Eine bereits laufende
Idol-GPU-Aufgabe darf fertig werden (nicht mitten in GPU-Arbeit einfrieren); danach pausiert
der Root-Hook die bekannten MAG-Rechendienste. Bereits vorher inaktive oder eingefrorene
Dienste werden nicht gestartet/aufgetaut. h3d wird nach Erwerb des GPU-Locks regulär gestoppt,
damit der VRAM frei wird, und am Ende wieder gestartet. MAG-Netzwerk, Speicher und Chat-UI
bleiben erreichbar. Keine Gewichte werden gelöscht oder verändert.

Box3D, kleine Inferenz-Batches, ELU, Adam und die PPO-Steuerung bleiben auf der CPU. Große
dichte Vorwärts- und Gradientenberechnungen werden mit HIP auf die sichtbaren GPUs verteilt.
Der native Start prüft auf jeder GPU die Ergebnisse gegen die CPU. Die GPU-Variante ist ein
optionaler Build; keine ROCm-Abhängigkeit für WASM/CPU. Die volle GPU-Auslastung oder ein
Geschwindigkeitsfaktor ist erst nach Messung auf MAG belegbar. Bitgleichheit ganzer HIP-Läufe
ist nicht durch den kleinen Selbsttest bewiesen.

Start/Pause/Resume/Stopp und Fortschritt kommen aus derselben Oberfläche. Pause hält die
Ressourcen für den aktuellen Job; Stopp wartet auf das Ende der laufenden Initialisierung oder Iteration und sichert ONNX
und Checkpoint. Alle 25 Iterationen wird ein neues Netz atomar gespeichert und in das Level
übernommen. Beim Ende, Fehler oder Dienststopp werden nur die vom Hook reservierten Dienste
wieder freigegeben. Der Root-Hook merkt den vorherigen Zustand unter /run/mag-lehrer-exclusive.json.
Bei unvollständiger Wiederherstellung startet kein neuer Job; prüfen:
"sudo journalctl -u mag-lehrer.service", ggf. "sudo /usr/local/lib/kern-lehrer/mag-exclusive.py leave"
**nur nachdem der Trainer beendet ist**. Bei Neustart des Servers sind vorher eingefrorene
Prozesse ohnehin beendet; der Checkpoint bleibt unter /var/lib/kern-lehrer/jobs.

Die Browser-Verbindung darf unterbrochen werden. Beim Öffnen des Lehrers, nach Tab-Neuladen
und bei Rückkehr aus dem Hintergrund wird ein bestehender MAG-Lauf anhand des Serverzustands
automatisch wiedergefunden. Ein Reload sendet weder einen Start- noch einen Stoppbefehl.
Eine zuvor ausdrücklich angeforderte Beendigung wird ausschließlich für dieselbe Job-ID
erneut zugestellt, falls nötig. Ein wiederverbundener Lauf übernimmt Fortschritt und Steuerung;
der Download ist verfügbar, aber kein automatischer Import in ein möglicherweise anderes Level.
"Mit MAG wiederverbinden" bleibt für eine manuelle Abfrage verfügbar. Ohne laufenden Job bleibt
Lokal die Voreinstellung. Der Server liefert den letzten Fortschrittsstand, nicht die gesamte Kurvenhistorie.
Ein Neustart des Dienstes setzt einen laufenden Job nicht automatisch fort. Ein Checkpoint
enthält den Lernzustand, nicht jeden laufenden Physikzustand; keine bitgleiche Fortsetzung
nach Prozessneustart versprechen.

## Prüfungen

~~~bash
python3 kern/tests/lehrer_remote_test.py
node kern/tests/lehrer_remote_test.mjs
~~~

Die Tests verwenden einen simulierten Trainer und prüfen HTTP, Origin- und Header-Prüfung, Versionskonflikt,
Ressourcensperren, Pause, Resume, Stopp, Ergebnisübertragung und Wiederherstellung.
Auf MAG zusätzlich: je ein kurzer Stand- und Keyframe-Lauf mit CPU/GPU-Lastmessung,
ONNX-Import im Studio und Nachweis der wiederhergestellten MAG-Dienste. Kein Live-Release
der HIP-Integration ohne diesen Hardwaretest.


### Portable Trainings-Checkpoints (Lokal und MAG)

Der Lehrer bietet **Checkpoint herunterladen** und **Checkpoint hochladen**.
`.onnx` bleibt ein separates Format für die Wiedergabe. Die Datei
`.kernckpt` enthält das ONNX-Netz des gespeicherten Zustands, den PPO-Lerner
inklusive Adam und Normalisierung, Zufallszustände, Imitationsdaten, alle
laufenden Physikepisoden, Trainingsparameter und bisherige Fortschrittswerte.
Die Datei besitzt eine versionierte Struktur und SHA-256-Prüfsummen für
Metadaten und Nutzdaten (Integrität, keine Signatur).

Lokal wird nach jeder vollständig abgeschlossenen Iteration beziehungsweise
Imitationsrunde atomar in IndexedDB gespeichert. MAG schreibt dieselbe
Trainingsgrenze mit atomarem Dateiaustausch und fsync; die gewöhnliche
ONNX-Vorschau und Evaluation behalten ihren eigenen Rhythmus. Der Export
liest ausschließlich eine vollständig veröffentlichte Checkpoint-Version.
Ein Stopp oder Reload löscht sie nicht. Unvollständige Iterationen werden
bei Fortsetzung wiederholt.

Ein Import darf keine vorhandenen lokalen Checkpoints oder laufenden
MAG-Jobs überschreiben. Das Hochladen setzt den gespeicherten Lauf mit
denselben Parametern fort, bzw. öffnet ein abgeschlossenes Ergebnis.
Ein verlorener HTTP-Response wird mit derselben Upload-ID behandelt.
Die Vorschau der wiederhergestellten Sprung- und Keyframe-Netze verändert
das aktuelle Level nicht.

Portable Wiederaufnahme ist innerhalb desselben Backends mit derselben
kompatiblen Version möglich. Ein lokaler Import führt niemals aus der Datei
stammenden WASM-Code aus; der SHA-256-Hash des vertrauenswürdigen aktuellen
WASM muss stimmen. MAG verlangt den ursprünglichen Build und dieselbe
Worker-Anzahl. Wechsel Lokal ↔ MAG und Migration auf andere Builds sind
nicht als bitgenau unterstützt. ONNX allein ist kein Trainingscheckpoint.
Alte unvollständige MAG-Checkpoints können nicht nachträglich zu exakten
Checkpoints rekonstruiert werden. Bei einem MAG-Dienstabsturz wird der
unterbrochene Job angezeigt; der vollständige Checkpoint kann exportiert
und erneut importiert werden, ohne einen laufenden Job vorzutäuschen.
