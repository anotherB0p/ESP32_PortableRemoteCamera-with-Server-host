/* ============================
 *        CAMERA (esp32-cam)
 * ============================
 */

#include "esp_camera.h"
#include <WiFi.h>
#include <esp_now.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include "security.h"
#include "esp_wifi.h"

#define DEFAULT_SLEEP_SEC 20
#define HOST_URL "http://192.168.5.1/upload"

static const uint8_t HOST_MAC[6] = { 0xD0,0xEF,0x76,0x5C,0xC0,0x10 }; // MAC хоста

typedef struct __attribute__((packed)) {
  uint8_t cmd;
  union {
    struct { uint8_t capture; uint16_t period; } ctl;
    struct { char ssid[32]; char pwd[64]; } wifi;
  };
} packet_t;

RTC_DATA_ATTR volatile packet_t rx;
Preferences nv;

#if ESP_ARDUINO_VERSION_MAJOR >= 3
void onDataRecv(const esp_now_recv_info_t *, const uint8_t *data, int len)
#else
void onDataRecv(const uint8_t *, const uint8_t *data, int len)
#endif
{
  if (len > sizeof(rx)) len = sizeof(rx);
  memcpy((void*)&rx, data, len);
  Serial.printf("\n← capture: %d, period: %d\n", rx.ctl.capture, rx.ctl.period);
}

void deepSleep(uint32_t sec) {
  Serial.printf("Going to sleep for %d sec...\n", sec);
  esp_sleep_enable_timer_wakeup((uint64_t)sec * 1e6);
  esp_deep_sleep_start();
}

void setupCamera() {
  camera_config_t c = {
    .pin_pwdn = 32, .pin_reset = -1, .pin_xclk = 0,
    .pin_sscb_sda = 26, .pin_sscb_scl = 27,
    .pin_d7 = 35, .pin_d6 = 34, .pin_d5 = 39, .pin_d4 = 36,
    .pin_d3 = 21, .pin_d2 = 19, .pin_d1 = 18, .pin_d0 = 5,
    .pin_vsync = 25, .pin_href = 23, .pin_pclk = 22,
    .xclk_freq_hz = 20000000,
    .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
    .pixel_format = PIXFORMAT_JPEG,
    .frame_size = FRAMESIZE_SXGA,
    .jpeg_quality = 12, .fb_count = 1, .grab_mode = CAMERA_GRAB_WHEN_EMPTY
  };
  esp_camera_deinit();
  delay(100);
  if (esp_camera_init(&c) != ESP_OK) {
    Serial.println("Camera init failed");
    deepSleep(60);
  }
  Serial.println("Camera init OK");
}


void setup() {
  Serial.begin(115200);
  nv.begin("net", false);

  WiFi.mode(WIFI_STA);
  delay(200);
  //esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(4, WIFI_SECOND_CHAN_NONE);
  //esp_wifi_set_promiscuous(false);
  Serial.print("Camera MAC: "); Serial.println(WiFi.macAddress());
  Serial.printf("Current WiFi channel: %d\n", WiFi.channel());
  esp_err_t pwr = esp_wifi_set_max_tx_power(78);   // 78 * 0.25 = 19.5 dBm
  Serial.printf("Tx‑power set: %s\n", esp_err_to_name(pwr));
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    deepSleep(60);
  }
  esp_now_set_pmk((uint8_t*)PMK);
  esp_now_register_recv_cb(onDataRecv);

  esp_now_peer_info_t peer{};
  memcpy(peer.peer_addr, HOST_MAC, 6);
  peer.encrypt = true;
  memcpy(peer.lmk, LMK, 16);
  esp_err_t ok = esp_now_add_peer(&peer);
  Serial.printf("ESP-NOW peer add result: %d\n", ok);

  packet_t ping{}; ping.cmd = 0;
  esp_err_t r = esp_now_send(HOST_MAC, (uint8_t*)&ping, sizeof(ping));
  Serial.printf("ESP-NOW ping send result: %d\n", r);
  delay(300);

  if (rx.cmd == 2) {
    nv.putString("ssid", (const char*)rx.wifi.ssid);
    nv.putString("pwd",  (const char*)rx.wifi.pwd);
    nv.end();
    ESP.restart();
  }

  if (!(rx.cmd == 0 && rx.ctl.capture)) deepSleep(DEFAULT_SLEEP_SEC);

  setupCamera();
  camera_fb_t *fb = esp_camera_fb_get();
  esp_camera_fb_return(fb);
  fb = esp_camera_fb_get();       // взять второй
  if (!fb) deepSleep(15);

  String ssid = nv.getString("ssid", "");
  String pwd  = nv.getString("pwd",  "");
  nv.end();

//  WiFi.begin("ITL-GST", "436942110");
  WiFi.begin("milk-host", "12345678");
//  WiFi.begin(ssid.c_str(), pwd.c_str());
  for (uint32_t t0 = millis(); WiFi.status() != WL_CONNECTED && millis()-t0 < 10000; ) {
  delay(250);
  Serial.printf(".");
}
Serial.println();
Serial.print("WiFi status: "); Serial.println(WiFi.status());   // должно стать 3
Serial.print("IP: ");         Serial.println(WiFi.localIP());

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 7000) delay(50);

  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin(HOST_URL);
    http.addHeader("Content-Type", "image/jpeg");
//    http.POST(fb->buf, fb->len);
    http.setTimeout(10000);
    int httpCode = http.POST(fb->buf, fb->len);
    Serial.printf("Captured frame size: %d bytes\n", fb->len);
    for (int i = fb->len - 2; i < fb->len; i++) {
      Serial.printf("End byte %d: %02X\n", i, fb->buf[i]);
    }
    Serial.printf("HTTP POST result: %d\n", httpCode);
    http.end();  // закрываем соединение
  }
  esp_camera_fb_return(fb);
  delay(1000);
  esp_camera_deinit();
  
  deepSleep(rx.ctl.period ? rx.ctl.period : DEFAULT_SLEEP_SEC);
}

void loop() { }