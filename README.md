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

| Komenda USB | Działanie |
|---|---|
| `set=16` | Ustawia 16°C. Można podać np. `set=19.5`. |
| `status` | Pokazuje stan radia, odczyt AHT20, nastawę i wynik jej weryfikacji. |
| `log` | Odtwarza ostatnie komunikaty. |
| `wifi` | Pokazuje nazwę sieci i adres panelu WWW. |
| `help` | Pokazuje dostępne komendy. |

Nastawa początkowa po restarcie wynosi **16°C**. Akceptowany zakres wynosi 5–32°C. Program potwierdza nastawę przez odczyt z pompy. Komunikat `atlantic.active` oznacza, że pompa zwróciła raportowaną temperaturę jako odczyt pokojowy. Program przesyła wartości, a decyzje o włączeniu ogrzewania pozostają w pompie.

## Panel WWW

1. Przy działającym ESP32 krótko naciśnij i puść **BOOT**. Panel włączy się na 5 minut. Kolejne naciśnięcie liczy czas od nowa. Pełną nazwę sieci pokaże komenda `wifi` w Serial Monitorze.
2. Na telefonie albo komputerze połącz się z siecią Wi‑Fi **Termostat-…**. Hasło pojawi się na LCD. Jeśli telefon zgłosi brak internetu, zachowaj połączenie z siecią termostatu.
3. Otwórz **http://192.168.4.1**, wpisz nową nastawę i wybierz **Zapisz nastawę**. Panel rozróżnia zapis na płytce od potwierdzenia przez pompę. Aktualny odczyt odświeża się co 10 sekund, gdy strona jest widoczna.

Panel obsługuje jedno urządzenie Wi‑Fi naraz i podczas tych 5 minut działa równolegle z Zigbee. Po upływie czasu Wi‑Fi wyłącza się, a termostat nadal komunikuje się przez Zigbee. Hasło składa się z ośmiu losowych cyfr i jest zapisywane w pamięci ESP32. Po aktualizacji wcześniejsze hasło o innym formacie zostanie zastąpione przy pierwszym uruchomieniu panelu. Zmiana nastawy przez WWW działa tak samo jak `set=` przez USB i obowiązuje do restartu ESP32. [Espressif opisuje współdzielenie radia przez Wi‑Fi i Zigbee](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c5/api-guides/coexist.html).

### Sprawdzenie po wgraniu

Po naciśnięciu BOOT sprawdź, czy telefon widzi sieć termostatu. Otwórz panel, zmień nastawę i poczekaj na komunikat o potwierdzeniu przez pompę. Porównaj stan ekranu z odpowiedzią `status` przy 115200 baud. Po pięciu minutach sprawdź, czy sieć Wi‑Fi zniknęła, a w logu nadal pojawiają się raporty Zigbee. W razie niestabilnej łączności zamknij stronę i sprawdź, czy zwykłe raportowanie wraca po zamknięciu panelu.
