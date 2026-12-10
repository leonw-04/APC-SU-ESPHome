# APC UPS-Link für ESPHome

Die externe Komponente `apc_ups_link` bindet APC-USVs mit klassischem UPS-Link über UART und RS‑232 an Home Assistant an. Sie schaltet beim Verbindungsaufbau in den APC-Smart-Modus, liest Messwerte und Statusregister, verarbeitet asynchrone Meldungen und baut eine verlorene Verbindung wieder auf.

## Anschluss

Der ESP arbeitet mit 3,3‑V-UART. Zwischen ESP und USV gehört ein 3,3‑V-tauglicher **RS‑232-Transceiver** und ein zum Modell passendes **APC-Smart-Signaling-Kabel**. Verwende am USV-Anschluss kein Standard-Seriellkabel und keine direkte GPIO-Verbindung. Schneider Electric beschreibt, dass die abweichende Belegung eines Standardkabels die USV abschalten kann. [APC-Hinweise zum seriellen Kabel](https://www.se.com/vn/en/faqs/FA156800/)

| ESP (Beispiel ESP32‑C3) | TTL-Seite des RS‑232-Transceivers |
| --- | --- |
| GPIO4 (TX) | TX-Eingang des Transceivers |
| GPIO5 (RX) | RX-Ausgang des Transceivers |
| GND | GND |
| 3,3 V | Versorgung laut Modul |

Verbinde die RS‑232-Seite über den passenden Adapter oder Steckverbinder mit dem Rechnerende des APC-Kabels. Prüfe dabei Signalrichtung und Pinbelegung anhand des konkreten Transceivers und Kabels. UART und Pegelwandler sind auf **2400 Baud, 8N1, ohne Flusssteuerung** ausgelegt.

Die Komponente setzt einen Port mit **klassischem APC UPS-Link** voraus, zum Beispiel bei geeigneten älteren Smart‑UPS und Matrix‑UPS. Funktionsumfang und Kabel hängen vom Modell und der Firmware ab. Baureihen mit MicroLink wie SMT und SMX benötigen für UPS-Link eine kompatible Legacy-Schnittstelle wie die AP9620. Das genaue Modell und dessen Firmware bestimmen die Kompatibilität. [APC-Protokollhinweise](https://www.se.com/us/en/faqs/FA276164/) · [AP9620-Kompatibilität](https://www.se.com/fi/fi/faqs/FA156172/)

## Installation

Kopiere den Abschnitt `apc_ups_link:` und die UART-Konfiguration aus [example.yaml](example.yaml). Passe Board, GPIOs und WLAN an. Für eine Einbindung aus GitHub ersetze den lokalen `external_components:`-Block durch:

```yaml
external_components:
  - source: github://leonw-04/APC-SU-ESPHome@main
    components: [apc_ups_link]
```

Alle Entitäten sind optional. Jeder Eintrag nimmt die üblichen ESPHome-Optionen für seinen Entitätstyp an, etwa `name`, `id` oder `internal`. Pro USV ist ein eigener UART-Bus erforderlich. Im Smart-Modus deaktiviert die USV laut Spezifikation ihre Simple-Signaling-Ausgänge. Die Komponente prüft die Verbindung mit dem Statusregister `Q`.

## Verfügbare Entitäten

| Gruppe | YAML-Schlüssel |
| --- | --- |
| Verbindung und Betriebszustand | `connected`, `online`, `on_battery`, `low_battery`, `replace_battery`, `overloaded`, `smart_boost`, `smart_trim`, `calibrating`, `line_quality_ok`, `bypass` (Matrix‑UPS) |
| Stromnetz und Last | `input_voltage`, `input_voltage_min`, `input_voltage_max`, `output_voltage`, `frequency`, `load` (% der Nennwirkleistung), `load_current` und `apparent_load` (% der Nennscheinleistung, Matrix‑UPS) |
| Akku und Temperatur | `battery_charge`, `battery_voltage`, `nominal_battery_voltage`, `runtime_remaining` (Minuten), `internal_temperature`, `battery_packs`, `bad_battery_packs` (SmartCell) |
| Geräteinformationen | `model`, `serial_number`, `ups_id`, `firmware`, `firmware_decimal`, `manufacture_date`, `battery_replacement_date` |
| Einstellungen auslesen | `low_transfer_voltage`, `high_transfer_voltage`, `nominal_output_voltage`, `low_battery_warning`, `shutdown_delay`, `wakeup_delay`, `sensitivity`, `audible_alarm_setting`, `automatic_test_interval`, `minimum_restart_charge_setting` |
| Diagnose | `status_register`, `state_register`, `trip_register`, `trip1_register`, `dip_switch_register`, `transfer_cause`, `last_alert`, `last_test_command`, `self_test_result` |
| Measure‑UPS | `ambient_temperature`, `ambient_humidity`, `measure_ups_firmware`, `measure_ups_alarm_register`, `measure_ups_contact_register`, `contact_1` bis `contact_4`, `contact_1_alarm` bis `contact_4_alarm`, `temperature_low_alarm`, `temperature_high_alarm`, `humidity_low_alarm`, `humidity_high_alarm` |
| Schaltflächen | `test_panel` (LEDs und Signalton), `start_self_test` (Batterieselbsttest) |

`input_voltage_min` und `input_voltage_max` liefern die Extremwerte seit der letzten jeweiligen Abfrage. Statusregister, Einstellungen und Datumsfelder erscheinen im Geräteformat. Die Measure‑UPS-Bitfelder setzen die in der Spezifikation beschriebene Antwort mit einem Hex-Byte voraus. `last_alert` zeigt das letzte erkannte Ereignis, etwa `line_failure`, `line_restored` oder `environment_alarm`. Der reguläre Statusabruf aktualisiert die Zustände auch dann, wenn eine Meldung fehlt. Freitextantworten können dieselben Zeichen wie Alarme enthalten. In einer laufenden Freitextantwort behandelt die Komponente diese Zeichen als Teil der Antwort.

Der Batterieselbsttest ist eine optionale Schaltfläche. Die Komponente fragt den Status vor dem Start ab und setzt Netzbetrieb ohne Batterie-, Überlast- oder Kalibrierungszustand voraus. Die USV kann während des Selbsttests auf Batteriebetrieb umschalten. Etwa zehn Sekunden nach dem Testbefehl wird einmal zusätzlich das Ergebnis abgefragt. `self_test_result` meldet den Gerätecode, zum Beispiel `OK` (bestanden), `BT` (Batterietest fehlgeschlagen), `NG` (Test wegen Überlast ungültig) oder `NO` (kein Ergebnis). `last_test_command` zeigt die Rückmeldung zum Startbefehl separat. Die angebotenen Steuerbefehle sind auf die beiden Testschaltflächen begrenzt.

## Abfrageintervalle

| Option | Standard | Bedeutung |
| --- | --- | --- |
| `status_interval` | `5s` | Statusregister prüfen. Alarme können eine zusätzliche Prüfung auslösen. |
| `update_interval` | `30s` | Zielintervall pro konfigurierter Abfrage. Viele Entitäten oder langsame Antworten verlängern einen Zyklus. |
| `command_interval` | `500ms` | Mindestabstand zwischen gesendeten Kommandos. |
| `response_timeout` | `1s` | Wartezeit auf die Antwort eines Kommandos. |
| `reconnect_interval` | `5s` | Wartezeit bis zur erneuten Anmeldung nach Verbindungsverlust. |
| `unsupported_retry_interval` | `5min` | Pause, bevor eine einzelne ausgebliebene oder ungültige Abfrage erneut versucht wird. |

Bei zwei fehlgeschlagenen Statusabfragen meldet `connected` einen Verbindungsverlust. Die Komponente kennzeichnet bereits gemeldete Zustände als unbekannt und startet den Handshake erneut. Meldet die USV, dass sie die Restlaufzeit nicht ermitteln kann, veröffentlicht der Sensor einen unbekannten Wert.

## Prüfen

`esphome config example.yaml` validiert die ESP32-Beispielkonfiguration. `python3 tests/test_uart.py` baut die Komponente für den lokalen ESPHome-Host und prüft das UART-Verhalten mit einer simulierten USV unter Linux. Das Beispiel setzt ESPHome 2026.11 oder neuer voraus.

[UPS-Link-Spezifikation von Schneider Electric](https://www.se.com/nz/en/download/document/AKRN-9UXG5P/) · [ESPHome External Components](https://esphome.io/components/external_components/)
