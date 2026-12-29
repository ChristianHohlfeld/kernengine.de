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

**Ein Training hat Vorrang.** Bekommt ein Training die beiden GPU-Sperren nicht binnen 5 s, nimmt
es sich die GPU: `mag-exclusive.py take` stoppt `mag-idol.service` und `mag-h3d.service` (ihre
Aufträge stehen in der Warteschlange und laufen danach weiter) und vermerkt das im selben Journal wie
`enter`; `leave` startet sie nach dem Training wieder. Scheitert `take`, endet das Training als
Fehler mit dem Grund. Die sudoers-Zeile dafür schreibt `mag-root-install.sh`.

Vor dem Dienststart prüfen, dass beide Sperrdateien des bestehenden MAG-Stacks vorhanden und
für chris zugänglich sind: /var/lib/mag-idol/gpu.lock und /var/lib/mag-idol/gpu.lock.idol.
Sie **nicht** ersetzen oder neu erzeugen, solange MAG läuft.

Was root gehört – der GPU-Hook, die Units des Dienstes und seines Updates, das Installationsskript
selbst und die sudoers-Zeile – installiert `kern/tools/mag-root-install.sh <checkout> <commit>` aus
den Objekten des Commits (`git show`, nicht aus dem Arbeitsbaum), prüft die sudoers-Zeile mit
`visudo` und aktiviert Dienst und Timer (nach einem Neustart läuft beides wieder). Die sudoers-Zeile
erlaubt chris ohne Passwort genau `mag-exclusive.py take|enter|leave` und `mag-root-install.sh`:

~~~bash
sudo kern/tools/mag-root-install.sh /opt/kern-lehrer "$(git rev-parse HEAD)"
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

Studio und Dienst sprechen nur miteinander, wenn sie **denselben Trainer** haben: Ein Training muss
auf beiden Seiten dasselbe rechnen. Verglichen wird weder der Commit noch der Quellcode, sondern die
**Kennung des Trainers** – sie sagt, ob ein Bau dasselbe rechnet.

### Die Kennung des Trainers

`kern_lehrer --kennung` gibt einen Text aus, `kern/tools/trainer_id.sh pfad/zu/kern_lehrer` macht
daraus 40 Hex-Ziffern (Gits Hash über den Text). Der Text hat zwei Teile:

- **Was ein Training rechnet, gerechnet** (`kern/src/lehrer/kennung.cpp`, der Probelauf): jede Art
  Aufgabe, die ein Training kennt (`task_kinds()` in `recipe.cpp`: Sprung mit und ohne Vorbild,
  Stehen, Laufen nach Pollens Rezept, zwei Szenarien, eine Keyframe-Bewegung), der saubere und der
  gestreute Roboter, die Lehrpläne am Anfang, in der Mitte und voll (ein längerer Lehrplan wie der
  des Laufens zusätzlich alle 500 Iterationen bis zu seinem Ende, `Task::curriculum_end`), Episoden, die auslaufen, und Episoden, die mit einem
  Sturz enden; gehandelt wird mit Pollens Laufnetz, mit Rauschen, mit dem Vorbild der Aufgabe, wild
  und mit eingedrehten Beinen. Jeder Tick geht Bit für Bit in einen Hash: Zustand, beide
  Beobachtungen, Belohnung, jeder Belohnungsanteil. Dazu eine Episode, die mitten im Lauf gesichert
  und wieder eingespielt wird, wie es das Fortsetzen eines Checkpoints tut; sie muss Bit für Bit
  gleich weitergehen. Dazu das Laufen einmal auf jedem anderen Servo, den ein Training nennen kann
  (`--profil hd1910`, im Dauerauftrag `servo`): Was ein Training für die HD-1910-Ente rechnet, gehört
  zur Kennung – ändert sich deren Modell, ist es ein anderer Trainer. Der Probelauf rechnet nur die
  CPU-Seite und dauert etwa eine Minute.
- **Wie gelernt wird, verglichen**: je Art Aufgabe die Lern-Einstellungen (PPO, Netzform, Lernrate,
  Warmstart, Nachahmen, das Servo-Profil) und Gits Hash über die Quellen des Lerners (PPO, das Netz,
  sein Export, die Rezepte, das Nachahmen des Sprungs, die GPU-Kernel `lehrer_hip.hip`, der
  Trainingslauf `lehrer_train.cpp`, die Mathematik) mit der Zeile `trainer_flags=` aus `lehrer.sh`.
  Das wird nicht gerechnet, weil eine GPU nicht dieselben Bits rechnen muss wie eine CPU.

**Vollständig.** Der Probelauf führt Buch, was er berührt, und gibt **keine Kennung**, wenn ihm etwas
fehlt: eine Art Aufgabe, die er nicht gerechnet hat; eine gestreute Größe (`varied_quantities()` in
`duck_env.cpp`: Start, Bau, jeder Servo, Getriebe, Akku, Bus, Sensoren, Stöße, die Szene einer
Aufgabe), die er nie aus einem Bereich gezogen hat; ein Belohnungsanteil, den eine Aufgabe nennt
(`Task::reward_terms`) und der nie etwas gab; einer, der etwas gab, ohne genannt zu sein. Wer eine
Aufgabe, einen Anteil oder eine Streuung einbaut, muss sie also in den Probelauf bringen, sonst hat
der Bau keine Kennung. Wie knapp er an einer Lücke vorbeigeht, schreibt `--kennung` auf stderr („the
probe's least touched“).

**Scharf.** `kern/tests/kennung_test.sh` (CI-Job `kennung`) baut eine Kopie des Stands und ändert je
eine Zeile: die Reibung der Servos und die des Bodens (Physik), zwei Belohnungen, zwei Streuungen,
eine Lern-Einstellung, PPOs Quelle und die GPU-Kernel – jede muss die Kennung ändern. Eine
umbenannte Variable in einer Aufgabe, ein Kommentar in der Umgebung und ein Werkzeug neben dem
Training (`kern_lehrer.cpp`) dürfen es nicht.

**Woher die Kennung kommt.** Die CI rechnet sie aus ihrem eigenen Bau (clang, ohne
CPU-Optimierung), schreibt sie in `editor/build.json` und ins Studio
(`window.KERN_TRAINER_BUILD`). mag rechnet sie aus seinem eigenen HIP-Bau und schreibt sie nach
`build-hip/BUILD`, der Dienst nennt sie unter `/v1/info`, jeder Checkpoint trägt die seines
Trainings. Beide Bauten müssen dieselbe Kennung ergeben (gemessen: gcc mit `-march=native` und clang
ohne geben denselben Text); tun sie es nicht, sagt das Update es laut und lässt mag, wie es ist.
Eine Stichprobe ist kein Beweis: Was der Probelauf nicht trifft, sieht die Kennung nicht.

**Keine Rückwärtsverträglichkeit.** Ein Checkpoint, der eine andere Kennung trägt – auch einer von vor
der Verhaltens-Kennung, der einen Commit oder den alten Quellcode-Hash nennt –, wird abgelehnt, mit
dem Grund.

### Wie mag nachzieht

Jedes Release veröffentlicht in `editor/build.json` drei Werte: `sha` (der Commit), `trainer` (die
Kennung des Trainers) und `mag` (dieselbe Art Hash über die Dateien, die auf mag neben dem Trainer
laufen: Dienst, Update, Units, `trainer_id.sh`, `lehrer.sh`). Veröffentlicht ist ein Release erst, wenn
kernengine.de es ausliefert: Die Seite baut GitHub aus dem Zweig `gh-pages` (`pages-build-deployment`),
und dieser Bau kann bei GitHub scheitern („Deployment failed, try again later“, 11.12.2026 – mag blieb
auf dem Release davor, ohne etwas zu sagen, denn für mag gab es kein neues). Der Job `deploy` der CI
wartet deshalb, bis `editor/build.json` auf der Seite den Commit nennt, stößt den Bau sonst bis zu
dreimal neu an und scheitert danach sichtbar. mag hält sich danach selbst aktuell:

- Der Timer `mag-lehrer-update.timer` startet alle fünf Minuten `mag-lehrer-update.sh --auto`
  (als `chris`, ohne sudo, 14 Compiler bei niedriger Priorität).
- Nennt das Release denselben Trainer und dieselben mag-Dateien wie die, die hier laufen: nichts
  geschieht, nichts wird geholt, der Lauf sagt nichts – gleich, welcher Commit es ist. Ein Release,
  das am Quellcode des Trainers etwas ändert, ohne dass sich ändert, was er rechnet, gehört dazu:
  ein laufendes und ein pausiertes Training bleiben, wie sie sind.
- Läuft das Training des Dauerauftrags, wartet jedes Release, bis es fertig ist (unten, „Während der Auftrag trainiert“).
- Sonst sofort: Stand holen und auschecken; rechnet der Bau hier nicht
  schon wie das Release, `kern_lehrer` (HIP) bauen, seine Kennung ausrechnen (`trainer_id.sh`) und
  nach `build-hip/BUILD` schreiben. Weicht sie von der des Releases ab, sagt das Update das, endet mit
  1 und lässt den Dienst, wie er ist (`kern_lehrer --kennung` hier und in der CI zeigen, wo sie
  auseinandergehen). Hat sich Trainer oder Dienst geändert, den eigenen Dienstprozess beenden –
  systemd startet ihn neu (`Restart=always`), und er liest seinen Trainer aus `build-hip/BUILD`.
  Bringt das Release ein neueres Update-Skript mit, führt dieses den Lauf zu Ende.
- mag läuft mit der Engine des Studios: Ein laufendes oder pausiertes Training hält kein Update auf.
  Der Dienst sichert es (gestoppt), wenn er für das Update endet; ein Training lässt sich jederzeit
  neu beginnen.
- Ändert ein Release eine der Dateien, die root installiert hat (`mag-lehrer.service`,
  `mag-exclusive.py`, `mag-root-install.sh`, die beiden Update-Units), installiert `--auto` sie
  selbst: `sudo -n mag-root-install.sh` (das root gehörende Skript, die eine Sache, die sudoers dem
  Timer erlaubt). Ein mag, dessen sudoers das nicht erlaubt, ist nicht eingerichtet: Das Update
  endet mit einem Fehler (`mag is not set up`), bevor es etwas auscheckt. Eingerichtet wird mag
  einmal von Hand, mit sudo:

~~~bash
/opt/kern-lehrer/kern/tools/mag-lehrer-update.sh            # das Release, das auf kernengine.de live ist
/opt/kern-lehrer/kern/tools/mag-lehrer-update.sh <commit>   # oder ein bestimmter Stand
~~~

Nachsehen, was der Timer getan hat:

~~~bash
systemctl list-timers mag-lehrer-update.timer              # letzter und nächster Lauf
journalctl -u mag-lehrer-update.service -n 20 --no-pager   # was die letzten Läufe gesagt haben
curl -fsS -H 'X-Kern-Lehrer: 1' http://127.0.0.1:8799/v1/info   # Trainer und Dienst, mit denen mag antwortet
~~~

Ein Lauf, der nichts zu tun hatte, sagt nichts. Ein Update schreibt `building <commit>`, `built
trainer …`, `the training on mag is saved` und `running <commit>, trainer …`; `the release names
trainer …, the build here computes …` und `mag is not set up` erklären sich selbst.

Die Kennung von mag selbst ansehen (sie muss die in `editor/build.json` sein):

~~~bash
cat /opt/kern-lehrer/build-hip/BUILD
/opt/kern-lehrer/kern/tools/trainer_id.sh /opt/kern-lehrer/build-hip/kern_lehrer   # neu gerechnet
~~~

Derselbe Befehl von Hand richtet das Ganze auch zum ersten Mal ein (Dienst, GPU-Sperrskript, Timer).
Von Hand gestartet hält er ein laufendes Training an und sichert es (das tut der Dienst beim Stoppen).

**Ein Neustart unterbricht ein Training nur.** Beendet der Dienst ein Training selbst – beim Beenden
(ein Update, ein Neustart von mag) oder durch einen Absturz –, setzt er es beim nächsten Start vom
letzten Checkpoint fort (höchstens 25 Iterationen gehen verloren), wenn sein Trainer derselbe ist.
Dafür spielt jede Ente ihre Episode bis zum Checkpoint nach, jeder Worker seine eigenen Enten
(`ThreadBackend::load`; bis 6.12.2026 alle 4088 nacheinander auf einem Kern – über 20 Minuten).
Gibt mag die GPU nicht her – die Dienste lassen sich nicht pausieren (`mag-exclusive.py take|enter`,
etwa direkt nach dem Booten) oder eine GPU besteht die Prüfung nicht –, ist das mags Zustand, nicht der
des Trainings: Es steht auf „stopped“ mit dem Grund, den systemd nennt, und der Dienst versucht es jede
Minute wieder (`RETRY_AFTER`). Am 6.12.2026 endete ein Lauf so mit einem Fehler, für immer.
Ein Training, das der Benutzer gestoppt oder pausiert hat, bleibt so. Mit einem anderen Trainer
(anderer Physik, anderen Aufgaben, anderem Lerner) setzt er nichts fort: Der Dauerauftrag bekommt
dann einen neuen Lauf, der vom Stand des alten weitergeht („Weiter statt von null“).

**Ein angehaltenes oder unterbrochenes Training fortsetzen.** Der Dienst hebt von jedem Auftrag das
letzte Netz und den vollständigen Checkpoint auf (alle 25 Iterationen und beim Stoppen). Im Studio
setzt „Dieses Training auf mag fortsetzen“ ihn fort: Das Studio holt den Checkpoint
(`GET /v1/jobs/<id>/checkpoint`) und gibt ihn als neuen Auftrag zurück (`POST /v1/checkpoints/<neue id>`).
Der Dienst nimmt ihn an, wenn der Checkpoint die Kennung seines Trainers trägt – gleich, von welchem
Commit. Jeden anderen lehnt er ab, mit dem Grund: Mit anderer Physik, anderen Aufgaben oder einem
anderen Lerner weiterzurechnen wäre kein Fortsetzen.

Den ROCm-Compiler nimmt das Skript aus `HIPCC`, sonst den des letzten Baus (`build-hip/.hipcc`),
sonst aus dem PATH, sonst den neuesten unter `/opt/rocm*/bin/hipcc`; findet es keinen, sagt es das
und ändert nichts. Einmal mit `HIPCC=/pfad/zu/hipcc …/mag-lehrer-update.sh` genannt, merkt es sich
den Ort (auf mag: `/home/chris/idol-mi50/rocm-6.3.4/root/opt/rocm-6.3.4/bin/hipcc`). Liegt der
Compiler in einem eigenen ROCm-Verzeichnis, setzt das Skript `ROCM_PATH`, `HIP_PATH`, `PATH` und
`LD_LIBRARY_PATH` für den Bau selbst. „running …“ meldet es erst, wenn der Dienst auf
`127.0.0.1:8799/v1/info` mit diesem Trainer und dieser Dienstdatei antwortet.

Geprüft wird der Ablauf ohne mag in `kern/tests/mag_update_test.sh` (CI): eigener Checkout, der echte
Dienst, ein „Live“-`build.json`, ein echter CPU-Bau. Die Fälle: dasselbe Release; Seite nicht
erreichbar; Release ohne Änderung für mag (ein Dokument); Training läuft; Datei von root geändert;
anderer Dienst bei gleichem Trainer (kein Bau); anderer Trainer (Bau); neueres Update-Skript; Seite
ohne Kennungen; zwei Updates zugleich. Der HIP-Bau und systemd selbst sind nur auf mag zu prüfen.

Falls das ROCm-Setup eine eigene Bibliothek benötigt, ergänze im EnvironmentFile
den tatsächlichen LD_LIBRARY_PATH. Der Dienst sieht nur die beiden GPUs auf NUMA-Knoten 0
(`ROCR_VISIBLE_DEVICES=0,1` in `mag-lehrer.service`; `rocm-smi --showtoponuma`: GPU 0 und 1 auf Knoten
0, GPU 2 auf Knoten 1): Das Lernen geht nicht über die Sockel. Beide werden erkannt und einzeln
geprüft (`gpus` im Job: 2). Die Physik nutzt alle Kerne.

HTTP bindet nur an 127.0.0.1:8799. Verwende **Tailscale Serve**, nicht Funnel. Prüfe
zuerst mit "tailscale serve status", ob Port 8443 frei ist; nichts Bestehendes überschreiben.
Für einen freien Port beispielsweise:

~~~bash
sudo tailscale serve --bg --https=8443 http://127.0.0.1:8799
tailscale serve status
~~~

Nur ausdrücklich berechtigte Geräte dürfen über Tailscale-ACLs/Grants auf den Lehrer-Port zugreifen. Kein Funnel und keine weitere Weiterleitung des Loopback-Ports. Jeder berechtigte Client kann Trainingsaufträge steuern; der feste X-Kern-Lehrer-Header ist kein Geheimnis, sondern verhindert einfache browserbasierte Cross-Origin-Schreibanfragen zusammen mit der Origin-Prüfung. Der Dienst muss ausdrücklich mit --tailnet-only gestartet werden. Im Editor die HTTPS-Adresse aus der Ausgabe (inkl. Port) einmalig in den Verbindungseinstellungen eintragen. Im Browser ggf. den lokalen Netzwerkzugriff erlauben. Die private Adresse bleibt auf dem Gerät und wird nicht in die öffentliche Website eingebaut. HTTP-Status und Methode (ohne Nutzdaten, Header oder Job-IDs) erscheinen im Journal.


## Aus dem Studio: der eigene Roboter, Pollens Rezepte

Ein Training für die eigene Ente braucht keinen Dauerauftrag mehr: Im Lehrer („2 · Trainieren“, Wo: Auf
mag) wählt man, **was** trainiert wird (die Bewegung des Levels, Laufen `velocity`, Aufstehen `standup`),
den **Roboter** (Servos, optional das gewogene Gewicht) und ob das Training **durch seine Prüfungen
endet** ([studio.md](studio.md), „Der Lehrer“). Der Dauerauftrag bleibt der Weg für Folgen, die ohne
Zutun nacheinander laufen sollen (unten, „Stufen“).

Was das Studio anbietet, sagt ihm der Dienst – nichts davon steht ein zweites Mal im Studio:

| `GET /v1/info` | Bedeutung |
|---|---|
| `build`, `service`, `program`, `workers`, `gpuRequired` | wie bisher: Kennung des Trainers, Dienstdatei, Trainer-Binary, Worker |
| `tasks` | die benannten Aufgaben, die ein Job nennen darf (`TASKS`: `jump`, `stand`, `velocity`, `standup`); dazu jede `motion:{…}` und `scenario:{…}` |
| `checkedTasks`, `checkEvery` | die Aufgaben, deren Netze mag prüft (`velocity`, `standup`), und alle wie viele Runden (500). Die Liste führt `lehrer_remote.py` (`CHECKED_TASKS`, `CHECK_EVERY`); geprüft wird in `mag-bericht.sh`, und `lehrer_remote_test.py` hält beide gegeneinander |
| `servos`, `ownServos` | die Servos des Trainers mit Namen (`SERVOS`) und die eigenen, deren Profil `kern/servos/<name>.json` in mags Checkout liegt |
| `envsMax` | Enten je Worker, höchstens: 4096 in allen, durch die Worker geteilt und abgerundet. Der Dauerauftrag nennt dazu `envsTotal`: genau so viele Enten in allen, wie viele Worker auch Platz haben |

Ein Job (`POST /v1/jobs`) darf tragen – alles andere lehnt der Dienst ab (`validate`, HTTP 400 mit `{"error": …}`; nimmt er eine Stufe des Dauerauftrags nicht, schreibt das Update seinen Grund ins Protokoll und damit in mags Bericht: „the service did not take the standing order: <Grund> (…)“):

| Feld | Bedeutung |
|---|---|
| `id`, `build` | UUID des Jobs; die Kennung des Trainers, die die des Dienstes sein muss |
| `task`, `iterations`, `envs`, `seed` | Aufgabe, Runden (1 bis 100 000), Enten je Worker (1 bis `envsMax`), Seed |
| `initStd`, `learningRate` | optional, die beiden PPO-Einstellungen (0 bis 1) |
| `servo` | optional, ein Name aus `servos` oder `ownServos`; ohne: Pollens `xl330` |
| `robotMass` | optional, das Gewicht der gebauten Ente in kg (0,3 bis 2); ohne: aus dem Bereich des Servoprofils |
| `robotToes` | optional, nur mit `robotMass`: was davon unter den Fußspitzen steht, in kg (`kern_lehrer --zehen`; docs/eigene-ente.md, Schritt 6) |
| `robotHead` | optional, nur mit `robotMass`: was davon der Kopf ist, mit Hals und Schnabel, in kg (`kern_lehrer --kopf`; docs/eigene-ente.md, Schritt 6) |
| `robotHeadForward`, `robotHeadUp` | optional: wo der Schwerpunkt des Kopfs gegen den des Modells sitzt, nach vorn und nach oben, in m, höchstens 0,06 (`kern_lehrer --kopf-vor`, `--kopf-hoch` in mm); ohne: wie im Profil. Das Studio schickt sie für eine Ente, wie sie im Editor eingestellt ist (docs/walker.md, „Gewicht und Schwerpunkt einer Ente“); `/v1/info` sagt `headPlace` |
| `endAfterPasses` | optional, 1 bis 100: Das Training endet, sobald so viele geprüfte Netze in Folge bestanden haben („Stufen“, unten); `iterations` ist dann die Obergrenze. Wirkt nur bei Aufgaben aus `checkedTasks` – das Studio bietet es nur dort an |
| `goOnFrom` | optional, bis zu 32 Job-IDs: der Dienst nimmt den weitesten Lauf derselben Aufgabe und Servos („Weiter statt von null“); das Studio nennt die früheren Läufe der Aufgabe aus `GET /v1/jobs` |
| `startFrom` | optional, nicht neben `goOnFrom`: das Netz, als das es beginnt – `"velocity_hd1910"` (Laufen) und `"standup_hd1910"` (Aufstehen), die eingebauten Netze aus `kern/policies` für eine Ente, die anders wiegt, oder bei `standup` `"alpha_stand"`: Das Training beginnt als Pollens `alpha_stand` (in den Job kopiert, `kern_lehrer --warmstart-von`; docs/lehrer.md, „Aufstehen: von null und vom Vorbild“) |
| `curriculumFrom` | optional, nur mit `startFrom`: die Runde, bei der die Lehrpläne des Rezepts zu Beginn stehen (`kern_lehrer --lehrplan-ab`). Ein Netz, das sie schon durchlaufen hat, verlernt in ihren leichten ersten Stufen. Gemessen 27.12.2026 (Laufen, `hd1910-chris`, 384 Enten, ein Startwert, 100 Runden ab `velocity_hd1910`): von vorn 0,075 m/s und 19 von 32 Stürzen, ab 2000 0,112 m/s und 11 von 32; der Anfang selbst 0,249 m/s und 25 von 32. Von vorn fing sich ein langer Lauf später wieder: `ae27c2f9` lief bei Runde 500 -0,057 m/s, in der letzten Prüfung vor seinem Ende bei Runde 758 0,221 m/s |
| `cleanShare` | optional, größer 0 bis 1: der Anteil der Episoden auf der sauberen Ente, still, ohne Streuung, wie in der Prüfung und im Studio (`kern_lehrer --sauber-anteil`; docs/lehrer.md, „Anlaufen aus dem Stand“) |

Das Ende durch die Prüfungen kommt von `mag-bericht.sh`, das mit dem Timer läuft (alle fünf Minuten): Es
liest `endAfterPasses` aus `/v1/current` und stoppt den Job wie eine Person. Der Lauf steht danach auf
„stopped“; das Studio meldet, dass nicht es selbst gestoppt hat, und bietet das Fortsetzen an. Auch die
Netze eines Trainings aus dem Studio gehen alle 500 Runden als Zweig `netz/<Aufgabe>-<Lauf>-<Runde>` ins
(öffentliche) Repository, ein bestandenes zusätzlich nach `netz/<Aufgabe>-<Servo>-bestanden` (unten,
„Netz-Prüfung“).

Ein eigener Servo steht dem Studio erst zur Wahl, wenn sein Profil eingecheckt und auf mag angekommen
ist. Nicht geprüft ist das Ganze gegen einen echten mag: Die Tests fahren den Dienst mit einem
nachgestellten Trainer und das Studio gegen nachgestellte Antworten (unten, „Prüfungen“).

## Der Dauerauftrag: was mag von selbst trainiert

`kern/tools/mag-auftrag.json` nennt ein Training: Aufgabe, Iterationen, Enten in allen
(`envsTotal`, je Worker abgerundet), Seed und, wenn nicht Pollens XL330, die Servos des Roboters
(`servo`, im Job `servo`, für `kern_lehrer --profil`: ein Name des Trainers – `hd1910`, `hd1910-b` – oder
der eines eigenen, vermessenen Servos, dessen Profil `kern/servos/<name>.json` dann zum Auftrag gehört;
docs/kalibrierung.md, „Der eigene Fit“). Ist die gebaute Ente gewogen, steht ihr
Gewicht in kg dabei (`robotMass`, für `kern_lehrer --masse`); sonst zieht das Training es aus dem
Bereich, den das Servo-Profil nennt. Jeder Lauf der Aktualisierung, der den Dienst als den
des Checkouts zurücklässt, gibt ihn dem Dienst – einmal je Auftrag und Trainer (der Schlüssel steht in
`build-hip/.auftrag`), und nur, wenn kein Training läuft, pausiert oder wartet. Ein Training aus dem
Studio hat also Vorrang; danach beginnt der Auftrag. Ein beendetes oder gestopptes Training des
Auftrags startet nicht noch einmal; ein neuer Trainer (ein Release, das ändert, was Training rechnet)
oder ein geänderter Auftrag startet ihn neu – als neuen Lauf, der vom Stand des alten weitergeht (unten,
„Weiter statt von null“). **Ausnahme: eine Stufe, deren Training durch seine Prüfungen beendet wurde**
(`endAfterPasses`; die Zeile „ended: the last N networks passed“ in `build-hip/netz-pruefung.log`), ist
erledigt, auch für jeden späteren Trainer – ein bestandenes Netz wird nicht noch einmal trainiert, die
nächste Stufe ist dran. Wer sie doch neu trainieren will, ändert die Stufe (dann ist sie eine neue). Am
17.12.2026 hatte ein Release mit neuem Trainer die beendete Aufsteh-Stufe neu gegeben und dafür velstand
abgebrochen; seitdem gilt diese Regel (`passed` in `mag-lehrer-update.sh`). Die Job-ID ist eine uuid5 aus Auftrag und Trainer: Zweimal gegeben,
antwortet der Dienst mit demselben Job. Der Auftrag gehört zu mags Dateien (`trainer_id.sh --mag`):
Ein Release, das ihn ändert oder herausnimmt, holt mag. Im Studio ist er wie jedes Training zu sehen
und zu stoppen.

**Stand 13.12.2026: mag trainiert das Aufstehen** (`standup` für die HD-1910-Ente, 0,82 kg, 4096 Enten):
eine Stufe, die endet, wenn ab Runde 4000 drei geprüfte Netze in Folge bestehen, höchstens 15 000 Runden
(Pollens Obergrenze; ihr ausgeliefertes `alpha_stand` ist Runde 9750). Das Rezept ist vorher an seinen
Belohnungen gegen Pollens Simulator geprüft worden (docs/referenzvergleich.md). Der erste Auftrag war Pollens Laufrezept für
die HD-1910-Ente, 4096 Enten, 50 000 Iterationen (`docs/lehrer.md` Abschnitt 10). Er ist bei Runde
22 751 beendet worden, nicht ausgelaufen: Bestandene Netze gab es seit Runde 14 800, das Netz für die
Ente ist das von Runde 19 500 (`kern/policies/velocity_hd1910.onnx`; steht, läuft 0,240 m/s bei 0,3,
dreht 0,791 rad/s bei 0,8, fällt in 0 von 32 gestreuten Episoden), und die Netze danach wurden nicht
besser (Runde 20 500 fiel durch, 21 000 bestand mit 0,163 m/s). Die 50 000 waren die Obergrenze aus
Pollens Rezept (`max_iterations`), nicht der Punkt, an dem Pollen aufhört: Ihr ausgeliefertes Laufnetz
ist Runde 3750 desselben Rezepts (`microduck_rl/docs/velstand_policy.md`). Der Lerner des Laufs bleibt
auf mag in seinem Job; ein späterer Auftrag derselben Aufgabe und Servos geht von ihm weiter.

**Vor dem Start** prüft mag die Stufe mit `kern/tools/pollen_pruefen.py` (die CI prüft den ganzen Auftrag ebenso): Ein Training
nach Pollens Rezept beginnt von null, mit Pollens Rundenzahl und 4096 Enten, auf dem Roboter, wie er gemessen ist – ohne
zusätzliche Streuung, Verspätung oder Filter. Weicht etwas ab, startet es nicht, und `build-hip/update.log` nennt, was. Eine
Abweichung, der Chris zugestimmt hat, steht in der Stufe: `"abweichung": {"startFrom": "warum, und wann er zugestimmt hat"}`.

Für jeden Auftrag gilt: Er nennt, welche Prüfung ihn beendet; die Rundenzahl ist nur seine Obergrenze, und der
Endpunkt kommt aus dem, was die Quelle ausliefert, nicht aus der Obergrenze ihrer Konfiguration.

### Stufen: mehrere Trainings nacheinander

Der Auftrag ist ein Training – oder eine Folge: `{"stufen": [ {…}, {…} ]}`, jede Stufe mit denselben
Feldern wie ein einzelner Auftrag. mag trainiert sie **in ihrer Reihenfolge, eine nach der anderen**:
Die erste Stufe, die noch nicht gegeben wurde, beginnt, sobald kein Training läuft, pausiert oder wartet.
Jede Stufe hat ihren eigenen Schlüssel (der Hash dieser Stufe allein, bei einem eigenen Servo mit dessen
Profil; ein einzelner Auftrag behält den Hash der Datei, den er immer hatte): Eine Stufe dahinter
anhängen oder eine daneben ändern lässt die übrigen, was sie waren. Solange eine Stufe
trainiert, wartet jedes Release, auch eines, das sie selbst ändert (unten, „Während der Auftrag trainiert“).

So entsteht, was die Ente braucht, wie bei Pollen (`microduck_rl/docs/velstand_policy.md`): erst der
Lauf-Lehrer, dann der Aufsteh-Lehrer, dann das eine Netz, das von beiden lernt. Für die HD-1910-Ente
beginnt der Aufsteh-Lehrer als Pollens `alpha_stand` und lernt nach Pollens Rezept auf ihr weiter
(`"startFrom": "alpha_stand"`; von null fand das Rezept den Weg aus dem Liegen nicht, docs/lehrer.md,
„Aufstehen: von null und vom Vorbild“); danach velstand. Er hat am 17.12.2026 bestanden (Lauf `c921d396`,
Runde 5000, eingebaut als `kern/policies/standup_hd1910.onnx`). Aufsteh-Lehrer von velstand wird ein solches Netz
erst, wenn es auch aufsteht, wie velstand es die Ente sehen lässt (ab 75° ohne Gelenke: `--als-lehrer`; mag prüft
das bei jedem bestandenen Aufsteher und legt das Urteil als `als-lehrer.txt` daneben). Bis dahin ist `alpha_stand`
selbst velstands Aufsteh-Lehrer – er besteht beide Prüfungen auf ihr (docs/lehrer.md Abschnitt 12). Der
HD-1910-Aufsteher `c921d396` besteht die zweite nicht (aus der Rückenlage 10 von 28, gemessen 18.12.2026). Pollen fährt keinen
dieser Läufe bis zur Obergrenze seines Rezepts (`max_iterations`: 50 000 beim Laufen, 15 000 beim
Aufstehen), sondern nimmt den Checkpoint, den die Auswertung wählt (Laufen: Runde 3750, Aufstehen: 9750).

**Eine Stufe endet durch ihre Prüfungen:** Mit `"endAfterPasses": N` bittet mag das Training zu enden,
sobald die letzten N geprüften Netze des Laufs alle bestanden haben (alle 500 Runden eines, unten
„Netz-Prüfung“); es wird gesichert wie von Hand beendet, und die nächste Stufe beginnt. `iterations`
bleibt das Höchste, was die Stufe rechnen darf. Mit `"endNotBefore": R` zählen nur die Prüfungen ab Runde
R: Die Lehrpläne eines Rezepts zählen Runden (Pollens Aufstehrezept bringt seine letzte Stufe in Runde
4000), und ein Netz, das vorher besteht, hat noch nicht geübt, was sie hinzufügen. Ein solches Netz geht
als das seines Laufs hinaus (`netz/<Aufgabe>-<Lauf>-<Runde>`), wird aber nicht „das bestandene“: Zweig
`netz/<Aufgabe>-<Servo>-bestanden` und `build-hip/bestanden/` wechseln bei einem Lauf mit `endAfterPasses`
erst mit einer Prüfung, die zählt. Zu jedem solchen bestandenen Netz bleibt auf mag **der Lerner
derselben Runde**: `build-hip/bestanden/<Aufgabe>-<Servo>/` (`n.onnx`, `learner.ckpt`, `stand.txt`: Lauf,
Runde, Urteil) – der Stand, von dem ein späteres Training weitergehen kann, von der Prüfung gewählt und
nicht einfach der letzte.

### Weiter statt von null

Ein neu gegebener Auftrag – das Gewicht der Ente ist gewogen, der Akku oder die Streuung des Trainings
hat sich geändert, die Physik des Zwillings ist berichtigt – beginnt nicht von vorn. Sein Lauf **geht
vom weitesten früheren Lauf des Auftrags weiter**: Der Lerner dieses Laufs (Netze, Normalisierer,
Aktionsrauschen, Adam, Lernrate und die erreichte Runde) wird geladen, die Enten sind neu, auf dem
Roboter des neuen Auftrags (`kern_lehrer --weiter-von <learner.ckpt des alten Laufs>`). Die Rundenzahl
läuft weiter: Ein Lauf, der bei Runde 14 800 übernimmt, trainiert bis zu den `iterations` des Auftrags,
nicht noch einmal so viele.

- **Welcher Lauf:** Das Update nennt dem Dienst die Läufe der früheren Aufträge (ihre Job-IDs folgen aus
  `build-hip/.auftrag`, die neuesten 32). Der Dienst nimmt von ihnen den mit derselben Aufgabe und
  denselben Servos, dessen Checkpoint am weitesten ist und das Ende des neuen Auftrags noch nicht
  erreicht hat (`carry_from` in `lehrer_remote.py`); der Job trägt ihn als `goOnFrom`, und das Update
  sagt es in seinem Protokoll („it goes on from the training …“ oder „it begins from nothing“).
- **Wann doch von null:** wenn das Modell es verlangt. Ein Lerner mit anderen Netzen (andere
  Beobachtung, andere Aktionen, andere Schichten) passt nicht; der Trainer merkt das beim Laden, sagt
  es im Trainings-Log („cannot go on from …: training from scratch“) und beginnt von vorn. Wer es
  erzwingen will (ein anderes Belohnungsrezept etwa, das ein altes Netz nicht mehr verlässt), schreibt
  `"goOnFrom": false` in den Auftrag; `"goOnFrom": "<Job-ID>"` nennt einen bestimmten Lauf.
- **Was es nicht ist:** kein bitgenaues Fortsetzen. Das gibt es nur im selben Lauf mit demselben Trainer
  (`--resume`, oben); ein Lauf, der weitergeht, ist ein neuer Lauf mit eigener Kennung, eigenen
  Netz-Zweigen und einer Kurve, die bei der übernommenen Runde beginnt.
- **Warum:** Am 11.12.2026 stand der Auftrag nach drei Tagen bei Runde 14 800, als der berichtigte
  Zwilling kam. Dessen Netz bestand auf dem berichtigten Zwilling die Prüfung fast unverändert (steht,
  0,23 m/s bei 0,3, dreht, kein Sturz in 32 gestreuten Episoden) – von null wären diese drei Tage noch
  einmal fällig gewesen, und mit dem gewogenen Gewicht ein drittes Mal.
- Tests: `kern/tests/lehrer_native_checkpoint_test.py` (der Trainer: geht weiter, auf einem anderen
  Roboter, mit dem eigenen Checkpoint danach bitgenau fortsetzbar; fremde Netze: von vorn),
  `kern/tests/lehrer_remote_test.py` (der Dienst wählt den weitesten passenden Lauf).

### Netz-Prüfung: wann ein Netz auf die Ente darf

Ein Lauf von 50 000 Runden dauert auf mag neun bis zehn Tage (rund 215 Runden je Stunde: je Runde
etwa 10 s Physik auf allen 56 Kernen und 5 s Lernen auf den GPUs). Auf sein Ende muss niemand warten:
`mag_netz.py` (von `mag-bericht.sh` aufgerufen) prüft jede 500. Runde, bevor ihr Netz als Zweig hinausgeht – auf dem
Roboter, für den es trainiert ist (`kern_lehrer --eval n.onnx --task velocity --profil hd1910
[--masse …]`): Stehen, vorwärts 0,3 m/s und Drehen 0,8 rad/s je 20 s auf dem sauberen Roboter, dann
32 Episoden von 20 s, gestreut wie das Training an seinem Ende. Die letzte Zeile ist das Urteil:

- Geprüft wird eine Datei, die sich nicht mehr ändert: der ganze Checkpoint genau dieser Runde (`network_it02500.ckpt` im
  Job, `kern_lehrer --keep-every 500`; die letzten vier bleiben liegen). Runde, Netz und Lernstand darin sind vom selben
  Moment. Der Roboter der Prüfung ist der des Jobs (`robot.json` und die Angaben des Auftrags), nicht das Profil, das der
  Checkout inzwischen hat. Auch die letzten Runden eines schon beendeten Laufs werden geprüft.
- `verdict: PASS`, wenn es steht (es entfernt sich in keiner Richtung schneller als 0,05 m/s und dreht sich höchstens mit
  0,05 rad/s; bis 29.12.2026 zählte nur der Weg nach vorn, und eine Ente, die sich mit 0,61 rad/s drehte, galt als stehend), mindestens halb so schnell läuft und dreht wie
  befohlen (ein junges Netz schlurft: 0,07 m/s bei 0,3), in keinem der drei Versuche fällt und gestreut
  in höchstens einer von 16 Episoden.
- Ein Aufsteh-Netz (`standup`) wird genauso geprüft (`kern_lehrer --eval n.onnx --task standup --profil …`):
  `PASS`, wenn es aus Bauch-, Rücken-, Seiten-, Sitz- und Standlage hochkommt und in den gestreuten Episoden
  besteht (docs/lehrer.md Abschnitt 11). Andere Aufgaben gehen ungeprüft hinaus.
- `endAfterPasses`: N beendet den Lauf nach N Runden **in Folge** – jede 500. genau einmal, keine fehlt, alle ab
  `endNotBefore`. Eine Prüfung ohne Urteil wird bis zu zweimal wiederholt. Tests: `kern/tests/mag_netz_test.py`.
- Was die Prüfung sagt, liegt als `pruefung.txt` neben `n.onnx` im Zweig des Netzes, dazu `herkunft.json` (Job, Runde,
  Trainer, Konfiguration, SHA-256 von Netz, Checkpoint und Roboter); das Urteil steht
  in `build-hip/netz-pruefung.log` und im Bericht („Netz-Prüfungen“).
- **`netz/velocity-hd1910-bestanden`** ist immer das neueste Netz, das bestanden hat: das Netz für die
  Ente (`git fetch origin netz/velocity-hd1910-bestanden && git show FETCH_HEAD:n.onnx > velstand.onnx`).
  Das Training läuft danach weiter und wird besser; gestoppt wird es von Hand (im Studio) – oder von
  der Prüfung, wenn der Job `endAfterPasses` trägt.
- Die Prüfung läuft auf einem Kern mit niedrigster Priorität, drei bis fünf Minuten;
  `KERN_NETZ_PRUEFEN=0` schaltet sie ab.

**Während der Auftrag trainiert, wartet jedes Release** – mit anderem Trainer, mit demselben, mit geänderter Stufe oder
geändertem Roboter-Profil. Ein begonnenes Training läuft durch; das Update sagt alle fünf Minuten, dass es wartet, und kommt,
sobald der Lauf fertig ist oder gestoppt wird. (Vorher ersetzte ein Release mit geänderter Stufe das Training mit Absicht, und
eines mit demselben Trainer startete den Dienst neu. Am 27.12.2026 gingen so zwei Läufe an einem Morgen verloren, 758 und 367
Runden.) Ein anderes Training, aus dem Studio, hält kein Release auf.

Beenden kann das laufende Training nur ein Release, dessen Dauerauftrag genau diesen Lauf nennt: `"replaces": "<die ersten acht
Zeichen der Job-ID oder mehr>"`, neben `stufen`. Das wirkt einmal, für diesen einen Lauf (`replaces_it`).

Ein Lauf behält den Roboter, mit dem er begann: Der Dienst kopiert das Profil des eigenen Servos beim ersten Start in den Job
(`robot.json`). Ein Checkpoint enthält die Enten dieses Roboters; mit einem geänderten Profil nahm der Trainer ihn nicht an
(`cannot resume from …`, der Lauf `da3ea585` endete daran). Passt ein Checkpoint aus einem anderen Grund nicht, lernt das
Gelernte mit frischen Enten weiter (`--weiter-von`), statt dass der Lauf als Fehler endet.

## Bericht: was mag tut, von überall lesbar

`mag-bericht.sh` schreibt nach jedem Lauf des Updaters (`--auto`, alle fünf Minuten), höchstens alle
zehn Minuten (`KERN_BERICHT_EVERY`), einen Bericht als Commit auf den Zweig **`mag/bericht`** des
Repositorys, eine Datei `bericht.txt`. So lässt sich der Zustand von mag lesen, ohne in mag
hineinzukommen – von jedem Rechner, von der CI, von Claude:

```
git fetch origin mag/bericht && git show FETCH_HEAD:bericht.txt
```

Alle 500 Runden (`KERN_NETZ_EVERY`) legt es außerdem das neueste Netz des Laufs auf einen eigenen Zweig
**`netz/<Aufgabe>-<Lauf>-<Runde>`** (Lauf: die ersten 8 Zeichen seiner Kennung, etwa
`netz/velocity-9555725f-3000`; eine Datei `n.onnx`, einmal je Runde; die Runde eines früheren Laufs mit
derselben Nummer bleibt dessen eigener Zweig) – so lässt es sich von überall
prüfen: in Kern und mit dem Workflow „Pollen-Referenz“ (Eingabe `netz`) gegen Pollens Simulator. Den
ersten Zweig gibt es mit dem ersten Bericht nach dem Update, für die Runde, bei der der Lauf gerade ist.
Das Skript gehört zu mags Dateien (`trainer_id.sh --mag`): ändert ein Release nur den Bericht, holt mag
es trotzdem, ohne dass der Lauf unterbrochen wird.

- Ein Laufnetz wird vorher geprüft; `pruefung.txt` liegt neben `n.onnx` (oben, „Netz-Prüfung“).
- Drin: der Checkout und der gebaute Trainer, `/v1/info` des Dienstes, der aktuelle Lauf (`/v1/current`
  ohne das Netz selbst), die GPUs (`rocm-smi`: Last, Speicher, Temperatur, Leistung; findet er es weder
  beim ROCm des Builds noch im PATH noch unter `/opt/rocm`, dieselben Werte aus sysfs), die letzten Sätze
  des Updaters (`build-hip/update.log`) und das Trainings-Log des neuesten Laufs: sein Kopf, die erste
  und die letzten 40 Zeilen.
- Nicht drin: Netzwerk, Benutzer, Dateien außerhalb des Lehrers – das Repository ist öffentlich.
- Jeder Bericht ist ein Commit nach dem letzten, nie erzwungen. mag schiebt mit den Git-Zugangsdaten
  des Benutzers `chris`, mit denen schon die Netz-Zweige (`netz/*`) geschoben werden. Geht das Schieben
  nicht, sagt der Updater es in seinem Journal, und es bleibt beim Training wie es ist: Der Bericht
  lässt seinen Aufrufer nie scheitern.

## Lauf und Ressourcen

Der Dienst akzeptiert eine Aufgabe, Seed, Enten pro Worker (bis 4096 in allen), Iterationen, die beiden
bestehenden PPO-Einstellungen und, was oben unter „Aus dem Studio“ steht (Roboter, Ende durch die
Prüfungen, Weitergehen). Alle CPUs im Affinitätsbereich des Dienstes werden verwendet,
keine CPU-Quote – auf einem mag, der frei ist; was ein Training von mag nehmen darf und wann es
beginnt, steht unter „Schutz“. Die GPU-Prioritätssperre wird exklusiv gehalten. Eine bereits laufende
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
Antwortet mag nicht (keine Verbindung, keine Antwort in der Zeit, ein HTTP-Fehler), meldet das Panel die
unterbrochene Verbindung und fragt von selbst wieder; ein Fehler des Studios selbst ist kein
Verbindungsproblem: Er steht mit seiner Meldung als „Studio-Fehler: …“ im Status und in der Konsole,
und nichts fragt von selbst weiter (`trainerRemoteFailure`, `studioFault` in `trainer.mjs`).
"Mit MAG wiederverbinden" bleibt für eine manuelle Abfrage verfügbar. Ohne laufenden Job bleibt
Lokal die Voreinstellung. Die Kurve eines Laufs (`GET /v1/jobs/<id>/history`) liest der Dienst aus dessen
`training.log`: je Iteration Rückgabe und Episodenlänge, bei jedem gesicherten Netz auch dessen Prüfung.
Ein Neustart des Dienstes setzt einen laufenden Job mit demselben Trainer vom letzten Checkpoint
fort (siehe oben). Ein Checkpoint enthält den Lernzustand, nicht jeden laufenden Physikzustand;
keine bitgleiche Fortsetzung nach Prozessneustart versprechen.

## Schutz: mag bleibt erreichbar

Am 11.12.2026 (23:21:51) und am 12.12.2026 (13:23:04) war mag von außen nicht mehr zu erreichen, bis
Chris ihn am Gerät zurücksetzte. Die Ursache war beide Male dieselbe, und sie war nicht das Training:

- mags WLAN-Stick läuft als Access Point mit dem Hersteller-Treiber `aic8800_fdrv`. Dessen
  „wireless extensions“ (`aicwf_get_name`, `aicwf_get_wireless_stats`) lesen `rwnx_vif->sta.ap`, ein
  Feld, das nur an einer Station ein Zeiger ist. Am Access Point stirbt der Kernel darin
  (`BUG: kernel NULL pointer dereference … RIP: aicwf_get_name` bzw. `aicwf_get_wireless_stats`) –
  während er die Netzwerk-Sperre (rtnl) hält. Der tote Prozess gibt sie nie zurück.
- Auslösen kann das jedes Programm: am 11.12. ein Chromium beim Start (ioctl `SIOCGIWNAME`), am 12.12.
  ein Lesen von `/proc/net/wireless`.
- Danach hängt alles, was den Kernel nach seinen Netzwerk-Geräten fragt: `systemd-networkd`
  (`Watchdog timeout`, nicht mehr zu beenden), DNS, jede neue ssh-Anmeldung vor der Authentifizierung.
  Die hängenden Anmeldungen füllten sshds zehn Plätze (`MaxStartups 10:30:100`), sshd wies jede neue
  Verbindung ab (`drop connection … past MaxStartups`). Bestehende Verbindungen und das Training
  liefen weiter: am 11.12. bis zum Reset 13,8 Stunden lang (Runde 14 807 bis 17 747), bei 18 % belegtem
  RAM, ohne OOM-Kill, ohne GPU-Fehler.

Was seither davor schützt, kommt mit jedem Release auf mag (`mag-root-install.sh`,
`kern/tools/mag-schutz`):

| Schutz | Was er tut |
| --- | --- |
| `mag_wext_guard` (Kernel-Modul, DKMS, `wext-guard/`) | Nimmt dem Treiber seine wext-Handler von jedem Netzwerk-Gerät (`wireless_handlers = NULL`), beim Laden und bei jedem neuen Gerät. Der Kernel beantwortet wext dann selbst über cfg80211, das Access Point und Station unterscheidet. Geladen bei jedem Boot (`/etc/modules-load.d`) und vor dem Treiber (`softdep`). hostapd und nl80211 bleiben unberührt. |
| `mag-gesund.sh` (die Schranke) | Vor jedem Start eines Trainings (`lehrer_remote.py --gate`) und vor jedem Update des Timers (`ExecCondition`): mag ist seit zehn Minuten oben, der Kernel ist in keinem Treiber gestorben (`tainted`, Bit D), er antwortet in 5 s auf eine Frage nach seinen Netzwerk-Geräten, der Treiber ist nur mit seinem Wächter geladen, sshd grüßt in 5 s, 32 GiB RAM sind verfügbar, der Speicher steht nicht unter Druck; für ein Training zusätzlich: die Last liegt unter der Hälfte der CPUs. Sonst startet nichts; das Training fragt nach einer Minute wieder, der Timer nach fünf. |
| `--fit` | Ein Training beginnt mit so vielen Workern (und damit Enten), wie mag in dem Moment frei hat: RAM (verfügbar minus 16 GiB, und was die Slice noch erlaubt; 2 GiB + 8 MiB je Ente), VRAM seiner GPUs (1 GiB frei je GPU), CPUs (was gerade nicht arbeitet; bis zu vier belegte Kerne zählen nicht). Auf einem freien mag sind das alle 56 Worker und 4088 Enten. Ein Checkpoint enthält seine Enten: Er wird nur mit der Worker-Zahl fortgesetzt, mit der er gesichert wurde (`workers.json` im Job); mit einer anderen geht sein Lerner mit frischen Enten weiter (`--weiter-von`). |
| `lehrer.slice` | Dienst mit Training und Update mit Build laufen darin: `MemoryHigh=64G`, `MemoryMax=96G` (ein Training mit 4088 Enten hält 12 GiB), kein Swap, `CPUWeight=30` (bei Andrang kommt der Rest von mag zuerst), `TasksMax=4096`. Beide tragen `OOMScoreAdjust=500`: Geht der Speicher aus, trifft es sie zuerst. |
| OOM-Schutz des Zugangs | `tailscaled`, die S23-API (Port 8700) und das bambu-Gateway (Port 4844) erhalten `OOMScoreAdjust=-900` – je ein Drop-in, sonst wird an ihnen nichts angefasst. Das Gateway ist eine Unit des Benutzers, dessen Dienstverwalter den Wert nicht unter seinen eigenen (100) senken kann; `mag-oom-schutz.timer` setzt ihn deshalb jede Minute als root an den laufenden Prozessen. sshd schützt sich selbst (−1000) und erhält bewusst kein Drop-in: Seine Anmeldungen würden den Wert erben. |
| earlyoom | Beendet den Prozess mit dem höchsten `oom_score`, bevor mag im Speichermangel steht: SIGTERM unter 2 % verfügbarem RAM, SIGKILL unter 1 %; zuerst `kern_lehrer` und Compiler, nie sshd, tailscaled, systemd, die VMs. |
| sshd | `MaxStartups 100:30:300`, `PerSourceMaxStartups 30`, `LoginGraceTime 30` (`/etc/ssh/sshd_config.d/10-mag-schutz.conf`): mehr Plätze für noch nicht angemeldete Verbindungen, keiner davon nur für einen Client, und eine hängende Anmeldung gibt ihren nach 30 s zurück. |
| `mag-rtnl-wacht.timer` (Watchdog) | Fragt den Kernel jede Minute nach seinen Netzwerk-Geräten. Antwortet er zweimal hintereinander nicht in 5 s, hängt die Sperre: Das wird einmal mit höchster Priorität gesagt (Journal, jedes offene Terminal, Konsole) und in `/var/lib/mag-schutz/rtnl-haengt` festgehalten; ebenso, wenn der Kernel in einem Treiber gestorben ist. Die Schranke lässt dann nichts mehr starten. Neu starten tut er mag nur mit `KERN_WACHT_AKTION=neustart` in `/etc/default/mag-rtnl-wacht` – auf mag nicht gesetzt, ein Neustart ist Chris' Entscheidung. |
| Timer | `mag-lehrer-update.timer` feuert zehn Minuten nach dem Boot statt zwei, und das Update läuft nur, wenn die Schranke ja sagt. |

Das WLAN bleibt, wie es ist: Der Wächter entfernt, sperrt oder entlädt den Treiber nicht, er nimmt
ihm nur die Antwort auf die alten wext-Abfragen ab. Der Access Point `MAG-BAMBU` (192.168.237.1,
hostapd über nl80211) läuft mit geladenem Wächter weiter (geprüft 12.12.2026: Station verbunden,
Ping beantwortet, `iw dev … station dump` zeigt sie).

Gegen die Ursache selbst hilft nur der Wächter: Hält ein toter Prozess die Netzwerk-Sperre, kommt
auch ein sshd mit mehr Plätzen nicht mehr durch die Anmeldung. Die übrigen Maßnahmen sorgen dafür,
dass ein Training mag nicht belasten kann, solange er nicht gesund ist, und dass Speichermangel den
Zugang als Letztes trifft.

Nachsehen auf mag:

~~~bash
cat /sys/module/mag_wext_guard/parameters/entschaerft   # 1: dem WLAN-Gerät sind die Handler genommen
/usr/local/lib/kern-lehrer/mag-gesund.sh start          # sagt, ob und warum (nicht) trainiert würde
systemctl status lehrer.slice earlyoom mag-oom-schutz.timer
cat /proc/$(pgrep -x tailscaled)/oom_score_adj          # -900
sudo sshd -T | grep -i maxstartups
~~~

Stirbt der Kernel trotzdem in einem Treiber (`journalctl -k | grep Oops`), startet danach kein
Training mehr, bis mag neu gestartet ist; die Schranke sagt es im Zustand des Laufs.

## Frühere Läufe

Jedes Training behält auf mag seinen Ordner unter `/var/lib/kern-lehrer/jobs/<id>/`: `job.json`
(Auftrag, Endstand, seit 7.12.2026 `created`), `training.log` (je Iteration eine Zeile
`KERN_PROGRESS {…}`), `network.onnx` (das letzte Netz) und `learner.ckpt` (der Checkpoint). Der Dienst
löscht keinen davon. Im Lehrer zeigt „Frühere Läufe“ → „Von mag laden“ die Liste, das neueste zuerst;
ein Klick auf einen Lauf zeigt seine Kurve und seine letzten Kennzahlen unter „Fortschritt“ (noch ein
Klick: zurück zum aktuellen Lauf). Sein letztes Netz lässt sich an der Ente testen und herunterladen,
sein Checkpoint auch (zum Fortsetzen: „Checkpoint hochladen“). Nur lesen: Steuern lässt sich nur der
aktuelle Lauf.

**Ein Laufnetz zeigt sich selbst.** „Netz an der Ente testen“ stellt die Micro Duck mit dem Netz auf die
Testbühne, und dort läuft sie von allein vor, was die Prüfung von ihr verlangt (`Studio::show_walk`):
2 s stehen, 6 s vorwärts mit 0,3 m/s, 4 s drehen mit 0,8 rad/s, zurück, andersherum drehen – immer
wieder, mit jedem neuen Checkpoint des Laufs weiter. Es braucht keine Taste (ein Handy hat keine). Wer
W A S D, Gamepad oder Stick anfasst, fährt selbst; zwei Sekunden nach dem Loslassen geht die Vorführung
weiter. Fällt sie, bleibt sie liegen, bis „Nochmal“ sie neu hinstellt.

| Anfrage | Antwort |
|---|---|
| `GET /v1/jobs` | `{"jobs": [...]}`, das neueste zuerst (höchstens 200): `id`, `state`, `taskKind`, `name`, `total`, `iteration`, `meanReturn`, `meanLength`, `meanStd`, `steps`, `report` (die letzte Prüfung), `duration` (einer Bewegung), `network`, `current`, `started`, `updated` (Sekunden seit 1970), `build` |
| `GET /v1/jobs/<id>/history` | die Kurve, je Iteration `it`, `ret`, `len` (s) und, wo geprüft wurde, `report` |
| `GET /v1/jobs/<id>/network` | das letzte Netz eines früheren Laufs (ONNX); das des laufenden über `/network/<Revision>` |
| `GET /v1/jobs/<id>/checkpoint` | der Checkpoint (`.kernckpt`), für jeden Lauf |

Auf mag selbst, ohne Studio:

~~~bash
sudo ls -lt /var/lib/kern-lehrer/jobs/
curl -fsS -H 'X-Kern-Lehrer: 1' http://127.0.0.1:8799/v1/jobs | python3 -m json.tool
~~~

Ein mag mit älterem Dienst kennt `GET /v1/jobs` nicht; der Lehrer sagt das. Es kommt mit dem nächsten
Update (nach einem laufenden Training des Dauerauftrags).

## Prüfungen

~~~bash
python3 kern/tests/lehrer_remote_test.py
node kern/tests/lehrer_remote_test.mjs
kern/tests/mag_schutz_test.sh
~~~

Die Tests verwenden einen simulierten Trainer und prüfen HTTP, Origin- und Header-Prüfung, Versionskonflikt,
Ressourcensperren, Pause, Resume, Stopp, Ergebnisübertragung und Wiederherstellung, dazu die Schranke
(ein Training wartet, bis mag gesund ist) und den Start mit den Workern, die passen.
Für das Training aus dem Studio: was `/v1/info` nennt und dass ein Job es tragen darf, die Liste der
geprüften Aufgaben gegen `mag-bericht.sh`, ein Lauf-Job mit Servos, Gewicht und `endAfterPasses` bis zum
Trainer (`lehrer_remote_test.py`); was das Panel daraus anbietet und sendet (`lehrer_remote_test.mjs`);
das Panel im Browser gegen nachgestellte Antworten von mag, auch am Telefon (`e2e/studio_e2e.mjs`,
„Lehrer and mag“).
`mag_schutz_test.sh` stellt der Schranke die Zustände vom 11. und 12.12.2026 nach (zwei Minuten nach
dem Boot, Kernel im Treiber gestorben, Treiber ohne Wächter, Netzwerk-Sperre gehalten, sshd grüßt
nicht, wenig RAM, Last) und prüft den OOM-Schutz an einem nachgebauten cgroup-Baum.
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
Checkpoints rekonstruiert werden. Nach einem MAG-Dienstabsturz setzt der Dienst den
unterbrochenen Job mit demselben Trainer vom letzten Checkpoint fort; mit einem anderen
Trainer zeigt er ihn als unterbrochen, und der Checkpoint kann exportiert werden.
