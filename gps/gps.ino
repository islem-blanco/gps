#include <Arduino.h>
#include <ArduinoJson.h>

#define RXD2 16
#define TXD2 17

// ── Configuration GPRS ──────────────────────────────────────
const char* APN      = "internet";
const char* APN_USER = "";
const char* APN_PASS = "";

// ── Configuration MQTT HiveMQ public ────────────────────────
const char* MQTT_HOST   = "broker.hivemq.com";
const int   MQTT_PORT   = 1883;
const char* MQTT_CLIENT = "ESP32-Shifter-001";
const char* MQTT_TOPIC  = "gps/position";
#define MQTT_KEEP_ALIVE 60

// ── Variables globales ───────────────────────────────────────
String buffer            = "";
unsigned long dernierAppel   = 0;
unsigned long dernierPublish = 0;
unsigned long dernierPing    = 0;
String derniereVille         = "...";
bool mqttConnecte            = false;

// ════════════════════════════════════════════════════════════
// Helpers AT
// ════════════════════════════════════════════════════════════
void flushSerial1() {
  delay(300);
  while (Serial1.available()) Serial1.read();
}

bool sendAT(const String& cmd, const String& expected, unsigned long timeout = 5000) {
  flushSerial1();
  Serial.println("[AT] >> " + cmd);
  Serial1.println(cmd);
  unsigned long t = millis();
  String resp = "";
  while (millis() - t < timeout) {
    while (Serial1.available()) resp += (char)Serial1.read();
    if (resp.indexOf(expected) != -1) {
      Serial.println("[AT] << OK");
      return true;
    }
  }
  Serial.println("[AT] TIMEOUT – got: " + resp.substring(0, 80));
  return false;
}

// ════════════════════════════════════════════════════════════
// GPS : couper / reprendre le flux NMEA
// ════════════════════════════════════════════════════════════
void gpsStopStream() {
  Serial1.println("AT+CGPSOUT=0");
  delay(1200);
  flushSerial1();
}

void gpsStartStream() {
  flushSerial1();
  sendAT("AT+CGPSOUT=255", "OK", 3000);
  flushSerial1();
}

// ════════════════════════════════════════════════════════════
// Extraction simple de champ JSON (clé : "valeur")
// ════════════════════════════════════════════════════════════
String extractJson(const String& json, const String& key) {
  int idx = json.indexOf(key);
  if (idx == -1) return "";
  int colon = json.indexOf(":", idx);
  if (colon == -1) return "";
  int q1 = json.indexOf("\"", colon + 1);
  if (q1 == -1) return "";
  int q2 = json.indexOf("\"", q1 + 1);
  if (q2 == -1) return "";
  return json.substring(q1 + 1, q2);
}

// ════════════════════════════════════════════════════════════
// Fermer la connexion TCP (avant d'utiliser HTTP)
// ════════════════════════════════════════════════════════════
void closeTCP() {
  Serial1.println("AT+CIPCLOSE");
  delay(2000);
  flushSerial1();
  Serial.println("[TCP] Fermé");
}

// ════════════════════════════════════════════════════════════
// Rouvrir la connexion MQTT après l'appel HTTP
// ════════════════════════════════════════════════════════════

// --- Déclaration forward ---
bool mqttConnect();

bool reopenMQTT() {
  Serial.println("[MQTT] Reconnexion...");
  String cmd = "AT+CIPSTART=\"TCP\",\"" + String(MQTT_HOST)
               + "\"," + String(MQTT_PORT);
  if (!sendAT(cmd, "CONNECT", 15000)) {
    Serial.println("[MQTT] CIPSTART échoué");
    mqttConnecte = false;
    return false;
  }
  delay(500);
  if (!mqttConnect()) {
    Serial.println("[MQTT] CONNACK échoué");
    mqttConnecte = false;
    return false;
  }
  mqttConnecte = true;
  Serial.println("[MQTT] Reconnecté ✓");
  return true;
}

// ════════════════════════════════════════════════════════════
// Reverse geocoding via BigDataCloud HTTP (sans proxy, sans HTTPS)
// ════════════════════════════════════════════════════════════
String getVille(float lat, float lon) {
  gpsStopStream();
  closeTCP();
  delay(500);

  String url = "http://api-bdc.net/data/reverse-geocode-client?latitude="
               + String(lat, 6)
               + "&longitude=" + String(lon, 6)
               + "&localityLanguage=fr";

  Serial.println("[GEO] URL: " + url);

  String ville = "Localisation inconnue";

  sendAT("AT+HTTPTERM", "OK", 3000);
  delay(500);

  if (!sendAT("AT+HTTPINIT", "OK", 5000)) goto reopen;

  sendAT("AT+HTTPPARA=\"CID\",1",               "OK", 3000);
  sendAT("AT+HTTPPARA=\"URL\",\"" + url + "\"", "OK", 5000);

  if (sendAT("AT+HTTPACTION=0", "OK", 25000)) {

    String actionResp = "";
    unsigned long t = millis();
    while (millis() - t < 20000) {
      while (Serial1.available()) actionResp += (char)Serial1.read();
      if (actionResp.indexOf("+HTTPACTION:") != -1) break;
      delay(100);
    }
    Serial.println("[+HTTPACTION] " + actionResp);

    if (actionResp.indexOf(",200,") != -1) {

      Serial1.println("AT+HTTPREAD");
      delay(1500);

      String response = "";
      t = millis();
      while (millis() - t < 10000) {
        while (Serial1.available()) response += (char)Serial1.read();
        delay(50);
      }

      // ── Extraction directe depuis la réponse BigDataCloud ──
      //
      // Le JSON ne contient pas "city" ni "locality" au niveau racine.
      // La structure est :
      //   "localityInfo": { "administrative": [ {...,"adminLevel":8,...} ] }
      //
      // On cherche adminLevel 8 (commune) puis 6 (délégation) en fallback,
      // et on nettoie countryName qui contient " (la)" ou " (le)".

      // 1. Chercher adminLevel 8 → commune (ex: "Ghar El Melh")
      String commune = "";
      int searchPos = 0;
      while (true) {
        int lvlIdx = response.indexOf("\"adminLevel\": 8", searchPos);
        if (lvlIdx == -1) break;
        // Remonter en arrière pour trouver le "name" de ce bloc
        int blockStart = response.lastIndexOf("{", lvlIdx);
        if (blockStart == -1) break;
        String bloc = response.substring(blockStart, lvlIdx + 20);
        String nom  = extractJson(bloc, "\"name\"");
        if (nom.length() > 0) { commune = nom; break; }
        searchPos = lvlIdx + 1;
      }

      // 2. Fallback adminLevel 6 si pas de niveau 8
      if (commune.length() == 0) {
        searchPos = 0;
        while (true) {
          int lvlIdx = response.indexOf("\"adminLevel\": 6", searchPos);
          if (lvlIdx == -1) break;
          int blockStart = response.lastIndexOf("{", lvlIdx);
          if (blockStart == -1) break;
          String bloc = response.substring(blockStart, lvlIdx + 20);
          String nom  = extractJson(bloc, "\"name\"");
          if (nom.length() > 0) { commune = nom; break; }
          searchPos = lvlIdx + 1;
        }
      }

      // 3. Pays — nettoyer " (la)", " (le)", " (les)", " (l')"
      String country = extractJson(response, "\"countryName\"");
      int parIdx = country.indexOf(" (");
      if (parIdx != -1) country = country.substring(0, parIdx);

      // 4. Assembler
      if (commune.length() > 0) {
        ville = commune;
        if (country.length() > 0) ville += ", " + country;
      } else if (country.length() > 0) {
        ville = country;
      }

      Serial.println("[GEO] Ville extraite: " + ville);
    }
  }

  sendAT("AT+HTTPTERM", "OK", 3000);

reopen:
  delay(500);
  reopenMQTT();
  gpsStartStream();
  return ville;
}

// ════════════════════════════════════════════════════════════
// MQTT sur TCP brut (AT+CIPSTART)
// ════════════════════════════════════════════════════════════
void sendRaw(const uint8_t* data, size_t len) {
  for (size_t i = 0; i < len; i++) Serial1.write(data[i]);
}

bool mqttConnect() {
  String clientId = String(MQTT_CLIENT);
  uint8_t cidLen  = clientId.length();
  uint8_t remLen  = 10 + 2 + cidLen;

  uint8_t pkt[60];
  uint8_t i = 0;

  pkt[i++] = 0x10;         // CONNECT
  pkt[i++] = remLen;
  pkt[i++] = 0x00; pkt[i++] = 0x04;
  pkt[i++] = 'M'; pkt[i++] = 'Q'; pkt[i++] = 'T'; pkt[i++] = 'T';
  pkt[i++] = 0x04;          // protocol level 4 = MQTT 3.1.1
  pkt[i++] = 0x02;          // connect flags : Clean Session
  pkt[i++] = (MQTT_KEEP_ALIVE >> 8) & 0xFF;
  pkt[i++] = MQTT_KEEP_ALIVE & 0xFF;
  pkt[i++] = 0x00;
  pkt[i++] = cidLen;
  for (uint8_t j = 0; j < cidLen; j++) pkt[i++] = clientId[j];

  Serial1.println("AT+CIPSEND=" + String(i));
  delay(600);
  sendRaw(pkt, i);

  // Attendre CONNACK (0x20)
  unsigned long t = millis();
  while (millis() - t < 8000) {
    while (Serial1.available()) {
      uint8_t b = Serial1.read();
      if (b == 0x20) {
        delay(100);
        flushSerial1();
        Serial.println("[MQTT] CONNACK reçu ✓");
        return true;
      }
    }
  }
  Serial.println("[MQTT] CONNACK timeout");
  return false;
}

void mqttPublish(const String& topic, const String& payload) {
  uint8_t tLen   = topic.length();
  uint16_t pLen  = payload.length();
  uint16_t remLen = 2 + tLen + pLen;

  uint8_t pkt[300];
  uint8_t i = 0;

  pkt[i++] = 0x30;    // PUBLISH QoS 0, no retain
  // Remaining length (encodage variable sur 1 ou 2 octets)
  if (remLen < 128) {
    pkt[i++] = remLen;
  } else {
    pkt[i++] = (remLen & 0x7F) | 0x80;
    pkt[i++] = remLen >> 7;
  }
  pkt[i++] = 0x00;
  pkt[i++] = tLen;
  for (uint8_t j = 0; j < tLen; j++) pkt[i++] = topic[j];
  for (uint16_t j = 0; j < pLen; j++) pkt[i++] = payload[j];

  Serial1.println("AT+CIPSEND=" + String(i));
  delay(600);
  sendRaw(pkt, i);
  delay(300);
}

void mqttPing() {
  Serial1.println("AT+CIPSEND=2");
  delay(500);
  uint8_t ping[2] = {0xC0, 0x00};
  sendRaw(ping, 2);
  delay(200);
  flushSerial1();
}

// ════════════════════════════════════════════════════════════
// Init GPRS — deux contextes séparés : SAPBR (HTTP) + CIP (TCP)
// ════════════════════════════════════════════════════════════
bool initGPRS() {
  sendAT("AT",          "OK", 3000);
  sendAT("AT+CPIN?",    "READY", 5000);
  sendAT("AT+CREG?",    "0,1",   10000);
  sendAT("AT+CGATT=1",  "OK",    8000);

  // --- Contexte 1 : SAPBR pour les requêtes HTTP ---
  Serial1.println("AT+SAPBR=0,1");   // fermer si déjà ouvert
  delay(2000);
  flushSerial1();

  sendAT("AT+SAPBR=3,1,\"Contype\",\"GPRS\"",             "OK");
  sendAT("AT+SAPBR=3,1,\"APN\",\""  + String(APN) + "\"", "OK");
  sendAT("AT+SAPBR=3,1,\"USER\",\"" + String(APN_USER) + "\"", "OK");
  sendAT("AT+SAPBR=3,1,\"PWD\",\""  + String(APN_PASS) + "\"", "OK");

  if (!sendAT("AT+SAPBR=1,1", "OK", 30000)) return false;
  sendAT("AT+SAPBR=2,1", "OK", 3000);

  // --- Contexte 2 : CIP stack pour TCP/MQTT ---
  // IMPORTANT : ne pas utiliser AT+CIPMUX / AT+CIPMODE / AT+CSTT / AT+CIICR
  // quand le bearer SAPBR est déjà ouvert — ils rentrent en conflit.
  // On utilise directement AT+CIPSTART avec le même APN implicite.

  return true;
}

// ════════════════════════════════════════════════════════════
// Init MQTT via TCP
// ════════════════════════════════════════════════════════════
bool initMQTT() {
  String cmd = "AT+CIPSTART=\"TCP\",\"" + String(MQTT_HOST)
               + "\"," + String(MQTT_PORT);
  if (!sendAT(cmd, "CONNECT", 15000)) return false;
  delay(500);
  if (!mqttConnect()) return false;
  mqttConnecte = true;
  Serial.println("[MQTT] Connecté à HiveMQ !");
  return true;
}

// ════════════════════════════════════════════════════════════
// Publication MQTT
// ════════════════════════════════════════════════════════════
void publishMQTT(float lat, float lon, float kmh,
                 const String& latDir, const String& lonDir,
                 const String& date,   const String& heure,
                 const String& ville) {

  if (!mqttConnecte) {
    Serial.println("[MQTT] Non connecté — on tente une reconnexion");
    if (!reopenMQTT()) return;
  }

  gpsStopStream();

  StaticJsonDocument<384> doc;
  doc["ville"]     = ville;
  doc["lat"]       = lat;
  doc["lat_dir"]   = latDir;
  doc["lon"]       = lon;
  doc["lon_dir"]   = lonDir;
  doc["vitesse"]   = kmh;
  doc["date"]      = date;
  doc["heure_utc"] = heure;

  String payload;
  serializeJson(doc, payload);

  mqttPublish(String(MQTT_TOPIC), payload);
  Serial.println("[MQTT] Publié → " + payload);

  gpsStartStream();
}

// ════════════════════════════════════════════════════════════
// Parser NMEA
// ════════════════════════════════════════════════════════════
float nmeaToDegrees(String nmea) {
  float raw = nmea.toFloat();
  int deg   = (int)(raw / 100);
  float min = raw - (deg * 100);
  return deg + (min / 60.0);
}

// ════════════════════════════════════════════════════════════
// Setup
// ════════════════════════════════════════════════════════════
void setup() {
  Serial.begin(115200);
  Serial1.begin(9600, SERIAL_8N1, RXD2, TXD2);
  delay(3000);

  // Allumer GPS
  Serial1.println("AT+CGPSPWR=1");
  delay(1000);
  while (Serial1.available()) Serial1.read();

  Serial1.println("AT+CGPSOUT=255");
  delay(1000);
  while (Serial1.available()) Serial1.read();

  // Couper NMEA avant GPRS
  gpsStopStream();

  Serial.print("Connexion GPRS");
  if (!initGPRS()) {
    Serial.println(" ✗ GPRS échoué.");
    gpsStartStream();
    while (1) delay(1000);
  }
  Serial.println(" ✓ Connecté !");

  Serial.print("Connexion MQTT");
  if (!initMQTT()) {
    Serial.println(" ✗ MQTT échoué.");
    gpsStartStream();
    while (1) delay(1000);
  }
  Serial.println(" ✓ Connecté !");

  // Reprendre NMEA
  gpsStartStream();

  Serial.println("\n╔══════════════════════════════╗");
  Serial.println("║  SHIFTER — GPS SIM808 READY  ║");
  Serial.println("╚══════════════════════════════╝\n");
}

// ════════════════════════════════════════════════════════════
// Loop
// ════════════════════════════════════════════════════════════
void loop() {

  // PINGREQ toutes les 50s pour maintenir la connexion MQTT
  if (mqttConnecte && millis() - dernierPing > 50000) {
    gpsStopStream();
    mqttPing();
    gpsStartStream();
    dernierPing = millis();
  }

  while (Serial1.available()) {
    char c = Serial1.read();
    if (c == '\n') {
      buffer.trim();

      if (buffer.startsWith("$GPRMC")) {
        String champs[12];
        int idx = 0, start = 0;
        for (int i = 0; i <= (int)buffer.length() && idx < 12; i++) {
          if (i == (int)buffer.length() || buffer[i] == ',' || buffer[i] == '*') {
            champs[idx++] = buffer.substring(start, i);
            start = i + 1;
          }
        }

        String statut  = champs[2];
        String latNmea = champs[3];
        String latDir  = champs[4];
        String lonNmea = champs[5];
        String lonDir  = champs[6];
        String vitesse = champs[7];
        String date    = champs[9];
        String heure   = champs[1];

        if (statut == "A" && latNmea.length() > 0) {
          float lat = nmeaToDegrees(latNmea);
          float lon = nmeaToDegrees(lonNmea);
          if (latDir == "S") lat = -lat;
          if (lonDir == "W") lon = -lon;

          float kmh = vitesse.toFloat() * 1.852;

          String h     = heure.substring(0, 2);
          String m     = heure.substring(2, 4);
          String s     = heure.substring(4, 6);
          String jour  = date.substring(0, 2);
          String mois  = date.substring(2, 4);
          String annee = "20" + date.substring(4, 6);

          // Appel API toutes les 60 secondes
          if (millis() - dernierAppel > 60000) {
            derniereVille = getVille(lat, lon);
            dernierAppel  = millis();
          }

          // Affichage Serial
          Serial.println("┌─────────────────────────────────────┐");
          Serial.println("│  ✓ GPS FIX                          │");
          Serial.println("├─────────────────────────────────────┤");
          Serial.println("│  Ville      : " + derniereVille);
          Serial.printf( "│  Latitude   : %.6f %s\n", lat, latDir.c_str());
          Serial.printf( "│  Longitude  : %.6f %s\n", lon, lonDir.c_str());
          Serial.printf( "│  Vitesse    : %.1f km/h\n", kmh);
          Serial.println("│  Date       : " + jour + "/" + mois + "/" + annee);
          Serial.println("│  Heure UTC  : " + h + ":" + m + ":" + s);
          Serial.println("└─────────────────────────────────────┘\n");

          // Publication MQTT toutes les 5 secondes
          if (millis() - dernierPublish > 5000) {
            publishMQTT(lat, lon, kmh, latDir, lonDir,
                        jour + "/" + mois + "/" + annee,
                        h + ":" + m + ":" + s,
                        derniereVille);
            dernierPublish = millis();
          }

        } else {
          Serial.println("⏳ Pas de fix GPS...");
        }
      }

      buffer = "";
    } else {
      buffer += c;
    }
  }
}
