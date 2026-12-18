# Termostat Atlantic na ESP32-C5

Samodzielny termostat dla Waveshare ESP32-C5-LCD-1.47-M i Atlantic CESA V2. Program obsługuje EP1 pompy, sprawdzony wcześniej dla obiegu 1 w testowanej instalacji. Na ekranie pokazuje temperaturę AHT20, nastawę, stan rejestracji, kanał Zigbee, liczbę potwierdzonych powiązań i czas od ostatniego wysłania pomiaru.

## Podłączenie czujnika

| Waveshare | AHT20 + BMP280 |
|---|---|
| 3V3 | VDD lub VCC |
| GND | GND |
| GPIO2 | SDA |
| GPIO3 | SCL |

Program korzysta z AHT20 pod adresem I²C 0x38. Obsługa BMP280 nie jest potrzebna do regulacji temperatury pokojowej. Próbki AHT20 są sprawdzane za pomocą CRC. W razie błędu ekran pokazuje brak pomiaru, a program wstrzymuje wysyłanie temperatury.

## Wgranie przez Arduino IDE

1. Otwórz `termostat.ino`.
2. Wybierz **ESP32C5 Dev Module**, **Flash Size 4 MB**, **Partition Scheme Custom**, **Zigbee Mode Zigbee ED** oraz **USB CDC On Boot Enabled**. Projekt sprawdzamy z pakietem Arduino ESP32 4.0.0 i biblioteką Adafruit ST7735 and ST7789 Library. IDE pobiera układ partycji z pliku `partitions.csv` w katalogu szkicu. Obszary NVS i `zb_fct` zachowują adresy standardowej partycji Zigbee. Ustaw `Erase All Flash Before Sketch Upload` na `Disabled`, aby zachować zapisane parowanie.
3. Zamknij poprzedni monitor USB, wybierz port płytki i wgraj szkic.
4. Otwórz **Serial Monitor**, ustaw **115200** i zakończenie linii **New Line**.

## Użycie

Nowa płytka skanuje kanały 11–26 i wybiera jedyny otwarty koordynator, który przyjmuje urządzenia końcowe. Jeśli widzi kilka otwartych koordynatorów, skanuje ponownie. Przy pompie wybierz **Dodaj termostat** dla wolnego obiegu 1. Na zapisanej sieci płytka próbuje odtworzyć połączenie. Parowanie Zigbee pozostaje w pamięci przy zwykłym wgraniu szkicu.

Po dołączeniu program sprawdza model CESA V2, odczytuje tabelę i uzupełnia powiązania Basic, Thermostat i Temperature Measurement w aktywnym oknie identyfikacji. Wpis termostatu innego urządzenia na EP1 wstrzymuje rejestrację. Po potwierdzeniu trzech wpisów program wysyła nastawę i pierwszy ważny pomiar. Panel pompy potwierdza przypisanie do obiegu. Kolejne raporty są wysyłane co około 30 sekund.

### Zmiana nastawy

- **Jedno krótkie kliknięcie BOOT** podnosi nastawę o 1°C.
- **Dwa szybkie kliknięcia BOOT** obniżają nastawę o 1°C. Drugie naciśnięcie rozpocznij w ciągu 350 ms od puszczenia przycisku. Pojedyncze kliknięcie czeka na to okno, żeby podwójne nie spowodowało chwilowego zwiększenia nastawy.
- Długie przytrzymanie przycisku nie zmienia nastawy. Używaj przycisku po uruchomieniu płytki.

| Komenda USB | Działanie |
|---|---|
| `set=16` | Ustawia 16°C. Można podać np. `set=19.5`. |
| `status` | Pokazuje stan radia, odczyt AHT20, nastawę i wynik jej weryfikacji. |
| `log` | Odtwarza ostatnie komunikaty. |
| `help` | Pokazuje dostępne komendy. |

Nastawa początkowa po restarcie wynosi **16°C**. Akceptowany zakres wynosi 5–32°C. Program potwierdza nastawę przez odczyt z pompy. Komunikat `atlantic.active` oznacza, że pompa zwróciła raportowaną temperaturę jako odczyt pokojowy. Program przesyła wartości, a decyzje o włączeniu ogrzewania pozostają w pompie.

Serial Monitor wymaga zakończenia linii **New Line** lub **Both NL & CR**. Komendy akceptują małe i wielkie litery oraz spacje na początku i końcu.

### Sprawdzenie po wgraniu

Po starcie nastawa wynosi 16°C. Kliknij raz BOOT i sprawdź, czy LCD pokaże 17°C. Kliknij szybko dwa razy i sprawdź, czy wróci do 16°C. W stanie połączenia odczytaj komendą `status`, czy pompa potwierdziła ostatnią nastawę.
