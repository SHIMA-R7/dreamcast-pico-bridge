#include <Arduino.h>
#include <Preferences.h>

// One-time local USB setup. Credentials are stored in ESP32 NVS, never in this source.
void setup() {
  Serial.begin(115200);
  Serial.setTimeout(120000);
  delay(1500);
  Serial.println("Enter 2.4 GHz Wi-Fi SSID, then newline:");
  String ssid = Serial.readStringUntil('\n');
  ssid.trim();
  Serial.println("Enter Wi-Fi password, then newline:");
  String password = Serial.readStringUntil('\n');
  password.trim();
  if (!ssid.length() || !password.length()) {
    Serial.println("No settings saved");
    return;
  }
  Preferences prefs;
  if (!prefs.begin("dc_remote", false)) {
    Serial.println("NVS open failed");
    return;
  }
  bool ok = prefs.putString("ssid", ssid) == ssid.length();
  ok &= prefs.putString("password", password) == password.length();
  prefs.end();
  password = "";
  Serial.println(ok ? "Wi-Fi settings saved" : "NVS write failed");
}

void loop() { delay(1000); }
