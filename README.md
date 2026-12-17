# Termostat do prób z Navilinkiem 128

Szkic dla Waveshare ESP32-C5-LCD-1.47-M (SKU 34960). Płytka skanuje Zigbee, wyświetla wyniki na ST7789 i może na żądanie dołączyć jako urządzenie końcowe do wskazanej sieci. Odbiornik widzi model DIY `ESP32-C5-Room`. USB służy do wydawania poleceń i zbierania logów. Połączenie z odbiornikiem przy pompie odbywa się radiowo.

## Wgranie przez Arduino IDE

1. W preferencjach dodaj adres pakietu płytek Espressif `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. Projekt korzysta z **esp32 by Espressif Systems 4.0.0**.
2. W menedżerze bibliotek wybierz **Adafruit ST7735 and ST7789 Library 1.12.0**, **Adafruit GFX Library 2.0.1** i **Adafruit BusIO 1.17.4**.
3. Otwórz `termostat.ino`. W menu **Narzędzia** ustaw **ESP32C5 Dev Module**, flash **4 MB**, **Zigbee Mode → Zigbee ED (end device)**, **Partition Scheme → Zigbee 4MB with spiffs** i **USB CDC On Boot → Enabled**.
4. Podłącz płytkę przewodem USB-C z transmisją danych, wybierz port i kliknij **Wgraj**. Otwórz monitor portu szeregowego, wybierz **115200** i zakończenie linii **Nowa linia** lub **CR i LF**.

## Pierwsze parowanie przez USB

1. Zostaw obecny Navilink sparowany. Wyślij `scan`, poczekaj na `scan.end`, następnie wyślij `list`. Zapisz identyfikatory widocznych sieci.
2. Włącz na swoim odbiorniku Atlantic zwykły tryb dodawania termostatu. Powtórz `scan` i `list`. Szukaj sieci, która teraz pokazuje `permit=1`. Jeśli dostępnych jest kilka, sprawdź kanał i PAN ID w diagnostyce Navilinka lub porównaj wyniki sprzed otwarcia i po zamknięciu okna.
3. Wyślij `pair IDENTYFIKATOR`, zastępując słowo IDENTYFIKATOR dokładnie 16 cyframi szesnastkowymi z pola `ext=` wybranej sieci. Firmware ustawia ten rozszerzony PAN ID jako cel i po dołączeniu sprawdza go ponownie. Jedno polecenie uruchamia jedną próbę.
4. Wyślij `status`. Stan `joined` i wpis `network.info` oznaczają udane dołączenie na poziomie Zigbee. Po ponownym uruchomieniu `restored` oznacza, że stos odtworzył dane zapisanej sieci. Odpowiedź na odczyt deskryptora pozwala osobno sprawdzić, czy konkretny odbiornik aktualnie odpowiada.

## Sterowanie przyciskiem BOOT

Po uruchomieniu na nowej płytce skan powtarza się automatycznie. Krótkie naciśnięcie BOOT uruchamia skan do ręcznego wyboru. Na ekranie **Wybierz siec** krótkie naciśnięcia przechodzą do kolejnych pozycji, a po ostatniej uruchamiają nowy skan. Na własnej sieci z komunikatem **Parowanie otwarte** przytrzymaj BOOT przez co najmniej 1,5 sekundy i puść. LCD pokaże wynik.

## Polecenia USB

- `help` wyświetla listę poleceń.
- `scan` skanuje kanały 11–26 na niesparowanej płytce i zatrzymuje wyniki do wyboru. `list` wypisuje wynik ostatniego skanu.
- `pair IDENTYFIKATOR` rozpoczyna parowanie z otwartą siecią z ostatniego skanu.
- `status` wypisuje stan, numery skanu i próby, pamięć, ostatni błąd oraz informacje o zapisanej lub właśnie dołączonej sieci.
- `discover 0000` pyta koordynator o listę punktów końcowych. `discover 0000/01` pyta o profil, typ urządzenia oraz klastry serwera i klienta na punkcie 01. Obie części adresu są szesnastkowe. W instalacji z osobnym koordynatorem podstaw krótki adres interfejsu Atlantic. Pole `local=` to adres samego ESP.
- `log` wypisuje do 128 ostatnich wpisów zapisanych w RAM. Numer `#` określa kolejność, a `t=` czas od startu. Po restarcie historia zaczyna się od nowa. Przy dłuższej sesji zostaw monitor otwarty i skopiuj jego zawartość.

## Co sprawdzić po dołączeniu

W eksperymencie z Navilinkiem 128 autor wskazał punkt **1 interfejsu** jako związany z ogrzewaniem i punkt **2 oryginalnego pilota** jako źródło raportów temperatury. Opisał też przypadki opuszczenia sieci po dołączeniu. Na własnym odbiorniku zacznij od odczytu listy punktów, potem deskryptora punktu 1, jeżeli występuje. Szukaj klastra **0201** (termostat) i **0402** (pomiar temperatury) oraz roli każdego z nich. Następny etap rozwoju to odczyt aktualnej nastawy i porównanie jej z Navilinkiem, a potem sprawdzenie, jak odbiornik korzysta z raportów rzeczywistego czujnika pokojowego. Obecny prototyp podaje stan pomiaru „niedostępny”. Obsługa nastaw i raportów temperatury wymaga weryfikacji z odbiornikiem. [Eksperyment z Navilinkiem 125/128](https://github.com/Koenkk/zigbee2mqtt/discussions/16807)

Do analizy skopiuj log od `pair.begin` przez `bdb.result` do odpowiedzi `zdo.endpoints` i `zdo.cluster` lub `error`. Przy problemie z wykryciem sieci dołącz też `scan.begin`, `scan.beacon` i `scan.end` sprzed otwarcia okna i po jego otwarciu. `aps.rx` i `zcl.rx` opisują komunikaty, które otrzymał ESP. Dopisz model pompy, komunikat z jej ekranu i to, czy pojawiła się informacja o nowym termostacie.

Parametry LCD i GPIO podaje [dokumentacja Waveshare](https://docs.waveshare.com/ESP32-C5-LCD-1.47). Schemat połączeń systemu i tryby parowania opisuje [instrukcja Navilink 125/128](https://downloads.acv.com/2252-6-PL__NAVILINK_125_128__MANUAL_USE_INS__NO_BRAND.pdf).
