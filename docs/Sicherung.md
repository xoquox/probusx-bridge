# Sicherung und Wiederherstellung

Ab Firmware 3.7.0 stehen beide Funktionen unter **Optionen → Sicherung und Wiederherstellung** bereit.
Sie benötigen keinen MQTT-Broker und kein Home Assistant.

## Inhalt der Sicherung

| Bestandteil                                  | Enthalten                                                                        |
| -------------------------------------------- | -------------------------------------------------------------------------------- |
| WLAN                                         | Name, Passwort und automatische oder feste Zugangspunktwahl einschließlich BSSID |
| MQTT                                         | Broker, Port, Benutzer, Passwort, TLS und Freigabe                               |
| Optionen                                     | Anzeigeintervalle, Analyse und Sendefreigabe                                     |
| Verlaufseinstellungen                        | Aufzeichnung, Intervall und FlexBox-Auswahl                                      |
| Heizungsschema                               | Gespeichertes Bild, Positionen, Sichtbarkeit und Bezeichnungen                   |
| Messverlauf im RAM                           | Nein                                                                             |
| Firmware, MAC-Adresse und MQTT-Gerätekennung | Nein                                                                             |
| Ungespeicherte Browseränderungen             | Nein                                                                             |

Die Datei enthält Zugangsdaten **unverschlüsselt**. Sicher aufbewahren und nicht veröffentlichen.
Dateien mit der Endung `.pbxbackup` bleiben außerhalb von Git und Veröffentlichungspaketen.

## Sicherung erstellen

1. Änderungen an Optionen und Schema speichern.
2. **Sicherung herunterladen** wählen.
3. Den vollständigen Download der Datei `.pbxbackup` abwarten.

Während des Vorgangs verarbeitet die Bridge keine Busdaten und sendet keine Tastenantworten.
Danach wird die Buskommunikation fortgesetzt. Die Bridge startet beim Export nicht neu.
Die Sicherung benötigt etwa 2,1 MiB PSRAM. Bei Platzbedarf können ältere RAM-Verlaufseinträge entfallen.

## Sicherung wiederherstellen

1. Auf dem Zielgerät Firmware mit der Sicherungsfunktion installieren.
2. Unter **Optionen** eine Datei `.pbxbackup` auswählen.
3. **Sicherung wiederherstellen** wählen.
4. Den Ersatz der vorhandenen Einstellungen und des Schemas bestätigen.
5. Den automatischen Neustart abwarten. Die Übernahme kann mehrere zehn Sekunden dauern.
6. Bei geänderten WLAN-Daten die neue Geräteadresse öffnen.
7. WLAN, MQTT, Optionen und Schema prüfen.

Die Bridge prüft die komplette Datei vor der Übernahme.
Sie prüft Größe, Formatversion, CRC, Einstellgrenzen sowie Bild und Schema-Anordnung.
Ein abgebrochener Upload ändert die Einstellungen nicht.

Nach vollständiger Prüfung wird der Auftrag im Flash vorgemerkt.
Er wird beim Neustart vor dem Bus- und Netzwerkstart übernommen.
Bei einem unterbrochenen Übernahmevorgang bleibt der Auftrag für den nächsten Start erhalten.
Erst nach erfolgreicher Übernahme aller Bestandteile wird die Vormerkung gelöscht.
Nach vollständig empfangenem Auftrag kann die Wiederherstellung auch bei verlorener HTTP-Antwort beginnen.

Ein Neustart löscht den RAM-Verlauf. Die Sicherung enthält keine alten Messpunkte.
Auf einem anderen Board erzeugt dessen MAC-Adresse weiterhin neue MQTT-Gerätekennungen.

## Grenzen und Speicherformat

Die Firmware unterstützt das Sicherungsformat 1 und die darin genannten Einstellversionen.
Eine ältere Firmware ohne Sicherungsfunktion kann die Datei nicht einlesen.
Die CRC erkennt Datenfehler. Sie bestätigt nicht die Herkunft einer Datei.

Die Datei ist 2.163.296 Byte groß und enthält einen 64-Byte-Kopf, 544 Byte Einstellungen und den Schema-Bereich.
Nur die jüngsten gültigen Schema-Bänke werden gesichert. Ältere Bilder und verworfene Änderungen werden ausgelassen.
NVS-Funkkalibrierung, Systemdaten und eFuses werden nicht übertragen.

Der Flash-Bereich `0x840000` bis `0xA60000` ist für die vorgemerkte Wiederherstellung reserviert.
Er darf bei späteren Änderungen nicht anderweitig verwendet werden.
Das vorhandene Partitionslayout und die OTA-Projektkennung bleiben erhalten.

Die automatischen Nachweise stehen in [Prüfergebnisse](../PRUEFERGEBNISSE.md).
Ein Test der Wiederherstellung auf einem echten Board steht noch aus.
