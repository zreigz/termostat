#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <WebServer.h>
#include <esp_random.h>
#include "diagnostyka.h"
#include "web_ui.h"

namespace {
constexpr uint32_t retryDelay = 15000;
constexpr uint32_t windowMs = 5 * 60 * 1000UL;
const IPAddress address(192, 168, 4, 1);
const IPAddress subnet(255, 255, 255, 0);
WebServer server(address, 80);
WebReader readStatus = nullptr;
WebSetter writeTarget = nullptr;
bool active = false;
bool requested = false;
uint32_t requestedAt = 0;
bool routesReady = false;
uint32_t nextStart = 0;
char pass[webPasswordLength + 1]{};
char token[33]{};
char name[24]{};

const char page[] PROGMEM = R"HTML(<!doctype html>
<html lang="pl">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Termostat pokojowy</title>
<style>
:root{color-scheme:dark;font:16px/1.5 system-ui,sans-serif;background:#0d1924;color:#eef6fa}
*{box-sizing:border-box}
body{margin:0}
main{width:min(100% - 2rem,34rem);margin:clamp(2rem,9vh,6rem) auto}
h1{font-size:clamp(1.7rem,6vw,2.4rem);line-height:1.15;margin:0 0 .45rem}
.status{color:#afc3cf;margin:0 0 1.65rem;min-height:1.5em}
.readings{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:.75rem;margin-bottom:1.4rem}
.reading,form{background:#152735;border:1px solid #2e4454;border-radius:1rem;padding:clamp(.85rem,3vw,1.25rem)}
.reading p{margin:0;color:#bdd1dc}
.reading strong{display:block;color:#86e5e0;font-size:clamp(1.45rem,6.6vw,2.5rem);letter-spacing:-.04em;font-variant-numeric:tabular-nums;white-space:nowrap}
.reading:last-child strong{color:#ffcd83}
label{display:block;font-weight:650;margin-bottom:.6rem}
.controls{display:flex;flex-wrap:wrap;gap:.65rem}
input,button{font:inherit;border-radius:.65rem;min-height:3rem;padding:.45rem .8rem}
input{flex:1 1 7rem;min-width:0;background:#0d1924;border:1px solid #637984;color:inherit}
button{flex:1 0 auto;background:#86e5e0;color:#10232b;font-weight:750;border:0;cursor:pointer}
button:disabled{opacity:.55;cursor:default}
input:focus-visible,button:focus-visible{outline:2px solid #ffcd83;outline-offset:3px}
.message{margin:.75rem 0 0;color:#bdd1dc}
.error{color:#ffb5a7}
</style>
<main>
<h1>Termostat pokojowy</h1>
<p class="status" id="state" role="status">Odczytuję stan ESP32…</p>
<div class="readings">
<section class="reading"><p>W pokoju</p><strong id="actual">—</strong></section>
<section class="reading"><p>Nastawa</p><strong id="target">—</strong></section>
</div>
<form id="settings">
<label for="degrees">Nowa nastawa (°C)</label>
<div class="controls">
<input id="degrees" name="value" type="number" step="0.01" min="5" max="32" required>
<button id="save" type="submit" disabled>Zapisz nastawę</button>
</div>
<p class="message" id="message" role="status">Zakres od 5 do 32°C.</p>
</form>
</main>
<script>
'use strict';
const byId=id=>document.getElementById(id);
const input=byId('degrees'), save=byId('save'), message=byId('message');
let token='', editing=false, saving=false, accepted=false;
const format=new Intl.NumberFormat('pl-PL',{minimumFractionDigits:1,maximumFractionDigits:2});
const degrees=centi=>format.format(centi/100)+' °C';
const states={'POLACZONY':'Połączony z pompą','SPRAWDZAM POMIAR':'Sprawdzam raport temperatury',
  'SPRAWDZ POMPE':'Sprawdź pompę','BLAD RADIA':'Błąd radia','WRACAM DO SIECI':'Ponowne łączenie z pompą',
  'SZUKAM SIECI':'Szukam sieci Zigbee','LACZENIE ZIGBEE':'Łączenie Zigbee',
  'DODAJ TERMOSTAT':'Włącz dodawanie termostatu na pompie','REJESTRACJA':'Rejestracja termostatu'};
function display(data){
  token=data.token;
  byId('actual').textContent=data.current===null?'—':degrees(data.current);
  byId('target').textContent=degrees(data.target);
  byId('state').textContent=states[data.state]||data.state;
  if(!editing && document.activeElement!==input) input.value=data.target/100;
  if(accepted){
    message.classList.remove('error');
    message.textContent=data.confirmed?'Pompa potwierdziła nastawę.':'Nastawa zapisana na ESP32. Czekam na pompę.';
  }
}
async function refresh(){
  if(saving||document.hidden) return;
  try{
    const response=await fetch('/api/status',{cache:'no-store',signal:AbortSignal.timeout(3500)});
    if(!response.ok) throw new Error();
    const data=await response.json();
    if(!saving) display(data);
  }catch{byId('state').textContent='Brak połączenia z ESP32';token='';}
  save.disabled=saving||!token;
}
input.addEventListener('input',()=>{editing=true;accepted=false;});
byId('settings').addEventListener('submit',async event=>{
  event.preventDefault();
  if(saving||!token) return;
  saving=true;save.disabled=true;
  try{
    const response=await fetch('/api/setpoint',{method:'POST',
      body:new URLSearchParams({value:input.value,token}),signal:AbortSignal.timeout(3500)});
    if(!response.ok) throw new Error();
    editing=false;accepted=true;display(await response.json());
  }catch{
    accepted=false;
    message.classList.add('error');
    message.textContent='Sprawdź połączenie i odśwież stronę, aby potwierdzić nastawę.';
  }finally{saving=false;save.disabled=!token;}
});
document.addEventListener('visibilitychange',refresh);
refresh();setInterval(refresh,10000);
</script>
</html>)HTML";

void headers() {
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Content-Type-Options", "nosniff");
  server.sendHeader("Content-Security-Policy",
      "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
}
void sendStatus() {
  headers();
  WebStatus s{};
  if (!readStatus(s)) {
    server.send(503, "text/plain; charset=utf-8", "Spróbuj ponownie.");
    return;
  }
  char current[12] = "null";
  if (s.current != INT16_MIN) snprintf(current, sizeof(current), "%d", s.current);
  char body[250];
  // Nazwy stanu są stałymi napisami z firmware, bez znaków składni JSON.
  snprintf(body, sizeof(body), "{\"current\":%s,\"target\":%d,\"state\":\"%s\",\"confirmed\":%s,\"token\":\"%s\"}",
           current, s.target, s.state, s.confirmed ? "true" : "false", token);
  server.send(200, "application/json", body);
}
void setTarget() {
  if (server.arg("token") != token) {
    headers();
    server.send(403, "text/plain; charset=utf-8", "Odśwież stronę.");
    return;
  }
  String value = server.arg("value");
  if (value.isEmpty() || value.length() > 5 || !writeTarget(value.c_str())) {
    headers();
    server.send(400, "text/plain; charset=utf-8", "Nie udało się ustawić temperatury. Zakres od 5 do 32°C.");
    return;
  }
  sendStatus();
}
void startWeb() {
  if (!WiFi.mode(WIFI_AP)) {
    logEvent("wifi.error", "tryb_AP");
    return;
  }
  uint8_t bytes[16];
  esp_fill_random(bytes, sizeof(bytes));
  for (size_t i = 0; i < sizeof(bytes); ++i) snprintf(token + i*2, 3, "%02x", bytes[i]);
  if (!pass[0]) {
    Preferences settings;
    bool opened = settings.begin("termostat-web", false);
    constexpr char digits[] = "0123456789";
    size_t saved = opened && settings.getStringLength("password") == sizeof(pass)
        ? settings.getString("password", pass, sizeof(pass)) : 0;
    if (saved != sizeof(pass) || strspn(pass, digits) != webPasswordLength) {
      // Draw uniformly from 00000000 through 99999999, including leading zeroes.
      constexpr uint32_t combinations = 100000000;
      constexpr uint32_t limit = UINT32_MAX - UINT32_MAX % combinations;
      uint32_t random;
      do { random = esp_random(); } while (random >= limit);
      snprintf(pass, sizeof(pass), "%08lu", static_cast<unsigned long>(random % combinations));
      if (opened && !settings.putString("password", pass))
        logEvent("wifi.error", "zapis_hasla");
    }
    if (opened) settings.end();
  }
  if (!WiFi.softAPConfig(address, address, subnet) || !WiFi.softAP(name, pass, 1, 0, 1)) {
    WiFi.softAPdisconnect(true);
    logEvent("wifi.error", "uruchomienie_AP");
    return;
  }
  if (!routesReady) {
    server.on("/", HTTP_GET, [] { headers(); server.send_P(200, "text/html; charset=utf-8", page); });
    server.on("/api/status", HTTP_GET, sendStatus);
    server.on("/api/setpoint", HTTP_POST, setTarget);
    server.onNotFound([] { headers(); server.send(404, "text/plain; charset=utf-8", "Brak strony."); });
    routesReady = true;
  }
  server.begin();
  active = true;
  logWebStatus();
}
}

void initWeb(WebReader reader, WebSetter setter) {
  readStatus = reader;
  writeTarget = setter;
  snprintf(name, sizeof(name), "Termostat-%04X", unsigned(ESP.getEfuseMac() & 0xffff));
}
void requestWebWindow() {
  requestedAt = millis();
  requested = true;
  nextStart = requestedAt;
  logEvent("wifi", "panel WWW na 5 min");
}
void logWebStatus() {
  if (active) logEvent("wifi", "SSID=%s adres=http://192.168.4.1 haslo_na_LCD", name);
  else if (requested) logEvent("wifi", "uruchamiam panel WWW");
  else logEvent("wifi", "panel wylaczony; nacisnij BOOT");
}
void serviceWeb() {
  if (!requested) return;
  uint32_t now = millis();
  if (now - requestedAt >= windowMs) {
    requested = false;
    if (active) {
      server.stop();
      WiFi.softAPdisconnect(true);
      active = false;
      logEvent("wifi", "panel WWW wylaczony po 5 min");
    }
    return;
  }
  if (active) server.handleClient();
  else if (readStatus && int32_t(now - nextStart) >= 0) {
    nextStart = now + retryDelay;
    startWeb();
  }
}
const char *webPassword() { return active ? pass : ""; }
