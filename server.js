const mqtt    = require("mqtt");
const http    = require("http");
const https   = require("https");
const url     = require("url");

// ── Serveur proxy geocoding ──────────────────────────────────
const server = http.createServer((req, res) => {
  const parsed = url.parse(req.url, true);

  if (parsed.pathname === "/geo") {
    const lat = parsed.query.lat;
    const lon = parsed.query.lon;

    if (!lat || !lon) {
      res.writeHead(400);
      res.end("bad request");
      return;
    }

    const apiUrl = `https://nominatim.openstreetmap.org/reverse?format=json&lat=${lat}&lon=${lon}`;
    const options = {
      headers: { "User-Agent": "ESP32-Shifter/1.0" }
    };

    https.get(apiUrl, options, (apiRes) => {
      let data = "";
      apiRes.on("data", chunk => data += chunk);
      apiRes.on("end", () => {
        try {
          const json = JSON.parse(data);
          const addr = json.address || {};
          const lieu = addr.city || addr.town || addr.village || "";
          const pays = addr.country || "";
          const result = lieu + ", " + pays;
          // Réponse minimaliste — juste le texte, pas de JSON
          res.writeHead(200, { "Content-Type": "text/plain" });
          res.end(result);
          console.log("[GEO] " + lat + "," + lon + " → " + result);
        } catch(e) {
          res.writeHead(500);
          res.end("parse error");
        }
      });
    }).on("error", (e) => {
      res.writeHead(500);
      res.end("error");
    });
  } else {
    res.writeHead(404);
    res.end();
  }
});

server.listen(3000, () => {
  console.log("✓ Proxy geocoding sur http://192.168.1.58:3000/geo?lat=XX&lon=YY");
});

// ── MQTT subscriber — identique à avant ─────────────────────
const client = mqtt.connect("mqtt://broker.hivemq.com:1883", {
  clientId: "NodeJS-Shifter-Server-001",
  clean: true,
  keepalive: 60,
});

client.on("connect", () => {
  console.log("✓ Connecté à HiveMQ public");
  client.subscribe("gps/position", { qos: 0 });
});

client.on("message", (topic, message) => {
  try {
    const d = JSON.parse(message.toString());
    console.log("┌─────────────────────────────────────┐");
    console.log("│  ✓ GPS FIX                          │");
    console.log("├─────────────────────────────────────┤");
    console.log(`│  Ville      : ${d.ville}`);
    console.log(`│  Latitude   : ${d.lat.toFixed(6)} ${d.lat_dir}`);
    console.log(`│  Longitude  : ${d.lon.toFixed(6)} ${d.lon_dir}`);
    console.log(`│  Vitesse    : ${d.vitesse.toFixed(1)} km/h`);
    console.log(`│  Date       : ${d.date}`);
    console.log(`│  Heure UTC  : ${d.heure_utc}`);
    console.log("└─────────────────────────────────────┘\n");
  } catch (e) {
    console.error("Payload invalide:", message.toString());
  }
});