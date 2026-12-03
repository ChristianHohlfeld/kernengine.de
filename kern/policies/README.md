# Kerns eigene Netze

Netze, die Kern selbst trainiert hat (Kern Lehrer, `docs/lehrer.md`), im Format von Pollens Netzen
(ONNX, Bewegungen mit 61 Beobachtungen → 14 Aktionen wie Pollens). Das Studio lädt sie wie Pollens
Netze aus `third_party/microduck/`.

| Datei | Bewegung | Wie entstanden |
|---|---|---|
| `jump.onnx` | Sprung (Logik-Knoten Robot Move, Bewegung „jump“). **Nicht ausgeliefert:** auf der Physik vor dem Referenzvergleich trainiert; in der richtigen Physik hebt die Ente ab (6,5 bis 11 mm, 60 ms) und kippt bei der Landung um. Die Datei bleibt als Beispiel eines gelernten Netzes (Format, Tests) und als Start fürs Neutrainieren; Studio und Sprungtaste laden sie nicht. | Vorbild (CMA-ES) → Nachahmen (DAgger) → Üben (PPO), siehe `docs/lehrer.md` |
| `play.onnx` | Spielschicht: Ball kicken, Socke aufheben, wegtragen, ausspucken (23 Beobachtungen → 9 Aktionen, 25 Hz, über Pollens Netzen; im Level mit `kernExtras`) | Vorbild → Nachahmen (DAgger, 12 Runden), siehe `docs/lehrer.md`, Abschnitt 8 |

Ein im Studio trainierter Sprung (Arbeitsbereich „Lehrer“, `docs/keyframe-lehrer.md`) steht im Level
(`motions`) und ersetzt in diesem Level das mitgelieferte Netz.
