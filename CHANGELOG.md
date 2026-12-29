# Änderungen / Changelog

## 1.7.5 (Build 21)

**Datensicherheit**

- **Falsche Daten bei mehreren komprimierten Laufwerken behoben:** Waren auf zwei oder mehr RAM-Laufwerken Daten komprimiert, konnte beim Lesen oder Speichern der Inhalt eines anderen Laufwerks geliefert werden und so auch in ein Image gelangen. Dasselbe war nach dem Aushängen und Wiedereinhängen möglich. **Wer mehrere Laufwerke mit Komprimierung und Image nutzt, sollte wichtige Dateien darauf prüfen.**
- **Ein Image geht nicht mehr verloren, nur weil es gerade nicht geladen werden kann:** Ist die Datei gesperrt oder ihr Speicherort nicht erreichbar, das Laufwerk zu klein, der Arbeitsspeicher knapp oder stammt das Image von einer neueren Version, wird das Laufwerk nicht eingehängt und das Image bleibt unverändert. Nur ein nachweislich beschädigtes Image wird wie bisher beiseitegelegt.
- **Inhalte werden nicht mehr still verworfen:** Kann das Image beim Aushängen, Entfernen oder Beenden nicht gespeichert werden, bleibt das Laufwerk eingehängt, auch bei „trotz offener Dateien“. RamDiskBox fragt dann getrennt und für jedes Laufwerk einzeln, ob der Inhalt wirklich verworfen werden soll. Beim Herunterfahren hält ein Laufwerk, das sich nicht speichern lässt, die anderen nicht mehr auf. Danach steht ein Hinweis am Laufwerk. Auch sonst bleibt ein fehlgeschlagenes Speichern dort sichtbar, bis es wieder gelingt.
- **Zwei Laufwerke können nicht mehr in dasselbe Image speichern**, auch nicht nach dem Ändern des Laufwerksbuchstabens.
- **Volles Laufwerk:** Passt eine Datei beim Überschreiben nicht mehr, bleibt die alte Fassung erhalten.
- **Wenig Arbeitsspeicher:** Lesen, Schreiben, Speichern und Laden melden einen Fehler, statt Nullen zu liefern oder eine halbe Datei zu hinterlassen.
- **Cache verlagern:** RamDiskBox benutzt nur Ordner, die es selbst neu angelegt hat, und entfernt beim Wiederherstellen nur diese. Ordner aus älteren Versionen, für die es keinen Nachweis gibt, bleiben mit einem Hinweis stehen.
- **Setup löscht nur noch eigene Dateien.** Bisher traf das Aufräumen jede Datei im Programmordner, deren Name `.old-` enthielt. Wählt man einen Ordner mit fremden Dateien, legt das Setup darin einen eigenen Unterordner an. Lässt sich vor einer Aktualisierung ein Laufwerk nicht sichern, fragt das Setup nach. Eine stille Installation bricht dann ab, ohne etwas zu ändern.

**Weitere Korrekturen**

- **„Normal“ entfernt Attribute:** „Schreibgeschützt“ und „Versteckt“ blieben auf dem RAM-Laufwerk stehen, wenn ein Programm die Attribute auf „Normal“ setzte.
- **TEMP und TMP** werden einzeln gesichert, samt Werttyp, und genau so wiederhergestellt. Scheitert ein Schritt, bleibt alles wie vorher und die Meldung nennt den Grund. Die Deinstallation weist darauf hin, wenn TEMP oder ein Programm-Cache noch auf ein RAM-Laufwerk zeigt.
- **Einstellungen:** Sehr lange Ordnerlisten und Freigabedaten werden vollständig gelesen, auch im Dialog. Lässt sich die Konfiguration nicht schreiben, gibt es eine Fehlermeldung, und nichts wird halb übernommen. „Benutzer ohne Administratorrechte dürfen RAM-Laufwerke steuern“ wirkt sofort, nicht erst nach einem Neustart des Dienstes.
- **Setup und Aktualisierung:** Das Setup läuft auch durch, wenn TEMP auf dem RAM-Laufwerk liegt. Bisher brach es dann ab, und der Dienst blieb beendet. Scheitert eine Aktualisierung, laufen Dienst und Oberfläche danach wieder. Bricht eine stille Deinstallation ab, ist das jetzt am Exitcode zu erkennen.
- **Gleichzeitige Aufträge** auf denselben Buchstaben oder dasselbe Image kommen sich nicht mehr in die Quere.
- **Die Oberfläche friert nicht mehr ein**, wenn der Dienst gerade nicht antwortet. Ein hängendes Programm an der Schnittstelle blockiert weder andere noch das Beenden.
- **Dienst einrichten und entfernen:** Erfolg wird erst gemeldet, wenn der Dienst wirklich läuft oder beendet ist, auch bei Images, die lange laden. Beim Entfernen von Hand bricht `RamDiskBoxSvc.exe uninstall` ab, wenn dabei Inhalte verloren gingen; `uninstall discard` entfernt trotzdem.
- **Bezeichnung:** Eine Änderung in RamDiskBox ist sofort im Explorer sichtbar und umgekehrt.
- **Offene Dateien:** Das Aushängen meldet keine offenen Dateien mehr, wenn Zugriffe nur abgewiesen wurden, weil eine Datei gerade benutzt wurde. „offen“ in `rdbctl list` zählt jetzt nur Dateien, die ein Programm wirklich geöffnet hat, und nicht mehr solche, die Windows noch im Zwischenspeicher hält.
- **Größen und Intervalle:** Ungültige Angaben wie `nan`, `1e9999`, `-1` oder `30min` werden abgelehnt. Krumme Größen wie 16,5 MB bleiben beim Bearbeiten genau erhalten.
- **Liste:** Der Dialog „Cache verlagern“ zeigt auch im hellen Design saubere Spaltenlinien, und die ausgewählte Zeile hat dort auch rechts einen Rand. Bei knappem Speicher bleibt die Liste nicht mehr leer.
- **Spalten ziehen:** War das Fenster zu schmal für alle Spalten, verkleinerte schon ein Klick auf die Spaltengrenze die Spalte, und eine breiter gezogene Spalte konnte schmaler werden. Beides ist behoben. Ein Doppelklick auf die Grenze setzt die Spalte zurück.
- **Kontrastdesigns:** Liste und ausgewählte Zeile benutzen die Systemfarben, und die Symbole heben sich vom Hintergrund ab. Bisher blieb die Liste weiß, und die Belegung war nicht zu lesen.
- **Menü im Infobereich:** Ein Eintrag tut genau das, was er anzeigt, auch wenn sich das Laufwerk inzwischen geändert hat.
- **Warnungen:** Nach einem gelungenen automatischen Speichern verschwindet dessen frühere Fehlermeldung, andere Hinweise bleiben stehen.
- **Netzwerkfreigaben:** Schlägt eine Abfrage fehl, bleiben die gemerkten Einstellungen erhalten. Eine noch nicht wiederhergestellte Freigabe steht als „Freigabe steht noch aus“ in der Statuszeile.
- **Kommandozeile:** neu sind `rdbctl quit discard` (ohne Speichern beenden) und `rdbctl update U letter=V` (Buchstabe eines ausgehängten Laufwerks ändern; Einstellungen und Image wandern mit).

**English**

*Data safety*

- **Wrong data with several compressed drives fixed:** if data was compressed on two or more RAM drives, reading or saving could return the contents of another drive, which could then also end up in an image. The same was possible after unmounting and mounting again. **If you use several drives with compression and an image, please check important files on them.**
- **An image is no longer lost just because it cannot be loaded right now:** if the file is locked or its location cannot be reached, the drive is too small, memory is short or the image comes from a newer version, the drive is not mounted and the image stays unchanged. Only an image that is proven to be damaged is set aside as before.
- **Contents are no longer discarded silently:** if the image cannot be saved while unmounting, removing or quitting, the drive stays mounted, even when unmounting despite open files. RamDiskBox then asks separately, drive by drive, whether the contents should really be discarded. During shutdown, a drive that cannot be saved no longer holds up the others, and it shows a note afterwards. Any other failed save also stays visible on the drive until saving works again.
- **Two drives can no longer save to the same image**, not even after changing the drive letter.
- **Full drive:** if a file no longer fits while being overwritten, the old version is kept.
- **Low memory:** reading, writing, saving and loading report an error instead of returning zeros or leaving half a file behind.
- **Relocate caches:** RamDiskBox only uses folders it has newly created itself, and removes only those when restoring. Folders from older versions without a record are kept and mentioned in a note.
- **Setup only deletes its own files.** Until now the cleanup hit every file in the program folder whose name contained `.old-`. If you choose a folder with files of other programs, Setup creates its own subfolder in it. If a drive cannot be saved before an update, Setup asks. A silent installation then stops without changing anything.

*Other fixes*

- **"Normal" clears attributes:** "Read-only" and "Hidden" stayed set on the RAM drive when a program set the attributes to "Normal".
- **TEMP and TMP** are backed up individually, including the value type, and restored exactly. If a step fails, everything stays as it was and the message names the reason. Uninstalling points out when TEMP or a program cache still points to a RAM drive.
- **Settings:** very long folder lists and share data are read completely, in the dialog too. If the configuration cannot be written, there is an error message and nothing is applied halfway. "Users without administrator rights may control RAM drives" takes effect immediately, not only after restarting the service.
- **Setup and updates:** Setup also completes when TEMP is on the RAM drive. Until now it stopped in that case and left the service stopped. If an update fails, the service and the window are running again afterwards. If a silent uninstallation stops, its exit code now shows it.
- **Simultaneous jobs** for the same letter or the same image no longer get in each other's way.
- **The window no longer freezes** when the service does not respond. A hanging program on the interface blocks neither others nor quitting.
- **Installing and removing the service:** success is only reported once the service is really running or stopped, including images that take long to load. When removed manually, `RamDiskBoxSvc.exe uninstall` stops if contents would be lost; `uninstall discard` removes it anyway.
- **Label:** a change in RamDiskBox is visible in Explorer immediately and vice versa.
- **Open files:** unmounting no longer reports open files when accesses were merely refused because a file was in use. "open" in `rdbctl list` now counts only files a program really has open, no longer those Windows still keeps in its cache.
- **Sizes and intervals:** invalid values such as `nan`, `1e9999`, `-1` or `30min` are rejected. Uneven sizes such as 16.5 MB are kept exactly when editing.
- **List:** the "Relocate caches" dialog now has clean column lines in the light theme too, and the selected row there also has a border on the right. The list no longer stays empty when memory is short.
- **Dragging columns:** if the window was too narrow for all columns, a mere click on a column divider shrank the column, and a column dragged wider could end up narrower. Both are fixed. A double-click on the divider resets the column.
- **Contrast themes:** the list and the selected row use the system colours, and the icons stand out from the background. Until now the list stayed white and the usage could not be read.
- **Menu in the notification area:** an entry does exactly what it says, even if the drive has changed in the meantime.
- **Warnings:** after a successful automatic save its earlier error message disappears, other notes stay.
- **Network shares:** if a query fails, the remembered settings are kept. A share that has not been restored yet is shown as "share still pending" in the status bar.
- **Command line:** new are `rdbctl quit discard` (quit without saving) and `rdbctl update U letter=V` (change the letter of an unmounted drive; settings and image move along).

## 1.7.4 (Build 20)

- **Saubere Spaltenlinien in der Liste:** Windows zeichnet im modernen Listenstil eigene Spaltenlinien. Im dunklen Modus waren sie zwei Pixel breit (grau und bläulich), saßen ein Pixel neben den Trennern der Kopfzeile, und die letzte stand doppelt neben dem rechten Rahmen. Jetzt gibt es pro Spalte eine feine Linie genau unter dem Trenner der Kopfzeile, in Liste und Kopfzeile in derselben Farbe, und keine Linie mehr am rechten Rand. Der Rahmen einer ausgewählten Zeile ist links und rechts gleich. Das gilt auch für die Liste unter **Extras → Cache verlagern**.

**English**

- **Clean column lines in the list:** Windows draws its own column lines in the modern list style. In dark mode they were two pixels wide (grey and bluish), sat one pixel next to the header dividers, and the last one doubled up next to the right border. Now each column has one thin line exactly below the header divider, in the same colour in the list and the header, and no line at the right edge. The frame of a selected row looks the same on both sides. This also applies to the list under **Tools → Relocate caches**.

## 1.7.3 (Build 19)

- **Ruhiger Start mit Defender-Ausnahme:** Beim Hochfahren ist Windows Defender oft noch nicht bereit, wenn RamDiskBox die Laufwerke einhängt. Bisher stand dann bei jedem Start „Defender-Ausnahme nicht möglich: Fehler 0x80041001“ im Protokoll, und die Oberfläche zeigte bis zu 15 Sekunden ein Warnsymbol. Jetzt versucht RamDiskBox es in den ersten drei Minuten still alle 5 Sekunden erneut. Die Ausnahme steht damit schneller, und ins Protokoll kommt nur noch die Erfolgsmeldung. Klappt es nach drei Minuten immer noch nicht, wird es wie bisher gemeldet.
- **Warnung, wenn ein Laufwerk fast voll ist:** ab 90 % Belegung und noch einmal ab 98 % als Hinweis im Infobereich, mit Prozent und freiem Platz. Ein Klick darauf öffnet das Fenster mit diesem Laufwerk. Abschaltbar unter **Extras → Einstellungen**.
- **Netzwerkfreigaben in der Statuszeile:** Ist das ausgewählte Laufwerk freigegeben (Dienstmodus), zeigt die Statuszeile die Adresse, z. B. „freigegeben als `\\PC\R`“.
- **Ein Knopf zum Einhängen und Aushängen:** Statt Haken und Quadrat nebeneinander, von denen immer einer ausgegraut war, gibt es in der Werkzeugleiste einen Umschaltknopf: ein grünes Dreieck („Einhängen“) für ein ausgehängtes Laufwerk, das Quadrat („Aushängen“) für ein eingehängtes. Er sitzt jetzt bei „Image speichern“ und „Öffnen“. Ausgegraute Knöpfe sind besser zu erkennen. Im Menü **Laufwerk** bleiben beide Befehle.

**English**

- **Quiet start with Defender exclusion:** at system startup Windows Defender is often not ready yet when RamDiskBox mounts its drives. Until now every start logged "Defender exclusion not possible: error 0x80041001", and the window showed a warning icon for up to 15 seconds. RamDiskBox now retries quietly every 5 seconds during the first three minutes. The exclusion is in place sooner, and only the success message goes to the log. If it still fails after three minutes, it is reported as before.
- **Warning when a drive is almost full:** at 90 % usage and again at 98 % as a notification, with percentage and free space. Clicking it opens the window with that drive. Can be turned off under **Tools → Settings**.
- **Network shares in the status bar:** if the selected drive is shared (service mode), the status bar shows its address, e.g. "shared as `\\PC\R`".
- **One button to mount and unmount:** instead of a check mark and a square side by side, one of which was always greyed out, the toolbar has a single toggle button: a green triangle ("Mount") for an unmounted drive, the square ("Unmount") for a mounted one. It now sits next to "Save image" and "Open". Greyed-out buttons are easier to see. The **Drive** menu keeps both commands.

## 1.7.2 (Build 16)

- **Netzwerkfreigaben überstehen den Neustart:** Eine Freigabe auf einem RAM-Laufwerk (z. B. `R:\`) fehlte nach dem Hochfahren. Windows legt gespeicherte Freigaben beim Start seines Server-Dienstes an; startet der vor RamDiskBox, gibt es das Laufwerk noch nicht und die Freigabe wird nicht angelegt.
  - Im Dienstmodus merkt sich RamDiskBox die Freigaben seiner Laufwerke (Name, Pfad, Kommentar, Berechtigungen, Offline-Verfügbarkeit, zugriffsbasierte Aufzählung) und legt fehlende nach jedem Start des Server-Dienstes wieder an. Fehlt ein freigegebener Unterordner, wird er neu angelegt.
  - Eine Freigabe, die du im Betrieb entfernst, wird vergessen. Beim Entfernen eines Laufwerks vergisst RamDiskBox auch dessen Freigaben.
  - Das Protokoll nennt jede gemerkte, wiederhergestellte und vergessene Freigabe.

**English**

- **Network shares survive a restart:** a share on a RAM drive (e.g. `R:\`) was missing after boot. Windows creates saved shares when its Server service starts; if that happens before RamDiskBox, the drive does not exist yet and the share is not created.
  - In service mode RamDiskBox remembers the shares on its drives (name, path, comment, permissions, offline availability, access-based enumeration) and recreates missing ones after every start of the Server service. A missing shared subfolder is created again.
  - A share you remove while running is forgotten. Removing a drive also forgets its shares.
  - The log lists every remembered, restored and forgotten share.

## 1.7.1 (Build 15)

- **Keine lokalen Pfade mehr in den Programmdateien:** Die EXE-Dateien enthielten den vollständigen Pfad der Debug-Datei (PDB) auf dem Entwicklungs-PC. Jetzt steht dort nur noch der Dateiname. Am Programm selbst ändert sich nichts.

**English**

- **No more local paths in the program files:** the EXE files contained the full path of the debug file (PDB) on the development PC. Now they only contain the file name. The program itself is unchanged.

## 1.7.0 (Build 14)

- **Neu: Extras → Cache verlagern …** legt den Cache von Browsern und Programmen auf ein RAM-Laufwerk. Das schont die SSD und kann schneller sein.
  - Unterstützt: Chrome (auch Beta/Canary), Chromium, Edge (alle Kanäle), Brave, Vivaldi, Yandex, Cent Browser, Comodo Dragon, Ulaa, Opera, Opera GX, Firefox, LibreWolf, Waterfox, Pale Moon, Thunderbird, VS Code (auch Insiders), Discord, Slack, Teams classic, Telegram, Steam und DuckDuckGo.
  - Bei Chromium-Browsern wird jedes Profil einzeln angezeigt.
  - Die Liste zeigt Größe und Dateizahl jedes Caches, und ob er schon umgeleitet ist (auch durch andere Programme) oder ob das Ziel fehlt.
  - Jedes Programm und Profil bekommt einen eigenen Ordner, z. B. `R:\Cache\Chrome-Default`. RamDiskBox trägt ihn in die Ordnerliste des Laufwerks ein und legt ihn so bei jedem Einhängen neu an.
  - Die Umleitung ist eine Verzeichnisverbindung (Junction) und braucht keine Administratorrechte.
  - Laufen die betroffenen Programme noch, verweigert RamDiskBox das Verschieben und nennt sie.
  - Beim Löschen des alten Caches folgt RamDiskBox keinen Verknüpfungen. War der Cache schon woandershin umgeleitet, wird nur die Verbindung ersetzt, das alte Ziel bleibt unangetastet.
  - **Standard wiederherstellen** entfernt die Umleitung; das Programm legt seinen Cache wieder an der normalen Stelle an.

**English**

- **New: Tools → Relocate caches …** moves the cache of browsers and programs to a RAM drive. This spares the SSD and can be faster.
  - Supported: Chrome (also Beta/Canary), Chromium, Edge (all channels), Brave, Vivaldi, Yandex, Cent Browser, Comodo Dragon, Ulaa, Opera, Opera GX, Firefox, LibreWolf, Waterfox, Pale Moon, Thunderbird, VS Code (also Insiders), Discord, Slack, Teams classic, Telegram, Steam and DuckDuckGo.
  - Chromium browsers list every profile separately.
  - The list shows size and file count of each cache, and whether it is already redirected (also by other programs) or its target is missing.
  - Every program and profile gets its own folder, e.g. `R:\Cache\Chrome-Default`. RamDiskBox adds it to the drive's folder list, so it is recreated at every mount.
  - The redirection is a directory junction and needs no administrator rights.
  - If the affected programs are still running, RamDiskBox refuses to move and names them.
  - When deleting the old cache, RamDiskBox follows no links. If the cache was already redirected elsewhere, only the link is replaced and the old target is left alone.
  - **Restore default** removes the redirection; the program creates its cache in the normal place again.

## 1.6.4 (Build 13)

- **Speicherleiste zählt die Größe der RAM-Laufwerke:**
  - Neuer, schraffierter Abschnitt „Reserviert“: der Teil der eingehängten RAM-Laufwerke, der noch nicht im Arbeitsspeicher belegt ist.
  - „Frei“ ist jetzt der verfügbare Speicher abzüglich dieser Reserve.
  - Laufwerke von SoftPerfect RAM Disk werden erkannt und mitgezählt.
  - Ist mehr reserviert als frei, wird der Abschnitt rot („zu viel“); wird es knapp, wird „Frei“ gelb.
  - Die Kurzinfo nennt alle Werte und jedes Laufwerk einzeln.
- **Spalten passen sich an:**
  - Laufwerk, Größe und Komprimierung richten sich nach dem Inhalt.
  - Bezeichnung, Belegung und Image teilen sich den restlichen Platz.
  - Rechts bleibt keine leere Fläche, und es gibt keinen Rollbalken mehr.
  - Bezeichnung und Belegung lassen sich weiter von Hand ziehen; ein Doppelklick auf den Trenner macht sie wieder automatisch.
  - Lange Image-Pfade werden in der Mitte gekürzt, der Dateiname bleibt sichtbar.
- **Fenstergröße:**
  - Die Mindestgröße richtet sich nach dem Inhalt (kleiner als bisher).
  - Die Statuszeile lässt bei Platzmangel zuerst die Betriebsart weg.
  - Gekürzter Text erscheint als Kurzinfo.
  - Weniger Flackern beim Ziehen.
  - Spalten und Schrift passen sich beim Wechsel auf einen Monitor mit anderer Skalierung an.
- **Behoben:** Beim Hochfahren startet der RamDiskBox-Dienst oft vor dem Windows Defender. Die Defender-Ausnahme schlug dann fehl (z. B. Fehler 0x80041001), und das Laufwerk zeigte ein Warnsymbol. RamDiskBox versucht es jetzt im Hintergrund erneut (nach 15 s, 30 s, 60 s, ... höchstens alle 5 Minuten), bis es klappt; das Warnsymbol verschwindet dann von selbst.
- **Behoben:** Hatte man das Laufwerk selbst in den Defender-Ausnahmen eingetragen, entfernte RamDiskBox diese Ausnahme beim Aushängen. Eine bereits vorhandene Ausnahme wird jetzt nur übernommen und bleibt erhalten. Eine eigene, übrig gebliebene Ausnahme räumt RamDiskBox später zuverlässig auf.

**English**

- **Memory bar counts the size of RAM drives:**
  - New hatched "Reserved" segment: the part of the mounted RAM drives not yet taken from memory.
  - "Free" is now the available memory minus this reserve.
  - SoftPerfect RAM Disk drives are detected and included.
  - If more is reserved than free, the segment turns red ("too much"); when memory gets low, "Free" turns amber.
  - The tooltip lists all values and every drive.
- **Columns adapt:**
  - Drive, size and compression follow their content.
  - Label, usage and image share the remaining space.
  - No empty area on the right and no scroll bar any more.
  - Label and usage can still be dragged; double-clicking the divider makes them automatic again.
  - Long image paths are shortened in the middle so the file name stays visible.
- **Window size:**
  - The minimum size follows the content (smaller than before).
  - The status bar drops the mode first when space is short.
  - Shortened text appears as a tooltip.
  - Less flicker while resizing.
  - Columns and font adapt when moving to a monitor with different scaling.
- **Fixed:** at system startup the RamDiskBox service often starts before Windows Defender. The Defender exclusion then failed (e.g. error 0x80041001), and the drive showed a warning icon. RamDiskBox now retries in the background (after 15 s, 30 s, 60 s, ... at most every 5 minutes) until it succeeds; the warning icon then disappears by itself.
- **Fixed:** if you had added the drive to the Defender exclusions yourself, RamDiskBox removed that exclusion on dismount. An existing exclusion is now only adopted and kept. RamDiskBox reliably cleans up a leftover exclusion of its own later.

## 1.6.2 (Build 11)

- **Frisch geschriebene Dateien bleiben im Cache:** Damit Programme nach dem Ändern einer Datei die richtige Änderungszeit sehen (seit 1.4.1), hat RamDiskBox Windows bisher über die Änderung benachrichtigt. WinFsp verwirft dabei aber immer auch den Cache der Datei, das erste Lesen danach war deutlich langsamer. Bei Dateien ab 1 MB frischt RamDiskBox die Angaben jetzt auf einem anderen Weg auf, und der Cache bleibt erhalten. Gemessen im Dienstmodus: erstes Lesen einer gerade geschriebenen 2-GB-Datei 5–6 statt 2,5 GB/s. Änderungszeit, Größe und Attribute stimmen weiterhin sofort.

**English**

- **Freshly written files stay in the cache:** so that programs see the correct modification time after changing a file (since 1.4.1), RamDiskBox notified Windows about the change. WinFsp always discards the file's cache when doing that, so the first read afterwards was much slower. For files of 1 MB and more, RamDiskBox now refreshes the information another way, and the cache is kept. Measured in service mode: first read of a just-written 2 GB file 5–6 instead of 2.5 GB/s. Modification time, size and attributes are still correct immediately.

## 1.6.1 (Build 10)

- **Große Dateien schneller hineinkopieren:** Bei Laufwerken mit Windows-Cache schreiben Kopiervorgänge (Explorer, CopyFile, robocopy) jetzt am Cache vorbei. Bisher füllte eine große Kopie den Cache, und Windows hielt den Kopiervorgang immer wieder für Sekunden an (Einbrüche in der Kopieranzeige). Gemessen mit einer 8-GB-Datei: Explorer 1,85 statt 1,05 GB/s, gleichmäßig und ohne Einbrüche. Lesen und alle anderen Programme nutzen den Cache weiter wie bisher.

**English**

- **Faster copying of large files onto the drive:** on drives with the Windows cache, copy operations (Explorer, CopyFile, robocopy) now write past the cache. Previously a large copy filled the cache, and Windows repeatedly paused the copy for seconds (dips in the copy dialog). Measured with an 8 GB file: Explorer 1.85 instead of 1.05 GB/s, steady and without dips. Reading and all other programs keep using the cache as before.

## 1.6.0 (Build 9)

- **Aufgeräumte Oberfläche:**
  - Symbolleiste mit großen, farbigen Symbolen statt Textknöpfen, mit Kurzhilfe beim Überfahren.
  - Weniger Spalten: Status als Symbol vor dem Buchstaben, Belegung als Balken mit Prozent.
  - Speicherleiste unten: RAM-Laufwerke, frei und andere Programme.
  - Die Statuszeile zeigt die Angaben zum ausgewählten Laufwerk.
  - Gesamtzähler und Höchstwerte stehen jetzt unter **Extras → Statistik**.
- Die Symbole kommen aus der Windows-Symbolschrift, sind bei jeder Skalierung scharf und passen sich Hell/Dunkel an.

**English**

- **Tidier user interface:**
  - Toolbar with large colored icons instead of text buttons, with tooltips.
  - Fewer columns: status as an icon before the letter, usage as a bar with percent.
  - Memory bar at the bottom: RAM drives, free and other programs.
  - The status line shows details of the selected drive.
  - Lifetime counters and peaks moved to **Tools → Statistics**.
- Icons come from the Windows icon font, are sharp at any scaling and follow light/dark mode.

## 1.5.0 (Build 8)

- **Schneller im Dienstmodus:** Der Windows-Cache bleibt beim Schließen einer Datei erhalten. Erneutes Öffnen und Lesen ist damit bei aktivem Defender rund 30-mal so schnell (gemessen: 7.200 statt 260 kleine Dateien pro Sekunde). Vor jeder Image-Sicherung wird das Laufwerk zurückgeschrieben; klappt das nicht, wird das Image nicht gespeichert und eine Meldung erscheint. Ohne Dienst bleibt es beim bisherigen, sicheren Verhalten.
- **Defender-Ausnahme per UAC:** Einstellungen, die der Dienst nur von Administratoren annimmt (Defender-Ausnahme, Quellordner, Image außerhalb des Image-Ordners), übernimmt die Oberfläche jetzt nach Rückfrage mit Administratorrechten. Die Defender-Ausnahme macht das Anlegen und Öffnen vieler kleiner Dateien gemessen 19- bis 41-mal schneller.
- **Behoben (Setup):** Ein stilles Update (`/quiet`) entfernte den Autostart der Oberfläche.
- `rdbctl` versteht `--instance=NAME` und `--lang=de|en` als führende Optionen.

**English**

- **Faster in service mode:** the Windows cache is kept when a file is closed. With Defender active, re-opening and reading are about 30 times faster (measured: 7,200 instead of 260 small files per second). Before every image backup the drive is written back; if that fails, the image is not saved and a message is shown. Without the service the previous safe behavior stays.
- **Defender exclusion via UAC:** settings that the service accepts only from administrators (Defender exclusion, source folder, image outside the image folder) are now applied by the user interface with administrator rights after asking. In measurements the Defender exclusion made creating and opening many small files 19 to 41 times faster.
- **Fixed (setup):** a quiet update (`/quiet`) removed the user interface's autostart.
- `rdbctl` accepts `--instance=NAME` and `--lang=de|en` as leading options.

## 1.4.1 (Build 7)

- **Behoben:** Ein beim Einhängen gesperrtes oder nicht lesbares Image (z. B. von einem Sicherungsprogramm geöffnet, fehlende Rechte) wurde fälschlich als beschädigt behandelt. Das Laufwerk startete dann leer und überschrieb beim Aushängen das gute Image. Jetzt wird das Laufwerk in diesem Fall nicht eingehängt, und die Meldung nennt den Grund. Dasselbe gilt, wenn der Speicherort des Images nicht erreichbar ist (Netz- oder USB-Laufwerk fehlt).
- **Behoben:** Nach dem Schreiben in eine vorhandene Datei, dem Kürzen oder Verlängern zeigten Programme eine veraltete Änderungszeit (Laufwerke mit Windows-Cache).
- **Behoben:** Der gemerkte Buchstabe eines getrennten Netzlaufwerks galt als frei und konnte für ein RAM-Laufwerk vorgeschlagen werden.

**English**

- **Fixed:** An image that was locked or unreadable at mount time (e.g. opened by a backup program, missing permissions) was treated as damaged. The drive then started empty and overwrote the good image on unmount. The drive is now not mounted in that case, and the message says why. The same applies when the image location is unreachable (network or USB drive missing).
- **Fixed:** After writing to an existing file, truncating or extending it, programs saw an outdated modification time (drives with Windows cache).
- **Fixed:** The remembered letter of a disconnected network drive was treated as free and could be offered for a RAM drive.

## 1.4.0 (Build 6)

- Setup: für alle Benutzer mit Windows-Dienst oder nur für mich, mit Deinstallation / for all users with Windows service or just for me, with uninstaller
- Sicherheit im Dienstmodus: ohne Administratorrechte Images nur im Image-Ordner, Quellordner und Defender-Ausnahme nur für Administratoren / service mode security: without administrator rights, images only in the image folder; source folder and Defender exclusion for administrators only

## 1.3.0 (Build 4)

- Neuer Name RamDiskBox; Deutsch/Englisch automatisch nach Windows-Sprache (Oberfläche, Kommandozeile, Dienst); Hell- und Dunkelmodus / renamed to RamDiskBox; German/English chosen from the Windows language; light and dark mode

## 1.2.0 (Build 3)

- zstd als Komprimierungsstufe „Stark“, Quellordner beim Einhängen, Ausnahme vom Defender-Echtzeitschutz / zstd as "strong" compression, source folder at mount, Defender exclusion

## 1.1.0 (Build 2)

- Komprimierung im Arbeitsspeicher (LZ4, LZ4 HC) / in-memory compression (LZ4, LZ4 HC)

## 1.0.0 (Build 1)

- Erste Version / first release
