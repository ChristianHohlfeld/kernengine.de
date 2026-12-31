// Kern game shell: the runtime page of games packaged with Kern Studio, plus
// the JavaScript wrapper over the Studio C ABI that the editor page shares.
//
// The engine module is the same one the editor runs (generated/kern_studio.wasm).
// A packaged game starts it in player-only mode, opens its level and plays it
// full screen: rendering, Box3D physics, controllers and game rules all run in
// C++ (kern::game::GameWorld). This file sizes the canvas, forwards input and
// draws the HUD text - nothing else.
import {loadKern, KERN_NOTICES, BrowserInput, readGamepad} from "../kern.mjs";
import {KernAudio} from "../audio.mjs";

/**
 * German interface for Kern Studio and the games, purely visual: the engine, its commands, the
 * level files and the console stay in English. The page's text is translated as it appears
 * (a MutationObserver swaps exact phrases in text nodes and in title / placeholder / aria-label),
 * so no panel code changes and nothing the user typed is touched: inputs, the outliner's actor
 * names, the level name and the output log are left alone.
 *
 * The language follows the browser / the operating system (navigator.languages). `?lang=en` or
 * `?lang=de` in the address overrides it and is remembered on this device.
 */

const I18N_KEY = "kern.lang";

function i18nPickLanguage() {
  try {
    const q = new URLSearchParams(location.search).get("lang");
    if (q === "de" || q === "en") { localStorage.setItem(I18N_KEY, q); return q; }
    const kept = localStorage.getItem(I18N_KEY);
    if (kept === "de" || kept === "en") return kept;
  } catch { /* storage blocked: follow the browser */ }
  const langs = (typeof navigator !== "undefined" && (navigator.languages?.length ? navigator.languages : [navigator.language])) || [];
  return String(langs[0] || "en").toLowerCase().startsWith("de") ? "de" : "en";
}

export const I18N_LANG = i18nPickLanguage();

// Exact phrases (as the page shows them, trimmed). Product and level names stay English.
const I18N_DE = {
  "Compute backend": "Rechenbackend", "Local": "Lokal", "MAG · CPU + HIP GPUs": "MAG · CPU + HIP-GPUs",
  "MAG URL": "MAG-Adresse (einmalig)", "MAG connection settings": "MAG-Verbindungseinstellungen", "Reconnect to MAG": "Mit MAG wiederverbinden",
  "Connected to MAG. Ready to start training.": "Mit MAG verbunden. Bereit zum Training.",
  "Continue saved training": "Gespeichertes Training fortsetzen", "Open saved result": "Gespeichertes Ergebnis öffnen",
  "Discard checkpoint": "Lernstand verwerfen",
  "Download checkpoint": "Checkpoint herunterladen",
  "Upload checkpoint": "Checkpoint hochladen",
  "ONNX is for playback; a checkpoint contains the complete training state.": "ONNX dient der Wiedergabe. Ein Checkpoint enthält den vollständigen Lernstand.",
  "Complete checkpoint downloaded.": "Vollständiger Checkpoint heruntergeladen.",
  "Discard the saved local training? This cannot be undone.": "Gespeichertes lokales Training unwiderruflich verwerfen?",
  "Restoring saved local training ...": "Gespeicherter Lernstand wird wiederhergestellt …",
  "Local training saved. Continue whenever ready.": "Lokales Training gespeichert. Jederzeit fortsetzbar.",
  "Local training complete. Result and checkpoint saved.": "Lokales Training abgeschlossen. Ergebnis und Lernstand gespeichert.",
  "Stop requested; saving local training at the next complete checkpoint.": "Stopp angefordert. Der nächste vollständige Lernstand wird gespeichert.",
  "Local checkpoint discarded.": "Lokaler Lernstand verworfen.",
  "Local training ready. MAG unavailable.": "Lokales Training bereit. MAG nicht erreichbar.",
  "MAG connection interrupted — job may still be running. Reconnecting ...": "MAG-Verbindung unterbrochen. Training läuft möglicherweise weiter. Verbindung wird wiederhergestellt …",
  // menu bar, toolbar, tabs
  "File": "Datei", "Edit": "Bearbeiten", "Window": "Fenster", "Play": "Spielen", "Help": "Hilfe",
  "Untitled": "Unbenannt", "Unsaved changes": "Ungespeicherte Änderungen",
  "⤓ Install": "⤓ Installieren", "Install Kern Studio as an app (works offline, full screen)": "Kern Studio als App installieren (offline, Vollbild)",
  "In Safari tap": "Tippe in Safari auf", "Share": "Teilen", "↑ and then": "↑ und dann auf", "Add to Home Screen": "Zum Home-Bildschirm",
  ": Kern Studio then starts full screen like an app and works offline.": ": Kern Studio startet dann im Vollbild wie eine App und läuft offline.",
  "Save (Ctrl+S)": "Speichern (Strg+S)", "Undo (Ctrl+Z)": "Rückgängig (Strg+Z)", "Redo (Ctrl+Y)": "Wiederholen (Strg+Y)",
  "Place an actor": "Actor platzieren", "Add": "Hinzufügen",
  "Select (Q)": "Auswählen (Q)", "Move (W)": "Verschieben (W)", "Rotate (E)": "Drehen (E)", "Scale (R)": "Skalieren (R)",
  "World / local coordinates (Ctrl+`)": "Welt- / lokale Koordinaten (Strg+`)", "Grid snap ([ and ])": "Am Raster ausrichten ([ und ])",
  "Rotation snap": "Drehung einrasten", "Scale snap": "Skalierung einrasten", "Camera speed (wheel while flying)": "Kamerageschwindigkeit (Mausrad beim Fliegen)",
  "Play in the viewport (Alt+P)": "Im Viewport spielen (Alt+P)", "Simulate physics (Alt+S)": "Physik simulieren (Alt+S)",
  "Pause (Pause)": "Pause (Pause)", "Advance one frame (.)": "Ein Bild weiter (.)", "Stop (Esc)": "Stopp (Esc)", "Eject / possess (F8)": "Aussteigen / übernehmen (F8)",
  "Viewport layout": "Viewport-Aufteilung", "Logic": "Logik",
  "Logic: the level's Blueprint-style graph (actors have their own: Details > Logic)": "Logik: der Graph des Levels im Blueprint-Stil (Actors haben eigene: Details > Logik)",
  "Package the game as one HTML file": "Spiel als eine HTML-Datei verpacken", "Outliner and Details": "Outliner und Details",
  "Stop playing": "Spiel beenden", "⟵ EXIT": "⟵ ENDE", "❚❚ PAUSE": "❚❚ PAUSE", "▶ RESUME": "▶ WEITER", "Resume": "Fortsetzen", "Pause": "Pause",
  "Outliner": "Outliner", "Details": "Details", "World": "Welt", "World Settings": "Welteinstellungen", "Close": "Schließen",
  "New folder for the selection": "Neuer Ordner für die Auswahl", "Search actors": "Actors suchen", "Label": "Name", "Type": "Typ",
  "All Blueprints": "Alle Blueprints", "New Folder": "Neuer Ordner", "Function Library": "Funktionsbibliothek", "Folder": "Ordner", "(no folder)": "(kein Ordner)",
  "Open": "Öffnen", "Open as C++": "Als C++ öffnen", "Open Graph": "Graph öffnen", "New Folder in it": "Neuer Ordner darin", "Rename Folder": "Ordner umbenennen", "An empty folder: a Blueprint's menu (long press) › Move to, or Add makes one here": "Ein leerer Ordner: im Menü eines Blueprints (lange drücken) › Verschieben nach, oder „Hinzufügen“ legt hier einen an",
  "New Blueprint in it": "Neuer Blueprint darin", "New Function Library in it": "Neue Funktionsbibliothek darin", "Function Library of the project": "Funktionsbibliothek des Projekts", "Move to": "Verschieben nach", "No Blueprint matches": "Kein Blueprint passt", "Save Project: the .kproject with its Blueprints": "Projekt speichern: die .kproject mit ihren Blueprints",
  "Function Library (actor)": "Funktionsbibliothek (Actor)", "Blueprint of the project": "Blueprint des Projekts", "An empty folder: drag Blueprints onto it, or Add makes one here": "Ein leerer Ordner: Blueprints hierher ziehen, oder „Hinzufügen“ legt hier einen an",
  "Double-click opens · right-click for more · drag onto a folder moves": "Doppelklick öffnet · Rechtsklick für mehr · auf einen Ordner ziehen verschiebt",
  "The project's Blueprints - its logic: open, rename, copy, move, delete": "Die Blueprints des Projekts – seine Logik: öffnen, umbenennen, kopieren, verschieben, löschen",
  "The project has no Blueprints yet - Add makes one": "Das Projekt hat noch keine Blueprints – „Hinzufügen“ legt einen an",
  "Place Actors": "Actors platzieren", "Materials": "Materialien", "Metals": "Metalle", "Plastic and Rubber": "Kunststoff und Gummi", "Building": "Bau", "Nature": "Natur", "Glass and Lights": "Glas und Licht",
  "select a building, street, pavement or tree in the viewport": "Gebäude, Straße, Gehweg oder Baum in der Szene antippen oder die Kugel darauf ziehen.",
  "return to editing to apply a material": "Zum Bearbeiten in den Editor zurückkehren.",
  "no actor there to put the material on": "Hier wurde keine Oberfläche getroffen.",
  "select what gets the material, or drag it onto an actor": "Objekt auswählen oder die Materialkugel darauf ziehen.",
  "nothing there has a mesh to put the material on": "Die Auswahl hat keine bearbeitbare Oberfläche.",
  "drag onto an actor, or click to put it on the selection": "auf einen Actor ziehen oder anklicken, um es auf die Auswahl zu legen", "Textures": "Texturen", "Sounds": "Sounds", "Output Log": "Ausgabeprotokoll", "Search": "Suchen",
  "Close (Ctrl+Space)": "Schließen (Strg+Leertaste)", "Content drawer (Ctrl+Space)": "Inhaltsablage (Strg+Leertaste)", "Content Drawer": "Inhaltsablage",
  "Enter console command (help)": "Konsolenbefehl eingeben (help)", "Sound on / off": "Ton an / aus", "Output level": "Ausgangspegel", "Version": "Version",
  "Play controls this actor": "Spielen steuert diesen Actor", "Player": "Spieler", "Locked": "Gesperrt",
  "Select an actor in the viewport or the outliner to edit its details.": "Wähle einen Actor im Viewport oder im Outliner, um seine Details zu bearbeiten.",
  "Search details": "Details durchsuchen", "Pick a colour": "Farbe wählen", "Hue": "Farbton", "Multiple values": "Mehrere Werte", "Reset to default": "Auf Standard zurücksetzen", "Reset to Default": "Auf Standard zurücksetzen",
  "Copy Value": "Wert kopieren", "Paste Value": "Wert einfügen",

  // menus
  "New Level...": "Neues Level...", "New Level": "Neues Level", "Open Level...": "Level öffnen...", "Save": "Speichern", "Save As...": "Speichern unter...",
  "Example Levels": "Beispiel-Levels", "Example Projects": "Beispielprojekte",
  "The drone game over real cities (OpenStreetMap): its whole logic as Program Blueprints - graph and C++, Play Project builds the city": "Das Drohnenspiel über echten Städten (OpenStreetMap): seine ganze Logik als Programm-Blueprints – Graph und C++, Play Project baut die Stadt", "Package Game (HTML)...": "Spiel verpacken (HTML)...", "Package Game": "Spiel verpacken", "Package": "Verpacken",
  "Import Texture...": "Textur importieren...", "Import texture": "Textur importieren", "Import Sound": "Sound importieren", "Import image": "Bild importieren",
  "Import an image": "Ein Bild importieren", "Import audio (WAV, MP3, OGG, M4A, FLAC)": "Audio importieren (WAV, MP3, OGG, M4A, FLAC)",
  "Undo": "Rückgängig", "Redo": "Wiederholen", "History...": "Verlauf...", "Undo History": "Rückgängig-Verlauf",
  "Cut": "Ausschneiden", "Copy": "Kopieren", "Paste": "Einfügen", "Duplicate": "Duplizieren", "Delete": "Löschen",
  "Select All": "Alles auswählen", "Select Children": "Kinder auswählen", "Deselect": "Auswahl aufheben",
  "Group": "Gruppieren", "Attach": "Anhängen", "Detach": "Lösen", "Hide": "Ausblenden", "Show All": "Alle einblenden", "Lock": "Sperren", "Unlock": "Entsperren",
  "Focus Selection": "Auswahl fokussieren", "Focus": "Fokussieren", "Snap to Floor": "Auf den Boden setzen", "Snap to floor": "Auf den Boden setzen",
  "Make Player": "Zum Spieler machen", "Make Player (control it in Play)": "Zum Spieler machen (beim Spielen steuern)",
  "Connect with Constraint": "Mit Gelenk verbinden", "Keep Simulation Changes": "Simulationsänderungen übernehmen",
  "Keep the simulated poses of the selection": "Die simulierten Posen der Auswahl übernehmen",
  "Move to folder": "In Ordner verschieben", "Remove from folder": "Aus Ordner entfernen", "Rename Folder": "Ordner umbenennen", "Rename folder": "Ordner umbenennen",
  "Remove Folder (keep actors)": "Ordner entfernen (Actors behalten)", "Rename": "Umbenennen", "Remove": "Entfernen",
  "Edit Logic": "Logik bearbeiten", "Add Logic (Blueprint)": "Logik hinzufügen (Blueprint)", "Open this actor's logic graph (Blueprint)": "Logik-Graph dieses Actors öffnen (Blueprint)",
  "Preferences...": "Einstellungen...", "Preferences": "Einstellungen", "Reset Settings to Defaults...": "Einstellungen zurücksetzen...", "Reset Settings to Defaults": "Einstellungen zurücksetzen",
  "Viewport Layout": "Viewport-Aufteilung", "1 viewport": "1 Viewport", "2 viewports": "2 Viewports", "4 viewports": "4 Viewports",
  "Fullscreen": "Vollbild", "Game View": "Spielansicht", "Game view": "Spielansicht", "Game view (hide editor helpers)": "Spielansicht (Editor-Hilfen ausblenden)",
  "Stats": "Statistik", "Icons": "Symbole", "Grid": "Raster", "Bounds": "Begrenzungen", "Collision Shapes": "Kollisionsformen", "Contact Points": "Kontaktpunkte",
  "Constraints": "Gelenke", "Selection Outline": "Auswahlumriss", "Fog": "Nebel", "Sky": "Himmel",
  "Simulate": "Simulieren", "Play Level": "Level spielen", "Play Project": "Projekt spielen", "Stop": "Stopp", "Advance One Frame": "Ein Bild weiter", "Restart Game": "Spiel neu starten", "Restart": "Neu starten",
  "Eject from Player": "Aus dem Spieler aussteigen", "Possess Player": "Spieler übernehmen", "Number of Players": "Anzahl der Spieler", "Play: one player": "Spielen: ein Spieler",
  "Host Online Game...": "Online-Spiel hosten...", "Host Online Game": "Online-Spiel hosten", "Join Online Game...": "Online-Spiel beitreten...", "Join Online Game": "Online-Spiel beitreten",
  "Leave Online Game": "Online-Spiel verlassen", "Host": "Hosten", "Join": "Beitreten", "Joining the game...": "Trete dem Spiel bei...", "Network Emulation": "Netzwerk-Emulation",
  "Perfect": "Perfekt", "Relay (optional)": "Relay (optional)", "Online play:": "Online spielen:",
  "1 Player": "1 Spieler", "LAN (5 ms)": "LAN (5 ms)", "Average (50 ms, 1% loss)": "Mittel (50 ms, 1 % Verlust)", "Bad (150 ms, 5% loss)": "Schlecht (150 ms, 5 % Verlust)",
  "Terrible (300 ms, 20% loss)": "Sehr schlecht (300 ms, 20 % Verlust)", "Room": "Raum", "Place Actor": "Actor platzieren", "Restore": "Wiederherstellen",
  "Player Collision": "Spieler-Kollision", "Robot Camera": "Roboterkamera", "Autonomous (camera, ToF)": "Autonom (Kamera, ToF)",
  "Controls...": "Steuerung...", "About Kern Studio": "Über Kern Studio",
  "Perspective": "Perspektive", "Top": "Oben", "Bottom": "Unten", "Front": "Vorne", "Back": "Hinten", "Left": "Links", "Right": "Rechts",
  "Lit": "Beleuchtet", "Unlit": "Unbeleuchtet", "Wireframe": "Drahtgitter", "Show": "Anzeigen", "View Mode": "Ansichtsmodus", "Viewport Type": "Viewport-Typ",
  "Viewport options": "Viewport-Optionen", "Layout": "Aufteilung", "Maximize / restore (quad layout)": "Maximieren / wiederherstellen (4er-Aufteilung)",
  "Bookmarks": "Lesezeichen", "Camera speed": "Kamerageschwindigkeit", "Camera speed (1-8)": "Kamerageschwindigkeit (1-8)",
  "Grid size": "Rastergröße", "Grid snapping": "Am Raster einrasten", "Rotation snapping": "Drehung einrasten", "Scale snapping": "Skalierung einrasten",
  "Rotation step": "Drehschritt", "Scale step": "Skalierungsschritt", "Mouse sensitivity": "Mausempfindlichkeit", "Invert mouse Y": "Maus-Y umkehren",
  "Interface": "Oberfläche", "Apply": "Übernehmen", "Cancel": "Abbrechen", "Create": "Erstellen", "Update": "Aktualisieren", "Later": "Später", "Dismiss": "Schließen",
  "New version available": "Neue Version verfügbar", "A newer version is online": "Eine neuere Version ist online", "Up to date": "Aktuell", "Start fresh": "Neu anfangen", "Play it": "Spielen",
  "Your settings are kept in this browser. Edit > Reset Settings to Defaults puts all of them back.": "Deine Einstellungen bleiben in diesem Browser. Bearbeiten > Einstellungen zurücksetzen stellt alle wieder her.",
  "Unsaved changes of the current level are kept in the autosave until you start editing the new one.": "Ungespeicherte Änderungen des aktuellen Levels bleiben in der automatischen Sicherung, bis du das neue bearbeitest.",
  "Builds one self-contained HTML file with the Kern runtime and this level. It plays full screen in any browser - no editor, no server.": "Erstellt eine eigenständige HTML-Datei mit der Kern-Laufzeit und diesem Level. Sie läuft im Vollbild in jedem Browser – ohne Editor, ohne Server.",
  "Game title": "Spieltitel", "Level name": "Level-Name", "Name": "Name", "Actor name": "Actor-Name",
  "World coordinates (Ctrl+` for local)": "Weltkoordinaten (Strg+` für lokal)", "Local coordinates (Ctrl+` for world)": "Lokale Koordinaten (Strg+` für Welt)",
  "Possess the player (F8)": "Spieler übernehmen (F8)", "Eject from the player (F8)": "Aus dem Spieler aussteigen (F8)", "Show four viewports": "Vier Viewports zeigen",
  "Show one viewport": "Einen Viewport zeigen", "Show / hide": "Ein- / ausblenden", "Show / hide (H)": "Ein- / ausblenden (H)", "Advance one simulation step": "Einen Simulationsschritt weiter",
  "Player (controlled in Play)": "Spieler (beim Spielen gesteuert)", "comma, separated": "durch Komma getrennt", "Preview": "Vorhören", "Burst color": "Funkenfarbe",
  "Period": "Periode", "Step rate": "Schrittrate", "Time scale (simulated s per real s)": "Zeitfaktor (simulierte s je echte s)", "Drone": "Drohne", "Sock": "Socke",
  "Pollen Robotics' biped robot on its trained networks: W/S walk, A/D turn, Space quacks, 1 sit, 2 pick up, 3/4 kick, 5 roll, 6 beak": "Der zweibeinige Roboter von Pollen Robotics auf seinen trainierten Netzen: W/S laufen, A/D drehen, Leertaste quakt, 1 sitzen, 2 aufheben, 3/4 kicken, 5 rollen, 6 Schnabel",
  "The Micro Duck on its roller skates: roller.onnx skates, 2 crouches": "Die Micro Duck auf Rollschuhen: roller.onnx fährt, 2 duckt",

  // controls dialog
  "Select (Shift adds, Ctrl toggles); click empty space to deselect": "Auswählen (Umschalt fügt hinzu, Strg schaltet um); Klick ins Leere hebt die Auswahl auf",
  "Marquee select (Shift adds, Ctrl toggles); actors move with the gizmo (W / E / R)": "Rahmenauswahl (Umschalt fügt hinzu, Strg schaltet um); Actors bewegen sich mit dem Gizmo (W / E / R)",
  "Move forward / back (zoom in orthographic views)": "Vor / zurück (Zoom in orthografischen Ansichten)", "Move up / down and sideways while flying": "Hoch / runter und seitwärts beim Fliegen",
  "Orbit / dolly / pan around the selection": "Um die Auswahl kreisen / heranfahren / schwenken", "Orbit around selection (Alt+LMB)": "Um die Auswahl kreisen (Alt+LMT)",
  "Duplicate while moving": "Beim Verschieben duplizieren", "Drag from Place Actors": "Aus „Actors platzieren“ ziehen", "Drop a new actor exactly where you release it": "Neuen Actor genau dort ablegen, wo du loslässt",
  "Select / move / rotate / scale  /  cycle": "Auswählen / verschieben / drehen / skalieren  /  durchschalten", "Focus selection  /  snap to floor": "Auswahl fokussieren  /  auf den Boden setzen",
  "Copy, paste, cut, duplicate, delete": "Kopieren, einfügen, ausschneiden, duplizieren, löschen", "Undo / redo": "Rückgängig / wiederholen",
  "Hide selected / hide others / show all": "Auswahl ausblenden / andere ausblenden / alle einblenden", "Set / jump to camera bookmark": "Kamera-Lesezeichen setzen / anspringen",
  "Smaller / larger grid snap": "Kleineres / größeres Raster", "Perspective / top / front / side view": "Perspektive / oben / vorne / seitlich",
  "Wireframe / unlit / lit / collision view": "Drahtgitter / unbeleuchtet / beleuchtet / Kollisionsansicht", "Play  /  Simulate": "Spielen  /  Simulieren",
  "Stop  /  eject or possess  /  free the mouse": "Stopp  /  aussteigen oder übernehmen  /  Maus freigeben", "Grab and throw physics bodies": "Physikkörper greifen und werfen",
  "Left click": "Linksklick", "Left drag": "Links ziehen", "Right mouse + WASD / QE": "Rechte Maustaste + WASD / QE", "Mouse wheel": "Mausrad",
  "Middle mouse drag": "Mittlere Maustaste ziehen", "Right + left mouse": "Rechte + linke Maustaste", "Alt + left / right / middle": "Alt + links / rechts / Mitte",
  "Alt + drag gizmo": "Alt + Gizmo ziehen", "Drag (Simulate)": "Ziehen (Simulieren)", "K (Simulate)": "K (Simulieren)", "Key": "Taste", "Action": "Aktion",

  // status line
  "Kern Studio ready - Orb Run loaded. Press Play (Alt+P) to drive, or fly around with the right mouse button + WASD.": "Kern Studio bereit – Orb Run geladen. Drück Spielen (Alt+P) zum Fahren oder flieg mit rechter Maustaste + WASD herum.",
  "Playing - WASD / arrows to move, mouse to look, Shift+F1 frees the mouse, F8 ejects, Esc stops": "Spielt – WASD / Pfeiltasten bewegen, Maus schaut, Umschalt+F1 gibt die Maus frei, F8 steigt aus, Esc beendet",
  "Playing - left stick moves, right stick or a drag looks around, the buttons act": "Spielt – linker Stick bewegt, rechter Stick oder Wischen schaut, die Knöpfe handeln",
  "Simulating - physics runs, drag a body to move or lift it, K keeps the selected actors' poses": "Simuliert – die Physik läuft, zieh einen Körper zum Bewegen oder Anheben, K übernimmt die Posen der Auswahl",
  "Stopped - back to editing": "Gestoppt – zurück im Editor", "Paused": "Pausiert", "Resumed": "Fortgesetzt", "Restarted": "Neu gestartet",
  "Ejected - free camera, F8 possesses the player again": "Ausgestiegen – freie Kamera, F8 übernimmt den Spieler wieder", "Possessed the player": "Spieler übernommen",
  "Watching - free camera, F8 takes over the player again": "Zuschauen – freie Kamera, F8 übernimmt den Spieler wieder",
  "Watching - WASD / QE fly, drag to look around, drag a body to move or lift it (wheel: nearer / farther), F8 takes over the player": "Zuschauen – WASD / QE fliegen, ziehen zum Umsehen, einen Körper ziehen zum Bewegen oder Anheben (Mausrad: näher / weiter), F8 übernimmt den Spieler",
  "Watching - drag to look around, pinch to fly, drag a body to move or lift it, F8 takes over the player": "Zuschauen – ziehen zum Umsehen, zwei Finger zum Fliegen, einen Körper ziehen zum Bewegen oder Anheben, F8 übernimmt den Spieler",
  "Mouse released - click the viewport to control the game again": "Maus freigegeben – klick in den Viewport, um wieder zu steuern",
  "Nothing to control yet: drop a player from Content > Players (Soldier, Hover Car...) - simulating instead": "Noch nichts zu steuern: zieh einen Spieler aus Inhalte > Spieler (Soldat, Hovercar...) – stattdessen wird simuliert",
  "Stop playing to add actors": "Beende das Spiel, um Actors hinzuzufügen", "Stop playing to undo": "Beende das Spiel, um rückgängig zu machen", "Stop playing to redo": "Beende das Spiel, um zu wiederholen",
  "Fix the errors above to play": "Behebe die Fehler oben, um zu spielen", "No player to possess": "Kein Spieler zum Übernehmen", "No server to join": "Kein Server zum Beitreten",
  "Only an actor with a Player Controller can be the player": "Nur ein Actor mit Spieler-Steuerung kann der Spieler sein",
  "Select two actors: the constrained one, then (last) the one it hangs on": "Wähle zwei Actors: den verbundenen, dann (zuletzt) den, an dem er hängt",
  "Select actors to put them into a new folder": "Wähle Actors, um sie in einen neuen Ordner zu legen",
  "Keep Simulation Changes works on selected actors while simulating": "„Simulationsänderungen übernehmen“ wirkt beim Simulieren auf ausgewählte Actors",
  "Cannot attach an actor to its own child": "Ein Actor kann nicht an sein eigenes Kind gehängt werden",
  "Only audio files can be imported as sounds": "Nur Audiodateien lassen sich als Sounds importieren",
  "Sound muted": "Ton aus", "Sound on": "Ton an", "Settings reset to defaults": "Einstellungen zurückgesetzt", "Saved": "Gespeichert", "Opened": "Geöffnet",
  "Starting the engine": "Engine startet", "Loading": "Lädt", "Game lost": "Spiel verloren",

  // details: sections and groups
  "Transform": "Transformation", "Location": "Position", "Rotation": "Drehung", "Scale": "Skalierung", "Lock proportions": "Proportionen sperren",
  "Mesh": "Mesh", "Static Mesh": "Statisches Mesh", "Physics": "Physik", "Physics (Box3D)": "Physik (Box3D)", "Rigid Body": "Starrkörper", "Rigid Body (Box3D)": "Starrkörper (Box3D)",
  "Material": "Material", "Collision": "Kollision", "Collider": "Kollider", "Constraint": "Gelenk", "Constraint (joint)": "Gelenk", "Light": "Licht", "Audio": "Audio",
  "Player Controller": "Spieler-Steuerung", "Camera": "Kamera", "Movement": "Bewegung", "Handling": "Fahrverhalten", "Weapon": "Waffe", "Health": "Gesundheit",
  "Pickup": "Pickup", "Trigger": "Trigger", "Mover": "Beweger", "Rotator": "Rotator", "Sky and light": "Himmel und Licht", "Gameplay": "Spielablauf", "Sound": "Sound",
  "Game": "Spiel", "Physical material": "Physikmaterial", "Limits": "Grenzen", "Spring": "Feder", "Motor": "Motor", "Breaking": "Bruch", "Respawn": "Wiedereinstieg",
  "Explosion": "Explosion", "Regeneration": "Regeneration", "Edit world settings": "Welteinstellungen bearbeiten", "Remove component": "Komponente entfernen",
  "Hidden (editor and game)": "Ausgeblendet (Editor und Spiel)", "Locked (not selectable)": "Gesperrt (nicht auswählbar)", "Tags": "Tags", "Outliner folder": "Outliner-Ordner",
  "Attached to": "Angehängt an", "Transform only: a parent or pivot": "Nur Transformation: ein Elternteil oder Drehpunkt",

  // details: fields
  "Shape": "Form", "Size": "Größe", "Radius": "Radius", "Height": "Höhe", "Segments": "Segmente", "Generate collision": "Kollision erzeugen", "Friction": "Reibung",
  "Restitution (bounce)": "Rückprall (Elastizität)", "Rolling resistance": "Rollwiderstand", "Base color": "Grundfarbe", "Roughness": "Rauheit", "Metallic": "Metallisch",
  "Emissive color": "Leuchtfarbe", "Emissive strength": "Leuchtstärke", "Opacity": "Deckkraft", "Texture": "Textur", "Texture tiling": "Texturkachelung", "Two sided": "Beidseitig",
  "Cast shadow": "Wirft Schatten", "Motion": "Bewegungsart", "Mobility": "Mobilität", "Mass (0 = from density)": "Masse (0 = aus Dichte)", "Density": "Dichte",
  "Linear damping": "Lineare Dämpfung", "Angular damping": "Winkeldämpfung", "Gravity scale": "Schwerkraftfaktor", "Allow sleep": "Ruhen erlauben", "Start awake": "Wach starten",
  "Lock position": "Position sperren", "Lock rotation": "Drehung sperren", "Continuous (bullet)": "Kontinuierlich (Geschoss)", "Initial velocity": "Anfangsgeschwindigkeit",
  "Initial spin": "Anfangsdrehung", "Sensor (overlap only)": "Sensor (nur Überlappung)", "Group index": "Gruppenindex", "Channels": "Kanäle", "Collides with": "Kollidiert mit", "Collision channels": "Kollisionskanäle", "Bit": "Bit", "Channel bits": "Kanal-Bits", "Collides with bits": "Kollidiert mit Bits",
  "Offset": "Versatz", "Box size": "Boxgröße", "Capsule length": "Kapsellänge", "Connected actor": "Verbundener Actor", "World (fixed point)": "Welt (fester Punkt)",
  "Anchor (local)": "Anker (lokal)", "Axis (local)": "Achse (lokal)", "Collide connected": "Verbundene kollidieren", "Limit": "Begrenzung", "Lower": "Unten", "Upper": "Oben",
  "Frequency": "Frequenz", "Damping ratio": "Dämpfungsgrad", "Max force / torque": "Max. Kraft / Drehmoment", "Speed": "Geschwindigkeit",
  "Break force (0 = never)": "Bruchkraft (0 = nie)", "Break torque (0 = never)": "Bruchmoment (0 = nie)", "Break sound": "Bruchgeräusch", "Rest length (0 = at start)": "Ruhelänge (0 = wie beim Start)",
  "Distance": "Abstand", "Light color": "Lichtfarbe", "Intensity": "Intensität", "Attenuation radius": "Reichweite", "Attenuation": "Abschwächung",
  "Volume": "Lautstärke", "Pitch": "Tonhöhe", "Spatial (3D)": "Räumlich (3D)", "Falloff distance": "Abfallentfernung", "Roll-off": "Abfall", "Doppler": "Doppler",
  "Play on start": "Beim Start abspielen", "Bus": "Bus", "Impact sound": "Aufprallgeräusch", "Impact threshold": "Aufprallschwelle",
  "Max speed": "Höchstgeschwindigkeit", "Acceleration": "Beschleunigung", "Turn rate": "Drehrate", "Boost": "Boost", "Boost speed": "Boost-Geschwindigkeit",
  "Jump speed (0 = none)": "Sprunggeschwindigkeit (0 = keiner)", "Hover height": "Schwebehöhe", "Field of view": "Sichtfeld", "Field of View": "Sichtfeld",
  "Eye height": "Augenhöhe", "Crouch speed": "Ducken-Geschwindigkeit", "Look sensitivity": "Blickempfindlichkeit", "Head bob": "Kopfwippen",
  "Fire rate": "Feuerrate", "Damage": "Schaden", "Range": "Reichweite", "Magazine": "Magazin", "Reserve": "Reserve", "Reload time": "Nachladezeit", "Recoil": "Rückstoß",
  "Hip spread": "Streuung aus der Hüfte", "Aimed spread": "Streuung beim Zielen", "Aim field of view": "Sichtfeld beim Zielen", "Pellets per shot": "Schrot pro Schuss",
  "Headshot multiplier": "Kopftreffer-Faktor", "Points for a kill": "Punkte pro Abschuss", "Armor": "Panzerung", "Respawn after (0 = never)": "Wiedereinstieg nach (0 = nie)",
  "Respawn delay": "Wiedereinstiegs-Verzögerung", "Respawn point": "Wiedereinstiegspunkt", "Regenerate after (0 = never)": "Regeneriert nach (0 = nie)",
  "Explosion damage": "Explosionsschaden", "Explosion radius (0 = none)": "Explosionsradius (0 = keiner)", "Impulse on bodies": "Impuls auf Körper",
  "Points": "Punkte", "Heals": "Heilt", "Ammo": "Munition", "Only once": "Nur einmal", "Message": "Nachricht",
  "Strength (launch m/s, damage)": "Stärke (Start m/s, Schaden)", "Teleport target": "Teleport-Ziel", "Rotation rate": "Drehrate", "Phase": "Phase",
  "Start delay": "Startverzögerung", "Win condition": "Siegbedingung", "Target score": "Zielpunktzahl", "Time limit (0 = none)": "Zeitlimit (0 = keins)",
  "Kill Z (respawn below)": "Kill-Z (darunter Wiedereinstieg)", "Gravity": "Schwerkraft", "Time of day": "Tageszeit", "Day length (0 = frozen)": "Tageslänge (0 = angehalten)",
  "Sun azimuth": "Sonnenrichtung", "Fog density": "Nebeldichte", "Exposure": "Belichtung", "Ambient occlusion radius (0 = off)": "Umgebungsverdeckung (0 = aus)",
  "Shadow distance (smaller: sharper)": "Schattenreichweite (kleiner: schärfer)", "Clouds": "Wolken", "Ground color": "Bodenfarbe", "Endless ground": "Endloser Boden",
  "Ground friction": "Bodenreibung", "Ground bounciness": "Bodenelastizität", "Contact stiffness": "Kontaktsteifigkeit", "Contact damping ratio": "Kontaktdämpfung",
  "Contact push-out speed": "Kontakt-Ausstoßgeschwindigkeit", "Sub-steps": "Teilschritte", "Music": "Musik", "Music volume": "Musiklautstärke", "Ambience": "Atmosphäre",
  "Ambience volume": "Atmosphärenlautstärke", "Reverb": "Hall", "Master volume": "Gesamtlautstärke", "Lit windows at night": "Erleuchtete Fenster bei Nacht",
  "Blocks per side": "Blöcke pro Seite", "Block pitch": "Blockraster", "Street width": "Straßenbreite", "Tallest building": "Höchstes Gebäude", "Trees": "Bäume",
  "Traffic cars": "Verkehr (Autos)", "Seed": "Seed", "Units": "Einheiten", "Pitch by speed": "Tonhöhe nach Tempo", "Engine loop": "Motorschleife",
  "Brain: walking": "Gehirn: Laufen", "Brain: the one network": "Gehirn: das eine Netz",
  "Kern's walker for HD-1910 servos (passed)": "Kerns Läufer für HD-1910-Servos (bestanden)", "Pollen's alpha_walking (XL330 servos)": "Pollens alpha_walking (XL330-Servos)",
  "Kern's stand-up network for a guessed 380 g head (not the built duck)": "Kerns Aufsteher für einen geratenen Kopf von 380 g (nicht die gebaute Ente)",
  "Kern's stand-up network for HD-1910 servos, the model's head (passed)": "Kerns Aufsteher für HD-1910-Servos, Kopf des Modells (bestanden)",
  "Pollen's alpha_stand (XL330 servos)": "Pollens alpha_stand (XL330-Servos)", "Kern's velstand for HD-1910 servos (passed)": "Kerns velstand für HD-1910-Servos (bestanden)",
  "Pollen's velstand (XL330 servos)": "Pollens velstand (XL330-Servos)",
  "Weight and centre of mass": "Gewicht und Schwerpunkt", "The head's centre of mass (neck, head, beak)": "Schwerpunkt des Kopfs (Hals, Kopf, Schnabel)",
  "The whole duck, standing": "Die ganze Ente im Stand", "Its robot's, as on the real duck": "Das seines Roboters, wie auf der echten Ente",
  "Brain: getting up": "Gehirn: Aufstehen", "Up": "Nach oben", "Centre of mass": "Schwerpunkt", "Train a fresh network for this duck on mag": "Ein frisches Netz für diese Ente auf mag trainieren",
  "The profile's": "Wie im Profil",
  "The head's centre of mass lies within 60 mm of the model's.": "Der Schwerpunkt des Kopfs liegt höchstens 60 mm neben dem des Modells.",
  "This mag cannot train for where the head's weight sits yet: it follows a release within minutes, try again shortly.": "Dieses mag kennt den Schwerpunkt des Kopfs noch nicht: Es zieht ein Release in wenigen Minuten nach, versuch es gleich noch mal.", "a Micro Duck's head does not weigh that: measure again": "So viel wiegt der Kopf einer Micro Duck nicht: noch einmal messen",
  "Initial state": "Anfangszustand", "Walking network": "Laufnetz", "Actions to servo goals": "Aktionen zu Servo-Zielen",
  "Kern extras (ball play, sock fetching, beak in the pick)": "Kern-Extras (Ballspiel, Socke holen, Schnabel beim Greifen)",

  // details: choices
  "Box": "Box", "Sphere": "Kugel", "Cylinder": "Zylinder", "Cone": "Kegel", "Capsule": "Kapsel", "Plane": "Ebene", "Torus": "Torus", "Ramp": "Rampe",
  "Static": "Statisch", "Kinematic": "Kinematisch", "Dynamic (simulate physics)": "Dynamisch (Physik simulieren)", "Fit to mesh": "An Mesh anpassen", "Convex hull": "Konvexe Hülle",
  "Hinge (revolute)": "Scharnier (Drehgelenk)", "Slider (prismatic)": "Schiene (Schubgelenk)", "Ball (spherical)": "Kugelgelenk", "Fixed (weld)": "Fest (verschweißt)",
  "Distance / rope": "Abstand / Seil", "Wheel (suspension)": "Rad (Federung)", "Parallel": "Parallel", "No collision (filter)": "Keine Kollision (Filter)",
  "Hover car": "Hovercar", "Rolling ball": "Rollende Kugel", "Character": "Figur", "Flyer": "Flieger", "Vehicle": "Fahrzeug", "Soldier (first person shooter)": "Soldat (Ego-Shooter)",
  "Walker (robot on its trained network)": "Läufer (Roboter auf seinem trainierten Netz)", "Rifle": "Gewehr", "Pistol": "Pistole", "Shotgun": "Schrotflinte", "Sniper rifle": "Scharfschützengewehr",
  "Chase": "Verfolger", "First person": "Ego-Perspektive", "Top down": "Von oben", "Goal (win)": "Ziel (Sieg)", "Hazard (lose)": "Gefahr (Niederlage)",
  "Checkpoint (respawn here)": "Checkpoint (hier wieder einsteigen)", "Jump pad (launch)": "Sprungfeld (Start)", "Teleport": "Teleport", "Damage zone": "Schadenszone",
  "Logic event only": "Nur Logik-Ereignis", "Sine": "Sinus", "Ping-pong": "Hin und her", "Loop": "Schleife", "None (sandbox)": "Keine (Sandkasten)",
  "Collect all pickups": "Alle Pickups sammeln", "Reach a goal trigger": "Ein Ziel erreichen", "Survive the time limit": "Das Zeitlimit überleben", "Reach a target score": "Eine Punktzahl erreichen",
  "None": "Keine", "Linear": "Linear", "Inverse (natural)": "Invers (natürlich)", "Exponential": "Exponentiell", "Automatic": "Automatisch", "Nothing at all": "Gar nichts",
  "As trained (scale 1, no filter)": "Wie trainiert (Faktor 1, kein Filter)", "As the robot's daemon (scale 0.9, low-pass 0.5 / 0.7)": "Wie der Daemon des Roboters (Faktor 0,9, Tiefpass 0,5 / 0,7)",
  "Effects": "Effekte", "Voice": "Stimme",

  // outliner types
  "Weather Meadow": "Wetterwiese",
  "In Play use R for rain, N for snow, P to pause precipitation and M to melt. Edit in Blueprint.": "Im Spiel regnet es mit R und schneit mit N. P stoppt den Niederschlag. M lässt Schnee schmelzen. Im Blueprint bearbeitbar.",
  "Procedural City": "Prozedurale Stadt", "Audio Source": "Audioquelle", "Constrained Mesh": "Verbundenes Mesh", "Physics Mesh": "Physik-Mesh", "Point Light": "Punktlicht",
  "Empty Actor": "Leerer Actor", "Actor": "Actor",

  // place actors: groups and descriptions
  "Shapes": "Formen", "Lights": "Lichter", "Players": "Spieler", "Physics Body": "Physikkörper", "Empty": "Leer",
  "Cube": "Würfel", "Physics Cube": "Physik-Würfel", "Physics Sphere": "Physik-Kugel", "Physics Barrel": "Physik-Fass", "Crate Stack": "Kistenstapel",
  "Hinged Door": "Scharniertür", "Moving Platform": "Bewegliche Plattform", "Spinner": "Drehbalken", "See-Saw": "Wippe", "Chain": "Kette", "Pendulum": "Pendel",
  "Jump Pad": "Sprungfeld", "Teleporter": "Teleporter", "Damage Zone": "Schadenszone", "Health Pack": "Medipack", "Ammo Box": "Munitionskiste",
  "Explosive Barrel": "Explosives Fass", "Target Dummy": "Zielpuppe", "Message Trigger": "Nachrichten-Trigger", "Goal": "Ziel", "Hazard": "Gefahr", "Checkpoint": "Checkpoint",
  "Hover Car": "Hovercar", "Rolling Ball": "Rollende Kugel", "Soldier": "Soldat", "Walker": "Läufer", "City Ambience": "Stadtatmosphäre", "Ambient Wind": "Wind",
  "Radio": "Radio", "Orb": "Orb", "Star": "Stern", "Ring": "Ring", "Wheel": "Rad", "Slider": "Schiene", "Hinge": "Scharnier", "Ball": "Kugel", "Cross": "Kreuz",
  "Dynamic Box3D box": "Dynamische Box3D-Box", "Dynamic ball": "Dynamische Kugel", "Dynamic cylinder (convex hull)": "Dynamischer Zylinder (konvexe Hülle)",
  "Pyramid of 10 crates": "Pyramide aus 10 Kisten", "Door on a sprung hinge with limits": "Tür an gefedertem Scharnier mit Anschlägen", "Kinematic platform on a mover": "Kinematische Plattform auf einem Beweger",
  "Rotating kinematic bar": "Rotierender kinematischer Balken", "Plank on a hinge": "Brett an einem Scharnier", "Ball on a distance joint": "Kugel an einem Abstandsgelenk",
  "Launches players up and forward": "Schleudert Spieler hoch und nach vorn", "Two linked pads: step on A, arrive at B": "Zwei verbundene Felder: auf A treten, bei B ankommen",
  "Hurts whoever walks in (25 per entry)": "Schadet jedem, der hineinläuft (25 pro Eintritt)", "Heals 50; stays while you are at full health; returns after 15 s": "Heilt 50; bleibt liegen, solange du volle Gesundheit hast; kommt nach 15 s zurück",
  "Blows up when shot: pushes and hurts what is near": "Explodiert bei Beschuss: stößt und verletzt, was in der Nähe ist", "Shootable target with health and a head; respawns": "Beschießbares Ziel mit Gesundheit und Kopf; kommt zurück",
  "Shows a text when touched": "Zeigt bei Berührung einen Text", "Trigger that wins the game": "Trigger, der das Spiel gewinnt", "Trigger that loses the game": "Trigger, der das Spiel verliert",
  "Glowing pickup worth 1 point": "Leuchtendes Pickup, 1 Punkt", "Spinning pickup worth 10 points": "Drehendes Pickup, 10 Punkte",
  "Coloured light with a radius": "Farbiges Licht mit Reichweite", "Looping city murmur with falloff": "Stadtrauschen in Schleife mit Abfall", "Looping wind, heard everywhere": "Wind in Schleife, überall hörbar",
  "Music box: plays the calm loop in 3D": "Spieluhr: spielt die ruhige Schleife in 3D", "Blocks, streets, trees and traffic": "Blöcke, Straßen, Bäume und Verkehr",
  "Fast Box3D hover car with boost": "Schnelles Box3D-Hovercar mit Boost", "Physics ball you roll and jump": "Physikkugel zum Rollen und Springen",
  "Third-person runner: walks, sprints, jumps, climbs steps": "Läufer aus der dritten Person: geht, sprintet, springt, steigt Stufen",
  "Flyer: Space / E up, Q / Ctrl down": "Flieger: Leertaste / E hoch, Q / Strg runter",
  "First-person shooter: rifle, health, respawn. Mouse, gamepad, touch; online ready": "Ego-Shooter: Gewehr, Gesundheit, Wiedereinstieg. Maus, Gamepad, Touch; online-fähig",
  "Floor, sun and sky - a clean start": "Boden, Sonne und Himmel – ein sauberer Anfang", "Procedural night city, Box3D hover car, 24 orbs to collect": "Prozedurale Nachtstadt, Box3D-Hovercar, 24 Orbs zum Sammeln",
  "Every Box3D joint: hinge, slider, wheel, rope bridge, motor, stacks": "Jedes Box3D-Gelenk: Scharnier, Schiene, Rad, Seilbrücke, Motor, Stapel",
  "Wedge to drive or roll up": "Keil zum Hochfahren oder -rollen", "Upright cone": "Aufrechter Kegel", "Upright cylinder": "Aufrechter Zylinder", "Capsule along Z": "Kapsel entlang Z",
  "Observer camera (Play: fly, watch, drag bodies)": "Beobachterkamera (Spielen: fliegen, zuschauen, Körper ziehen)",

  // game HUD and touch controls
  "collected": "gesammelt", "score": "Punkte", "time": "Zeit", "left": "übrig", "best": "Bestzeit", "Victory": "Gewonnen", "Game over": "Spiel vorbei",
  "Play again": "Nochmal spielen", "R to restart": "R startet neu", "Click to continue": "Klicken zum Fortfahren", "Musik": "Musik", "Effekte": "Effekte",
  "STEER / GAS": "LENKEN / GAS", "MOVE": "LAUFEN", "LOOK": "SCHAUEN", "FLY": "FLIEGEN", "JUMP": "SPRUNG", "BOOST": "BOOST", "DRIFT": "DRIFT", "LIFT": "LIFT",
  "VIEW": "SICHT", "HOP": "HÜPFEN", "USE": "NUTZEN", "UP": "HOCH", "DOWN": "RUNTER", "AIM": "ZIELEN", "RELOAD": "LADEN", "CROUCH": "DUCKEN",
  "QUACK": "QUAK", "PICK": "GREIFEN", "SIT": "SITZ", "KICK L": "KICK L", "KICK R": "KICK R", "ROLL": "ROLLEN", "BEAK": "SCHNABEL", "WHEEE": "HUIII",
  "Reloading": "Lädt nach", "R / X to reload": "R / X lädt nach", "No ammo": "Keine Munition", "Down": "Ausgeschaltet",
  "Survived!": "Überlebt!", "Time is up": "Die Zeit ist um", "Target score reached!": "Zielpunktzahl erreicht!", "All collected - reach the goal!": "Alles gesammelt – erreiche das Ziel!",
  "All collected!": "Alles gesammelt!", "Collect everything first": "Sammle zuerst alles ein", "Goal reached!": "Ziel erreicht!", "Hit a hazard": "In eine Gefahr geraten",
  "The teleporter has no target": "Der Teleporter hat kein Ziel", "Respawned": "Wieder eingestiegen", "You win!": "Gewonnen!",
  // messages of the example levels and the Message Trigger's first text (level data, shown in the HUD)
  "Swept away!": "Weggefegt!", "Lab complete!": "Labor geschafft!", "Hello from Kern Studio!": "Hallo aus Kern Studio!",

  // file menu and New Level: the templates ("Basic" is a level with floor, sun and sky)
  "Basic": "Basis",
  "First-person Soldier (desktop, gamepad, touch), targets, cover - multiplayer ready": "Ego-Soldat (Desktop, Gamepad, Touch), Ziele, Deckung – mehrspielerfähig",
  "The built walking robot (Pollen Robotics' design) on the networks it runs itself: roams on its own with ToF and camera": "Der gebaute Laufroboter (Entwurf von Pollen Robotics) auf den Netzen, die er selbst nutzt: streift selbstständig umher, mit ToF und Kamera",
  "The built Micro Duck (HD-1910 servos, 782 g)": "Die gebaute Micro Duck (HD-1910-Servos, 782 g)",
  "Micro Duck with Feetech HD-1910 servos": "Micro Duck mit Feetech-HD-1910-Servos", "Pollen's Micro Duck (XL330 servos)": "Pollens Micro Duck (XL330-Servos)",

  // dialogs
  "Controls": "Steuerung", "Reset": "Zurücksetzen", "Pan": "Schwenken",
  "Fly (Unreal fly mode); wheel while flying changes speed, Shift = faster, Z / C zoom": "Fliegen (wie in Unreal); Mausrad beim Fliegen ändert das Tempo, Umschalt = schneller, Z / C zoomt",
  "Puts every editor setting back to its default: preferences, snapping, sound, viewport layout, view types and modes, show flags (Constraints off) and the panel sizes. Your levels are not touched.":
    "Setzt jede Editor-Einstellung auf den Standard zurück: Einstellungen, Einrasten, Ton, Viewport-Aufteilung, Ansichtstypen und -modi, Anzeige-Optionen (Gelenke aus) und die Größen der Bereiche. Deine Levels bleiben unberührt.",
  "Players join with the same room name. Leave the relay empty for players in other tabs of this browser; for other machines run tools/net_relay.mjs and enter its address (ws://host:8790). Everyone needs this level.":
    "Mitspieler treten mit demselben Raumnamen bei. Lass das Relay leer für Mitspieler in anderen Tabs dieses Browsers; für andere Rechner starte tools/net_relay.mjs und trag seine Adresse ein (ws://host:8790). Alle brauchen dieses Level.",
  "Enter the room the host chose (and the relay address if the host uses one). You need the same level as the host.":
    "Gib den Raum ein, den der Host gewählt hat (und die Relay-Adresse, falls der Host eines nutzt). Du brauchst dasselbe Level wie der Host.",
  "The editor of the Kern engine: a C++ renderer (WebGL2 through WebAssembly) and Box3D rigid-body physics, with levels made of actors and components that play right in the viewport. Everything in the viewport is rendered and simulated by the same native code that runs exported games.":
    "Der Editor der Kern-Engine: ein C++-Renderer (WebGL2 über WebAssembly) und Box3D-Starrkörperphysik, mit Levels aus Actors und Komponenten, die direkt im Viewport spielen. Alles im Viewport wird vom selben nativen Code gerendert und simuliert, der auch exportierte Spiele ausführt.",

  // viewports: tooltips, menus, hints, the robot camera
  "Maximize this viewport": "Diesen Viewport maximieren", "Icons (lights, empties)": "Symbole (Lichter, leere Actors)", "Selection outline": "Auswahlumriss",
  "Collision shapes": "Kollisionsformen", "Contact points": "Kontaktpunkte", "Orthographic": "Orthografisch", "View mode": "Ansichtsmodus", "Is the Player": "Ist der Spieler",
  "Grabbing - release to throw": "Greifen – loslassen zum Werfen", "Click the viewport to control the game · Esc stops · F8 ejects": "Klick in den Viewport, um das Spiel zu steuern · Esc beendet · F8 steigt aus",
  "Ejected · free camera · F8 possess · Esc stop": "Ausgestiegen · freie Kamera · F8 übernimmt · Esc beendet", "Simulating · drag grabs bodies · K keeps poses · Esc stops": "Simuliert · Ziehen greift Körper · K übernimmt Posen · Esc beendet",
  // The robot camera's state ("Chill", "Wander"...) stays English: it is the name the logic node Robot State returns.
  "HEAD CAMERA": "KOPFKAMERA", "TOF 8×8": "TOF 8×8", "Fallen": "Gestürzt", "clear": "frei",

  // status line and messages
  "Stop playing to edit the level": "Beende das Spiel, um das Level zu bearbeiten", "Sound is off - click to turn it on": "Ton ist aus – klicken zum Einschalten",
  "WebGL2 is not available in this browser": "WebGL2 ist in diesem Browser nicht verfügbar", "The relay closed the connection": "Das Relay hat die Verbindung geschlossen",
  "the decoded audio was rejected": "das dekodierte Audio wurde abgelehnt", "the browser could not decode it": "der Browser konnte ihn nicht dekodieren",
  "a name cannot be empty": "ein Name darf nicht leer sein", "a level needs a name": "ein Level braucht einen Namen",
  "a level must be a JSON object": "ein Level muss ein JSON-Objekt sein", "not a Kern level (format must be \"kern-level\")": "kein Kern-Level (format muss \"kern-level\" sein)",
  "level was written by a newer Kern Studio": "das Level stammt aus einem neueren Kern Studio", "too many actors": "zu viele Actors",
  "Console: play | simulate | stop | spawn <item> | select <name> | tod <0..1> | gravity <x y z> | camspeed <1-8> | stat | clear":
    "Konsole: play | simulate | stop | spawn <Element> | select <Name> | tod <0..1> | gravity <x y z> | camspeed <1-8> | stat | clear",
  // undo history
  "Add actor": "Actor hinzufügen", "Move": "Verschieben", "Rotate": "Drehen", "Duplicate and move": "Duplizieren und verschieben", "Duplicate and rotate": "Duplizieren und drehen",
  "Duplicate and scale": "Duplizieren und skalieren", "Keep simulation changes": "Simulationsänderungen übernehmen", "Remove texture": "Textur entfernen",
  "Rename Sound": "Sound umbenennen", "Connect": "Verbinden",
  // level checks (status line)
  "duplicate or missing id": "doppelte oder fehlende ID", "parent does not exist": "das Elternteil existiert nicht", "transform is not finite": "die Transformation ist nicht endlich",
  "scale must not be zero": "die Skalierung darf nicht null sein", "a joint cannot connect an actor to itself": "ein Gelenk kann einen Actor nicht mit sich selbst verbinden",
  "joint target does not exist": "das Gelenkziel existiert nicht", "joint axis must not be zero": "die Gelenkachse darf nicht null sein",
  "a joint needs a body on its actor (it is ignored)": "ein Gelenk braucht einen Körper an seinem Actor (es wird ignoriert)",
  "joint target has neither a body nor collision (the joint is ignored)": "das Gelenkziel hat weder Körper noch Kollision (das Gelenk wird ignoriert)",
  "a weapon is only used by a Soldier player controller": "eine Waffe nutzt nur eine Spieler-Steuerung vom Typ Soldat", "the audio source has no sound": "die Audioquelle hat keinen Sound",
  "a controller needs a body on the same actor": "eine Steuerung braucht einen Körper am selben Actor", "a controller only drives dynamic bodies": "eine Steuerung bewegt nur dynamische Körper",
  "a city must be a top-level actor": "eine Stadt muss ein Actor der obersten Ebene sein",
  "pickups and triggers react to sensor colliders; none is marked as sensor": "Pickups und Trigger reagieren auf Sensor-Kollider; keiner ist als Sensor markiert",
  "more than one actor has a player controller; the first one is possessed": "mehr als ein Actor hat eine Spieler-Steuerung; der erste wird übernommen",
  "the win condition is \"reach goal\" but no trigger is a goal": "die Siegbedingung ist „Ziel erreichen“, aber kein Trigger ist ein Ziel",
  "impact sound": "Aufprallgeräusch", "collider impact sound": "Aufprallgeräusch des Kolliders", "joint break sound": "Bruchgeräusch des Gelenks", "engine sound": "Motorgeräusch",
  "jump sound": "Sprunggeräusch", "boost sound": "Boost-Geräusch", "fire sound": "Schussgeräusch", "reload sound": "Nachladegeräusch", "hit sound": "Treffergeräusch",
  "down sound": "Ausschaltgeräusch", "pickup sound": "Pickup-Geräusch", "trigger sound": "Trigger-Geräusch", "audio source sound": "Sound der Audioquelle", "world sound": "Welt-Sound",

  // details: fields, units and choices
  "Inner radius": "Innerer Radius", "Jump": "Sprung", "Fire": "Schuss", "Reload": "Nachladen", "Hit": "Treffer", "Multiple": "Mehrere",
  "rpm": "Schuss/min", "(rpm)": "(Schuss/min)", "limits in m, speed in m/s (wheel: °/s)": "Grenzen in m, Tempo in m/s (Rad: °/s)", "limits in °, speed in °/s": "Grenzen in °, Tempo in °/s",


  // place actors: names and descriptions
  "Micro Duck (Rollers)": "Micro Duck (Rollschuhe)", "60 rounds for soldiers; returns after 20 s": "60 Schuss für Soldaten; kommt nach 20 s zurück",
  "1 m box with collision": "1-m-Würfel mit Kollision", "1 m sphere": "1-m-Kugel", "10 x 10 m floor": "10 × 10 m Boden", "8 links on ball joints": "8 Glieder an Kugelgelenken",
  "3D sound emitter (machine hum)": "3D-Schallquelle (Maschinenbrummen)",
  "A crumpled sock at Micro Duck scale (soft lumps on springs): the duck picks it up with 2 or on its own": "Eine zerknüllte Socke im Maßstab der Micro Duck (weiche Klumpen an Federn): die Ente hebt sie mit 2 oder von selbst auf",

  // sounds: the built-in sounds and their categories (Sounds tab, sound fields)
  "Imported": "Importiert", "built-in": "eingebaut", "loop": "Schleife", "Playing preview": "Vorschau läuft",
  "Sound starts after the first click or key press (browser rule).": "Ton startet nach dem ersten Klick oder Tastendruck (Browser-Regel).",
  "Sound starts after the first click or key press (browser rule). This browser has no Web Audio: the editor works silently.": "Ton startet nach dem ersten Klick oder Tastendruck (Browser-Regel). Dieser Browser hat kein Web Audio: der Editor arbeitet stumm.",
  "Combat": "Kampf", "Robot": "Roboter", "UI": "Oberfläche",
  "Power-up": "Power-up", "Land": "Landung", "Goal fanfare": "Zielfanfare", "Laser": "Laser", "Gunshot": "Gewehrschuss", "SMG shot": "MP-Schuss", "Pistol shot": "Pistolenschuss",
  "Sniper shot": "Scharfschützenschuss", "Launcher shot": "Werferschuss", "Hit marker": "Trefferanzeige", "Impact": "Aufprall", "Light impact": "Leichter Aufprall",
  "Joint break": "Gelenkbruch", "Footstep": "Schritt", "Plastic tap": "Plastikklopfen", "Small footstep": "Kleiner Schritt", "Engine": "Motor", "Hover drive": "Schwebeantrieb",
  "Wind": "Wind", "City": "Stadt", "Electric hum": "Elektrisches Brummen", "Servo": "Servo", "Quack": "Quaken", "Robot beep": "Roboterpiepen", "Click": "Klick",
  "Confirm": "Bestätigen", "Error": "Fehler", "Drive (music)": "Fahrt (Musik)", "Calm (music)": "Ruhe (Musik)", "Micro Duck voice": "Stimme der Micro Duck",

  // the Lehrer's workspace (trainer.mjs, kern/src/studio/trainer.cpp)
  "Lehrer: teach the Micro Duck new motions - it learns them on this device": "Lehrer: bring der Micro Duck neue Bewegungen bei – sie lernt sie auf diesem Gerät",
  "Close the Lehrer (back to the level)": "Lehrer schließen (zurück zum Level)",
  "Lehrer · drag a part of the duck to pose it · it holds where you let go · Esc leaves": "Lehrer · zieh ein Körperteil der Ente in die Pose · es bleibt, wo du loslässt · Esc verlässt",
  "Lehrer · the duck tries the move on its network · Esc leaves": "Lehrer · die Ente probiert die Bewegung mit ihrem Netz · Esc verlässt",

  // the Roboter panel (robot.mjs, kern/tools/kern_robotd.cpp): the real duck
  "Roboter: the real Micro Duck - its servos, ids, zero calibration, and its pose in the Lehrer": "Roboter: die echte Micro Duck – ihre Servos, IDs, Nullpunkt-Kalibrierung und ihre Pose im Lehrer",
  "Roboter": "Roboter", "Close the Roboter panel": "Roboter-Panel schließen", "Connection": "Verbindung", "Duck": "Ente",
  "IMU board: its data is not used": "IMU-Platine: ihre Daten werden nicht benutzt",
  "Servos": "Servos", "Hold all": "Alle halten", "Release all": "Alle loslassen", "Hold": "Halten", "Release": "Loslassen",
  "Torque on: each goal first onto where the joint is (no jump), with the main program's P / D / limit": "Drehmoment an: jedes Ziel zuerst auf die aktuelle Stellung (kein Sprung), mit P / D / Limit des Hauptprogramms",
  "Every torque off at once, latched until someone holds again": "Alle Drehmomente sofort aus, gesperrt bis jemand wieder hält",
  "Moves stop where the joints are": "Bewegungen halten an, wo die Gelenke sind",
  "Goal 20 steps down": "Ziel 20 Schritte runter", "Goal 20 steps up": "Ziel 20 Schritte hoch",
  "Id": "ID", "Joint": "Gelenk", "Angle": "Winkel", "Raw": "Roh",
  "New servos (ids)": "Neue Servos (IDs)", "Find servos (0-253)": "Servos suchen (0–253)", "Set id": "ID setzen", "Searching ...": "Suche ...",
  "One new servo on the bus at a time: a servo comes with id 1. Find it, give it the id of its place, stick the number on it.": "Immer nur ein neuer Servo am Bus: ab Werk hat er ID 1. Suchen, ihm die ID seines Platzes geben, Nummer draufkleben.",
  "IMU board": "IMU-Platine", "new servo": "neuer Servo", "All 15 servos answer.": "Alle 15 Servos antworten.",
  "Poses": "Posen", "Time": "Zeit", "Zero": "Null", "Stand": "Stehen", "Sit": "Sitzen", "Fold": "Falten",
  "Zero calibration": "Nullpunkt-Kalibrierung", "Calibrate selected": "Ausgewählte kalibrieren", "Undo last": "Letzte rückgängig",
  "Hold the duck in its zero pose (the official keyframe \"Zero\"), select the servos in the table, then calibrate: each one's present reading becomes 2048. Undo writes the old offsets back.": "Ente in ihre Nullpose halten (offizieller Keyframe „Null“), Servos in der Tabelle auswählen, dann kalibrieren: der aktuelle Messwert jedes Servos wird 2048. Rückgängig schreibt die alten Offsets zurück.",
  "Puppet follows the duck": "Puppe folgt der Ente", "Duck takes the puppet's pose": "Ente übernimmt die Pose der Puppe",
  "With the Lehrer open (posing): the puppet follows the real duck - release the duck, pose it by hand, press + Keyframe. Or the real duck takes the puppet's pose.": "Mit offenem Lehrer (Posieren): die Puppe folgt der echten Ente – Ente loslassen, von Hand posieren, + Keyframe drücken. Oder die echte Ente übernimmt die Pose der Puppe.",
  "Calibration file": "Kalibrierdatei", "Read": "Lesen", "Calibration saved": "Kalibrierung gespeichert",
  "Calibrated. Now press Hold the standing pose: does it stand straight there by itself?": "Kalibriert. Drück jetzt „Stehposition halten“: Steht sie dort allein gerade?",
  "Calibrate leads you through joint by joint, with a picture for each.": "„Kalibrieren“ führt dich Gelenk für Gelenk durch, mit einem Bild zu jedem.",
  "Calibrate does this too, at its end.": "Auch das macht „Kalibrieren“, ganz am Ende.",
  "Look from below. Turn the leg until the orange servo points straight ahead, parallel to the middle of the body.": "Schau von unten. Dreh das Bein, bis der orange Servo gerade nach vorn zeigt, parallel zur Körpermitte.",
  "Look from the front. The orange arm is level: parallel to the lower edge of the body.": "Schau von vorn. Der orange Arm liegt waagerecht: parallel zur Unterkante des Körpers.",
  "Look from the side. The upper edge of the thigh is parallel to the lower edge of the body.": "Schau von der Seite. Die Oberkante des Oberschenkels ist parallel zur Unterkante des Körpers.",
  "Look from the side. The lower leg points straight down, at a right angle to the lower edge of the body.": "Schau von der Seite. Der Unterschenkel zeigt gerade nach unten, im rechten Winkel zur Unterkante des Körpers.",
  "Look from the side. The sole is parallel to the lower edge of the body.": "Schau von der Seite. Die Sohle ist parallel zur Unterkante des Körpers.",
  "Hold the duck by its body now. Look from the side. The neck stands straight up, at a right angle to the lower edge of the body.": "Halte die Ente jetzt am Körper. Schau von der Seite. Der Hals steht gerade nach oben, im rechten Winkel zur Unterkante des Körpers.",
  "Look from the side. The lower edge of the head is parallel to the lower edge of the body.": "Schau von der Seite. Die Unterkante des Kopfs ist parallel zur Unterkante des Körpers.",
  "Look from above. The beak points straight ahead. Turn the head the short way, so that its cable is not twisted.": "Schau von oben. Der Schnabel zeigt gerade nach vorn. Dreh den Kopf auf dem kurzen Weg, damit das Kabel nicht verdreht ist.",
  "Look from the front. The head is level: its lower edge is parallel to the body.": "Schau von vorn. Der Kopf ist waagerecht: Seine Unterkante ist parallel zum Körper.",
  "Close the beak until it lies against the head.": "Schließ den Schnabel, bis er am Kopf anliegt.",
  "hip, turn": "Hüfte drehen",
  "hip, sideways": "Hüfte seitlich",
  "thigh": "Oberschenkel",
  "knee": "Knie",
  "foot": "Fuß",
  "Neck": "Hals",
  "Head, nod": "Kopf nicken",
  "Head, turn": "Kopf drehen",
  "Head, tilt": "Kopf neigen",
  "Beak": "Schnabel",
  "Tilt the duck forward as in the picture, hold it still for a moment and press OK.": "Kipp die Ente nach vorn wie im Bild, halte sie kurz still und drück OK.",
  "Tilt it back, hold it still and press OK.": "Kipp sie nach hinten, halte sie still und drück OK.",
  "Tilt it to its left, hold it still and press OK.": "Kipp sie auf ihre linke Seite, halte sie still und drück OK.",
  "Tilt it to its right, hold it still and press OK.": "Kipp sie auf ihre rechte Seite, halte sie still und drück OK.",
  "Press the button, then hold the duck by its head in the air. After ten seconds every joint freezes where it hangs. Then you set one joint after the other.": "Drück den Knopf und halte die Ente dann am Kopf in die Luft. Nach zehn Sekunden friert jedes Gelenk so ein, wie es hängt. Danach stellst du ein Gelenk nach dem anderen ein.",
  "Hold the duck by its head in the air and let its legs hang.": "Halte die Ente am Kopf in die Luft und lass die Beine hängen.",
  "Hold it like this ...": "Halte es so …",
  "It is stiff now. Does it stand as in the picture? Correct it with − and +, or set it again.": "Jetzt ist es fest. Steht es wie im Bild? Mit − und + kannst du es fein nachstellen, oder du stellst es noch mal ein.",
  "Put the duck on the table and hold it lightly by its head. Do both soles lie flat? If not, tap the joint below and set it again.": "Stell die Ente auf den Tisch und halte sie leicht am Kopf. Liegen beide Sohlen flach auf? Wenn nicht, tipp unten auf das Gelenk und stell es noch mal ein.",
  "Hold it still ...": "Halte sie still …",
  "One thing is unusual:": "Eine Sache ist ungewöhnlich:",
  "Install the update above first: this duck's software does not know the guided calibration yet.": "Installiere zuerst oben das Update: Die Software dieser Ente kennt die geführte Kalibrierung noch nicht.",
  "All other joints are stiff: you can also lay the duck down to have both hands free.": "Alle anderen Gelenke sind steif: Du kannst die Ente auch hinlegen, dann hast du beide Hände frei.",
  "Make it fast": "Festmachen",
  "Fits, next": "Passt, weiter", "Fits": "Passt", "Set one joint again": "Ein Gelenk nachstellen",
  "Only this joint is set again; the other 14 and the IMU stay": "Nur dieses Gelenk wird neu eingestellt; die anderen 14 und die IMU bleiben",
  "Hold the duck by its head and tap the joint that does not fit.": "Halte die Ente am Kopf und tipp auf das Gelenk, das nicht stimmt.",
  "It is set. Does another joint not fit? Then tap it too. If all of them fit, save.": "Eingestellt. Stimmt noch eines nicht? Dann tipp es auch an. Wenn alle stimmen, speichern.",
  "Saved. Press Hold the zero pose to look at it once more.": "Gespeichert. Drück „Nullstellung halten“ und schau es dir noch mal an.",
  "tap the joint that does not fit": "Tipp auf das Gelenk, das nicht stimmt",
  "press Hold the zero pose first: there it shows which joint does not fit": "Drück zuerst „Nullstellung halten“: Dort siehst du, welches Gelenk nicht stimmt",
  "not every joint is calibrated: calibrate the whole duck": "Es sind nicht alle Gelenke kalibriert: Kalibriere die ganze Ente",
  "Right so, save": "Stimmt so, speichern",
  "Start again": "Neu starten",
  "One joint after the other, each with its picture": "Ein Gelenk nach dem anderen, jedes mit seinem Bild",
  "Calibrate again": "Noch einmal kalibrieren",
  "Start the calibration": "Kalibrierung starten",
  "Without a key, from anywhere, on your devices with Tailscale:": "Ohne Schlüssel, von überall, auf deinen Geräten mit Tailscale:",
  "Open without a key": "Ohne Schlüssel öffnen",
  "too much current": "zu viel Strom", "overloaded": "überlastet", "too hot": "zu heiß", "encoder": "Encoder",
  "Set it again": "Noch mal einstellen",
  "Back to the table": "Zurück zum Tisch",
  "Read aloud": "Vorlesen",
  "A little back": "Ein wenig zurück",
  "A little on": "Ein wenig weiter",
  "it still moves: hold the duck still, then once more": "Es bewegt sich noch: Halte die Ente still und drück dann noch mal",
  "the servo does not hold it there: set it again": "Der Servo hält es dort nicht: Stell es noch mal ein",
  "it does not say that its torque is on": "Er bestätigt nicht, dass er hält",
  "the servo did not take hold: once more": "Der Servo ist nicht fest geworden: Versuch es noch mal",
  "further only by hand: set the joint again": "Weiter geht es nur von Hand: Stell das Gelenk noch mal ein",
  "nothing was pressed for 15 minutes": "15 Minuten lang wurde nichts gedrückt",
  "that joint is not confirmed yet": "Dieses Gelenk ist noch nicht eingestellt",
  "the calibration is not running": "Die Kalibrierung läuft nicht",
  "Hold the zero pose": "Nullstellung halten", "Hold the standing pose": "Stehposition halten",
  "Slowly into the zero pose and stiff there, without walking: look whether every joint is right": "Langsam in die Nullstellung und dort steif, ohne zu laufen: So siehst du, ob jedes Gelenk stimmt",
  "Slowly into the standing pose and stiff there, without walking": "Langsam in die Stehposition und dort steif, ohne zu laufen",
  "Goes slowly into the zero pose. Hold it lightly by its head.": "Fährt langsam in die Nullstellung. Halte sie leicht am Kopf.",
  "Goes slowly into the standing pose.": "Fährt langsam in die Stehposition.",
  "Does not get into the pose:": "Kommt nicht in die Stellung:", "Is something in its way?": "Ist etwas im Weg?",
  "Stiff in the zero pose, it does not walk. Hold it lightly by its head and compare it with the pictures under Calibrate.": "Steif in der Nullstellung, sie läuft nicht. Halte sie leicht am Kopf und vergleiche sie mit den Bildern unter „Kalibrieren“.",
  "Stiff in the standing pose, it does not walk. Does it stand straight on both soles? Then weigh it before the first Start: First start, Weighed.": "Steif in der Stehposition, sie läuft nicht. Steht sie gerade auf beiden Sohlen? Dann wieg sie vor dem ersten Start: Erster Start, Gewogen.",
  "Stiff in the standing pose, it does not walk. Does it stand straight on both soles? Then press Start.": "Steif in der Stehposition, sie läuft nicht. Steht sie gerade auf beiden Sohlen? Dann drück Start.",
  "Released for safety:": "Zur Sicherheit losgelassen:", "No reading from:": "Kein Messwert von:", "all servos": "allen Servos",
  "Whether it stands right is not known: press Release all and check the cable.": "Ob sie richtig steht, ist unbekannt: Drück „Alle loslassen“ und prüf das Kabel.",
  "the device that guides it is gone": "Das steuernde Gerät ist nicht mehr verbunden",
  "It is being written: leave the duck as it is.": "Wird gespeichert: Lass die Ente, wie sie ist.",
  "Lies: its controller is about to take it.": "Liegt: Gleich übernimmt ihr Regler.",
  "Not confirmed the release:": "Loslassen nicht bestätigt:", "Take the battery out if it still holds.": "Nimm den Akku heraus, falls es noch hält.",
  "too much at once: wait until the duck has answered": "Zu viel auf einmal: Warte, bis die Ente geantwortet hat",
  "Not calibrated, nothing was changed.": "Nicht kalibriert, es wurde nichts geändert.",
  "Bring back the calibration before": "Vorherige Kalibrierung zurückholen", "The calibration before is back": "Die vorherige Kalibrierung ist zurück", "Corrected": "Korrigiert",
  "released": "Alles wurde losgelassen",
  "Calibrate": "Kalibrieren",
  "no page is connected any more": "Keine Seite war mehr verbunden", "the duck does not lie still": "Die Ente liegt nicht still",
  "the battery is too low: charge it": "Der Akku ist zu leer: Lade ihn",
  "the battery is empty: charge it first": "Der Akku ist leer: Lade ihn zuerst", "the bus stopped answering": "Die Servos antworten nicht mehr",
  "the duck is being calibrated: finish it, or stop it": "Die Ente wird gerade kalibriert: Mach das fertig oder stoppe es",
  "motion_enabled and imu_mount_verified are": "motion_enabled und imu_mount_verified sind", "motion_enabled is": "motion_enabled ist", "imu_mount_verified is": "imu_mount_verified ist",
  "Calibration file not read": "Kalibrierdatei nicht gelesen", "The duck could not read this file": "Die Ente konnte diese Datei nicht lesen",
  "Until it is repaired here and saved, the duck moves nothing by it and writes nothing over it.": "Bis sie hier repariert und gespeichert ist, bewegt die Ente nichts danach und überschreibt sie nicht.",
  "/etc/robot/feetech-ft5/hd1910-calibration.toml - the file the duck's runtime reads.": "/etc/robot/feetech-ft5/hd1910-calibration.toml – die Datei, die die Laufzeit der Ente liest.",
  "Enter the duck's address (its name or IP, port 8080).": "Adresse der Ente eingeben (Name oder IP, Port 8080).",
  "Not connected to the duck": "Nicht mit der Ente verbunden", "The duck refused": "Die Ente hat abgelehnt",
  "Select the servos to calibrate in the table": "Die zu kalibrierenden Servos in der Tabelle auswählen",
  "Open the Lehrer and its posing stage first": "Erst den Lehrer und seine Posier-Bühne öffnen", "Open the Lehrer first": "Erst den Lehrer öffnen",
  "everything was released: hold again (torque on) first": "alles wurde losgelassen: erst wieder halten (Drehmoment an)",
  "Walk (Kern's network)": "Laufen (Kern-Netz)",
  "Gait": "Gangart", "Pause when lifted": "Pause beim Hochheben", "auto (on; with alpha only while it stands)": "automatisch (an; bei alpha nur im Stand)",
  "Pause when lifted (pick-up detector)": "Pause beim Hochheben (Erkennung „in der Hand“)",
  "One network: walks, stands, gets up (velstand)": "Ein Netz: läuft, steht, steht auf (velstand)",
  "Two networks: one walks, one gets up (alpha)": "Zwei Netze: eines läuft, eines steht auf (alpha)",
  "Gamepad on the duck": "Gamepad an der Ente",
  "A Bluetooth pad paired with the duck drives it without a phone (A sit/stand, B pick up, LB / RB kicks, Y roulade, X beak, LT chirp, RT wheee, Back jump).": "Ein mit der Ente gekoppeltes Bluetooth-Pad steuert sie ohne Handy (A sitzen/stehen, B aufheben, LB / RB Kicks, Y Rolle, X Schnabel, LT Piepsen, RT Wheee, Back Sprung).",
  "Search pads (8 s)": "Pads suchen (8 s)",
  "Pad state": "Pad-Zustand",
  "Pair": "Koppeln",
  "No pad on the duck": "Kein Pad an der Ente",
  "Paired: the pad drives the duck when it is on its controller": "Gekoppelt: das Pad steuert die Ente, sobald sie am Regler läuft",
  "As walking network": "Als Laufnetz",
  "As the walking network of the duck's gait (alpha_walking.onnx or velstand.onnx)": "Als Laufnetz der Gangart der Ente (alpha_walking.onnx oder velstand.onnx)",
  "replace the duck's walking network with it?": "das Laufnetz der Ente damit ersetzen?",
  "the duck walks on it": "die Ente läuft darauf",
  "replace the network that gets the duck up with it?": "das Aufsteh-Netz der Ente damit ersetzen?",
  "the duck gets up with it": "die Ente steht damit auf",
  "Network from a file": "Netz aus Datei",
  "A network Kern's Lehrer trained for this duck (.onnx): it takes the place it was trained for": "Ein Netz, das Kerns Lehrer für diese Ente trainiert hat (.onnx): Es kommt an die Stelle, für die es trainiert ist",
  "not a network that walks the duck or gets it up": "kein Netz, mit dem die Ente läuft oder aufsteht",
  "System": "System",
  "Refresh": "Aktualisieren",
  "Wi-Fi": "WLAN",
  "Search networks": "Netze suchen",
  "Hotspot on": "Hotspot an",
  "Hotspot off": "Hotspot aus",
  "network": "Netz",
  "password": "Passwort",
  "SSH keys": "SSH-Schlüssel",
  "Paste a public key (one line: type, key, comment); then this computer logs in without a password.": "Öffentlichen Schlüssel einfügen (eine Zeile: Typ, Schlüssel, Kommentar); dann meldet sich dieser Rechner ohne Passwort an.",
  "Add key": "Schlüssel hinzufügen",
  "Install the update": "Update installieren",
  "Installed": "Installiert", "New version": "Neu", "unknown version": "unbekannte Version",
  "The update is installed:": "Das Update ist installiert:",
  "The update did not go through.": "Das Update hat nicht geklappt.",
  "An update is being installed. Leave the duck switched on: it takes a few minutes, then it connects again by itself.": "Ein Update wird installiert. Lass die Ente eingeschaltet: Das dauert ein paar Minuten, dann verbindet sie sich von selbst wieder.",
  "an update is being installed": "Ein Update wird gerade installiert",
  "the duck is on its controller: stop it first": "Die Ente steht auf ihrem Regler: Drück zuerst Stopp",
  "the duck is stiff: lay it down and press Release all, then update": "Die Ente ist steif: Leg sie hin, drück „Alle loslassen“ und installiere dann das Update",
  "it did not get up: it holds still where it is - put it on its feet and press Start": "Sie kam nicht hoch und hält jetzt still: Stell sie auf die Füße und drück Start",
  "the duck's daemon ends": "Die Software der Ente wird beendet",
  "the calibration is running": "Die Kalibrierung läuft noch",
  "kernengine.de is not reachable from the duck": "Die Ente erreicht kernengine.de nicht (hat sie Internet?)",
  "The duck's software does not know this yet: install the update on the card above.": "Das kann die Software der Ente noch nicht: Installiere oben auf der Karte das Update.",
  "not every servo has its middle back from before the calibration": "Nicht jeder Servo hat seine Mitte von vor dem Kalibrieren zurück. Schalte die Ente aus und wieder ein, dann versucht sie es noch einmal",
  "Live (2 pictures a second)": "Live (2 Bilder pro Sekunde)",
  "Picture": "Bild",
  "Speaker and microphone": "Lautsprecher und Mikrofon",
  "text": "Text",
  "Say": "Sprechen",
  "Microphone level": "Mikrofonpegel",
  "Devices": "Geräte",
  "AI": "KI",
  "Endpoint": "Endpunkt",
  "Model": "Modell",
  "Speak the answers": "Antworten sprechen",
  "Show the camera's picture": "Kamerabild mitschicken",
  "say something to the duck": "sag der Ente etwas",
  "Send": "Senden",
  "Power": "Strom",
  "On its controller the duck sits down first; then the servos let go and the board shuts down or reboots.": "Am Regler setzt sich die Ente erst hin; dann lassen die Servos los und die Platine fährt herunter oder startet neu.",
  "Shut down": "Herunterfahren",
  "Reboot the board": "Platine neu starten",
  "Connected": "Verbunden",
  "up to date": "aktuell",
  "Microphone": "Mikrofon",
  "Shut the duck down?": "Ente herunterfahren?",
  "Reboot the duck's board?": "Platine der Ente neu starten?",
  "Board": "Platine",
  "Running": "Läuft",
  "load": "Last",
  "Memory": "Speicher",
  "disk free": "frei",
  "Battery": "Akku",
  "Build": "Build",
  "Hotspot": "Hotspot",
  "No network": "Kein Netz",
  "Choose": "Wählen",
  "User": "Benutzer",
  "Remove the key": "Schlüssel entfernen",
  "You": "Du",
  "set": "gesetzt",
  "1 Servo zeros": "1 Servo-Nullpunkte",
  "2 IMU mounting": "2 IMU-Einbaulage",
  "3 Motion allowed": "3 Bewegung freigegeben", "the duck may move": "die Ente darf sich bewegen",
  "Drag: the duck walks and turns. Let go: it stands.": "Ziehen: Die Ente läuft und dreht. Loslassen: Sie steht.",
  "Drag the stick: the duck walks and turns. Let go: it stands.": "Den Stick ziehen: Die Ente läuft und dreht. Loslassen: Sie steht.",
  "Another device has the duck's controls.": "Ein anderes Gerät steuert die Ente.", "Take over": "Übernehmen",
  "This device gets the duck's controls; the other one watches from then on": "Dieses Gerät bekommt die Steuerung der Ente; das andere sieht von da an zu",
  "This device has the duck's controls now.": "Dieses Gerät steuert die Ente jetzt.",
  "Another device has the duck's controls. Take over on the card above, or stop the duck there.": "Ein anderes Gerät steuert die Ente. Oben auf der Karte übernehmen – oder die Ente dort stoppen.",
  "Allow motion": "Bewegung freigeben", "Open the file": "Datei öffnen",
  "Zeros and IMU are done: one press allows the duck to move on its controller (motion_enabled in its calibration file).": "Nullpunkte und IMU sind fertig: Ein Druck erlaubt der Ente, sich auf ihrem Regler zu bewegen (motion_enabled in ihrer Kalibrierdatei).",
  "The duck may move now: Start is on the card above.": "Die Ente darf sich jetzt bewegen: Start steht oben auf der Karte.",
  "4 Gamepad": "4 Gamepad",
  "5 Emergency stop tried": "5 Not-Aus ausprobiert",
  "7 Stood": "7 Gestanden",
  "7 Walked a few steps": "7 Ein paar Schritte gelaufen",
  "6 Weighed": "6 Gewogen",
  "First start": "Erster Start",
  "From the bare board to a walking duck, one step after the other. A step that is done gets its tick by itself.": "Vom nackten Board zur laufenden Ente, ein Schritt nach dem anderen. Was erledigt ist, bekommt seinen Haken von selbst.",
  "Install Kern on the duck": "Kern auf der Ente installieren",
  "Once, on the duck's board (Radxa), as root. It installs the duck's program, starts it, and prints the link to open on this device.": "Einmal, auf dem Board der Ente (Radxa), als root. Das installiert das Programm der Ente, startet es und gibt am Ende den Link aus, den man auf diesem Gerät öffnet.",
  "Copied": "Kopiert",
  "Connect to the duck": "Mit der Ente verbinden",
  "optional": "optional",
  "Measure one servo (bench)": "Einen Servo vermessen (Prüfstand)",
  "Shows whether Kern's HD-1910 model is your servo: one spare servo with a pendulum arm, driven by kern_robotd --messfahrt (docs/roboter.md).": "Zeigt, ob Kerns HD-1910-Modell dein Servo ist: ein einzelner Servo mit Pendelarm, gefahren von kern_robotd --messfahrt (docs/roboter.md).",
  "Could not copy: mark the link and copy it by hand.": "Kopieren ging nicht: den Link markieren und von Hand kopieren.",
  "Could not copy: mark the text and copy it by hand.": "Kopieren ging nicht: den Text markieren und von Hand kopieren.",
  "Open Servos": "Servos öffnen", "Open Zero calibration": "Nullpunkt-Kalibrierung öffnen",
  "Optional: pair a Bluetooth gamepad with the duck. It also walks from this panel.": "Optional: ein Bluetooth-Gamepad mit der Ente koppeln. Sie läuft auch von diesem Panel aus.",
  "Hold all servos, then press Release all once: everything must go limp at once. This is your emergency stop.": "Alle Servos halten, dann einmal „Alle loslassen“ drücken: Alles muss sofort schlaff werden. Das ist dein Not-Aus.",
  "Hold the duck up or put it on a stand, press Walk without a command: it rises and stands for 3 seconds.": "Die Ente hochhalten oder aufbocken, Laufen ohne Befehl drücken: Sie richtet sich auf und steht 3 Sekunden.",
  "On the floor with room around it: push Forward all the way and let it walk 5 seconds. Stop is next to it.": "Auf dem Boden mit Platz ringsum: Vorwärts ganz aufziehen und 5 Sekunden laufen lassen. Stopp ist daneben.",
  "Put the whole duck with its battery on a kitchen scale and enter what it shows, in grams.": "Die ganze Ente mit Akku auf eine Küchenwaage stellen und eintragen, was sie zeigt, in Gramm.",
  "Stiff in the standing pose, it does not walk.": "Steif in der Stehposition, sie läuft nicht.",
  "Its weight sits too far back:": "Ihr Gewicht sitzt zu weit hinten:", "Its weight sits too far forward:": "Ihr Gewicht sitzt zu weit vorn:",
  "what to do is under First start, Weighed.": "Was zu tun ist, steht unter Erster Start, Gewogen.",
  "the head": "Kopf", "Of it the head": "Davon der Kopf",
  "The head is a part of the weight: enter the weight too.": "Der Kopf ist ein Teil des Gewichts: Trag auch das Gewicht ein.", "The head weighs less than the whole robot.": "Der Kopf wiegt weniger als der ganze Roboter.",
  "This mag cannot train for the head's weight yet: it follows a release within minutes, try again shortly.": "Dieses mag kennt das Kopfgewicht noch nicht: Es zieht ein Release in wenigen Minuten nach, versuch es gleich noch mal.",
  "Where the weight sits": "Wo das Gewicht sitzt",
  "Press Hold the standing pose. The duck stays stiff from now on.": "„Stehposition halten“ drücken. Die Ente bleibt ab jetzt steif.",
  "Put a book as high as the scale next to it. Lay a pencil across the scale and one across the book, and set the scale to 0.": "Ein Buch, so hoch wie die Waage, daneben legen. Einen Stift quer auf die Waage und einen quer auf das Buch legen, dann die Waage auf 0 stellen.",
  "Stand the duck on both pencils: the very front of its feet over the pencil on the scale, the very back over the one on the book.": "Die Ente auf beide Stifte stellen: vorn die Fußspitzen genau auf den Stift auf der Waage, hinten das Fußende genau auf den Stift auf dem Buch.",
  "Keep your hands close without touching it. Enter what the scale shows and press Save while it stands there.": "Hände nah dran lassen, aber nicht berühren. Eintragen, was die Waage zeigt, und „Speichern“ drücken, solange sie dort steht.",
  "Its weight sits where the model has it.": "Ihr Gewicht sitzt dort, wo es im Modell sitzt.",
  "Its weight sits": "Ihr Gewicht sitzt",
  "further back than in the model.": "weiter hinten als im Modell.",
  "further forward than in the model.": "weiter vorn als im Modell.",
  "The built-in network walks with that (simulated). The measurement is good to about 3 mm.": "Damit läuft das eingebaute Netz (in der Simulation). Die Messung ist auf etwa 3 mm genau.",
  "The built-in network does not walk well with that (simulated).": "Damit läuft das eingebaute Netz nicht gut (in der Simulation).",
  "Quickest: move weight inside the duck. 100 g of it, about its battery, by": "Am schnellsten: Gewicht in der Ente verschieben. 100 g davon, etwa den Akku, um",
  "to the front,": "nach vorn rücken,", "to the back,": "nach hinten rücken,", "then measure again.": "dann neu messen.",
  "If that is not possible, train for this duck.": "Geht das nicht, trainiere für diese Ente.",
  "Measure again": "Neu messen", "Train for this duck": "Für diese Ente trainieren",
  "The built-in network passes from 750 to 900 g (simulated).": "Das eingebaute Netz besteht von 750 bis 900 g (in der Simulation).",
  "the whole duck's weight comes first": "erst das Gewicht der ganzen Ente eintragen",
  "press Hold the standing pose first: it is weighed stiff": "erst „Stehposition halten“ drücken: Gewogen wird sie steif",
  "calibrate first: the IMU says how level it stands": "erst kalibrieren: Der Lagesensor sagt, wie gerade sie steht",
  "it does not stand in its standing pose: press Hold the standing pose again": "sie steht nicht in ihrer Stehposition: noch einmal „Stehposition halten“ drücken",
  "the IMU does not answer": "der Lagesensor antwortet nicht",
  "what the scale shows under the front ends of its soles, in kg": "was die Waage unter den Fußspitzen zeigt, in Gramm",
  "under its front ends stands only a part of the whole weight": "unter den Fußspitzen steht nur ein Teil des ganzen Gewichts",
  "that would put its weight more than 2.5 cm from where a Micro Duck has it: measure again": "dann säße ihr Gewicht über 2,5 cm neben dem einer Micro Duck: noch einmal messen",
  "The one network: walks, stands, gets up": "Das eine Netz: läuft, steht, steht auf",
  "Of it at the toes": "Davon an den Fußspitzen", "at the toes": "an den Fußspitzen", "Not measured": "Nicht gemessen",
  "A training is running: its robot stays what it is.": "Es läuft ein Training: Sein Roboter bleibt, wie er ist.",
  "What stands on the toes is a part of the weight: enter the weight too.": "Was an den Fußspitzen steht, ist ein Teil des Gewichts: Trag auch das Gewicht ein.",
  "What stands on the toes is less than the whole weight.": "An den Fußspitzen steht weniger als das ganze Gewicht.",
  "This mag cannot train for the measured balance yet: it follows a release within minutes, try again shortly.": "Dieses mag kann noch nicht für den gemessenen Schwerpunkt trainieren: Es zieht nach einer Veröffentlichung in Minuten nach, versuch es gleich noch einmal.",
  "The network the duck runs on: it walks, stands and gets up. When it has passed, send it to the real duck below.": "Das Netz, auf dem die Ente läuft: Es läuft, steht und steht auf. Hat es bestanden, schickst du es unten auf die echte Ente.",
  "The walking network was trained for": "Das Laufnetz ist trainiert für",
  "A duck with HD-1910 servos weighs": "Eine Ente mit HD-1910-Servos wiegt",
  "Yours": "Deine",
  "the duck's weight in kg, between 0.5 and 1.5": "das Gewicht der Ente: zwischen 500 und 1500 g",
  "verified": "verifiziert",
  "not verified yet": "noch nicht verifiziert",
  "motion allowed": "Bewegung erlaubt",
  "not used yet": "noch nicht benutzt",
  "not tried yet": "noch nicht ausprobiert",
  "not yet": "noch nicht",
  "estimating": "wird geschätzt",
  "at rest": "in Ruhe",
  "under load (rough)": "unter Last (grob)",
  "no reading": "kein Messwert",
  "Trust the duck (once)": "Der Ente vertrauen (einmalig)",
  "Key": "Schlüssel",

  "The duck rises and stands on Kern's controller, ready to walk": "Die Ente steht auf und steht auf Kerns Regler, bereit zu laufen",
  "The controller lets go; the duck stands where it is": "Der Regler lässt los; die Ente bleibt stehen, wo sie ist",
  "Every servo free at once (it sinks down): the emergency stop": "Alle Servos sofort frei (sie sinkt zusammen): der Not-Aus",
  "Connecting ...": "Verbinde ...", "Not connected.": "Nicht verbunden.", "Virtual duck": "Virtuelle Ente",
  "The battery is empty: charge it before the duck moves.": "Der Akku ist leer: laden, bevor die Ente sich bewegt.",
  "Rises ...": "Steht auf ...", "Stands. Ready to walk.": "Steht. Bereit zu laufen.", "Walks.": "Läuft.",
  "Fell. It gets up by itself.": "Gefallen. Sie steht von selbst auf.", "Lifted: it waits until it is put down.": "Hochgehoben: Sie wartet, bis sie wieder steht.",
  "Stands: its network is not loaded.": "Steht: Ihr Netz ist nicht geladen.", "Does:": "Macht:",
  "Its controller runs too slow on this board.": "Ihr Regler läuft auf diesem Board zu langsam.",
  "Everything released: the servos are free. Start holds them again.": "Alles losgelassen: Die Servos sind frei. Start hält sie wieder.",
  "Stopped:": "Angehalten:",
  "Stands still (servos held). Start: it rises and stands on its controller.": "Steht still (Servos gehalten). Start: Sie steht auf und steht auf ihrem Regler.",
  "Servos free. Start: it rises and stands on its controller.": "Servos frei. Start: Sie steht auf und steht auf ihrem Regler.",
  "Set it up first: the open steps under First start.": "Erst einrichten: die offenen Schritte unter Erster Start.",
  "Setting up and tools": "Einrichten und Werkzeuge", "Hide setting up and tools": "Einrichten und Werkzeuge ausblenden",
  "Reach it from anywhere (Tailscale)": "Von überall erreichen (Tailscale)", "Log the board in to your tailnet": "Board in dein Tailnet aufnehmen",
  "The duck is reached from anywhere now, by the devices of your tailnet.": "Die Ente ist jetzt von überall erreichbar, für die Geräte deines Tailnets.",
  "From anywhere, for the devices of your tailnet - the first link below.": "Von überall, für die Geräte deines Tailnets – der erste Link unten.",
  "Tailscale waits for you: open the link and log the board in to your tailnet.": "Tailscale wartet auf dich: Öffne den Link und nimm das Board in dein Tailnet auf.",
  "Setting up Tailscale on the board ...": "Tailscale wird auf dem Board eingerichtet ...",
  "Tailscale is not set up yet:": "Tailscale ist noch nicht eingerichtet:",
  "With Tailscale the duck is reached from anywhere, by your devices only, and asks for no key. One press sets it up on the board.": "Mit Tailscale ist die Ente von überall erreichbar, nur für deine Geräte und ohne Schlüssel. Ein Druck richtet es auf dem Board ein.",
  "That did not work.": "Das hat nicht geklappt.",
  "Secure it": "Sichern", "New key": "Neuer Schlüssel",
  "Every device in the network needs the new link afterwards": "Danach braucht jedes Gerät im Netzwerk den neuen Link",
  "Secured: in its network the duck asks for its key. The link below carries it.": "Gesichert: Im Netzwerk verlangt die Ente ihren Schlüssel. Der Link unten trägt ihn.",
  "Open: anyone in the duck's network can drive it. Secure it - this device keeps the key and gives the link for others.": "Offen: Jeder im Netzwerk der Ente kann sie steuern. Sichern – dieses Gerät behält den Schlüssel und gibt den Link für andere.",
  "The duck has a new key. Other devices need the new link.": "Die Ente hat einen neuen Schlüssel. Andere Geräte brauchen den neuen Link.",
  "Secured: devices in its network need the duck's key now. This device has it.": "Gesichert: Geräte im Netzwerk brauchen jetzt den Schlüssel der Ente. Dieses Gerät hat ihn.",
  "This duck asks for its key. Open the link its installer printed (on the duck: sudo kern-duck), or paste the key here.": "Diese Ente verlangt ihren Schlüssel. Öffne den Link vom Ende der Installation (auf der Ente: sudo kern-duck) oder füge den Schlüssel hier ein.",
  "That is not this duck's key. Open the link its installer printed (on the duck: sudo kern-duck), or paste the key here.": "Das ist nicht der Schlüssel dieser Ente. Öffne den Link vom Ende der Installation (auf der Ente: sudo kern-duck) oder füge den Schlüssel hier ein.",
  "This duck on another device - open:": "Diese Ente auf einem anderen Gerät – dort öffnen:",
  "from anywhere, for the devices of your tailnet": "von überall, für die Geräte deines Tailnets",
  "in the same network": "im selben Netzwerk",
  "Link copied": "Link kopiert",
  "Open the link the installer printed at its end, on this device (on the duck: sudo kern-duck shows it again). It is the duck's own Kern Studio and connects by itself.": "Öffne auf diesem Gerät den Link, den die Installation am Ende ausgibt (auf der Ente zeigt ihn sudo kern-duck wieder). Das ist das Kern Studio der Ente selbst; es verbindet sich von allein.",
  "Everything released: hold again to move.": "Alles losgelassen: zum Bewegen wieder halten.",
  "Lebendigkeit": "Lebendigkeit",
  "The head's small random moves (Lebendigkeit)": "Kleine zufällige Kopfbewegungen (Lebendigkeit)",
  "Scan": "Scannen",
  "Which of the 15 answer": "Welche der 15 antworten",
  "Timing test": "Timing-Test",
  "200 sync reads of all servos: time and misses": "200 Sync-Reads aller Servos: Zeit und Aussetzer",
  "Way": "Art",
  "smooth (the servos' own ramp)": "sanft (Rampe der Servos)",
  "streamed (20 Hz)": "gestreamt (20 Hz)",
  "Save the present pose": "Aktuelle Pose speichern",
  "name": "Name",
  "Go": "Anfahren",
  "Hold the duck in its zero pose (the official keyframe \"Zero\"), select the servos in the table, then calibrate: each one's present reading becomes 2048, the calibration file and the saved poses follow. Undo writes the old offsets back.": "Ente in ihre Nullpose halten (offizieller Keyframe „Null“), Servos in der Tabelle auswählen, dann kalibrieren: der aktuelle Messwert jedes Servos wird 2048, Kalibrierdatei und gespeicherte Posen ziehen mit. Rückgängig schreibt die alten Offsets zurück.",
  "Select all": "Alle auswählen",
  "Select none": "Keine auswählen",
  "Direction: hold a joint and press + in the table: the puppet (Lehrer, \"Puppet follows the duck\") must turn the same way. If not, flip its direction with ±.": "Richtung: Gelenk halten und in der Tabelle + drücken: die Puppe (Lehrer, „Puppe folgt der Ente“) muss sich gleich drehen. Wenn nicht, Richtung mit ± umdrehen.",
  "IMU mounting": "IMU-Einbaulage",
  "The duck stands on the table. Each step: press Start, do it, then Done. Then Solve; confirm what it asks and write it.": "Die Ente steht auf dem Tisch. Je Schritt: Start drücken, ausführen, dann Fertig. Danach Berechnen; Rückfragen bestätigen und schreiben.",
  "Kind": "Art",
  "standing, five steps": "stehend, fünf Schritte",
  "coarse: held, still and forward": "grob: gehalten, Ruhe und vorwärts",
  "Stand still (3 s, hands off)": "Ruhig stehen (3 s, Hände weg)",
  "Tilt forward (head down), hold 1 s": "Nach vorn kippen (Kopf runter), 1 s halten",
  "Tilt back, hold 1 s": "Nach hinten kippen, 1 s halten",
  "Tilt to its left, hold 1 s": "Zu ihrer Linken kippen, 1 s halten",
  "Tilt to its right, hold 1 s": "Zu ihrer Rechten kippen, 1 s halten",
  "Start": "Start",
  "Done": "Fertig",
  "Solve": "Berechnen",
  "Write the mount": "Einbaulage schreiben",
  "Do again": "Wiederholen",
  "IMU mount written": "IMU-Einbaulage geschrieben",
  "Finish the step under way first": "Erst den laufenden Schritt beenden",
  "Walk (Kern's controller)": "Laufen (Kern-Regler)",
  "The duck rises into its home pose in one second, then Kern's controller drives it at 50 Hz - the simulation's, fed the real sensors: the networks, the pick-up pause, the fall and the stand-up. The calibration must allow motion.": "Die Ente richtet sich in einer Sekunde in ihre Grundpose auf, dann steuert sie Kerns Regler mit 50 Hz – derselbe wie in der Simulation, gespeist mit den echten Sensoren: die Netze, die Pause beim Hochheben, Fallen und Aufstehen. Die Kalibrierung muss Bewegung erlauben.",
  "Autonomous": "Autonom",
  "Gamepad": "Gamepad",
  "Sit / stand": "Sitzen / Stehen",
  "Pick up": "Aufheben",
  "Kick left": "Kick links",
  "Kick right": "Kick rechts",
  "Roulade": "Rolle",
  "Head yaw": "Kopf drehen",
  "Head pitch": "Kopf neigen",
  "Beak open / shut": "Schnabel auf / zu",
  "No gamepad: press a button on it": "Kein Gamepad: eine Taste darauf drücken",
  "With the Lehrer open (posing): the puppet follows the real duck - release the duck, pose it by hand, press + Keyframe. Or the real duck takes the puppet's pose. The level's taught networks go to the duck and run there as its moves.": "Mit offenem Lehrer (Posieren): die Puppe folgt der echten Ente – Ente loslassen, von Hand posieren, + Keyframe drücken. Oder die echte Ente übernimmt die Pose der Puppe. Die gelernten Netze des Levels gehen auf die Ente und laufen dort als ihre Bewegungen.",
  "The level's taught motions": "Gelernte Bewegungen des Levels",
  "To the duck": "Auf die Ente",
  "On the duck": "Auf der Ente",
  "on the duck": "auf der Ente",
  "Robot log (digital twin)": "Roboter-Log (digitaler Zwilling)",
  "While the duck is on Kern's controller: every tick's 61 observations and 14 actions. The file goes to the Lehrer's comparison with the simulation (kern_lehrer --abgleich, docs/kalibrierung.md).": "Solange die Ente am Kern-Regler läuft: je Takt 61 Beobachtungen und 14 Aktionen. Die Datei geht in den Abgleich des Lehrers mit der Simulation (kern_lehrer --abgleich, docs/kalibrierung.md).",
  "Record": "Aufnehmen",
  "Download CSV": "CSV herunterladen",
  "Clear": "Leeren",
  "Registers": "Register",
  "Read 0-86": "0–86 lesen",
  "Reboot (0x08)": "Neustart (0x08)",
  "addr": "Adr.",
  "value": "Wert",
  "1 byte": "1 Byte",
  "2 bytes": "2 Bytes",
  "EEPROM (unlock)": "EEPROM (entsperren)",
  "Write": "Schreiben",
  "Log": "Protokoll",
  "Not on the bus": "Nicht am Bus",
  "Alarm": "Alarm",
  "IMU board: no answer": "IMU-Platine: keine Antwort",
  "Address and value: whole numbers": "Adresse und Wert: ganze Zahlen",
  "Flip the joint's direction (calibration file)": "Richtung des Gelenks umdrehen (Kalibrierdatei)",
  "the duck is on its controller: stop it first (walk off, or release all)": "die Ente läuft am Regler: erst stoppen (Laufen aus oder alle loslassen)",
  "the duck is not on its controller: walk first": "die Ente ist nicht am Regler: erst Laufen starten",
  "the calibration file does not allow motion yet (motion_enabled and imu_mount_verified must be true, as for the replica's runtime)": "die Kalibrierdatei erlaubt noch keine Bewegung (motion_enabled und imu_mount_verified müssen true sein, wie bei der Replik-Laufzeit)", "Forward": "Vorwärts", "Sideways": "Seitwärts", "Turn": "Drehen", "Walk": "Laufen", "Stop walking": "Laufen stoppen",
  "The duck stands up into the network's pose in one second, then walks on velstand at 50 Hz. It needs a calibration that allows motion. Tilted more than 26° it lets go.": "Die Ente richtet sich in einer Sekunde in die Pose des Netzes auf und läuft dann mit velstand bei 50 Hz. Dafür muss die Kalibrierung Bewegung erlauben. Über 26° gekippt lässt sie los.",
  "Lehrer - drag a part of the duck to pose it; it holds where you let go": "Lehrer – zieh ein Körperteil der Ente in die Pose; es bleibt, wo du loslässt",
  "Lehrer closed - back to the level": "Lehrer geschlossen – zurück im Level", "The Lehrer's stage could not start": "Die Bühne des Lehrers konnte nicht starten",
  "New motion": "Neue Bewegung", "Length": "Länge", "Keyframes": "Keyframes",
  "Remove all keyframes": "Alle Keyframes löschen", "Time of the keyframe (s)": "Zeitpunkt des Keyframes (s)",
  "1 · Pose": "1 · Posieren", "2 · Train": "2 · Trainieren", "3 · Motions of this level": "3 · Bewegungen dieses Levels",
  "Height": "Höhe", "Tilt": "Neigung", "Stand again": "Wieder hinstellen", "Where": "Wo", "On this device": "Auf diesem Gerät", "On mag (server)": "Auf mag (Server)", "More": "Mehr",
  "The duck floats weightless. Drag a limb and let go: it stays. Drag it by its body to lift (up, down) or tilt (forward, back) all of it - or use the sliders. Then press + Keyframe.": "Die Ente schwebt schwerelos. Zieh an einem Glied und lass los: Es bleibt stehen. Zieh sie am Körper, um sie ganz zu heben (hoch, runter) oder zu neigen (vor, zurück) – oder nimm die Regler. Dann drück + Keyframe.",
  "The first keyframe is at 0 s, the last at the motion's end. A keyframe taken with the duck lifted shows where its body should be then: low and crouched, then up in the air, is a jump.": "Der erste Keyframe liegt bei 0 s, der letzte am Ende der Bewegung. Ein Keyframe mit angehobener Ente zeigt, wo ihr Körper dann sein soll: tief in der Hocke, dann oben in der Luft, ist ein Sprung.",
  "Height above standing in centimetres": "Höhe über dem Stand in Zentimetern", "Tilt nose down in degrees": "Neigung Nase nach unten in Grad",
  "Spread evenly": "Gleichmäßig verteilen", "All keyframes in equal steps over the motion's length": "Alle Keyframes in gleichen Abständen über die Länge der Bewegung",
  "Spread keyframes evenly": "Keyframes gleichmäßig verteilen",
  "After each keyframe the time moves on by the same step: after 0.3 and 0.6 it stands at 0.9. Spread evenly sets all keyframes in equal steps over the length.":
    "Nach jedem Keyframe geht die Zeit im gleichen Abstand weiter: nach 0.3 und 0.6 steht sie bei 0.9. „Gleichmäßig verteilen“ setzt alle Keyframes in gleichen Abständen über die Länge.",
  "The servos take the duck to this pose": "Die Servos fahren die Ente in diese Pose", "Remove this keyframe": "Diesen Keyframe entfernen",
  "Drag a part of the duck in the viewport and let go: it holds the pose. Add it as a keyframe at its time. The first keyframe is the home pose at 0 s, the last one lies at the motion's end.":
    "Zieh ein Körperteil der Ente im Viewport und lass los: sie hält die Pose. Füg sie als Keyframe zu ihrem Zeitpunkt hinzu. Der erste Keyframe ist die Grundpose bei 0 s, der letzte liegt am Ende der Bewegung.",
  "Keyframe at": "Keyframe bei", "Home pose": "Grundpose", "Again": "Nochmal", "Back to posing": "Zurück zum Posieren",
  "Episode length": "Episodenlänge", "Progress": "Fortschritt",
  "Training": "Training", "Try the network on the duck": "Netz an der Ente testen", "Walking network: it shows itself; W A S D, the pad or the stick take over": "Laufnetz: läuft von selbst vor; W A S D, Gamepad oder Stick übernehmen", "iteration": "Runde", "Download .onnx": ".onnx herunterladen", "Expert settings": "Experteneinstellungen",
  "Workers": "Worker", "Ducks per worker": "Enten je Worker", "Iterations": "Iterationen", "Initial action noise": "Aktionsrauschen am Anfang", "Learning rate": "Lernrate",
  "Recipe": "Rezept", "Duck steps": "Entenschritte", "Steps / s": "Schritte / s", "Mean episode return": "Mittlere Episoden-Rückgabe",
  "Action noise (std)": "Aktionsrauschen (std)", "Pose error (degrees)": "Posenfehler (Grad)",
  "Forward (asked 0.3 m/s)": "Vorwärts (verlangt 0,3 m/s)", "Turning (asked 0.8 rad/s)": "Drehen (verlangt 0,8 rad/s)",
  "Steps / s walking": "Schritte / s beim Laufen", "Falls in the check": "Stürze in der Prüfung",
  "Earlier runs": "Frühere Läufe", "Load from mag": "Von mag laden", "Asking mag ...": "Frage mag ...", "Downloading ...": "Lade herunter ...",
  "The trainings mag keeps, newest first. Pick one to see its curve and its checks; try its last network on the duck or download it.":
    "Die Trainings, die mag aufbewahrt, das neueste zuerst. Einen anklicken zeigt seine Kurve und seine Prüfungen; sein letztes Netz lässt sich an der Ente testen oder herunterladen.",
  "mag keeps no training yet.": "mag hat noch kein Training aufbewahrt.",
  "This mag does not list earlier runs yet; it does once it has updated (after its running training).":
    "Dieses mag listet frühere Läufe noch nicht; das tut es nach seinem Update (nach dem laufenden Training).",
  "No network saved yet.": "Noch kein Netz gespeichert.",
  "return": "Rückgabe", "forward": "vorwärts", "current": "aktuell", "done": "fertig", "stopped": "gestoppt", "error": "Fehler", "running": "läuft",
  "paused": "pausiert", "waiting": "wartet", "checking": "prüft", "stopping": "stoppt", "unknown": "unbekannt",
  "Its last network on the duck on the stage": "Sein letztes Netz an der Ente auf der Bühne", "Download its checkpoint (.kernckpt)": "Seinen Checkpoint herunterladen (.kernckpt)",
  "Download its last network (.onnx)": "Sein letztes Netz herunterladen (.onnx)",
  "Episode return": "Episoden-Rückgabe",
  "Motions of this level": "Bewegungen dieses Levels", "Try": "Testen", "In the level": "Im Level", "The duck tries the move on the stage": "Die Ente probiert die Bewegung auf der Bühne",
  "The level's Micro Duck plays the move": "Die Micro Duck des Levels spielt die Bewegung", "Remove from the level": "Aus dem Level entfernen",
  "Its keyframes on the stage": "Ihre Keyframes auf der Bühne", "Download the network (.onnx)": "Netz herunterladen (.onnx)", "Not taught yet": "Noch nicht beigebracht",
  "This level's ducks were not taught anything yet. A motion you teach appears here; it is saved with the level, and the Blueprint node Robot Move plays it by its name.":
    "Den Enten dieses Levels wurde noch nichts beigebracht. Eine Bewegung, die du ihnen beibringst, erscheint hier; sie wird mit dem Level gespeichert, und der Blueprint-Knoten Robot Move spielt sie unter ihrem Namen.",
  "New: it is the level's with its first keyframe.": "Neu: Mit ihrem ersten Keyframe gehört sie zum Level.", "In the level, taught.": "Im Level, beigebracht.",
  "In the level, not taught yet.": "Im Level, noch nicht beigebracht.", "Import into this level": "In dieses Level importieren", "Import": "Importieren", "Not now": "Jetzt nicht",
  "The network goes into the level when it stops playing.": "Das Netz kommt ins Level, sobald es nicht mehr gespielt wird.",
  // (the level's history: the steps the Lehrer takes)
  "Add keyframe": "Keyframe hinzufügen", "Remove keyframe": "Keyframe entfernen", "Move keyframe": "Keyframe verschieben", "Edit motion": "Bewegung ändern",
  "Remove motion": "Bewegung entfernen", "Teach motion": "Bewegung beibringen", "Import learned motions": "Gelernte Bewegungen importieren",
  "The level has no such motion": "Diese Bewegung hat das Level nicht", "The level has no such network": "Dieses Netz hat das Level nicht",
  "The network is not one the robot runs": "Dieses Netz kann der Roboter nicht ausführen", "Stop playing to edit the level": "Beende das Spielen, um das Level zu bearbeiten",
  "Nothing to import: the level has these motions already": "Nichts zu importieren: Das Level hat diese Bewegungen schon",
  "How it works": "Wie es funktioniert",
  "A motion from keyframes is learned in two steps: first the network imitates the poses you set, played through the servos under gravity; then it practices with PPO and all the variations (masses, centers of mass, servos, sensors) until it holds the motion on its own. At run time there is only the network.":
    "Eine Bewegung aus Keyframes lernt die Ente in zwei Schritten: Zuerst ahmt das Netz die Posen nach, die du gesetzt hast, unter Schwerkraft durch die Servos gespielt; danach übt es mit PPO und allen Variationen (Massen, Schwerpunkte, Servos, Sensoren), bis es die Bewegung selbst sicher kann. Zur Laufzeit gibt es nur das Netz.",
  "Each worker runs its own ducks in Kern's engine (the same servos, sensors and the same 50 Hz controller as in the viewport) and acts with the current policy. The learner collects their steps and improves the policy with PPO, the recipe Pollen Robotics uses to train the robot's networks. The result is an ONNX file in the format of Pollen's networks; Kern Studio and the robot itself can load it.":
    "Jeder Worker führt seine eigenen Enten in Kerns Engine (dieselben Servos, Sensoren und derselbe 50-Hz-Regler wie im Viewport) und handelt mit der aktuellen Policy. Der Lerner sammelt ihre Schritte und verbessert die Policy mit PPO, dem Rezept, mit dem Pollen Robotics die Netze des Roboters trainiert. Heraus kommt eine ONNX-Datei im Format von Pollens Netzen; Kern Studio und der Roboter selbst können sie laden.",
  "Training goes on while you edit, play or leave this workspace; keep the tab open, and a phone on its charger. More workers use more cores. The same seed and the same number of ducks produce the same network bit for bit, on every device.":
    "Das Training läuft weiter, während du bearbeitest, spielst oder diesen Arbeitsbereich verlässt; lass den Tab offen und ein Handy am Ladekabel. Mehr Worker nutzen mehr Kerne. Gleicher Seed und gleich viele Enten ergeben Bit für Bit dasselbe Netz, auf jedem Gerät.",
  "Every 25 iterations the newest network goes into the level: a motion is a move the Blueprint node Robot Move plays by its name. It is saved with the level, and a packaged or exported game has it.":
    "Alle 25 Iterationen kommt das neueste Netz ins Level: Eine Bewegung spielt der Blueprint-Knoten Robot Move unter ihrem Namen. Sie wird mit dem Level gespeichert, und ein verpacktes oder exportiertes Spiel hat sie dabei.",
  // (what mag trains, for which robot, and how such a training ends)
  "What": "Was", "The level's motion (keyframes)": "Die Bewegung des Levels (Keyframes)", "Walking (Pollen's recipe)": "Laufen (Pollens Rezept)",
  "Getting up (Pollen's recipe)": "Aufstehen (Pollens Rezept)", "Robot of the training": "Roboter des Trainings", "Weight": "Gewicht",
  "From the servo's profile": "Aus dem Servoprofil", "Pollen's": "Pollens", "the built Micro Duck": "die gebaute Micro Duck", "own, measured": "eigener, vermessen",
  "Ends when its networks pass mag's check": "Endet, wenn seine Netze mags Prüfung bestehen", "Passed in a row": "Bestanden in Folge",
  "Goes on from mag's furthest training of this task and these servos": "Geht von mags weitestem Training dieser Aufgabe und dieser Servos weiter",
  "To the real duck": "Auf die echte Ente",
  "The real duck runs on it from then on, in the gait it belongs to (Roboter panel)": "Die echte Ente nutzt es ab dann, in der Gangart, zu der es gehört (Roboter-Panel)",
  "Connect to the duck first (Roboter panel), then send the network again.": "Erst mit der Ente verbinden (Roboter-Panel), dann das Netz noch einmal senden.",
  "Up at the end (of 5 starts)": "Am Ende oben (von 5 Startlagen)", "up": "oben",
  "Walking and getting up are trained on mag (choose it under Where); this device trains the level's motion.":
    "Laufen und Aufstehen werden auf mag trainiert (unter „Wo“ wählen); dieses Gerät trainiert die Bewegung des Levels.",
  "Walking and getting up can be chosen once mag has answered.": "Laufen und Aufstehen sind wählbar, sobald mag geantwortet hat.",
  "This mag does not say yet what it trains (it does once it has updated): from here it gets the level's motion.":
    "Dieses mag sagt noch nicht, was es trainiert (das tut es nach seinem Update): Von hier bekommt es die Bewegung des Levels.",
  "Its network walks on the stage while it learns, and it can go to the real duck as its walking network.":
    "Sein Netz läuft auf der Bühne, während es lernt, und kann als Laufnetz auf die echte Ente.",
  "Its network gets the duck up (gait alpha). When it has passed, send it to the real duck below.":
    "Sein Netz stellt die Ente auf (Gangart alpha). Hat es bestanden, schickst du es unten auf die echte Ente.",
  "mag says which robots it trains for once it has answered.": "Für welche Roboter mag trainiert, sagt es, sobald es geantwortet hat.",
  "This mag does not say yet which robots it trains for (it does once it has updated): a training from here is for Pollen's servos.":
    "Dieses mag sagt noch nicht, für welche Roboter es trainiert (das tut es nach seinem Update): Ein Training von hier ist für Pollens Servos.",
  "For trainings on mag; on this device the Lehrer trains the built Micro Duck. Without a weight the training draws it from the range the servo's profile names.":
    "Für Trainings auf mag; auf diesem Gerät trainiert der Lehrer die gebaute Micro Duck. Ohne Gewicht zieht das Training es aus dem Bereich, den das Servoprofil nennt.",
  "mag checks the training's newest network every {0} iterations, on the robot it is trained for. When that many in a row have passed, mag ends the training; Iterations (under More) is then only the most it may take. Each checked network also goes to a branch of the repository (netz/...).":
    "mag prüft alle {0} Iterationen das neueste Netz des Trainings, auf dem Roboter, für den es trainiert wird. Haben so viele in Folge bestanden, beendet mag das Training; „Iterationen“ (unter „Mehr“) ist dann nur das Höchste, was es rechnen darf. Jedes geprüfte Netz kommt außerdem auf einen Zweig des Repositorys (netz/...).",
  "{0} for {1}: at most {2} iterations with {3} ducks ({4} workers × {5}).": "{0} für {1}: höchstens {2} Iterationen mit {3} Enten ({4} Worker × {5}).",
  "It ends when {0} checked networks in a row have passed.": "Es endet, wenn {0} geprüfte Netze in Folge bestanden haben.",
  "It runs to its last iteration unless it is stopped.": "Es läuft bis zu seiner letzten Iteration, wenn es nicht gestoppt wird.",
  "mag does not train for these servos.": "Für diese Servos trainiert mag nicht.",
  "The robot's weight is between 0.3 and 2 kg; leave it empty until the robot is weighed.": "Das Gewicht des Roboters liegt zwischen 0,3 und 2 kg; leer lassen, bis er gewogen ist.",
  "This training is mag's: choose mag under Where and wait for its answer.": "Dieses Training gehört mag: unter „Wo“ mag wählen und auf seine Antwort warten.",
  "Asking mag for its earlier trainings ...": "Frage mag nach seinen früheren Trainings ...",
  "mag has no earlier training of this task and these servos to go on from: it begins from nothing.":
    "mag hat kein früheres Training dieser Aufgabe und dieser Servos, von dem es weitergehen könnte: Es beginnt von null.",
  "On mag a training is for the robot you name - its servos, and its weight once it is weighed - and besides the level's motion mag trains Pollen's recipes: walking and getting up. Their iterations are the most they may take; such a training ends when its networks pass mag's check, and a walking network goes to the real duck from here.":
    "Auf mag ist ein Training für den Roboter, den du nennst – seine Servos und, sobald er gewogen ist, sein Gewicht –, und neben der Bewegung des Levels trainiert mag Pollens Rezepte: Laufen und Aufstehen. Ihre Iterationen sind das Höchste, was sie rechnen dürfen; ein solches Training endet, wenn seine Netze mags Prüfung bestehen, und ein Laufnetz geht von hier auf die echte Ente.",
  "Continue this training on mag": "Dieses Training auf mag fortsetzen", "Take this training's motion into the level": "Die Bewegung dieses Trainings ins Level holen",
  "Its keyframes, and its newest network, become this level's motion of that name": "Seine Keyframes und sein neuestes Netz werden die Bewegung dieses Namens in diesem Level",
  "Fetching the checkpoint from MAG ...": "Hole den Checkpoint von MAG ...", "Continuing on MAG ...": "Setze auf MAG fort ...",
  "This training has no motion from keyframes": "Dieses Training hat keine Bewegung aus Keyframes", "This training's motion cannot be read": "Die Bewegung dieses Trainings lässt sich nicht lesen",
  "This training was made with another trainer (the physics or the trainer changed since); it cannot be continued. Its motion can be taught anew.":
    "Dieses Training stammt von einem anderen Trainer (Physik oder Trainer haben sich seither geändert); es lässt sich nicht fortsetzen. Seine Bewegung kann neu gelehrt werden.",
  "Studio and MAG have different trainers. MAG follows the Studio by itself within minutes of a release (after a running training); try again shortly.":
    "Studio und MAG haben verschiedene Trainer. MAG zieht nach einem Release innerhalb von Minuten von selbst nach (nach einem laufenden Training); gleich noch einmal versuchen.",
  "No complete checkpoint saved yet": "Noch kein vollständiger Checkpoint gespeichert", "Not a MAG checkpoint": "Kein MAG-Checkpoint",
  "Loading the Lehrer ...": "Der Lehrer lädt ...", "Paused.": "Pausiert.", "Learning ...": "Lernt ...",
  "The Lehrer does not take this task": "Der Lehrer nimmt diese Aufgabe nicht an",
  "A motion's name is made of a-z, 0-9, _ and -": "Der Name einer Bewegung besteht aus a-z, 0-9, _ und -", "A motion lasts 0.3 to 15 seconds": "Eine Bewegung dauert 0,3 bis 15 Sekunden",
  "No such keyframe": "Diesen Keyframe gibt es nicht", "A keyframe lies between 0 and the motion's length": "Ein Keyframe liegt zwischen 0 und der Länge der Bewegung",
  "A motion needs two keyframes at least: its start and its end": "Eine Bewegung braucht mindestens zwei Keyframes: ihren Anfang und ihr Ende",
  "The first keyframe must be at 0 s": "Der erste Keyframe muss bei 0 s liegen", "Open the Lehrer first": "Öffne zuerst den Lehrer", "Go back to posing first": "Geh zuerst zurück zum Posieren",
  "The stage has no Micro Duck": "Auf der Bühne steht keine Micro Duck", "The pose is outside what the servos reach": "Die Pose liegt außerhalb dessen, was die Servos erreichen",
  "A motion has 32 keyframes at most": "Eine Bewegung hat höchstens 32 Keyframes", "This level has no Micro Duck": "In diesem Level gibt es keine Micro Duck",
  "Could not start the simulation": "Die Simulation konnte nicht starten", "no such move": "diese Bewegung gibt es nicht",
};

// Phrases with a variable part (counts, names): [pattern, replacement].
const I18N_PATTERNS = [
  // The guard, the controller's pace and its networks (kern_robotd).
  [/^it leans (\d+) degrees: the scale and what is under its heels must be about as high$/, "sie steht $1° schief: Waage und Buch müssen etwa gleich hoch sein"],
  [/^(\d+) mm in front of the soles' middle, (\d+) mm high$/, "%1 mm vor der Mitte der Sohlen, %2 mm hoch"],
  [/^(\d+) mm behind the soles' middle, (\d+) mm high$/, "%1 mm hinter der Mitte der Sohlen, %2 mm hoch"],
  [/^a servo reports a fault: (.+)$/, "Ein Servo meldet einen Fehler: $1", "deep"],
  [/^(\d+) \(([^()]+)\), (\d+ \(.+)$/, "$1 ($2), $3", "deep"], [/^(\d+) \((too much current|overloaded|too hot|encoder)\)$/, "$1 ($2)"],
  [/^servo (\d+) reports a fault: (.+) - take the battery out for a moment, then look at it$/, "Servo $1 meldet einen Fehler ($2): Nimm den Akku kurz ab und sieh dir den Servo dann an"],
  [/^the controller stood still for (\d+) ms: released$/, "Der Regler stand $1 ms still"],
  [/^the controller kept only (\d+) of 50 ticks a second for three seconds: stopped, the duck holds$/, "Der Regler schaffte nur $1 von 50 Takten je Sekunde: gestoppt, die Ente hält"],
  [/^servo (\d+) did not take its goal or its torque: nothing holds, once more$/, "Servo $1 hat Ziel oder Drehmoment nicht angenommen: Es hält nichts, versuch es noch mal"],
  [/^(\S+\.onnx): trained for (.+) servos, this duck has HD-1910$/, "%1: für $2-Servos trainiert, diese Ente hat HD-1910"],
  [/^(\S+\.onnx) is not loaded$/, "%1 ist nicht geladen"],
  // The guided calibration (kern_robotd op "guide"), and stiff in a pose.
  [/^servo (\d+) does not take hold: (.+)$/, "Servo $1 wird nicht fest: $2"],
  [/^the battery fell to ([\d.]+) V under load \(under ([\d.]+) V for a second\): charge it$/, "Der Akku fiel unter Last auf $1 V (eine Sekunde unter $2 V): Lade ihn"],
  [/^not every servo answers any more: (.+)$/, "Nicht mehr alle Servos antworten: $1"],
  [/^nothing moves, not every servo answers: (.+)$/, "Es bewegt sich nichts, denn nicht jeder Servo antwortet: $1"],
  [/^Step (\d+) of (\d+)$/, "Schritt $1 von $2"],
  [/^Only (\d+) readings standing still \(at least (\d+)\): .*$/, "Zu wenige Messwerte im Stillstand ($1 von $2): Drück noch mal"],
  [/^The readings wobbled ([\d.]+) degrees standing still \(at most ([\d.]+)\): .*$/, "Sie hat gewackelt ($1°, höchstens $2°): Halte sie ruhig und drück noch mal"],
  [/^"Tilt \w+" has no readings$/, "Keine Messwerte: Kipp sie und drück noch mal"],
  [/^"Tilt \w+" did not hold still once tilted \((\d+) held readings\): .*$/, "Nicht still genug: Kipp sie, halte sie eine Sekunde still und drück dann OK"],
  [/^"Tilt \w+" tilted only ([\d.]+) degrees, at least (\d+)$/, "Nur $1° gekippt: Es müssen mindestens $2° sein"],
  [/^"Tilt \w+" tilted (\d+) degrees, too much \(at most (\d+)\): .*$/, "$1° gekippt, das ist zu viel: höchstens $2°"],
  [/^Tilt \w+ and Tilt \w+ do not agree \((\d+) degrees apart, they should be opposite\): .*$/, "Die beiden Richtungen passen nicht zusammen: Vielleicht hast du zweimal in dieselbe Richtung gekippt?"],
  [/^Tilt left and tilt right were swapped: .*$/, "Links und rechts waren vertauscht: Gemeint sind die Seiten der Ente. Schaut sie dich an, ist ihre linke Seite rechts von dir"],
  [/^Tilt forward and tilt back were swapped: .*$/, "Vorn und hinten waren vertauscht: Nach vorn heißt, der Kopf geht nach unten"],
  [/^One pair was swapped: .*$/, "Eine Richtung war vertauscht: Nach vorn heißt, der Kopf geht nach unten. Links und rechts sind die Seiten der Ente"],
  [/^"Tilt \w+" was (\d+) degrees askew: .*$/, "$1° schief gekippt: Kipp sie genau in Pfeilrichtung, ohne sie zu drehen"],
  [/^Forward-back and left-right are not at right angles \((\d+) degrees off.*$/, "Die Richtungen stehen nicht im rechten Winkel ($1° daneben): Kipp sie genau in Pfeilrichtung, ohne sie zu drehen"],
  [/^The heading changes by ([+-]\d+) degrees\. .*$/, "Die IMU wäre $1° verdreht eingebaut. Wahrscheinlich waren vorn und hinten sowie links und rechts vertauscht. Speichere nur, wenn sie wirklich so eingebaut ist"],
  [/^([\d.]+) degrees from the present mount, which is a lot: .*$/, "Die IMU wäre $1° anders eingebaut als bisher. Ist sie schief oder neu eingebaut?"],
  [/^Standing, the reading is ([\d.]+) degrees from the official HOME .*$/, "Auf dem Tisch misst die IMU $1° Schräglage. Lagen beide Sohlen flach auf, und ist der Tisch gerade? Dann ist sie schief eingebaut, und du kannst speichern"],
  [/^the duck is not calibrated yet \((\d+) of 15 joints\): press Calibrate first$/, "Die Ente ist noch nicht kalibriert ($1 von 15 Gelenken): Drück zuerst „Kalibrieren“"],
  [/^not every servo answers: (.+)$/, "Nicht jeder Servo antwortet: $1"],
  [/^servo (\d+) is (\d+) C hot: let it cool down, then start again$/, "Servo $1 ist $2 °C heiß: Lass ihn abkühlen und starte dann neu"],
  [/^servo (\d+) did not let go: start again$/, "Servo $1 hat nicht losgelassen – dreh ihn nicht. Starte neu"],
  [/^servo (\d+) did not let go: once more$/, "Servo $1 hat nicht losgelassen – dreh ihn nicht. Versuch es noch mal"],
  [/^servo (\d+) does not confirm that it let go: press Release all$/, "Servo $1 bestätigt nicht, dass er losgelassen hat: Drück „Alle loslassen“"],
  [/^it stands at (-?\d+), outside the turn it can hold \((\d+) to (\d+)\): turn it back by hand$/, "Er steht bei $1, außerhalb der Umdrehung, die er halten kann ($2 bis $3): Dreh ihn von Hand zurück"],
  [/^it moved by itself by (\d+) degrees when it was switched on, and was let go$/, "Er hat sich beim Einschalten von selbst um $1° bewegt und wurde sofort losgelassen"],
  [/^servo (\d+) did not freeze \((.+)\): start again$/, "Servo $1 ist nicht fest geworden ($2): Starte neu"],
  [/^servo (\d+) does not answer: once more$/, "Servo $1 antwortet nicht: Versuch es noch mal"],
  [/^servo (\d+) did not take its zero \((.+)\)$/, "Servo $1 hat seinen Nullpunkt nicht angenommen ($2)"],
  [/^(\w+) has moved since it was confirmed: tap it in the list and set it again$/, "%1 hat sich seitdem bewegt: Tipp es in der Liste an und stell es noch mal ein"],
  [/^(\w+): its (?:servo is mounted too far from its middle|zero lies outside the servo's turn) - turn its horn$/, "%1: Der Servo sitzt zu weit von seiner Mitte – setz sein Horn um"],
  // The duck's controller refuses: what its calibration says (kern_robotd start_brain, unread()).
  [/^the calibration does not allow motion yet: (motion_enabled and imu_mount_verified are|motion_enabled is|imu_mount_verified is) false in (.+) \(both must be true, as for the replica's runtime\)$/,
   "Die Kalibrierung erlaubt noch keine Bewegung: $1 false in %2 (beide müssen true sein, wie für die Laufzeit des Nachbaus)"],
  [/^the calibration file (.+) is there and could not be read \((.+)\): the duck is not moved with factory values, and the file is not written over - repair it under Calibration file$/,
   "Die Kalibrierdatei %1 ist da und konnte nicht gelesen werden (%2): Die Ente wird nicht mit Werkswerten bewegt, und die Datei wird nicht überschrieben – repariere sie unter „Kalibrierdatei“"],
  // The duck's first start: the daemon's count of servo zeros.
  [/^(\d+) of (\d+) calibrated$/, "$1 von $2 kalibriert"],
  // A project whose game builds its world: the Play button.
  [/^Play the game (.+) \(Alt\+P\)$/, "Das Spiel %1 spielen (Alt+P)"],
  // The project's Blueprints in the Content Drawer.
  [/^(\d+) ƒ · (\d+) nodes$/, "$1 ƒ · $2 Knoten"], [/^1 item$/, "1 Eintrag"], [/^(\d+) items$/, "$1 Einträge"], [/^Search: “(.*)”$/, "Suche: „%1“"],
  [/^Save Project( \*)?$/, "Projekt speichern$1"], [/^Deleted (.+)$/, "%1 gelöscht"], [/^(\d+) Blueprints$/, "$1 Blueprints"],
  [/^Blueprint · (.+)$/, "Blueprint · %1"], [/^Add in (.+)$/, "Hinzufügen in %1"],
  // The Lehrer's workspace: the run's status line and notes.
  [/^Ready\. (\S+) cores on this device\.$/, "Bereit. $1 Kerne auf diesem Gerät."],
  [/^Starting 1 worker with 1 duck each \.\.\.$/, "Starte 1 Worker mit 1 Ente ..."], [/^Starting (\d+) workers? with 1 duck each \.\.\.$/, "Starte $1 Worker mit je 1 Ente ..."],
  [/^Starting (\d+) workers? with (\d+) ducks each \.\.\.$/, "Starte $1 Worker mit je $2 Enten ..."],
  [/^Imitating: round (\d+) of (\d+) \.\.\.$/, "Nachahmen: Runde $1 von $2 ..."],
  [/^Imitating: round (\d+) of (\d+), (\S+) samples, error (\S+)$/, "Nachahmen: Runde $1 von $2, $3 Beispiele, Fehler $4"],
  [/^Learning: iteration (\d+) of (\d+), collecting (\S+) s, learning (\S+) s$/, "Lernt: Iteration $1 von $2, sammeln $3 s, lernen $4 s"],
  [/^Done: (\d+) iterations\. Download the network, or play the move in your level\.$/, "Fertig: $1 Iterationen. Lade das Netz herunter oder spiel die Bewegung in deinem Level."],
  [/^Stopped after (\d+) iterations\.$/, "Angehalten nach $1 Iterationen."],
  [/^Taken into the level: "(.+)" with its keyframes\.$/, "Ins Level geholt: „%1“ mit ihren Keyframes."],
  [/^The level's ducks know "(.+)" now \(iteration (\d+)\)\.$/, "Die Enten des Levels können jetzt „%1“ (Iteration $2)."],
  [/^"(.+)" is a move of the robot's own$/, "„%1“ ist eine eigene Bewegung des Roboters"], [/^The level has a motion "(.+)" already$/, "Das Level hat schon eine Bewegung „%1“"],
  [/^The motion "(.+)" is no longer in the level$/, "Die Bewegung „%1“ ist nicht mehr im Level"],
  [/^Motion "(.+?)": its network is not one the robot runs( \(.+\))?$/, "Bewegung „%1“: Ihr Netz kann der Roboter nicht ausführen%2"],
  [/^From the Lehrer's old page, on this device: (.+)$/, "Von der alten Lehrer-Seite, auf diesem Gerät: $1"], [/^Imported into the level: (.+)$/, "Ins Level importiert: $1"],
  [/^The duck learned on the Lehrer's old page on this device: (.+)\. Import into this level\?$/, "Auf der alten Lehrer-Seite hat die Ente auf diesem Gerät gelernt: $1. In dieses Level importieren?"],
  [/^The network is ready to download \(iteration (\d+)\)\.$/, "Das Netz ist zum Herunterladen bereit (Iteration $1)."],
  [/^Goes on from mag's training ([a-f0-9]{8})\.$/, "Geht von mags Training %1 weiter."],
  [/^Stopped on mag, not from this Studio: by its checks \(its last (\d+) checked networks passed\) or by someone else\. Latest network and checkpoint kept\.$/,
   "Auf mag gestoppt, nicht von diesem Studio: durch seine Prüfungen (seine letzten $1 geprüften Netze haben bestanden) oder von jemand anderem. Letztes Netz und Checkpoint bleiben."],
  [/^There is a keyframe at (\S+) s already$/, "Bei $1 s gibt es schon einen Keyframe"],
  [/^The last keyframe must be at the motion's end \((\S+) s\)$/, "Der letzte Keyframe muss am Ende der Bewegung liegen ($1 s)"],
  // Specific forms first; the general "Saved …", "Deleted …" below would take them otherwise.
  [/^Deleted 1 actor$/, "1 Actor gelöscht"], [/^Deleted (\d+) actors$/, "$1 Actors gelöscht"], [/^Copied (\d+) actors$/, "$1 Actors kopiert"],
  [/^Selected (\d+) actors$/, "$1 Actors ausgewählt"], [/^Kept the simulated placement of (\d+) actors$/, "Simulierte Position von $1 Actors übernommen"],
  [/^Physics set to (\d+) Hz with (\d+) sub-steps for the robot \(World Settings\)$/, "Physik auf $1 Hz mit $2 Teilschritten für den Roboter gestellt (Welteinstellungen)"],
  [/^(.+) is the player now - press Play \(Alt\+P\) to control it$/, "%1 ist jetzt der Spieler – drück Spielen (Alt+P), um ihn zu steuern"], [/^(.+) is the player now$/, "%1 ist jetzt der Spieler"],
  [/^Unknown actor type (.+)$/, "Unbekannter Actor-Typ: %1"],
  [/^Imported (.+) and applied it to the selection$/, "Importiert und auf die Auswahl angewendet: %1"], [/^Imported sound "(.+)"$/, "Sound „%1“ importiert"],
  [/^Could not use the sound "(.+?)": (.+)$/, "Der Sound „%1“ ließ sich nicht verwenden: $2", "deep"],
  [/^Could not decode the sound "(.+?)": (.+)$/, "Der Sound „%1“ ließ sich nicht dekodieren: $2", "deep"], [/^Could not decode the sound "(.+)"$/, "Der Sound „%1“ ließ sich nicht dekodieren"],
  [/^The sound "(.+)" is not available$/, "Der Sound „%1“ ist nicht verfügbar"],
  [/^Unknown console command: (.+) \(try help\)$/, "Unbekannter Konsolenbefehl: %1 (versuch help)"],
  [/^Play: (\d+) players \(listen server \+ 1 client\)$/, "Spielen: $1 Spieler (Listen-Server + 1 Client)"],
  [/^Play: (\d+) players \(listen server \+ (\d+) clients\)$/, "Spielen: $1 Spieler (Listen-Server + $2 Clients)"],
  [/^(\d+) fps - (\d+) bodies \((\d+) awake\), (\d+) shapes, (\d+) joints \((\d+) broken\), (\d+) contacts$/, "$1 fps – $2 Körper ($3 wach), $4 Formen, $5 Gelenke ($6 gebrochen), $7 Kontakte"],
  [/^(\d+) fps - (\d+) actors, (\d+) textures$/, "$1 fps – $2 Actors, $3 Texturen"],
  [/^Restore "(.+)" from your last session\?$/, "„%1“ aus deiner letzten Sitzung wiederherstellen?"],
  [/^Hosting room "(.+)" - players join with Play > Join Online Game$/, "Raum „%1“ gehostet – Mitspieler treten über Spielen > Online-Spiel beitreten bei"],
  [/^Joined room "(.+)"$/, "Raum „%1“ beigetreten"], [/^Online play: (.+)$/, "Online spielen: $1", "deep"],
  [/^no game is hosted in room "(.+)" in this browser$/, "in diesem Browser hostet niemand den Raum „%1“"], [/^the relay (.+) is not reachable$/, "das Relay %1 ist nicht erreichbar"],
  [/^nobody hosts room "(.+)" on the relay$/, "auf dem Relay hostet niemand den Raum „%1“"],
  [/^"(.+)" is not a Kern level$/, "„%1“ ist kein Kern-Level"], [/^Packaged (.+) \(([\d.]+) MB\)$/, "Verpackt: %1 ($2 MB)"],
  [/^(.+) is larger than (\d+) MB - shorten or compress it \(OGG \/ MP3\)$/, "%1 ist größer als $2 MB – kürze oder komprimiere die Datei (OGG / MP3)"],
  [/^(.+) is not an audio file this browser can play$/, "%1 ist keine Audiodatei, die dieser Browser abspielen kann"], [/^Imported (.+)$/, "Importiert: %1"],
  [/^The WebGL context could not be restored: (.+)$/, "Der WebGL-Kontext ließ sich nicht wiederherstellen: $1"],
  [/^Kern Studio failed to start: (.+)$/, "Kern Studio konnte nicht starten: $1"], [/^Studio error: (.+)$/, "Studio-Fehler: $1"],
  [/^Missing: (.+)$/, "Fehlt: %1"], [/^(.+) - click to listen, double-click to use on the selection$/, "%1 – klicken zum Anhören, Doppelklick setzt ihn bei der Auswahl ein"],
  [/^Game won: (.*)$/, "Spiel gewonnen: $1", "deep"], [/^Game lost: (.*)$/, "Spiel verloren: $1", "deep"],
  [/^Joint on "(.+)" ignored: the actor has no body$/, "Gelenk an „%1“ ignoriert: der Actor hat keinen Körper"],
  [/^Joint on "(.+)" ignored: the target has no body$/, "Gelenk an „%1“ ignoriert: das Ziel hat keinen Körper"],
  [/^Joint on "(.+)" rejected: (.+)$/, "Gelenk an „%1“ abgelehnt: $2"], [/^Joint on "(.+)" broke$/, "Gelenk an „%1“ gebrochen"],
  [/^Collider of "(.+)" skipped: (.+)$/, "Kollider von „%1“ übersprungen: $2"],
  // HUD: who went down, respawn countdown.
  [/^(.+) down - headshot!$/, "%1 ausgeschaltet – Kopftreffer!"], [/^([^/]+) down$/, "%1 ausgeschaltet"], [/^Respawn in (\d+)$/, "Wiedereinstieg in $1"],
  // Level checks: "Name": problem, and the sounds that do not exist.
  [/^(.+) "(.*)" does not exist \(it is silent\)$/, "$1 „%2“ gibt es nicht (bleibt stumm)", "deep"],
  [/^"(.+)": (.+)$/, "„%1“: $2", "deep"],
  // Viewport info, hints and the status bar's simulation line.
  [/^(\S+) {2}([\d.]+ k?m) wide$/, "$1  $2 breit", true],
  [/^(\d+) fps {2}(\d+) bodies {2}(\d+) contacts {2}step (\d+)$/, "$1 fps  $2 Körper  $3 Kontakte  Schritt $4"],
  [/^(\d+) draw calls {2}(\d+) meshes {2}(\d+)k triangles$/, "$1 Draw Calls  $2 Meshes  $3k Dreiecke"],
  [/^Blueprints: (\d+) native C\+\+ {2}(\d+) compiled {2}(\d+) interpreted$/, "Blueprints: $1 als C++  $2 kompiliert  $3 interpretiert"],
  [/^Flying · WASD move · Q\/E down\/up · wheel speed (\S*) · Shift faster · Z\/C zoom$/, "Fliegen · WASD bewegen · Q/E runter/hoch · Mausrad Tempo $1 · Umschalt schneller · Z/C Zoom"],
  [/^(Server|Client) · (\d+) players? · ([\d.]+) ms · ([\d.]+)% loss · (.+)$/, "$1 · $2 Spieler · $3 ms · $4 % Verlust · $5"],
  // Undo history: the step's own label is translated too.
  [/^Undo (.+) \(Ctrl\+Z\)$/, "Rückgängig: $1 (Strg+Z)", "deep"], [/^Redo (.+) \(Ctrl\+Y\)$/, "Wiederholen: $1 (Strg+Y)", "deep"],
  [/^Undo (.+)$/, "Rückgängig: $1", "deep"], [/^Redo (.+)$/, "Wiederholen: $1", "deep"], [/^History: (.+)$/, "Verlauf: $1", "deep"],
  [/^Open (.+)$/, "%1 öffnen"], [/^Edit ([a-z][A-Za-z0-9]*)$/, "„%1“ ändern"],
  [/^Add ([a-z][A-Za-z0-9]*)$/, "Komponente „%1“ hinzufügen"], [/^Remove ([a-z][A-Za-z0-9]*)$/, "Komponente „%1“ entfernen"],
  [/^(Collider|Constraint) (\d+)$/, "$1 $2", true],  // the second, third... collider or joint of an actor
  [/^(\d+) actors$/, "$1 Actors"], [/^(\d+) actors \((\d+) selected\)$/, "$1 Actors ($2 ausgewählt)"], [/^(\d+) of (\d+) selected$/, "$1 von $2 ausgewählt"],
  [/^Saved (.+)$/, "Gespeichert: $1"], [/^Opened (.+)$/, "Geöffnet: $1"], [/^Deleted (.+)$/, "Gelöscht: $1"], [/^Copied (.+)$/, "Kopiert: $1"],
  [/^New level: (.+)$/, "Neues Level: $1"], [/^Physics set to (.+)$/, "Physik: $1"],
  [/^Reopened "(.+)", where you worked last time$/, "„$1“ wieder geöffnet, wo du zuletzt warst"],
  [/^Kept the simulated placement of (.+)$/, "Simulierte Position übernommen: $1"], [/^Packaging (.+)$/, "Verpacke $1"],
  [/^Saving failed: (.+)$/, "Speichern fehlgeschlagen: $1"], [/^Opening failed: (.+)$/, "Öffnen fehlgeschlagen: $1"], [/^Packaging failed: (.+)$/, "Verpacken fehlgeschlagen: $1"],
  [/^Unknown console command: (.+)$/, "Unbekannter Konsolenbefehl: $1"], [/^Camera speed (\d+)$/, "Kamerageschwindigkeit $1"], [/^Grid snap (.+)$/, "Raster $1"],
  [/^Speed (.+)$/, "Tempo $1"],
  [/^(\d+) Players \(listen server\)$/, "$1 Spieler (Listen-Server)"], [/^Attach to (.+)$/, "Anhängen an $1"],
  [/^Jump to bookmark (\d)$/, "Zu Lesezeichen $1 springen"], [/^Set bookmark (\d)$/, "Lesezeichen $1 setzen"],
  [/^(\d+) bodies · (\d+) awake · (\d+) joints · (\d+) contacts$/, "$1 Körper · $2 wach · $3 Gelenke · $4 Kontakte"],
  [/^(\d+) bodies · (\d+) awake · (\d+) joints \((\d+) broken\) · (\d+) contacts$/, "$1 Körper · $2 wach · $3 Gelenke ($4 gebrochen) · $5 Kontakte"],
  // Only when the named part is a known phrase ("Add Point Light"), never half-translated.
  [/^Add (.+)$/, "$1 hinzufügen", true], [/^Remove (.+)$/, "$1 entfernen", true],
  [/^(.+) - drag into a viewport or click$/, "$1 – in einen Viewport ziehen oder anklicken", true],
  [/^(.+) \(([^()]*)\)$/, "$1 ($2)", true],  // a field's tooltip with its unit: "Friction (N)"
];

// A text made only of keys ("F  /  End", "H  /  Shift+H  /  Ctrl+H"): the key names follow the keyboard.
const I18N_KEYS = /^(?:(?:Ctrl|Shift|Alt|Space|Delete|End|Esc|F\d{1,2}|[A-Z0-9]|\d\.\.\d)(?:\s*[+\/,]\s*|\s+|$))+$/;

const I18N_ATTRS = ["title", "placeholder", "aria-label"];
// What the user wrote or the engine prints stays as it is.
const I18N_SKIP = "input, textarea, select, #log, #outliner .label, #levelName, #console, #logicEditor, [data-i18n-skip], script, style, svg, code, pre";

/** The German phrase for `s` (or `s` itself): exact phrases, then the patterns. */
export function tr(s) {
  if (I18N_LANG !== "de" || !s) return s;
  const key = s.trim();
  if (!key) return s;
  let out = I18N_DE[key];
  if (out === undefined) {
    for (const [re, rep, known] of I18N_PATTERNS) {
      const m = key.match(re);
      if (!m) continue;
      if (known === true && I18N_DE[m[1]] === undefined) continue;
      // The variable part is translated too when it is a known phrase ("Add Point Light");
      // "deep" patterns translate it like any other text ("Undo Edit friction", a status inside a status).
      // %1 keeps the part as it is: actor, room, file and sound names.
      out = rep.replace(/([$%])(\d)/g, (_, k, i) => m[+i] === undefined ? "" : k === "%" ? m[+i] : known === "deep" ? tr(m[+i]) : I18N_DE[m[+i]] ?? m[+i]);
      break;
    }
  }
  // Shortcuts as German keyboards label them: Strg, Umschalt, Leertaste, Entf, Ende.
  if (out === undefined && (/^(Ctrl|Shift|Alt)\+/.test(key) || (I18N_KEYS.test(key) && /\b(Ctrl|Shift|Space|Delete|End)\b/.test(key))))
    out = trKeys(key);
  if (out === undefined || out === key) return s;
  return s.replace(key, out);
}

/** A shortcut as German keyboards label it (Strg+D, Entf) - for a menu's shortcut column, where "Delete" is the key,
 *  not the menu entry. */
function trKeys(key) {
  return key.replace(/\bCtrl\b/g, "Strg").replace(/\bShift\b/g, "Umschalt").replace(/\bSpace\b/g, "Leertaste").replace(/\bDelete\b/g, "Entf").replace(/\bEnd\b/g, "Ende");
}

function i18nSkipped(el) {
  return !el || el.closest?.(I18N_SKIP) != null;
}

function i18nText(node) {
  const v = node.nodeValue;
  if (!v || !/[A-Za-z]/.test(v)) return;
  if (i18nSkipped(node.parentElement)) return;
  const out = node.parentElement?.matches?.(".mi > .k") ? (I18N_LANG === "de" ? trKeys(v) : v) : tr(v);
  if (out !== v) node.nodeValue = out;
}

function i18nAttrs(el) {
  if (i18nSkipped(el) && !(el.matches?.("input, textarea") && el.closest?.("#log, #outliner .label, [data-i18n-skip]") == null)) return;
  for (const a of I18N_ATTRS) {
    const v = el.getAttribute?.(a);
    if (v) { const out = tr(v); if (out !== v) el.setAttribute(a, out); }
  }
}

function i18nWalk(root) {
  if (root.nodeType === Node.TEXT_NODE) { i18nText(root); return; }
  if (root.nodeType !== Node.ELEMENT_NODE) return;
  i18nAttrs(root);
  const it = document.createTreeWalker(root, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_TEXT);
  for (let n = it.nextNode(); n; n = it.nextNode()) {
    if (n.nodeType === Node.TEXT_NODE) i18nText(n);
    else i18nAttrs(n);
  }
}

/** Sets the interface language ("de" or "en"), remembers it on this device and reloads the page. */
export function setLanguage(lang) {
  try { localStorage.setItem(I18N_KEY, lang); } catch { /* storage blocked */ }
  const u = new URL(location.href);
  u.searchParams.delete("lang");
  location.replace(u.href);
}

let i18nStarted = false;
/** Starts translating the page (German browsers only); safe to call more than once. */
export function localizePage() {
  if (I18N_LANG !== "de" || i18nStarted || typeof document === "undefined") return;
  i18nStarted = true;
  document.documentElement.lang = "de";
  const run = () => {
    i18nWalk(document.body);
    new MutationObserver(records => {
      for (const r of records) {
        if (r.type === "characterData") i18nText(r.target);
        else if (r.type === "attributes") i18nAttrs(r.target);
        else for (const n of r.addedNodes) i18nWalk(n);
      }
    }).observe(document.body, {subtree: true, childList: true, characterData: true, attributes: true, attributeFilter: I18N_ATTRS});
  };
  if (document.body) run(); else addEventListener("DOMContentLoaded", run, {once: true});
}


export const POINTER = {down: 0, move: 1, up: 2, cancel: 3, wheel: 4, leave: 5};

/** Thin wrapper over kern/src/studio/api.cpp. */
const AO_QUALITIES = ["low", "medium", "high", "ultra"];
/** PCF taps for the sun's shadow: phones 4 (3x3 kernel), desktop 9 (5x5). ?shadowFilter=1|4|9 overrides. */
function defaultShadowFilter() {
  const q = typeof location === "object" ? +new URLSearchParams(location.search).get("shadowFilter") : 0;
  if (q === 1 || q === 4 || q === 9) return q;
  return typeof matchMedia === "function" && matchMedia("(pointer: coarse)").matches ? 4 : 9;
}
/** Phones: medium at half resolution; desktop: high at full resolution. ?ao=off|low|medium|high|ultra and ?aoRes=half|full override. */
function defaultAmbientOcclusion() {
  const coarse = typeof matchMedia === "function" && matchMedia("(pointer: coarse)").matches;
  const o = coarse ? {quality: "medium", fullResolution: false} : {quality: "high", fullResolution: true};
  const q = typeof location === "object" ? new URLSearchParams(location.search) : null;
  const ao = q?.get("ao"), res = q?.get("aoRes");
  if (ao === "off") o.enabled = false;
  else if (AO_QUALITIES.includes(ao)) o.quality = ao;
  if (res === "half" || res === "full") o.fullResolution = res === "full";
  return o;
}


/** The networks Kern trained itself (kern/policies/, docs/lehrer.md); all others are Pollen's. */
const KERN_POLICIES = new Set(["play.onnx", "velocity_hd1910.onnx", "velocity_hd1910-chris.onnx", "standup_hd1910.onnx", "standup_hd1910_heavy.onnx", "velstand_hd1910.onnx"]);  // (a robot's own: game::walker_network_files)  // (jump.onnx: not shipped until trained again, kern/policies/README.md)

/** Where the networks lie beside the page: the repository's own copies for its pages, the site's folders else. */
const POLICY_BASES = () => /\/kern\/web\/studio\//.test(location.pathname) ? ["../../third_party/microduck/", "../../policies/"]
  : /\/generated\/[^/]*$/.test(location.pathname) ? ["../kern/third_party/microduck/", "../kern/policies/"] : ["microduck/", "policies/"];
/** A network the page carries itself (KERN_NETWORKS, file -> base64): the built duck's in the editor's single file, those of
 *  its level's ducks in a packaged game. Both play from file://, where nothing lies beside them. */
const carriedNetwork = file => {
  const text = globalThis.KERN_NETWORKS?.[file];
  return text ? Uint8Array.from(atob(text), c => c.charCodeAt(0)) : null;
};

export class StudioEngine {
  constructor(kern) {
    this.kern = kern;
    this.e = kern.exports;
  }
  withStrings(strings, fn) {
    const enc = this.kern.encoder, ptrs = [], args = [];
    try {
      for (const s of strings) {
        const bytes = enc.encode(s), p = bytes.length ? this.e.kern_alloc(bytes.length) : 0;
        if (bytes.length) this.kern.u8.set(bytes, p);
        ptrs.push(p);
        args.push(p, bytes.length);
      }
      return fn(...args);
    } finally {
      for (const p of ptrs) if (p) this.e.kern_free(p);
    }
  }
  text(ptr) { return ptr ? this.kern.string(ptr, this.e.kern_studio_result_length()) : null; }
  result(ptr) { const t = this.text(ptr); return t == null ? null : JSON.parse(t); }
  init(width, height, playerOnly) {
    if (this.e.kern_studio_init(width, height, playerOnly ? 1 : 0) !== 1) return false;
    this.setAmbientOcclusion(defaultAmbientOcclusion());
    this.e.kern_studio_shadow_filter?.(defaultShadowFilter());
    return true;
  }
  /** {enabled, quality: "low"|"medium"|"high"|"ultra", fullResolution, radius} */
  setAmbientOcclusion({enabled = true, quality = "medium", fullResolution = false, radius = 0} = {}) {
    const q = Math.max(0, AO_QUALITIES.indexOf(quality));
    this.e.kern_studio_ao_set?.(enabled ? 1 : 0, q, fullResolution ? 0 : 1, radius);
  }
  resize(width, height) { this.e.kern_studio_resize(width, height); }
  frame(time) { this.e.kern_studio_frame(time); }
  revision() { return this.e.kern_studio_revision(); }
  command(obj) { return this.withStrings([JSON.stringify(obj)], (p, n) => this.result(this.e.kern_studio_command(p, n))); }
  state() { return this.result(this.e.kern_studio_state()); }
  status() { return this.result(this.e.kern_studio_status()); }
  takeUi() { return this.result(this.e.kern_studio_take_ui()) || []; }
  key(key, code, down, mods, repeat) {
    return this.withStrings([key, code], (kp, kn, cp, cn) => this.result(this.e.kern_studio_key(kp, kn, cp, cn, down ? 1 : 0, mods, repeat ? 1 : 0)));
  }
  pointer(viewport, type, x, y, {button = 0, buttons = 0, mods = 0, wheel = 0} = {}) {
    return this.result(this.e.kern_studio_pointer(viewport, type, x, y, button, buttons, mods, wheel));
  }
  look(dx, dy) { this.e.kern_studio_look(dx, dy); }
  /** A touch / pen finger in css px of the active viewport; true when the engine's touch controls took it. */
  touch(type, id, x, y, time) { return this.e.kern_studio_touch(type, id, x, y, time) === 1; }
  blur() { this.e.kern_studio_blur(); }
  setViewport(i, x, y, w, h, cssW, cssH, dpr, visible) { this.e.kern_studio_set_viewport(i, x, y, w, h, cssW, cssH, dpr, visible ? 1 : 0); }
  takeAutosave(now) { return this.text(this.e.kern_studio_take_autosave(now)); }
  takeAutosaveDiscard() { return this.e.kern_studio_take_autosave_discard() === 1; }
  dirty() { return this.e.kern_studio_dirty() === 1; }
  textureSource(id) { return this.withStrings([id], (p, n) => this.text(this.e.kern_studio_texture_source(p, n))); }
  texturePixels(id, width, height, rgba) {
    const ptr = this.e.kern_alloc(Math.max(4, rgba.length));
    try {
      this.kern.u8.set(rgba, ptr);
      return this.withStrings([id], (p, n) => this.e.kern_studio_texture_pixels(p, n, width, height, ptr));
    } finally {
      this.e.kern_free(ptr);
    }
  }
  /** Loads the robot's policy set (microduck/<file>.onnx next to the page; the dev page reads the
   *  repository's copy, so does the repository's single-file build in generated/) and Kern's own
   *  trained networks (policies/<file>.onnx: jump.onnx, play.onnx, docs/lehrer.md). A file that fails is fetched again later; until then the move it
   *  drives is unavailable (the duck stands and says why). */
  async loadPolicies(bases = POLICY_BASES()) {
    // What the page carries itself is there at once - before the first Play, and without a host.
    if (globalThis.KERN_NETWORKS)
      for (const file of this.result(this.e.kern_studio_pending_policies()) || []) { const own = carriedNetwork(file); if (own) this.registerPolicy(file, own); }
    if (this.policiesLoading) return this.policiesLoading;
    // A file that failed is asked for again later (5 s, 10 s, 20 s ... at most every minute).
    const retry = this.policyRetry ??= new Map(), now = Date.now();
    const files = (this.result(this.e.kern_studio_pending_policies()) || []).filter(f => !retry.has(f) || retry.get(f).at <= now);
    if (!files.length) return;
    for (const f of files) retry.set(f, {at: Infinity, n: retry.get(f)?.n ?? 0});
    this.policiesLoading = Promise.all(files.map(async file => {
      const bytes = await this.networkBytes(file, bases);
      if (bytes && this.registerPolicy(file, bytes)) return true;
      const n = retry.get(file).n + 1;
      retry.set(file, {at: Date.now() + Math.min(60000, 5000 * 2 ** (n - 1)), n});
      console.warn("Kern: robot policy " + file + " not loaded, trying again in " + Math.round(Math.min(60000, 5000 * 2 ** (n - 1)) / 1000) + " s");
      return false;
    })).finally(() => { this.policiesLoading = null; });
    return this.policiesLoading;
  }
  /** The bytes of one network: the page's own copy, else the file beside the page. null: neither is there. */
  async networkBytes(file, bases = POLICY_BASES()) {
    const own = carriedNetwork(file);
    if (own) return own;
    // Kern's own networks live in policies/, Pollen's in microduck/ (no request that must fail).
    for (const base of bases.filter(b => /policies\/$/.test(b) === KERN_POLICIES.has(file))) {
      try {
        // (revalidated, never the HTTP cache's copy: a release that changes a network must not
        // meet last release's file - every page plays the networks of its own build)
        const r = await fetch(base + file, {cache: "no-cache"});
        if (r.ok) return new Uint8Array(await r.arrayBuffer());
      } catch { /* next base */ }
    }
    return null;
  }
  /** Hands one network (ONNX bytes) to the engine under `file`; true when it took it. */
  registerPolicy(file, bytes) {
    const ptr = this.e.kern_alloc(Math.max(4, bytes.length));
    try {
      this.kern.u8.set(bytes, ptr);
      return this.withStrings([file], (p, n) => this.e.kern_studio_load_policy(p, n, ptr, bytes.length)) === 1;
    } finally {
      this.e.kern_free(ptr);
    }
  }
  /** Decodes the level's texture images (data URLs) into RGBA for the engine. */
  pollTextures(maxSide = 2048) {
    this.decoding ??= new Set();
    const ids = this.result(this.e.kern_studio_pending_textures()) || [];
    for (const id of ids) {
      if (this.decoding.has(id)) continue;
      this.decoding.add(id);
      const img = new Image();
      img.onload = () => {
        this.decoding.delete(id);
        const scale = Math.min(1, maxSide / Math.max(img.naturalWidth, img.naturalHeight));
        const c = document.createElement("canvas");
        c.width = Math.max(1, Math.round(img.naturalWidth * scale));
        c.height = Math.max(1, Math.round(img.naturalHeight * scale));
        const ctx = c.getContext("2d", {willReadFrequently: true});
        ctx.drawImage(img, 0, 0, c.width, c.height);
        this.texturePixels(id, c.width, c.height, ctx.getImageData(0, 0, c.width, c.height).data);
      };
      img.onerror = () => { this.decoding.delete(id); this.texturePixels(id, 0, 0, new Uint8Array(4)); };
      img.src = this.textureSource(id);
    }
  }
  // ---- audio ----
  audioInit(rate) { return this.e.kern_studio_audio_init(rate) === 1; }
  /** Renders queued built-in sounds for about `ms`; true when none is left. */
  audioPrepare(ms) { return this.e.kern_studio_audio_prepare(ms) === 1; }
  /** Interleaved stereo PCM of the next `frames` frames (a copy). */
  audioRender(frames) {
    const ptr = this.e.kern_studio_audio_render(frames);
    if (!ptr) return new Float32Array(frames * 2);
    return new Float32Array(this.kern.memory.buffer, ptr, frames * 2).slice();
  }
  soundSource(id) { return this.withStrings([id], (p, n) => this.text(this.e.kern_studio_sound_source(p, n))); }
  soundPcm(id, pcm, frames, channels, rate) {
    const ptr = this.e.kern_alloc(Math.max(4, pcm.length * 4));
    try {
      new Float32Array(this.kern.memory.buffer, ptr, pcm.length).set(pcm);
      return this.withStrings([id], (p, n) => this.e.kern_studio_sound_pcm(p, n, ptr, frames, channels, rate)) === 1;
    } finally {
      this.e.kern_free(ptr);
    }
  }
  soundFailed(id, reason) { this.withStrings([id, reason || ""], (p, n, rp, rn) => this.e.kern_studio_sound_failed(p, n, rp, rn)); }
  /** Decodes the level's imported sounds (data URLs) with Web Audio for the engine's mixer. */
  pollSounds(audio) {
    if (!audio?.context) return;
    this.soundDecoding ??= new Set();
    const ids = this.result(this.e.kern_studio_pending_sounds()) || [];
    for (const id of ids) {
      if (this.soundDecoding.has(id)) continue;
      this.soundDecoding.add(id);
      const src = this.soundSource(id) || "";
      audio.decode(src).then(d => {
        this.soundDecoding.delete(id);
        if (!this.soundPcm(id, d.pcm, d.frames, d.channels, d.rate)) this.soundFailed(id, "the decoded audio was rejected");
      }, error => {
        this.soundDecoding.delete(id);
        this.soundFailed(id, error?.message || "the browser could not decode it");
      });
    }
  }
  // ---- network ----
  netPush(from, bytes) {
    const ptr = this.e.kern_alloc(Math.max(4, bytes.length));
    try {
      this.kern.u8.set(bytes, ptr);
      this.e.kern_studio_net_push(from, ptr, bytes.length);
    } finally {
      this.e.kern_free(ptr);
    }
  }
  /** The next datagram the engine wants sent ({to, bytes}) or null. */
  netTake() {
    const n = this.e.kern_studio_net_take();
    if (!n) return null;
    const bytes = new Uint8Array(this.kern.memory.buffer, this.e.kern_studio_net_out(), n).slice();
    return {to: this.e.kern_studio_net_out_to(), bytes};
  }
  contextLost() { this.e.kern_studio_context_lost(); }
  contextRestored() { return this.e.kern_studio_context_restored() === 1; }
}

// ---------------------------------------------------------------------------
// Audio output: the engine's C++ mixer renders PCM, KernAudio (kern/web/audio.mjs) moves it to the speakers.

/** Connects the engine's mixer to the speakers; returns the KernAudio (or null without Web Audio). */
export function startAudio(engine) {
  if (!KernAudio.supported()) return null;
  const audio = new KernAudio(frames => engine.audioRender(frames));
  const rate = audio.create();
  if (!rate || !engine.audioInit(rate)) return null;
  // Timer pump: keeps sound flowing when frames are slow (and while the tab is in the background),
  // and renders the level's built-in sounds between frames.
  setInterval(() => { audio.pump(); engine.audioPrepare(5); }, 20);
  return audio;
}

// ---------------------------------------------------------------------------
// Network transport: moves Kern Net datagrams (kern/src/net) between browsers.
// Kern's C++ stack does acks, resends, channels, the handshake and timeouts;
// this only delivers bytes, like UDP would.
//
//   "local"  BroadcastChannel: tabs of this browser on this machine, no server
//   "relay"  WebSocket to tools/net_relay.mjs: players on different machines

const randomPeerId = () => {
  const a = new Uint32Array(2);
  crypto.getRandomValues(a);
  return (a[0] & 0x1fffff) * 4294967296 + a[1] || 1;  // 53-bit, never 0
};

/** Host-side datagram transport for one engine. */
export class KernNet {
  constructor(engine) {
    this.engine = engine;
    this.kind = null;
    this.room = "";
    this.self = 0;
    this.host = 0;
    this.channel = null;
    this.socket = null;
    this.timer = 0;
    this.onstatus = null;
    this.sent = 0;
    this.received = 0;
  }
  get active() { return !!this.kind; }

  /** Opens the transport; resolves with {self, host} (host 0 = this peer hosts). */
  async open({kind = "local", room = "kern", hosting = false, url = ""} = {}) {
    this.close();
    this.kind = kind;
    this.room = room;
    if (kind === "local") {
      this.self = randomPeerId();
      this.channel = new BroadcastChannel("kern-net-" + room);
      this.channel.onmessage = e => this.onLocal(e.data);
      if (hosting) {
        this.host = this.self;
        this.announce = setInterval(() => this.channel?.postMessage({hello: this.self}), 500);
        this.channel.postMessage({hello: this.self});
      } else {
        this.host = await new Promise((resolve, reject) => {
          const done = id => { clearTimeout(t); this.channel.removeEventListener("message", listen); resolve(id); };
          const listen = e => { if (e.data?.hello) done(e.data.hello); };
          const t = setTimeout(() => { this.channel?.removeEventListener("message", listen); reject(Error(`no game is hosted in room "${room}" in this browser`)); }, 4000);
          this.channel.addEventListener("message", listen);
          this.channel.postMessage({who: this.self});
        });
      }
    } else {
      const ws = new WebSocket(url);
      ws.binaryType = "arraybuffer";
      this.socket = ws;
      const hello = await new Promise((resolve, reject) => {
        ws.onerror = () => reject(Error("the relay " + url + " is not reachable"));
        ws.onopen = () => ws.send(JSON.stringify(hosting ? {host: room} : {join: room}));
        ws.onmessage = e => { if (typeof e.data === "string") resolve(JSON.parse(e.data)); };
      });
      if (!hosting && !hello.host) throw Error(`nobody hosts room "${room}" on the relay`);
      this.self = hello.id;
      this.host = hello.host;
      ws.onmessage = e => {
        if (typeof e.data === "string" || e.data.byteLength < 9) return;
        const view = new DataView(e.data);
        const from = view.getUint32(0, true) + view.getUint32(4, true) * 4294967296;
        this.deliver(from, new Uint8Array(e.data, 8));
      };
      ws.onclose = () => this.onstatus?.("The relay closed the connection");
    }
    this.timer = setInterval(() => this.flush(), 8);
    return {self: this.self, host: hosting ? 0 : this.host};
  }

  onLocal(m) {
    if (!m) return;
    if (m.who && this.host === this.self) this.channel.postMessage({hello: this.self});
    if (m.to === this.self && m.data) this.deliver(m.from, new Uint8Array(m.data));
  }

  deliver(from, bytes) {
    this.received++;
    this.engine.netPush(from, bytes);
  }

  /** Sends what the engine queued (called from a timer and every frame). */
  flush() {
    if (!this.kind) return;
    for (let guard = 0; guard < 256; guard++) {
      const d = this.engine.netTake();
      if (!d) break;
      this.sent++;
      if (this.channel) this.channel.postMessage({from: this.self, to: d.to, data: d.bytes.buffer}, [d.bytes.buffer]);
      else if (this.socket?.readyState === 1) {
        const out = new Uint8Array(8 + d.bytes.length);
        const view = new DataView(out.buffer);
        view.setUint32(0, d.to % 4294967296, true);
        view.setUint32(4, Math.floor(d.to / 4294967296), true);
        out.set(d.bytes, 8);
        this.socket.send(out);
      }
    }
  }

  close() {
    clearInterval(this.timer);
    clearInterval(this.announce);
    this.channel?.close();
    this.socket?.close();
    this.channel = this.socket = null;
    this.kind = null;
    this.host = this.self = 0;
  }
}

/** Opens the network for an engine and hosts or joins (shared by the editor and packaged games). */
export async function openNetwork(engine, net, {host, room = "kern", relay = ""}) {
  const r = await net.open({kind: relay ? "relay" : "local", room, hosting: host, url: relay});
  engine.command({cmd: "netAddress", self: r.self});
  return host ? engine.command({cmd: "netHost"}) : engine.command({cmd: "netJoin", server: r.host});
}

export const modifiers = e => (e.shiftKey ? 1 : 0) | (e.ctrlKey || e.metaKey ? 2 : 0) | (e.altKey ? 4 : 0);

export const toBase64 = bytes => {
  let s = "";
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode.apply(null, bytes.subarray(i, i + 0x8000));
  return btoa(s);
};

export const escHtml = s => String(s ?? "").replace(/[&<>"']/g, c => ({"&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;"}[c]));

/**
 * Gamepad (Xbox layout, browser "standard" mapping): sticks, triggers and buttons
 * go to the engine every frame while a pad is connected. Kern applies dead zones,
 * response curves and the soldier's aim rates (SpawnCity mapping):
 * left stick move, right stick look, RT fire, LT aim, A jump, B crouch,
 * X reload, Y interact, L3 / LB sprint, Back / View the vehicle camera, Start pause.
 */
export class GamepadInput {
  constructor(engine) { this.engine = engine; this.connected = false; this.last = ""; }
  poll() {
    const g = readGamepad();  // (the pad in use, read as for every Kern host)
    if (!g) {
      if (this.connected) { this.connected = false; this.last = ""; this.engine.command({cmd: "gamepad", connected: false}); }
      return null;
    }
    const b = i => (g.bits >> i & 1) === 1;
    // (the engine's right stick takes the browser's y axis: down is positive)
    const s = {cmd: "gamepad", connected: true, lx: g.lx, ly: g.ly, rx: g.rx, ry: -g.ry, lt: g.lt, rt: g.rt,
      a: b(0), b: b(1), x: b(2), y: b(3), lb: b(4), rb: b(5), l3: b(10), start: b(9), view: b(8), active: g.active};
    const key = JSON.stringify(s);
    // Sticks at rest and nothing pressed: send once, then stay quiet.
    if (key !== this.last || Math.abs(s.rx) > 0.05 || Math.abs(s.ry) > 0.05) { this.last = key; this.engine.command(s); }
    this.connected = true;
    return g.pad;
  }
}

/** Styles of the engine-drawn touch controls (see TouchOverlay). */
export const TOUCH_STYLE = `.k-touch{position:absolute;inset:0;pointer-events:none;z-index:6;font:700 10px Inter,system-ui,sans-serif;letter-spacing:.05em;text-transform:uppercase;color:#f2f4f7;user-select:none;-webkit-user-select:none}
.k-touch .ts{position:absolute;border-radius:50%;border:1.5px solid rgba(255,255,255,.2);box-sizing:border-box}
.k-touch .ts.live{border-color:rgba(255,255,255,.5)}.k-touch .ts.accent{border-color:#f5b301}
.k-touch .ts i{position:absolute;width:31%;height:31%;border-radius:50%;background:rgba(255,255,255,.16);border:1.5px solid rgba(255,255,255,.42);transform:translate(-50%,-50%);box-sizing:border-box}
.k-touch .ts.live i{background:rgba(255,255,255,.34);border-color:rgba(255,255,255,.75)}
.k-touch .ts span{position:absolute;left:0;right:0;top:-15px;text-align:center;opacity:.5;font-size:9px;white-space:nowrap}
.k-touch .tb{position:absolute;display:grid;place-items:center;border:2px solid rgba(255,255,255,.7);box-sizing:border-box;border-radius:50%;font-size:10px;font-weight:900;text-shadow:0 1px 2px #000;transition:transform .06s}
.k-touch .tb.sq{border-radius:10px}.k-touch .tb.pressed{transform:scale(.94);border-color:#fff;background:#ff7a1acc!important}
.k-touch .tb.on{border-color:#f5b301;color:#f5b301}
.k-touch-on .k-hud-top{top:58px}
.k-touch-on .k-hp,.k-touch-on .k-ammo,.k-touch-on .k-hud-speed{left:auto;right:max(14px,env(safe-area-inset-right));bottom:auto}
.k-touch-on .k-ammo,.k-touch-on .k-hud-speed{top:58px}.k-touch-on .k-hp{top:114px}.k-touch-on .k-ammo b{font-size:30px}
.k-touch .tf{position:absolute;width:46px;height:46px;margin:-23px 0 0 -23px;border-radius:50%;border:2px solid rgba(255,138,106,.8);box-shadow:0 0 12px rgba(255,90,60,.5)}`;

/**
 * Draws the touch controls the engine lays out and drives (status.touch, see
 * kern/game/touch.h): sticks, buttons and the firing finger. Purely visual; the
 * fingers go to the engine (StudioEngine.touch).
 */
export class TouchOverlay {
  constructor(parent) {
    this.el = document.createElement("div");
    this.el.className = "k-touch";
    this.el.hidden = true;
    this.key = "";
    parent.appendChild(this.el);
  }
  attach(parent) {
    if (this.el.parentNode === parent) return;
    this.el.parentNode?.classList.remove("k-touch-on");
    parent.appendChild(this.el);
  }
  update(t) {
    // The parent knows the corners belong to the thumbs (the HUD moves up, see TOUCH_STYLE).
    this.el.parentNode?.classList.toggle("k-touch-on", !!t);
    if (!t) { if (!this.el.hidden) { this.el.hidden = true; this.key = ""; } return; }
    this.el.hidden = false;
    const key = JSON.stringify(t);
    if (key === this.key) return;
    this.key = key;
    const px = v => `${Math.round(v)}px`;
    const stick = (s, id) => `<div class="ts${s.live ? " live" : ""}${s.accent ? " accent" : ""}" data-stick="${id}" style="left:${px(s.x)};top:${px(s.y)};width:${px(s.size)};height:${px(s.size)}">` +
      `<span>${escHtml(s.label)}</span><i style="left:${50 + 31 * s.kx}%;top:${50 + 31 * s.ky}%"></i></div>`;
    let html = stick(t.move, "move") + stick(t.look, "look");
    for (const b of t.buttons)
      html += `<div class="tb${b.round ? "" : " sq"}${b.pressed ? " pressed" : ""}${b.on ? " on" : ""}" data-touch="${escHtml(b.id)}" style="left:${px(b.x)};top:${px(b.y)};width:${px(b.w)};height:${px(b.h)};background:${b.color}b8">${escHtml(b.label)}</div>`;
    if (t.fire) html += `<div class="tf" style="left:${px(t.fireX)};top:${px(t.fireY)}"></div>`;
    this.el.innerHTML = html;
  }
}

/**
 * Tells the engine what device this is and which one the player uses right now
 * (SpawnCity's rules, decided in C++: touch switches to the touch layout, a mouse
 * only on fine-pointer devices, any key to desktop), plus the safe-area insets.
 * Returns {onDevice, onKey} for the host's BrowserInput (which sees the devices).
 */
export function watchInputDevice(engine) {
  const mq = q => matchMedia(q).matches;
  const probe = document.createElement("div");
  probe.style.cssText = "position:fixed;left:0;top:0;visibility:hidden;pointer-events:none;padding:env(safe-area-inset-top,0px) env(safe-area-inset-right,0px) env(safe-area-inset-bottom,0px) env(safe-area-inset-left,0px)";
  document.body.appendChild(probe);
  const safe = () => { const c = getComputedStyle(probe); return [c.paddingLeft, c.paddingTop, c.paddingRight, c.paddingBottom].map(v => parseFloat(v) || 0); };
  const platform = () => engine.command({cmd: "device", safe: safe(),
    platform: {fine: mq("(hover: hover) and (pointer: fine)"), coarse: mq("(pointer: coarse)"), touchPoints: navigator.maxTouchPoints || 0}});
  platform();
  addEventListener("resize", platform);
  addEventListener("orientationchange", platform);
  // (a moving mouse only matters while the touch layout is up: the engine is asked then)
  let touch = mq("(pointer: coarse)");
  return {
    onDevice(kind) {
      if (kind === "mousemove") {
        if (!touch) return;
        engine.command({cmd: "device", event: "mousemove"});
        touch = engine.status()?.input?.device === "touch";
        return;
      }
      touch = kind === "touch";
      engine.command({cmd: "device", event: kind});
    },
    onKey() { touch = false; },
  };
}

/**
 * Routes a viewport's touch / pen pointers to the engine's touch controls.
 * `pos(e)` gives css px in the viewport; returns true when the event was used.
 */
export function routeTouch(engine, type, e, pos) {
  if (e.pointerType === "mouse") return false;
  if (type === POINTER.move) {
    let used = false;
    for (const c of e.getCoalescedEvents?.() || [e]) { const [x, y] = pos(c); used = engine.touch(type, c.pointerId, x, y, c.timeStamp) || used; }
    return used;
  }
  const [x, y] = pos(e);
  return engine.touch(type, e.pointerId, x, y, e.timeStamp);
}

/**
 * Keeps a networked game running while its tab is in the background: browsers
 * pause requestAnimationFrame there (and throttle timers), which would freeze
 * a host and time out its players. A worker's timer keeps ticking; `tick` runs
 * only while the page is hidden.
 */
export function backgroundTicker(tick, ms = 16) {
  let worker = null;
  try {
    const src = `setInterval(() => postMessage(0), ${ms});`;
    worker = new Worker(URL.createObjectURL(new Blob([src], {type: "text/javascript"})));
    worker.onmessage = () => { if (document.hidden) tick(performance.now()); };
  } catch { /* workers unavailable: background tabs pause */ }
  return worker;
}

/** "83.4" -> "1:23.4" */
export function formatTime(seconds) {
  if (!(seconds >= 0)) return "-";
  const m = Math.floor(seconds / 60), s = seconds - m * 60;
  return m ? `${m}:${s.toFixed(1).padStart(4, "0")}` : `${s.toFixed(1)}`;
}

/**
 * HUD markup shared by the editor's Play mode and packaged games:
 * score, pickups, timer, speed and boost, the latest message, and the
 * win / lose banner.
 */
// Music and effects on / off: the two switches at the top right of every game, remembered on this device.
const AUDIO_KEY = "kern.audio";
export const audioPrefs = (() => {
  try { const v = JSON.parse(localStorage.getItem(AUDIO_KEY) || "{}"); return {music: v.music !== false, effects: v.effects !== false}; }
  catch { return {music: true, effects: true}; }
})();
/** Sends the remembered music / effects switches to the engine (call once it runs). */
export function applyAudioPrefs(engine) {
  engine.command({cmd: "audioBus", bus: "music", muted: !audioPrefs.music});
  engine.command({cmd: "audioBus", bus: "effects", muted: !audioPrefs.effects});
}
/** Handles a click in the HUD (the restart button of the win / lose banner). */
export function hudClick(engine, e) {
  if (e.target.closest("[data-hud=restart]")) engine.command({cmd: "restart"});
}
const ICON_MUSIC = `<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M9 18V5l11-2v13" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round"/><circle cx="6.5" cy="18" r="2.5" fill="currentColor"/><circle cx="17.5" cy="16" r="2.5" fill="currentColor"/></svg>`;
const ICON_FX = `<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 9h4l5-4v14l-5-4H4z" fill="currentColor"/><path d="M16.5 8.5a5 5 0 0 1 0 7M19 6a8.5 8.5 0 0 1 0 12" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"/></svg>`;
/**
 * The music and effects switches (top right): one element that stays (the HUD markup is redrawn
 * every frame, a tap needs a button that is still there when the finger lifts). Returns it; the
 * caller shows it while a game plays.
 */
export function mountAudioSwitches(parent, engine) {
  const el = document.createElement("div");
  el.className = "k-audio";
  const make = (id, icon, label) => {
    const b = document.createElement("button");
    b.type = "button";
    b.dataset.audio = id;
    b.title = label;
    b.innerHTML = icon;
    const de = I18N_LANG === "de";
    const show = () => { const on = audioPrefs[id]; b.classList.toggle("off", !on); b.setAttribute("aria-pressed", String(on)); b.setAttribute("aria-label", `${label} ${on ? (de ? "an" : "on") : (de ? "aus" : "off")}`); };
    show();
    // Taps stay on the button: they never reach the game's touch controls or the canvas.
    for (const t of ["pointerdown", "pointerup", "touchstart", "touchend", "mousedown"]) b.addEventListener(t, e => e.stopPropagation());
    b.addEventListener("click", e => {
      e.preventDefault();
      e.stopPropagation();
      audioPrefs[id] = !audioPrefs[id];
      try { localStorage.setItem(AUDIO_KEY, JSON.stringify(audioPrefs)); } catch {}
      applyAudioPrefs(engine);
      show();
    });
    el.appendChild(b);
  };
  make("music", ICON_MUSIC, I18N_LANG === "de" ? "Musik" : "Music");
  make("effects", ICON_FX, I18N_LANG === "de" ? "Effekte" : "Effects");
  parent.appendChild(el);
  return el;
}

export function hudHtml(h) {
  if (!h) return "";
  const parts = [];
  if (h.title) parts.push(`<div class="k-hud-title">${escHtml(h.title)}</div>`);
  const stats = [];
  if (h.pickupsTotal) stats.push(`<div class="k-hud-stat"><b>${h.pickups}<i>/${h.pickupsTotal}</i></b><span>collected</span></div>`);
  stats.push(`<div class="k-hud-stat"><b>${Math.round(h.score)}</b><span>score</span></div>`);
  stats.push(h.remaining >= 0
    ? `<div class="k-hud-stat${h.remaining < 10 ? " k-warn" : ""}"><b>${formatTime(h.remaining)}</b><span>left</span></div>`
    : `<div class="k-hud-stat"><b>${formatTime(h.elapsed)}</b><span>time</span></div>`);
  if (h.best > 0) stats.push(`<div class="k-hud-stat"><b>${formatTime(h.best)}</b><span>best</span></div>`);
  parts.push(`<div class="k-hud-stats">${stats.join("")}</div>`);
  let html = "";
  // Boost in the low interior view: streaks rush past the edges of the view.
  if (h.boosting && h.interior && h.status === "playing")
    html += `<div class="k-streaks" style="--a:${Math.round((h.elapsed * 997) % 360)}deg"></div>`;
  html += `<div class="k-hud-top">${parts.join("")}</div>`;
  if (h.soldier) html += soldierHtml(h.soldier, h.status === "playing");
  else if (h.player) {
    const kmh = Math.round(h.speed * 3.6);
    html += `<div class="k-hud-speed"><b>${kmh}</b><span>km/h</span>` +
      (h.boost >= 0 ? `<div class="k-hud-boost"><div style="width:${Math.round(h.boost * 100)}%"></div></div>` : "") + `</div>`;
  }
  if (h.message && h.messageAge < 3.5 && h.status === "playing")
    html += `<div class="k-hud-message" style="opacity:${Math.min(1, (3.5 - h.messageAge) * 1.5).toFixed(2)}">${escHtml(h.message)}</div>`;
  if (h.status === "won" || h.status === "lost")
    html += `<div class="k-hud-banner k-${h.status}"><div>${h.status === "won" ? "Victory" : "Game over"}</div>` +
      `<small>${escHtml(h.message || "")}</small><button type="button" data-hud="restart">Play again</button><em>R to restart</em></div>`;
  return html;
}

/** First-person shooter HUD: crosshair sized by the spread, hit marker, health, ammo, damage direction. */
function soldierHtml(f, playing) {
  let html = "";
  const tanHalf = Math.tan((f.fov || 60) * Math.PI / 360);
  // Crosshair gap: the spread cone's radius on screen (vh), plus a little room.
  const gap = Math.min(18, 50 * Math.tan(f.spread * Math.PI / 180) / tanHalf + 0.6).toFixed(2);
  if (f.respawnIn < 0 && playing) {
    html += f.aiming ? `<div class="k-xh k-xh-dot"></div>`
      : `<div class="k-xh" style="--g:${gap}vh"><i class="k-xh-t"></i><i class="k-xh-b"></i><i class="k-xh-l"></i><i class="k-xh-r"></i><i class="k-xh-c"></i></div>`;
    if (f.hitAge < 0.28) html += `<div class="k-hit${f.hitKill ? " k-kill" : f.hitHead ? " k-head" : ""}" style="opacity:${(1 - f.hitAge / 0.28).toFixed(2)}"><i></i><i></i><i></i><i></i></div>`;
  }
  if (f.damageAge < 1.2) {
    const a = Math.max(0, 1 - f.damageAge / 1.2);
    html += `<div class="k-dmg" style="opacity:${(a * 0.85).toFixed(2)}"></div>`;
    html += `<div class="k-dmg-dir" style="transform:translate(-50%,-50%) rotate(${(-f.damageYaw).toFixed(0)}deg);opacity:${a.toFixed(2)}"><i></i></div>`;
  }
  const hp = Math.max(0, f.health), max = Math.max(1, f.maxHealth);
  html += `<div class="k-hp${hp / max < 0.3 ? " k-low" : ""}"><b>${Math.ceil(hp)}</b><div class="k-hp-bar"><div style="width:${Math.round(100 * hp / max)}%"></div>` +
    (f.armor > 0 ? `<div class="k-armor" style="width:${Math.round(100 * Math.min(1, f.armor / max))}%"></div>` : "") + `</div></div>`;
  if (f.ammo >= 0) {
    html += `<div class="k-ammo${f.ammo === 0 ? " k-empty" : ""}"><b>${f.ammo}</b><span>/ ${f.reserve}</span>` +
      (f.reload >= 0 ? `<div class="k-reload"><div style="width:${Math.round(f.reload * 100)}%"></div></div><em>Reloading</em>`
        : f.ammo === 0 ? `<em>${f.reserve > 0 ? "R / X to reload" : "No ammo"}</em>` : "") + `</div>`;
  }
  if (f.respawnIn >= 0) html += `<div class="k-respawn"><div>Down</div><small>Respawn in ${Math.ceil(f.respawnIn)}</small></div>`;
  return html;
}

export const HUD_STYLE = `.k-hud{position:absolute;inset:0;pointer-events:none;color:#f4f7fb;font:500 13px/1.25 system-ui,-apple-system,"Segoe UI",sans-serif;text-shadow:0 1px 3px rgba(0,0,0,.55);font-variant-numeric:tabular-nums}
.k-hud-top{position:absolute;left:18px;top:16px;display:flex;flex-direction:column;gap:8px}
.k-hud-title{font-size:12px;letter-spacing:.14em;text-transform:uppercase;opacity:.8}
.k-hud-stats{display:flex;gap:18px}
.k-hud-stat b{display:block;font-size:26px;font-weight:700;letter-spacing:-.01em}
.k-hud-stat b i{font-style:normal;opacity:.55;font-size:17px}
.k-hud-stat span{font-size:10px;letter-spacing:.12em;text-transform:uppercase;opacity:.65}
.k-hud-stat.k-warn b{color:#ff8f6b}
.k-hud-speed{position:absolute;right:20px;bottom:18px;text-align:right}
.k-audio{position:absolute;top:max(10px,env(safe-area-inset-top));right:max(10px,env(safe-area-inset-right));display:flex;gap:8px;pointer-events:auto;z-index:20;touch-action:manipulation}.k-audio[hidden]{display:none}
.k-audio button{width:40px;height:40px;padding:9px;border-radius:50%;border:1.5px solid rgba(255,255,255,.55);background:rgba(10,14,20,.45);color:#fff;cursor:pointer;position:relative}
.k-audio button svg{width:100%;height:100%;display:block}
.k-audio button.off{opacity:.55}.k-audio button.off::after{content:"";position:absolute;left:8px;right:8px;top:50%;height:2px;background:#ff6a5a;transform:rotate(-45deg)}
.k-hud-speed b{font-size:34px;font-weight:700}
.k-hud-speed span{margin-left:4px;font-size:11px;opacity:.7;letter-spacing:.1em;text-transform:uppercase}
.k-streaks{position:absolute;inset:0;pointer-events:none;background:repeating-conic-gradient(from var(--a) at 50% 46%,rgba(255,255,255,.0) 0deg 5deg,rgba(220,240,255,.55) 5deg 5.6deg,rgba(255,255,255,0) 5.6deg 11deg);-webkit-mask:radial-gradient(ellipse 70% 62% at 50% 46%,transparent 52%,#000 100%);mask:radial-gradient(ellipse 70% 62% at 50% 46%,transparent 52%,#000 100%);opacity:.55}
.k-hud-boost{width:150px;height:4px;margin-top:6px;margin-left:auto;background:rgba(255,255,255,.18);border-radius:2px;overflow:hidden}
.k-hud-boost div{height:100%;background:linear-gradient(90deg,#4fe3c8,#9ff7e8)}
.k-hud-message{position:absolute;left:50%;top:22%;transform:translateX(-50%);padding:8px 16px;border-radius:999px;background:rgba(8,12,18,.55);font-size:15px;white-space:nowrap}
.k-hud-banner{position:absolute;left:50%;top:42%;transform:translate(-50%,-50%);min-width:280px;padding:22px 30px 18px;border-radius:12px;background:rgba(10,13,19,.82);text-align:center;pointer-events:auto;box-shadow:0 12px 40px rgba(0,0,0,.45)}
.k-hud-banner div{font-size:32px;font-weight:800;letter-spacing:-.01em}
.k-hud-banner.k-won div{color:#7ef0c4}
.k-hud-banner.k-lost div{color:#ff9a7a}
.k-hud-banner.k-paused{pointer-events:none}
.k-hud-banner small{display:block;margin:6px 0 14px;font-size:14px;opacity:.85}
.k-hud-banner button{font:600 14px system-ui,sans-serif;padding:8px 20px;border:0;border-radius:6px;background:#2f7de1;color:#fff;cursor:pointer}
.k-hud-banner em{display:block;margin-top:8px;font-size:11px;font-style:normal;opacity:.55}
.k-xh{position:absolute;left:50%;top:50%;width:0;height:0;--g:1vh;filter:drop-shadow(0 0 1px rgba(0,0,0,.9))}
.k-xh i{position:absolute;background:rgba(255,255,255,.92);border-radius:1px}
.k-xh-t,.k-xh-b{width:2px;height:9px;left:-1px}.k-xh-t{bottom:var(--g)}.k-xh-b{top:var(--g)}
.k-xh-l,.k-xh-r{height:2px;width:9px;top:-1px}.k-xh-l{right:var(--g)}.k-xh-r{left:var(--g)}
.k-xh-c{width:2px;height:2px;left:-1px;top:-1px}
.k-xh-dot{width:4px;height:4px;margin:-2px 0 0 -2px;border-radius:50%;background:rgba(255,255,255,.85)}
.k-hit{position:absolute;left:50%;top:50%;width:0;height:0}
.k-hit i{position:absolute;width:2px;height:10px;background:#fff;left:-1px;top:-5px}
.k-hit i:nth-child(1){transform:rotate(45deg) translateY(-12px)}.k-hit i:nth-child(2){transform:rotate(135deg) translateY(-12px)}
.k-hit i:nth-child(3){transform:rotate(225deg) translateY(-12px)}.k-hit i:nth-child(4){transform:rotate(315deg) translateY(-12px)}
.k-hit.k-head i{background:#ffd34d}.k-hit.k-kill i{background:#ff4d4d;height:14px}
.k-dmg{position:absolute;inset:0;background:radial-gradient(ellipse at center,transparent 55%,rgba(200,20,20,.55) 100%)}
.k-dmg-dir{position:absolute;left:50%;top:50%;width:min(46vh,46vw);height:min(46vh,46vw)}
.k-dmg-dir i{position:absolute;left:50%;top:0;width:60px;height:14px;margin-left:-30px;border-radius:50% 50% 0 0;background:rgba(255,60,50,.85)}
.k-hp{position:absolute;left:20px;bottom:20px;display:flex;align-items:center;gap:10px}
.k-hp b{font-size:30px;font-weight:700;min-width:52px}
.k-hp-bar{position:relative;width:180px;height:8px;border-radius:4px;background:rgba(255,255,255,.18);overflow:hidden}
.k-hp-bar div{position:absolute;left:0;top:0;bottom:0;background:linear-gradient(90deg,#5fe08a,#b5f5c9)}
.k-hp-bar .k-armor{background:#69b7ff;height:3px;top:auto}
.k-hp.k-low b{color:#ff8a7a}.k-hp.k-low .k-hp-bar div:first-child{background:#ff6b5b}
.k-ammo{position:absolute;right:22px;bottom:18px;text-align:right}
.k-ammo b{font-size:38px;font-weight:700}.k-ammo span{margin-left:6px;font-size:16px;opacity:.65}
.k-ammo em{display:block;font-size:11px;font-style:normal;letter-spacing:.1em;text-transform:uppercase;opacity:.8}
.k-ammo.k-empty b{color:#ff8a7a}
.k-reload{width:120px;height:3px;margin:4px 0 2px auto;background:rgba(255,255,255,.2)}.k-reload div{height:100%;background:#fff}
.k-respawn{position:absolute;left:50%;top:40%;transform:translate(-50%,-50%);text-align:center}
.k-respawn div{font-size:34px;font-weight:800;color:#ff8a7a}.k-respawn small{font-size:15px;opacity:.85}`;

export const PLAYER_STYLE = `html,body{margin:0;height:100%;overflow:hidden;background:#0d1015;color:#eef3f8;font:14px system-ui,-apple-system,"Segoe UI",sans-serif;touch-action:none;user-select:none;-webkit-user-select:none}
#gl{position:fixed;inset:0;width:100%;height:100%;display:block;outline:none}
#hud{position:fixed;inset:0;pointer-events:none}
#hint{position:fixed;left:0;right:0;bottom:10px;text-align:center;opacity:.6;font-size:12px;pointer-events:none;text-shadow:0 1px 2px #000}
#error{position:fixed;inset:auto 12px 40px 12px;padding:10px 14px;border-radius:6px;background:#7a1f1f;display:none}
#loading{position:fixed;inset:0;display:grid;place-items:center;font-size:13px;letter-spacing:.2em;text-transform:uppercase;opacity:.6}
#restart{position:fixed;left:max(8px,env(safe-area-inset-left));top:max(8px,env(safe-area-inset-top));width:44px;height:40px;border-radius:10px;border:1.5px solid rgba(255,255,255,.3);background:rgba(10,13,18,.56);color:#fff;font:600 18px system-ui;touch-action:none;z-index:7}
[hidden]{display:none!important}
${HUD_STYLE}
${TOUCH_STYLE}`;

export const PLAYER_BODY = `<canvas id="gl" tabindex="0" aria-label="Game view"></canvas><div id="hud" class="k-hud"></div><div id="loading">Loading</div>
<div id="hint">WASD / arrows move · Space jump · Shift boost · Space lift · X handbrake · double-tap A/D kickflip · C camera · mouse look (click to capture, Esc frees) · P pause · R restart · gamepad supported</div>
<button id="restart" hidden aria-label="Restart">↻</button><div id="error" role="alert"></div>`;

/**
 * Joins ES module sources into one inline module: import lines and export
 * keywords are removed (the sources import each other only by name).
 */
export function inlineModules(...texts) {
  return texts.map(t => t.replace(/^import \{[^}]*\} from "[^"]+";\n/gm, "").replace(/^export (?=(const|let|function|async function|class) )/gm, "")).join("\n");
}

/**
 * Writes a standalone HTML game: engine module (base64), kern.mjs, audio.mjs and this
 * file as one inline module, the level, and the networks its ducks walk on (`networks`: file -> base64).
 * Plays offline from any host.
 */
export function buildGameHtml({sources, wasmBase64, levelText, title, networks = {}}) {
  const code = inlineModules(sources.kern, sources.audio, sources.game).replace(/<\/script/gi, "<\\/script");
  const boot = `\n{const t=id=>document.getElementById(id).textContent;globalThis.KERN_NETWORKS=JSON.parse(t("kern-networks"));` +
    `startGame({base64:t("kern-wasm").trim(),levelText:t("kern-level")}).catch(e=>{const b=document.getElementById("error");b.style.display="block";b.textContent="Game failed to start: "+e.message;console.error(e);});}`;
  const notices = typeof KERN_NOTICES === "string" ? `<!--\nMade with Kern (https://github.com/ChristianHohlfeld/kernengine.de).\n${KERN_NOTICES.replace(/--/g, "- -")}\n-->\n` : "";
  return `<!doctype html>\n${notices}<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">` +
    `<meta name="generator" content="Kern Studio"><title>${escHtml(title || "Kern game")}</title><style>${PLAYER_STYLE}</style></head><body>${PLAYER_BODY}` +
    `<script type="application/json" id="kern-level">${levelText.replace(/</g, "\\u003c")}<\/script>` +
    `<script type="application/json" id="kern-networks">${JSON.stringify(networks)}<\/script>` +
    `<script type="text/plain" id="kern-wasm">${wasmBase64}<\/script>` +
    `<script type="module">${code}${boot}<\/script></body></html>`;
}

/**
 * Plays one level full screen. `levelText` is .klevel JSON (or `template` names
 * a built-in level: orbRun, physicsLab, basic); the wasm comes from `bytes`,
 * `base64` or `url`.
 */
export async function startGame({levelText = null, template = null, bytes = null, base64 = null, url = null, canvas = document.getElementById("gl")} = {}) {
  localizePage();  // German interface on German systems (visual only)
  const kern = await loadKern({bytes, base64, url});
  const engine = new StudioEngine(kern);
  const gl = canvas.getContext("webgl2", {antialias: true, alpha: false, powerPreference: "high-performance"});
  if (!gl) throw Error("WebGL2 is not available in this browser");
  kern.attachContext(canvas, gl);
  const coarse = matchMedia("(pointer:coarse)").matches;
  let dpr = 1;
  const size = () => {
    dpr = Math.min(devicePixelRatio || 1, coarse ? 1.5 : 2);
    const w = Math.max(1, Math.round(canvas.clientWidth * dpr)), h = Math.max(1, Math.round(canvas.clientHeight * dpr));
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; return true; }
    return false;
  };
  size();
  if (!engine.init(canvas.width, canvas.height, true)) throw Error(kern.lastError());
  const audio = startAudio(engine);
  const opened = template ? engine.command({cmd: "new", template}) : engine.command({cmd: "open", text: levelText, name: "game.klevel"});
  engine.loadPolicies().catch(() => {});
  if (!opened?.ok) throw Error(engine.state()?.statusText || "the level could not be loaded");
  const params = new URLSearchParams(location.search);
  const online = params.get("host") ?? params.get("join");
  let net = null;
  if (online != null) {
    net = new KernNet(engine);
    net.flushEveryFrame = true;
    try {
      await openNetwork(engine, net, {host: params.has("host"), room: online || "kern", relay: params.get("relay") || ""});
    } catch (error) {
      net.close();
      net = null;
      document.getElementById("loading").textContent = "Online play failed: " + error.message + " - playing alone";
      engine.command({cmd: "play", mode: "play"});
    }
  } else {
    const started = engine.command({cmd: "play", mode: "play"});
    if (!started?.ok) throw Error(engine.state()?.statusText || "the level has errors");
  }
  const $ = id => document.getElementById(id);
  $("loading").hidden = true;
  const hud = $("hud");
  const overlay = new TouchOverlay(document.body);
  const device = watchInputDevice(engine);
  canvas.addEventListener("webglcontextlost", e => { e.preventDefault(); engine.contextLost(); kern.resetTables(); });
  canvas.addEventListener("webglcontextrestored", () => { kern.attachContext(canvas, gl); engine.contextRestored(); });

  // Mouse: click captures the pointer for mouse look; touch drags orbit the camera.
  // Touch drags look around; only mouse buttons fire and aim (touch has its own buttons).
  // Touch and pen fingers go to the engine's touch controls; the mouse looks (pointer lock) and fires.
  // (The events are read by kern.mjs' BrowserInput, as in every Kern host.)
  const at = e => [e.clientX, e.clientY];
  const sendTouch = (type, e) => engine.pointer(0, type, e.clientX, e.clientY, {button: -1, buttons: e.buttons, mods: modifiers(e), wheel: 0});
  const sendMouse = (type, m, e, extra = {}) => engine.pointer(0, type, m.x, m.y, {button: e.button, buttons: m.buttons, mods: modifiers(e), wheel: 0, ...extra});
  const TOUCH_PHASE = [POINTER.down, POINTER.move, POINTER.up, POINTER.cancel];
  let wasLocked = false;
  const input = new BrowserInput({
    surface: canvas,
    onDown(e) { canvas.focus(); e.preventDefault(); },
    onTouch(phase, e) {
      const type = TOUCH_PHASE[phase];
      if (routeTouch(engine, type, e, at)) return;
      if (type !== POINTER.move || !input.locked) sendTouch(type, e);
    },
    onMouseButton(button, down, m, e) {
      // The mouse looks through pointer lock - not while watching (observer camera: it drags bodies).
      if (e.type === "pointerdown" && !m.locked && !engine.state()?.play?.observing) input.lock();
      if (e.type === "pointermove") e.preventDefault();  // (a second button while one is held)
      sendMouse(down ? POINTER.down : POINTER.up, m, e);
    },
    onMouseMove(m, e) { if (!m.locked) sendMouse(POINTER.move, m, e); },
    onMouseCancel(m, e) { sendMouse(POINTER.cancel, m, e); },
    onWheel(pixels, m, e) { sendMouse(POINTER.wheel, m, e, {button: -1, wheel: pixels}); },
    onLook(dx, dy) { engine.look(dx, dy); },
    // The browser's Escape ends pointer lock without telling the page: pause right away (one press),
    // and the next click into the game resumes and captures the mouse again.
    onLock(locked, {focused}) {
      if (wasLocked && !locked && focused && engine.status()?.hud?.status === "playing") engine.command({cmd: "pause", value: true});
      if (locked) engine.command({cmd: "pause", value: false});
      wasLocked = locked;
    },
    onKey(e, down) {
      if (down) device.onKey();
      const r = engine.key(e.key, e.code, down, modifiers(e), e.repeat);
      if (r?.handled && !(e.code === "Escape")) e.preventDefault();
    },
    onFocus(focused) { if (!focused) engine.blur(); },
    onVisibility(hidden) { if (hidden) engine.command({cmd: "touchRelease"}); },
    onDevice: device.onDevice,
    // No finger left on the screen: nothing can still be held (SpawnCity's ground truth).
    onFingersGone() { engine.command({cmd: "touchRelease"}); },
  });

  const gamepad = new GamepadInput(engine);
  let touchShown = false;
  $("restart").addEventListener("click", () => engine.command({cmd: "restart"}));
  hud.addEventListener("click", e => hudClick(engine, e));
  applyAudioPrefs(engine);
  mountAudioSwitches(hud.parentNode, engine);

  let rectKey = "", hudKey = "", lastTextures = 0;
  const frame = time => {
    size();
    const k = `${canvas.width}x${canvas.height}`;
    if (k !== rectKey) {
      rectKey = k;
      engine.resize(canvas.width, canvas.height);
      engine.setViewport(0, 0, 0, canvas.width, canvas.height, canvas.clientWidth, canvas.clientHeight, dpr, true);
    }
    engine.frame(time);
    engine.takeUi();
    audio?.pump();
    net?.flush();
    if (time - lastTextures > 250) { lastTextures = time; engine.pollTextures(); engine.pollSounds(audio); engine.loadPolicies().catch(() => {}); }
    gamepad.poll();
    const st = engine.status();
    const html = hudHtml(st?.hud) + (st?.paused ? `<div class="k-hud-banner k-paused"><div>Paused</div><small>Click to continue</small></div>` : "");
    if (html !== hudKey) { hudKey = html; hud.innerHTML = html; }
    overlay.update(st?.touch);
    const onTouch = st?.input?.device === "touch";
    if (onTouch !== touchShown) { touchShown = onTouch; $("restart").hidden = !onTouch; $("hint").hidden = onTouch; }
    requestAnimationFrame(frame);
  };
  requestAnimationFrame(frame);
  if (net) backgroundTicker(time => { engine.frame(time); engine.takeUi(); audio?.pump(); net.flush(); });
  canvas.focus();
  const api = {engine, audio, net, get status() { return engine.status(); }, command: c => engine.command(c)};
  window.KernGame = api;
  return api;
}
