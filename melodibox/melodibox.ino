/*
 * Melodi Box: a screen-free music player (work in progress)
 *
 * Hardware: ESP32, PN532 NFC reader (I2C), rotary encoder with push button
 * Playback: Spotify Connect (via the Spotify Web API) and web radio (via
 *           Google Cast), on a smart speaker the person already owns.
 *
 * Each card stores what to play as plain text in its NTAG memory:
 *   spotify:album:...   or   radio:<station code or stream URL>
 *
 * All credentials live in secrets.h (git-ignored). See secrets.example.h.
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <HTTPUpdate.h>
#include <base64.h>
#include <ArduinoJson.h>
#include <SinricPro.h>
#include <SinricProSwitch.h>
#include <Wire.h>
#include <Adafruit_PN532.h>
#include <esp8266-google-home-notifier.h>
#include "secrets.h"

// --- FIRMWARE UPDATES (not enabled yet: see checkForUpdates) ---
const String currentFirmwareVersion = "v1.0.0";

#define BAUD_RATE 115200

// --- HARDWARE PINS ---
// PN532 uses the ESP32's default I2C pins: SDA 21, SCL 22
#define PN532_RESET (32)
#define ENCODER_CLK (25)
#define ENCODER_DT  (26)
#define BUTTON_PIN  (27)

// PN532 over I2C: no IRQ pin, reset on GPIO 32
Adafruit_PN532 nfc(-1, PN532_RESET);

// --- CONFIGURATION ---
IPAddress speakerIP(SPEAKER_IP);  // the smart speaker's local IP, from secrets.h

SinricProSwitch &mySwitch = SinricPro[SWITCH_ID];
GoogleHomeNotifier ghn;

String currentAccessToken = "";

// State tracking
String lastScannedUID = "";
unsigned long lastScanTime = 0;
String currentMode = "NONE";  // "SPOTIFY" or "RADIO"
bool isPlaying = false;

String lastPlayedSpotifyURI = "";
String lastPlayedRadioURL = "";

// --- ROTARY ENCODER & BUTTON ---
volatile int encoderPos = 30;  // Start volume at 30%
int lastLoopPos = 30;
int lastVolumeSent = 30;
unsigned long lastTurnTime = 0;
unsigned long lastButtonPress = 0;
bool lastButtonState = HIGH;

bool onPowerState(const String &deviceId, bool &state) {
  return true;
}

// ---------------- HARDWARE INTERRUPTS ----------------

void IRAM_ATTR readEncoder() {
  static unsigned long lastInterruptTime = 0;
  unsigned long interruptTime = millis();

  // 25ms lock: debounces the mechanical detent
  if (interruptTime - lastInterruptTime > 25) {
    if (digitalRead(ENCODER_DT) == HIGH) {
      encoderPos += 5; // Clockwise
    } else {
      encoderPos -= 5; // Counter-clockwise
    }

    if (encoderPos > 100) encoderPos = 100;
    if (encoderPos < 0) encoderPos = 0;

    lastInterruptTime = interruptTime;
  }
}

// ---------------- FIRMWARE UPDATES ----------------
// Checks this repository's releases for newer firmware and installs it.
// The connection is verified against the ESP32's built-in bundle of trusted
// root certificates, so the device only accepts firmware from the real
// GitHub servers. Not called yet: enable it once it has been tested on the
// device (for example, from setup() after Wi-Fi connects).

// Root certificate bundle compiled into the ESP32 Arduino core
extern const uint8_t rootca_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");
#if ESP_ARDUINO_VERSION_MAJOR >= 3
extern const uint8_t rootca_crt_bundle_end[] asm("_binary_x509_crt_bundle_end");
#endif

void useTrustedCertificates(WiFiClientSecure &client) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  client.setCACertBundle(rootca_crt_bundle_start, rootca_crt_bundle_end - rootca_crt_bundle_start);
#else
  client.setCACertBundle(rootca_crt_bundle_start);
#endif
}

void checkForUpdates() {
  Serial.println("\nChecking GitHub for firmware updates...");
  WiFiClientSecure client;
  useTrustedCertificates(client); // verify GitHub's certificate: no tampered updates
  HTTPClient http;

  String versionUrl = "https://raw.githubusercontent.com/superioroil4373/melodibox/main/version.txt";
  String binUrl = "https://github.com/superioroil4373/melodibox/releases/latest/download/firmware.bin";

  http.begin(client, versionUrl);
  int httpCode = http.GET();

  if (httpCode == HTTP_CODE_OK) {
    String latestVersion = http.getString();
    latestVersion.trim();
    if (latestVersion != currentFirmwareVersion && latestVersion != "") {
      Serial.println("New version found! Installing...");
      httpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
      httpUpdate.update(client, binUrl);
    } else {
      Serial.println("Firmware is up to date.");
    }
  }
  http.end();
}

// ---------------- GOOGLE CAST V2 (PORT 8009) ----------------
// Volume and stop are sent as hand-built Cast protobuf messages.

void setSpeakerVolume(int vol) {
  float volumeLevel = constrain(vol / 100.0f, 0.0f, 1.0f);
  Serial.println("Setting Speaker Master Volume to: " + String(vol) + "%");

  WiFiClientSecure castClient;
  castClient.setInsecure();
  castClient.setTimeout(3000); // 3000 ms

  if (!castClient.connect(speakerIP, 8009)) {
    Serial.println("Cast connection to port 8009 failed.");
    return;
  }

  // 1. CONNECT to receiver-0
  String connPayload = "{\"type\":\"CONNECT\"}";
  String connNs = "urn:x-cast:com.google.cast.tp.connection";

  uint8_t packet[256];
  int idx = 0;

  packet[idx++] = 0x08; packet[idx++] = 0x00;
  packet[idx++] = 0x12; packet[idx++] = 0x08; memcpy(&packet[idx], "sender-0", 8); idx += 8;
  packet[idx++] = 0x1a; packet[idx++] = 0x0a; memcpy(&packet[idx], "receiver-0", 10); idx += 10;
  packet[idx++] = 0x22; packet[idx++] = connNs.length(); memcpy(&packet[idx], connNs.c_str(), connNs.length()); idx += connNs.length();
  packet[idx++] = 0x28; packet[idx++] = 0x00;
  packet[idx++] = 0x32; packet[idx++] = connPayload.length(); memcpy(&packet[idx], connPayload.c_str(), connPayload.length()); idx += connPayload.length();

  uint32_t len = htonl(idx);
  castClient.write((uint8_t*)&len, 4);
  castClient.write(packet, idx);

  // 2. SET_VOLUME on receiver-0
  String volPayload = "{\"type\":\"SET_VOLUME\",\"volume\":{\"level\":" + String(volumeLevel, 2) + "},\"requestId\":1}";
  String recNs = "urn:x-cast:com.google.cast.receiver";

  idx = 0;
  packet[idx++] = 0x08; packet[idx++] = 0x00;
  packet[idx++] = 0x12; packet[idx++] = 0x08; memcpy(&packet[idx], "sender-0", 8); idx += 8;
  packet[idx++] = 0x1a; packet[idx++] = 0x0a; memcpy(&packet[idx], "receiver-0", 10); idx += 10;
  packet[idx++] = 0x22; packet[idx++] = recNs.length(); memcpy(&packet[idx], recNs.c_str(), recNs.length()); idx += recNs.length();
  packet[idx++] = 0x28; packet[idx++] = 0x00;
  packet[idx++] = 0x32; packet[idx++] = volPayload.length(); memcpy(&packet[idx], volPayload.c_str(), volPayload.length()); idx += volPayload.length();

  len = htonl(idx);
  castClient.write((uint8_t*)&len, 4);
  castClient.write(packet, idx);

  castClient.stop();
  Serial.println("Master volume updated successfully!");
}

void stopCastPlayback() {
  Serial.println("Executing hardware STOP on speaker...");

  WiFiClientSecure castClient;
  castClient.setInsecure();
  castClient.setTimeout(3000);

  if (!castClient.connect(speakerIP, 8009)) {
    Serial.println("Cast connection failed for STOP.");
    return;
  }

  String connPayload = "{\"type\":\"CONNECT\"}";
  String connNs = "urn:x-cast:com.google.cast.tp.connection";
  uint8_t packet[256];
  int idx = 0;
  packet[idx++] = 0x08; packet[idx++] = 0x00;
  packet[idx++] = 0x12; packet[idx++] = 0x08; memcpy(&packet[idx], "sender-0", 8); idx += 8;
  packet[idx++] = 0x1a; packet[idx++] = 0x0a; memcpy(&packet[idx], "receiver-0", 10); idx += 10;
  packet[idx++] = 0x22; packet[idx++] = connNs.length(); memcpy(&packet[idx], connNs.c_str(), connNs.length()); idx += connNs.length();
  packet[idx++] = 0x28; packet[idx++] = 0x00;
  packet[idx++] = 0x32; packet[idx++] = connPayload.length(); memcpy(&packet[idx], connPayload.c_str(), connPayload.length()); idx += connPayload.length();
  uint32_t len = htonl(idx);
  castClient.write((uint8_t*)&len, 4);
  castClient.write(packet, idx);

  String stopPayload = "{\"type\":\"STOP\",\"requestId\":1}";
  String recNs = "urn:x-cast:com.google.cast.receiver";
  idx = 0;
  packet[idx++] = 0x08; packet[idx++] = 0x00;
  packet[idx++] = 0x12; packet[idx++] = 0x08; memcpy(&packet[idx], "sender-0", 8); idx += 8;
  packet[idx++] = 0x1a; packet[idx++] = 0x0a; memcpy(&packet[idx], "receiver-0", 10); idx += 10;
  packet[idx++] = 0x22; packet[idx++] = recNs.length(); memcpy(&packet[idx], recNs.c_str(), recNs.length()); idx += recNs.length();
  packet[idx++] = 0x28; packet[idx++] = 0x00;
  packet[idx++] = 0x32; packet[idx++] = stopPayload.length(); memcpy(&packet[idx], stopPayload.c_str(), stopPayload.length()); idx += stopPayload.length();
  len = htonl(idx);
  castClient.write((uint8_t*)&len, 4);
  castClient.write(packet, idx);

  castClient.stop();
  isPlaying = false;
  Serial.println("Playback terminated.");
}

// ---------------- SPOTIFY CONTROLS ----------------

// Waits without starving the SinricPro connection
void smartDelay(int ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    SinricPro.handle();
    delay(10);
  }
}

void refreshSpotifyToken() {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, "https://accounts.spotify.com/api/token");
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  String authStr = String(SPOTIFY_CLIENT_ID) + ":" + String(SPOTIFY_CLIENT_SECRET);
  String authBase64 = base64::encode(authStr);
  http.addHeader("Authorization", "Basic " + authBase64);

  String payload = "grant_type=refresh_token&refresh_token=" + String(SPOTIFY_REFRESH_TOKEN);
  int httpResponseCode = http.POST(payload);
  if (httpResponseCode == 200) {
    String response = http.getString();
    JsonDocument doc;
    deserializeJson(doc, response);
    currentAccessToken = doc["access_token"].as<String>();
    Serial.println("Spotify token refreshed.");
  } else {
    Serial.println("Error refreshing token: " + String(httpResponseCode));
  }
  http.end();
  client.stop();
}

int sendSpotifyPlayRequest(String uri) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  http.begin(client, "https://api.spotify.com/v1/me/player/play?device_id=" + String(TARGET_DEVICE_ID));
  http.addHeader("Authorization", "Bearer " + currentAccessToken);
  http.addHeader("Content-Type", "application/json");

  String playPayload = "{\"context_uri\":\"" + uri + "\"}";
  int code = http.PUT(playPayload);
  http.end();
  client.stop();
  return code;
}

int sendSpotifyResumeRequest() {
  if (currentAccessToken == "") refreshSpotifyToken();

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  http.begin(client, "https://api.spotify.com/v1/me/player/play?device_id=" + String(TARGET_DEVICE_ID));
  http.addHeader("Authorization", "Bearer " + currentAccessToken);
  http.addHeader("Content-Length", "0");

  int code = http.PUT("");
  http.end();
  client.stop();
  return code;
}

void toggleSpotifyCommand(String endpoint) {
  if (currentAccessToken == "") refreshSpotifyToken();

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.begin(client, "https://api.spotify.com/v1/me/player/" + endpoint + "?device_id=" + String(TARGET_DEVICE_ID));
  http.addHeader("Authorization", "Bearer " + currentAccessToken);
  http.addHeader("Content-Length", "0");
  http.PUT("");
  http.end();
  client.stop();
}

void wakeSpeakerAndPlaySpotify(String uri) {
  lastPlayedSpotifyURI = uri;

  if (currentAccessToken == "") {
    Serial.println("Fetching fresh Spotify token...");
    refreshSpotifyToken();
  }

  if (currentMode == "RADIO") {
    Serial.println("Stopping web radio before switching to Spotify...");
    stopCastPlayback();
    smartDelay(3000);
  }

  // 1. Optimistic attempt: the speaker may already be awake
  Serial.println("Checking if speaker is already awake...");
  int initialCode = sendSpotifyPlayRequest(uri);

  if (initialCode == 204) {
    Serial.println("Speaker was already awake. Playback started!");
    currentMode = "SPOTIFY";
    isPlaying = true;
    return;
  }
  else if (initialCode == 401) {
    refreshSpotifyToken();
    initialCode = sendSpotifyPlayRequest(uri);
    if (initialCode == 204) {
      currentMode = "SPOTIFY";
      isPlaying = true;
      return;
    }
  }

  // 2. Speaker asleep: flip a SinricPro virtual switch, which triggers a
  //    smart-home routine that wakes the speaker
  Serial.println("Speaker is sleeping (404). Triggering SinricPro wake routine...");
  mySwitch.sendPowerStateEvent(true);

  // 3. Poll Spotify Connect until the speaker appears
  int attempts = 0;
  const int maxAttempts = 12;

  while (attempts < maxAttempts) {
    attempts++;
    int retryDelay = (attempts <= 3) ? 2500 : 3500;
    smartDelay(retryDelay);

    Serial.println("Connecting to Spotify Connect (Attempt " + String(attempts) + "/" + String(maxAttempts) + ")...");
    int playCode = sendSpotifyPlayRequest(uri);

    if (playCode == 204) {
      Serial.println("Speaker online. Spotify playback started!");
      currentMode = "SPOTIFY";
      isPlaying = true;

      // Reset the switch now that playback is active
      mySwitch.sendPowerStateEvent(false);
      return;
    } else if (playCode == 401) {
      refreshSpotifyToken();
    } else if (playCode != 404) {
      Serial.println("Playback call failed with code: " + String(playCode));
      mySwitch.sendPowerStateEvent(false);
      return;
    }
  }

  // Reset the switch if we gave up
  mySwitch.sendPowerStateEvent(false);
  Serial.println("Gave up waiting for speaker. Tap card again.");
}

// ---------------- WEB RADIO ----------------

void playRadioStream(String streamUrl) {
  Serial.println("\n--- CASTING WEB RADIO ---");
  Serial.println("Connecting to speaker at " + speakerIP.toString() + "...");

  stopCastPlayback();
  delay(1000);

  if (!ghn.ip(speakerIP, "en")) {
    Serial.println("Failed to establish speaker IP connection.");
    return;
  }
  lastPlayedRadioURL = streamUrl; // Remember the station for resume
  Serial.println("Sending stream URL to the Google media receiver: " + streamUrl);
  if (ghn.play(streamUrl.c_str())) {
    Serial.println("Success! Live radio stream started.");
    isPlaying = true;
    currentMode = "RADIO";
  } else {
    Serial.println("Radio cast failed! Error: " + String(ghn.getLastError()));
  }
}

// ---------------- PLAY/PAUSE STATE MACHINE ----------------

void handleSmartPlayPause() {
  Serial.println("[Button] Click detected! Mode: " + currentMode + " | Playing: " + String(isPlaying));

  if (currentMode == "RADIO") {
    if (isPlaying) {
      Serial.println("[Radio] Pausing live stream...");
      stopCastPlayback();
      isPlaying = false;
    } else {
      if (lastPlayedRadioURL != "") {
        Serial.println("[Radio] Resuming last stream: " + lastPlayedRadioURL);
        playRadioStream(lastPlayedRadioURL);
      } else {
        Serial.println("[Radio] No previous radio station stored.");
      }
    }
  }
  else if (currentMode == "SPOTIFY") {
    if (isPlaying) {
      Serial.println("[Spotify] Pausing playback...");
      toggleSpotifyCommand("pause");
      isPlaying = false;
    } else {
      Serial.println("[Spotify] Attempting to resume...");
      int playCode = sendSpotifyResumeRequest();

      if (playCode == 204) {
        Serial.println("[Spotify] Resumed.");
        isPlaying = true;
      }
      else if (playCode == 404 || playCode == 403) {
        Serial.println("[Spotify] Speaker asleep. Running the wake routine...");
        if (lastPlayedSpotifyURI != "") {
          wakeSpeakerAndPlaySpotify(lastPlayedSpotifyURI);
        } else {
          Serial.println("[Spotify] No previous album stored.");
        }
      }
    }
  }
}

// ---------------- SETUP & LOOP ----------------

void setupWiFi() {
  Serial.print("Connecting to WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected! IP: " + WiFi.localIP().toString());
}

void setupSinricPro() {
  mySwitch.onPowerState(onPowerState);
  SinricPro.begin(APP_KEY, APP_SECRET);
}

void setup() {
  Serial.begin(BAUD_RATE);
  delay(1000);
  Serial.println("\n--- BOOTING MELODI BOX ---");

  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(ENCODER_CLK, INPUT_PULLUP);
  pinMode(ENCODER_DT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(ENCODER_CLK), readEncoder, FALLING);

  setupWiFi();
  setupSinricPro();

  nfc.begin();
  uint32_t versiondata = nfc.getFirmwareVersion();
  if (!versiondata) {
    Serial.println("Didn't find PN53x board. Check wiring.");
    while (1) delay(1000); // Halt, but keep yielding so the watchdog stays happy
  }

  nfc.SAMConfig();

  // Reset the SinricPro switch at boot
  mySwitch.sendPowerStateEvent(false);
  smartDelay(1000);

  Serial.println("Melodi Box ready for cards!");
}

void loop() {
  SinricPro.handle();

  // 1. --- VOLUME KNOB ---
  // Wait until the knob has been still for 500ms, then send one update
  if (encoderPos != lastLoopPos) {
    lastTurnTime = millis();
    lastLoopPos = encoderPos;
  }

  if (lastLoopPos != lastVolumeSent && (millis() - lastTurnTime > 500)) {
    setSpeakerVolume(lastLoopPos);
    lastVolumeSent = lastLoopPos;
  }

  // 2. --- PLAY/PAUSE BUTTON ---
  bool buttonState = digitalRead(BUTTON_PIN);
  if (buttonState == LOW && lastButtonState == HIGH && (millis() - lastButtonPress > 350)) {
    lastButtonPress = millis();
    handleSmartPlayPause();
  }
  lastButtonState = buttonState;

  // 3. --- NFC CARDS ---
  uint8_t uid[] = { 0, 0, 0, 0, 0, 0, 0 };
  uint8_t uidLength;

  if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLength, 150)) {
    String scannedUID = "";
    for (byte i = 0; i < uidLength; i++) {
      if (uid[i] < 0x10) scannedUID += "0"; // zero-pad so IDs can't collide
      scannedUID += String(uid[i], HEX);
    }

    // Ignore the same card for 8 seconds so it doesn't restart playback
    if (scannedUID == lastScannedUID && (millis() - lastScanTime < 8000)) {
      return;
    }
    lastScannedUID = scannedUID;
    lastScanTime = millis();

    Serial.println("\n--- NEW CARD DETECTED ---");
    Serial.println("UID: " + scannedUID);

    // Read the card's text (NTAG pages 4-31) and keep printable characters
    String extractedText = "";
    for (uint8_t page = 4; page < 32; page++) {
      uint8_t buffer[4];
      if (nfc.ntag2xx_ReadPage(page, buffer)) {
        for (int i = 0; i < 4; i++) {
          if (buffer[i] >= 32 && buffer[i] <= 126) {
            extractedText += (char)buffer[i];
          }
        }
      } else {
        break;
      }
    }

    Serial.println("Raw memory read: " + extractedText);

    int spotifyIndex = extractedText.indexOf("spotify:");
    int radioIndex = extractedText.indexOf("radio:");

    if (spotifyIndex != -1) {
      String uri = extractedText.substring(spotifyIndex);
      uri.trim();

      if (uri.length() < 36) {
        Serial.println("[NFC] Incomplete card read (" + String(uri.length()) + " chars). Please hold card steady.");
        lastScannedUID = "";
        return;
      }

      Serial.println("Routing: SPOTIFY");
      wakeSpeakerAndPlaySpotify(uri);
    }
    else if (radioIndex != -1) {
      Serial.println("Routing: WEB RADIO");
      String stationCode = extractedText.substring(radioIndex + 6);
      stationCode.trim();

      // Short station codes keep the card's text small; full URLs work too
      String streamUrl = "";

      if (stationCode == "bbc4") streamUrl = "http://lsn.lv/bbcradio.m3u8?station=bbc_radio_fourfm&bitrate=96000";
      else if (stationCode == "bbcw") streamUrl = "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service;";
      else if (stationCode == "guaiba") streamUrl = "http://radio.saopaulo01.com.br:10827/stream;";
      else if (stationCode == "continental") streamUrl = "http://cast4.audiostream.com.br:2650/mp3;";
      else if (stationCode == "antena1") streamUrl = "http://hd-antena1.crossradio.com.br/stream/2;";
      else if (stationCode.startsWith("http")) streamUrl = stationCode;

      if (streamUrl != "") {
        Serial.println("Mapped '" + stationCode + "' to URL: " + streamUrl);
        playRadioStream(streamUrl);
      } else {
        Serial.println("Unknown radio station code: " + stationCode);
      }
    }
  }
}
