#pragma once
/* ---------- ESP-NOW AES-ключи ---------
   PMK  – общий (16 симв. макс.)
   LMK  – уникален для пары «хост ↔ камера»
   Измените оба, чтобы трафик был только ваш!           */
static const char PMK[] = "camProject#2025";
static const uint8_t LMK[16] = {
  0xA4,0x07,0xB9,0x55,0x20,0x20,0x25,0x01,
  0x71,0xC3,0x5E,0xD9,0x99,0x00,0xAA,0x11
};