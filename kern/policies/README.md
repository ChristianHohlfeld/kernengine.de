# Kerns eigene Netze

Netze, die Kern selbst trainiert hat (Kern Lehrer, `docs/lehrer.md`), im Format von Pollens Netzen
(ONNX, Bewegungen mit 61 Beobachtungen → 14 Aktionen wie Pollens). Das Studio lädt sie wie Pollens
Netze aus `third_party/microduck/`.

| Datei | Bewegung | Wie entstanden |
|---|---|---|
| `jump.onnx` | Sprung (Logik-Knoten Robot Move, Bewegung „jump“). **Nicht ausgeliefert:** auf der Physik vor dem Referenzvergleich trainiert; in der richtigen Physik hebt die Ente ab (6,5 bis 11 mm, 60 ms) und kippt bei der Landung um. Die Datei bleibt als Beispiel eines gelernten Netzes (Format, Tests) und als Start fürs Neutrainieren; Studio und Sprungtaste laden sie nicht. | Vorbild (CMA-ES) → Nachahmen (DAgger) → Üben (PPO), siehe `docs/lehrer.md` |
| `play.onnx` | Spielschicht: Ball kicken, Socke aufheben, wegtragen, ausspucken (23 Beobachtungen → 9 Aktionen, 25 Hz, über Pollens Netzen; im Level mit `kernExtras`) | Vorbild → Nachahmen (DAgger, 12 Runden), siehe `docs/lehrer.md`, Abschnitt 8 |
| `velocity_hd1910.onnx` | Laufen (stehen, gehen, drehen) für die Micro Duck mit Feetech HD-1910, 0,82 kg: das Laufnetz, auf dem die echte Ente läuft. **In `kern_robotd` eingebaut** als `alpha_walking.onnx` der Gangart alpha, der Voreinstellung des Daemons, neben Pollens `alpha_stand.onnx` (`tools/kern_robotd_networks.S` liest diese Datei beim Bauen; `docs/roboter.md`, „Laufen“, `docs/walker.md`, „Eigenes Laufnetz“). Wer die Datei hier ersetzt, ersetzt das Netz im nächsten Build des Daemons. Im Studio und im Spiel läuft es, wenn die Ente der Roboter mit HD-1910 ist (Details › Robot: `hd1910`; `game::walker_policy_of`, docs/walker.md „Der Roboter“). Es ist auch der Prüfling der Tests und ein Stand des laufenden Trainings, nicht dessen Ende – das jeweils neueste bestandene Netz liegt auf dem Zweig `netz/velocity-hd1910-bestanden`. | Pollens Laufrezept (`velocity`, `docs/lehrer.md` Abschnitt 10) auf mag, Lauf `ede63ecc`, Runde 19 500 (Zweig `netz/velocity-ede63ecc-19500`, 13.12.2026). `kern_lehrer --eval … --profil hd1910 --masse 0.82`: steht, 0,240 m/s bei 0,3, 0,791 rad/s bei 0,8, 0 Stürze in 32 variierten Episoden; auf `hd1910-b` 4 von 32 |

Ein im Studio trainierter Sprung (Arbeitsbereich „Lehrer“, `docs/keyframe-lehrer.md`) steht im Level
(`motions`) und ersetzt in diesem Level das mitgelieferte Netz.
