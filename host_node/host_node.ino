/* ============================
 *          HOST (esp32)
 * ============================
 */

#include <WiFi.h>
#include <WiFiManager.h>
#include <ESPAsyncWebServer.h>
#include <ESPmDNS.h>
#include <esp_now.h>
#include <LittleFS.h>
#define FS LittleFS
#include <time.h>
#include <Preferences.h>
#include "security.h"


Preferences prefs;
String lastTS = "—";
uint8_t camMac[6] = { 0x3C,0x8A,0x1F,0xAF,0x8D,0x2C }; // MAC камеры
char latestName[32];
AsyncWebServer server(80);
volatile bool  wantCapture = false;
AsyncEventSource events("/events");   // глобально

typedef struct __attribute__((packed)) {
  uint8_t cmd;
  union {
    struct { uint8_t capture; uint16_t period; } ctl;
    struct { char ssid[32]; char pwd[64]; } wifi;
  };
} packet_t;

void updateLastTS(const String& ts) {
  lastTS = ts;
  prefs.putString("stamp", lastTS);     // записали во Flash
  events.send(lastTS.c_str(), "jpg");
}

void syncTime()
{
  configTime(/*gmtOffset*/ 3*3600,  /*dst*/ 0,
             "pool.ntp.org", "time.nist.gov");

  // ждём, пока придёт валидное время (epoch > 1971)
  time_t now = 0;
  uint8_t tries = 0;
  while (now < 60*60*24 && tries < 10) {  // ≤ 1 day from 1970‑01‑01
    delay(200);
    now = time(nullptr);
    tries++;
  }
  if (now < 60*60*24)
    Serial.println("❌ NTP не достигнут");
  else
    Serial.printf("✅ Time synced: %s", ctime(&now));
}

void pushWiFiToCam(const char* ssid, const char* pwd) {
  packet_t pkt{}; pkt.cmd = 2;
  strlcpy(pkt.wifi.ssid, ssid, sizeof(pkt.wifi.ssid));
  strlcpy(pkt.wifi.pwd,  pwd,  sizeof(pkt.wifi.pwd));
  esp_now_send(camMac, (uint8_t*)&pkt, sizeof(pkt));
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onPingRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len)
#else
void onPingRecv(const uint8_t *mac, const uint8_t *data, int len)
#endif
{
  int8_t rssi = info->rx_ctrl->rssi;                // ← нужный уровень
    char macStr[18];
    snprintf(macStr, sizeof(macStr),
             "%02X:%02X:%02X:%02X:%02X:%02X",
             info->src_addr[0], info->src_addr[1], info->src_addr[2],
             info->src_addr[3], info->src_addr[4], info->src_addr[5]);
    Serial.printf("From %s  RSSI: %d dBm  len: %d\n", macStr, rssi, len);

  Serial.println(">>> Ping received");
  packet_t out{}; out.cmd = 0;
  out.ctl.capture = wantCapture ? 1 : 0;
  out.ctl.period  = 70; // B0p changed time
  esp_now_send(camMac, (uint8_t*)&out, sizeof(out));
  wantCapture = false;
}

void bodyHandler(AsyncWebServerRequest *req,
                 uint8_t *data, size_t len,
                 size_t index, size_t total) {

  static File f;

  if (index == 0) {                       // первый кусок
    f = FS.open("/latest.jpg", FILE_WRITE);
    Serial.printf("[UPLOAD] Start, %d bytes total\n", total);
  }

  if (f) f.write(data, len);              // пишем очередной блок

  if (index + len == total) {             // последний кусок
    if (f) { f.close(); Serial.println("[UPLOAD] Done"); }
    time_t now = time(nullptr);            // ← синхронизируйте NTP в setup()
    struct tm t;
    localtime_r(&now, &t);                 // разложили epoch по полям
    char buf[20];                          // "dd.mm.yyyy HH:MM:SS" = 19 + '\0'
    strftime(buf, sizeof(buf),
         "%d.%m.%Y %H:%M:%S", &t);
    lastTS = String(buf);
//    lastTS     = String(ctime(&now));      // «Sat Jul 26 12:34:56 2025\n»
    req->send(200, "text/plain", "Saved"); // <-- ТОЛЬКО ЗДЕСЬ
    updateLastTS(lastTS);
    //events.send(lastTS.c_str(), "jpg");          // push всем браузерам (см. Шаг C)
  }
}

void setup() {
  Serial.begin(115200);
  prefs.begin("clock", false); 
  if (!FS.begin(true)) {
    Serial.println("LittleFS mount failed!");
    return;
  }

  WiFiManager wm;
  if (!wm.autoConnect("ESP-SETUP", "12345678")) ESP.restart();

  Serial.print("WiFi channel: "); Serial.println(WiFi.channel());
  Serial.print("Host MAC: "); Serial.println(WiFi.macAddress());

  WiFi.mode(WIFI_AP_STA);
  delay(300);
  Serial.print("Host STA  IP: "); Serial.println(WiFi.localIP());
  Serial.print("Host AP   IP: "); Serial.println(WiFi.softAPIP());
  syncTime();
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed"); return;
  }
  esp_err_t pwr = esp_wifi_set_max_tx_power(78);   // 78 * 0.25 = 19.5 dBm
  Serial.printf("Tx‑power set: %s\n", esp_err_to_name(pwr));
  esp_now_set_pmk((uint8_t*)PMK);
  esp_now_register_recv_cb(onPingRecv);

  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, camMac, 6);
  peer.encrypt = true; memcpy(peer.lmk, LMK, 16);
  esp_now_add_peer(&peer);

//  MDNS.begin("milkcam");

  server.serveStatic("/", FS, "/").setDefaultFile("index.html");
  server.serveStatic("/style.css", FS, "/style.css");
  server.serveStatic("/latest.jpg", FS, "/latest.jpg").setCacheControl("no-cache");

  server.on("/capture", HTTP_GET, [](AsyncWebServerRequest *r) {
    wantCapture = true;
    r->send(200,"text/plain; charset=utf-8","Запрос отправлен");
  });
  server.on("/upload", HTTP_POST, [](AsyncWebServerRequest *r) {
    r->send(200,"text/plain","OK");
  }, nullptr, bodyHandler);

  // host_node.ino
  IPAddress apIP(192,168,5,1);
  IPAddress gw  (192,168,5,1);
  IPAddress mask(255,255,255,0);

  WiFi.softAPConfig(apIP, gw, mask);
  WiFi.softAP("milk-host", "12345678", 11);   // канал тот же
                          // теперь слушает 5.1 и 4.10
  server.addHandler(&events);
  lastTS = prefs.getString("stamp", "—");
  events.onConnect([](AsyncEventSourceClient *client){
  if (client->lastId() == 0 && lastTS != "—") {
    client->send(lastTS.c_str(), "jpg", millis());  // ✅ OK
    }
  });
  server.begin();
  Serial.println("HTTP server started");
  pushWiFiToCam(WiFi.SSID().c_str(), WiFi.psk().c_str());
}

void loop() {}
