# Kern Net

Der Netzwerk-Stack von Kern ist C++ im Engine-Modul (`kern/src/net`, `kern/include/kern/net`) und folgt den Artikeln von Glenn Fiedler (Gaffer On Games) und dem Aufbau von yojimbo / reliable.io / netcode.io. Er läuft über jede Transportschicht, die Datagramme verschicken kann – im Browser über BroadcastChannel (Tabs auf einem Rechner) oder einen WebSocket-Relay (verschiedene Rechner), nativ und in Tests über ein In-Process-Netz mit Netzwerksimulator.

## Schichten

| Schicht | Datei | Aufgabe |
|---|---|---|
| Serialisierung | `serialize.h` | Bitpacker (32-Bit-Wörter, Little Endian), **eine** `serialize()`-Funktion je Typ für Lesen, Schreiben und Messen; Integer im Wertebereich, Bools, Floats, quantisierte Floats und Vektoren, Quaternionen „smallest three“, Strings, relative Sequenznummern. Leser prüfen alles: falsche Werte, abgeschnittene Pakete und Müll liefern `false`, nie einen Absturz. |
| Zuverlässigkeit | `reliable.h` | Jede Sendung trägt Sequenz, Ack und 32 Ack-Bits (komprimierter Header). Liefert Acks, RTT, Paketverlust und Bandbreite; Pakete über 1 KB werden fragmentiert und wieder zusammengesetzt. |
| Kanäle | `connection.h` | **Reliable ordered**: genau einmal, in Reihenfolge, Neuversand nach ~1,25 × RTT, große Nachrichten als Blöcke in 1-KB-Fragmenten. **Unreliable unordered**: einmal, im nächsten Paket. Nachrichten sind typisierte Bytefolgen; eigene Structs serialisieren sich selbst. |
| Verbindung | `client_server.h` | Handshake mit Client-Salt, Challenge-Salt und XOR-Verbindungs-ID (gepolsterte Requests: kein Verstärkungsangriff), Slots, Keep-Alive, Timeouts, Disconnect, „Server voll“. Jedes Datagramm beginnt mit CRC32 über Protokoll-ID und Inhalt: Fremdverkehr und andere Spielversionen fallen vor dem Parsen heraus. |
| Transport | `transport.h` | `LoopbackNetwork` (In-Process), `HostTransport` (Datagramme mit der Browser-Seite), `Simulator` für Latenz, Jitter, Verlust und Duplikate mit festem Seed. |
| Spiel | `kern/game/net_game.h` | Autoritativer Server, Snapshot-Interpolation, Eingaben, Ereignisse (siehe unten). |

## Spiele im Netz

`NetGame` macht aus jedem Kern-Level ein Mehrspieler-Spiel, ohne dass das Level dafür vorbereitet sein muss:

- **Server** simuliert alles (Box3D, Regeln, Pickups, Trigger). Jeder Spieler, der beitritt, bekommt eine Kopie des Spieler-Actors des Levels als Pawn.
- **Clients** machen aus ihrer Eingabe je festem Schritt der Welt einen nummerierten Befehl und schicken pro Netz-Tick (30 Hz) alle, die der Server noch nicht bestätigt hat (die neuesten 32) – ein verlorenes Paket kostet nichts, ein Sprung geht nie verloren.
- **Vorhersage der eigenen Figur** (Client-side Prediction mit Abgleich, wie Quake, Source, Overwatch und Rocket League): Der eigene Spieler bewegt sich auf seinem Client sofort, mit demselben Code wie auf dem Server. Damit beide Seiten mit denselben Zahlen rechnen, rechnet der Client jeden Befehl so, wie der Server ihn liest (durch dieselbe Serialisierung).
  - **Laufende Spieler** (Soldat, Charakter): ihr Character-Mover – beim Soldaten `GameWorld::soldier_move` (Ducken, Tempo, Sprung, Schritt), beim Charakter `drive_player`. Der Server lässt jeden ihrer Befehle genau einmal laufen, der Reihe nach, einen je Schritt; mehr auf einmal nur mit den Schritten, die er gewartet hat (höchstens eine Viertelsekunde) – nie schneller als die Uhr, also kein Speedhack.
  - **Gefahrene Spieler** (Kugel, Auto, Hovercar, Flieger): ihr Körper. Der Client gibt ihm die Kräfte des Servers (`drive_player`) und macht einen Box3D-Schritt; die anderen Körper stehen dabei kinematisch dort, wo er sie zeigt, der Verkehr (Dekoration) läuft nur mit den echten Schritten weiter, nicht mit den wiederholten. Der Server lässt je Physikschritt genau einen Befehl laufen; fehlt einer, den letzten noch einmal (gezählt).
  - **Zeitdehnung** (Overwatch): Die Befehle des Clients laufen etwas schneller oder langsamer (höchstens 5 %), bis beim Server etwa zwei warten – er wartet nie auf einen, und sie liegen nicht lange. Der Client schickt sie, sobald er sie macht.
  - Jeder Snapshot an einen Client trägt die Nummer seines zuletzt gelaufenen Befehls und den Zustand danach, als volle Floats: den Mover (Position, Geschwindigkeit, Feder, Bodenkontakt, Kapselhöhe) oder den Körper (Pose, Geschwindigkeiten) und alles, was der Controller von Schritt zu Schritt trägt (Ducken, Sprungpuffer, Coyote-Zeit, Boost-Tank, Lift, Kickflip, Haftung, Blickrichtung des Charakters, seine eigene Uhr für Doppeltipps).
  - Der Client übernimmt ihn und lässt die Befehle danach noch einmal laufen. Was sich dabei verschiebt oder dreht, blendet er über 100 ms aus, statt zu springen; mehr als 2 m (Teleport, Respawn) springt er. Was der Spieler berührt (Pickups, Trigger), entscheidet nur der Server.
  - Gemessen (Tests `net_game_predicts_its_own_soldier`, `net_game_predicts_every_player`, 60 ms Latenz, auch mit 15 % Verlust und 25 ms Jitter): Soldat und Charakter verschieben bei keiner Bestätigung, ihre Schritte sind die des Servers aufs Bit. Gefahrene Spieler um höchstens 0,3 mm – ihr Physikschritt beginnt mit Box3Ds Kontakt-Cache der neuesten Vorhersage, nicht mit dem des Servers für diesen Schritt. In Ruhe stehen alle auf unter 1 mm dort, wo der Server sie hat.
  - Seine eigenen Schritte, Sprünge, Landungen und Boost-Stöße hört der Client sofort; dieselben Töne vom Server lässt er weg.
  - **Die Ente** (`walker`) wird nicht vorhergesagt: Jeder ihrer Schritte ist ein Robotersimulationsschritt mit 15 Gelenken und ihrem neuronalen Netz samt Gedächtnis. Sie vorherzusagen hieße, bei jeder Bestätigung (30 mal je Sekunde) rund 15 solcher Schritte samt Netz noch einmal zu rechnen und ihren ganzen Gelenk- und Netzzustand (über 2 KB) in jeden Snapshot zu legen – das kann kein Spiel-Client. Sie fährt mit dem neuesten Befehl auf dem Server und erscheint wie alle anderen.
- **Snapshots** enthalten HUD und Posen bewegter Actors (Position auf 1 mm, Rotation mit 11 Bit je Komponente). Ein Prioritätsakkumulator hält jeden Snapshot unter einem Paket: Was sich bewegt, steigt schnell, Ruhendes wird selten gesendet, der eigene Pawn immer.
- **Interpolation**: Alle anderen zeichnen Clients zwei Snapshot-Abstände in der Vergangenheit (67 ms bei 30 Hz; `NetSettings::interpolation_delay` setzt eine eigene Zeit) und interpolieren zwischen Snapshots (Jitter-Puffer); bei Lücken extrapolieren sie bis zu 250 ms. Die Uhr gleicht sich an den Server an. Treffer gleicht der Server aus, indem er die Welt um diese Zeit plus die halbe Paketlaufzeit zurückdreht: Man trifft, wo man sieht.
- **Ereignisse**, die ankommen müssen (Willkommen, Pawns, gesammelte Pickups), laufen zuverlässig; Sounds unzuverlässig.
- Beide Seiten brauchen dasselbe Level; das Willkommen enthält eine Prüfsumme, ein anderes Level wird abgewiesen.

## Relay

Browser können kein UDP senden. Für Spieler auf verschiedenen Rechnern leitet `tools/net_relay.mjs` (Node, Paket `ws`) Datagramme über WebSockets weiter – ohne eigene Logik: Kern Net darüber verhält sich wie über UDP.

```sh
npm install ws
node tools/net_relay.mjs 8790
```

## Tests

`kern/tests/run.sh` prüft Serialisierung (Rundreise, Grenzwerte, abgeschnittene Daten, 2000 Zufallspuffer), Acks und Fragmentierung, den zuverlässigen Kanal unter 25 % Verlust, 60 ± 30 ms Latenz und 10 % Duplikaten (alle Nachrichten und Blöcke in Reihenfolge), Client/Server (Handshake, volle Server, Disconnect, Timeout, 500 Müll-Datagramme, Wiederverbinden) und Spiele im Netz.
