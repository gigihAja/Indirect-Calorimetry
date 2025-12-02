#include "firebase_user_codes.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// TODO: ganti sesuai project kamu
static const char *PROJECT_ID = "skripsi-9e617";
static const char *API_KEY = "AIzaSyCMgjxacltLzDUv8pI9QqbBCLg4GQn7cWE"; // Web API key Firebase

bool firebase_lookupUserName(const String &code, String &outName)
{
    if (WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[FB] WiFi not connected");
        return false;
    }

    // URL Firestore REST:
    // GET https://firestore.googleapis.com/v1/projects/<PROJECT_ID>/databases/(default)/documents/userCodes/<code>?key=<API_KEY>
    String url = String("https://firestore.googleapis.com/v1/projects/") +
                 PROJECT_ID +
                 "/databases/(default)/documents/userCodes/" +
                 code +
                 "?key=" + API_KEY;

    Serial.print("[FB] GET ");
    Serial.println(url);

    WiFiClientSecure client;
    client.setInsecure(); // untuk dev; kalau mau aman, set root cert

    HTTPClient http;
    if (!http.begin(client, url))
    {
        Serial.println("[FB] http.begin failed");
        return false;
    }

    int httpCode = http.GET();
    if (httpCode == 200)
    {
        String payload = http.getString();
        Serial.println("[FB] 200 OK");
        Serial.println(payload);

        // Parse JSON Firestore
        // Parse JSON Firestore (versi baru)
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, payload);

        if (err)
        {
            Serial.print("[FB] JSON error: ");
            Serial.println(err.c_str());
            http.end();
            return false;
        }

        // Struktur Firestore: { fields: { name: { stringValue: "Gigih" }, ... } }
        JsonVariant nameField = doc["fields"]["name"]["stringValue"];
        if (!nameField.is<String>())
        {
            Serial.println("[FB] 'name' field missing");
            http.end();
            return false;
        }

        outName = nameField.as<String>();
        http.end();
        return true;
    }
    else if (httpCode == 404)
    {
        Serial.println("[FB] 404 Not Found (code tidak ada)");
    }
    else
    {
        Serial.print("[FB] HTTP error: ");
        Serial.println(httpCode);
        Serial.println(http.getString());
    }

    http.end();
    return false;
}
