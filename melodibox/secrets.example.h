// Copy this file to secrets.h and fill in your own values.
// secrets.h is git-ignored: never commit real credentials.
#pragma once

// Home Wi-Fi
#define WIFI_SSID     "your-wifi-ssid"
#define WIFI_PASSWORD "your-wifi-password"

// The smart speaker's local IP address (comma-separated), e.g. 192.168.1.50
#define SPEAKER_IP 192, 168, 1, 50

// Spotify app credentials (developer.spotify.com) and a refresh token for
// the listener's account
#define SPOTIFY_CLIENT_ID     "your-spotify-client-id"
#define SPOTIFY_CLIENT_SECRET "your-spotify-client-secret"
#define SPOTIFY_REFRESH_TOKEN "your-spotify-refresh-token"

// Spotify Connect device ID of the speaker
#define TARGET_DEVICE_ID "your-spotify-device-id"

// SinricPro (sinric.pro): app key and secret, and the ID of the virtual
// switch that triggers the "wake the speaker" smart-home routine
#define APP_KEY    "your-sinricpro-app-key"
#define APP_SECRET "your-sinricpro-app-secret"
#define SWITCH_ID  "your-sinricpro-switch-id"
