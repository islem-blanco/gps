import 'dart:convert';
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import 'package:mqtt_client/mqtt_client.dart';
import 'package:mqtt_client/mqtt_browser_client.dart';   // ← CHANGEMENT IMPORTANT

class GpsMapScreen extends StatefulWidget {
  const GpsMapScreen({super.key});

  @override
  State<GpsMapScreen> createState() => _GpsMapScreenState();
}

class _GpsMapScreenState extends State<GpsMapScreen> {
  // ── MQTT ─────────────────────────────────────────────────
  static const String _broker = 'broker.hivemq.com';
  static const String _topic = 'gps/position';
  static const int _port = 1883;

  MqttBrowserClient? _client;        // ← Changé en MqttBrowserClient

  // ── État GPS ──────────────────────────────────────────────
  LatLng? _currentPos;
  String _ville = 'En attente de signal...';
  double _vitesse = 0.0;
  String _heure = '';
  bool _connected = false;

  final List<LatLng> _track = [];
  final _mapController = MapController();

  @override
  void initState() {
    super.initState();
    _connectMqtt();
  }

  @override
  void dispose() {
    _client?.disconnect();
    _mapController.dispose();
    super.dispose();
  }

  // ════════════════════════════════════════════════════════
  // Connexion MQTT (Version Web)
  // ════════════════════════════════════════════════════════
 Future<void> _connectMqtt() async {
  // Configuration correcte pour HiveMQ sur Web
  _client = MqttBrowserClient(
    'ws://broker.hivemq.com:8000/mqtt',   // ← Port 8000 + /mqtt obligatoire
    'flutter-shifter-${DateTime.now().millisecondsSinceEpoch}',
  );

  _client!.port = 8000;                    // ← Important
  _client!.keepAlivePeriod = 60;
  _client!.logging(on: true);

  _client!.onConnected = () {
    print("✅ MQTT Connecté avec succès via WebSocket !");
    setState(() => _connected = true);
  };

  _client!.onDisconnected = () {
    print("❌ MQTT Déconnecté");
    setState(() => _connected = false);
  };

  _client!.onSubscribed = (topic) => print("✅ Abonné au topic : $topic");

  final connMsg = MqttConnectMessage()
      .withClientIdentifier(_client!.clientIdentifier)
      .startClean()
      .withWillQos(MqttQos.atMostOnce);

  _client!.connectionMessage = connMsg;

  try {
    print("🔄 Tentative de connexion MQTT sur ws://broker.hivemq.com:8000/mqtt");
    await _client!.connect();

    if (_client!.connectionStatus!.state == MqttConnectionState.connected) {
      print("🚀 Connexion réussie !");
      _client!.subscribe(_topic, MqttQos.atMostOnce);
      _client!.updates!.listen(_onMessage);
    }
  } catch (e) {
    print("❌ Erreur de connexion MQTT : $e");
    setState(() => _connected = false);
  }
}

  // ════════════════════════════════════════════════════════
  // Réception des messages
  // ════════════════════════════════════════════════════════
  void _onMessage(List<MqttReceivedMessage<MqttMessage>> messages) {
    for (var message in messages) {
      final payload = message.payload as MqttPublishMessage;
      final raw = MqttPublishPayload.bytesToStringAsString(payload.payload.message);

      print("📥 Message reçu : $raw");

      try {
        final d = jsonDecode(raw) as Map<String, dynamic>;

        final lat = (d['lat'] as num).toDouble();
        final lon = (d['lon'] as num).toDouble();

        final latFinal = (d['lat_dir'] ?? 'N') == 'S' ? -lat : lat;
        final lonFinal = (d['lon_dir'] ?? 'E') == 'W' ? -lon : lon;

        final newPos = LatLng(latFinal, lonFinal);

        setState(() {
          _currentPos = newPos;
          _ville = (d['ville'] ?? 'Sfax, Tunisie').toString();
          _vitesse = (d['vitesse'] as num?)?.toDouble() ?? 0.0;
          _heure = (d['heure_utc'] ?? '').toString();

          if (_track.isEmpty || _track.last != newPos) {
            _track.add(newPos);
            if (_track.length > 500) _track.removeAt(0);
          }
        });

        _mapController.move(newPos, 15.0);
        print("📍 Position mise à jour : $newPos");
      } catch (e) {
        print("❌ Erreur parsing JSON : $e");
        print("Payload : $raw");
      }
    }
  }

  // ... Le reste de ton build() reste identique ...

  // ════════════════════════════════════════════════════════
  // UI
  // ════════════════════════════════════════════════════════
  @override
  Widget build(BuildContext context) {
    return Scaffold(
      backgroundColor: const Color(0xFF0F0F14),
      body: SafeArea(
        child: Stack(
          children: [
            // ── Carte avec OSM (version fiable) ─────────────────────
            FlutterMap(
              mapController: _mapController,
              options: MapOptions(
                initialCenter: _currentPos ?? const LatLng(34.7406, 10.7603), // Sfax
                initialZoom: 13.0,
                minZoom: 5.0,
                maxZoom: 18.0,
              ),
              children: [
                // === TILE LAYER OSM (le plus stable) ===
                TileLayer(
                  urlTemplate: 'https://tile.openstreetmap.org/{z}/{x}/{y}.png',
                  userAgentPackageName: 'com.example.shifter', // ← Change si ton package name est différent
                  // Optionnel : pour éviter les erreurs de cache
                  tileProvider: NetworkTileProvider(),
                ),

                // Polyligne (trajectoire)
                if (_track.length > 1)
                  PolylineLayer(
                    polylines: [
                      Polyline(
                        points: _track,
                        strokeWidth: 4.0,
                        color: const Color(0xFF4FC3F7),
                      ),
                    ],
                  ),

                // Marqueur position actuelle
                if (_currentPos != null)
                  MarkerLayer(
                    markers: [
                      Marker(
                        point: _currentPos!,
                        width: 50,
                        height: 50,
                        child: const _PulsingMarker(),
                      ),
                    ],
                  ),
              ],
            ),

            // Header
            Positioned(top: 16, left: 16, right: 16, child: _buildHeader()),

            // Info card en bas
            Positioned(
              bottom: 24,
              left: 16,
              right: 16,
              child: _buildInfoCard(),
            ),
          ],
        ),
      ),
    );
  }

  Widget _buildHeader() {
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
      decoration: BoxDecoration(
        color: const Color(0xCC0F0F14),
        borderRadius: BorderRadius.circular(14),
        border: Border.all(color: const Color(0x334FC3F7)),
      ),
      child: Row(
        children: [
          const Text(
            'SHIFTER GPS',
            style: TextStyle(
              color: Colors.white,
              fontSize: 18,
              fontWeight: FontWeight.bold,
              letterSpacing: 1.5,
            ),
          ),
          const Spacer(),
          Container(
            width: 10,
            height: 10,
            decoration: BoxDecoration(
              shape: BoxShape.circle,
              color: _connected ? Colors.green : Colors.red,
            ),
          ),
          const SizedBox(width: 8),
          Text(
            _connected ? 'Connecté' : 'Déconnecté',
            style: TextStyle(
              color: _connected ? Colors.green : Colors.red,
              fontWeight: FontWeight.w500,
            ),
          ),
        ],
      ),
    );
  }

  Widget _buildInfoCard() {
    return Container(
      padding: const EdgeInsets.all(16),
      decoration: BoxDecoration(
        color: const Color(0xF00F0F14),
        borderRadius: BorderRadius.circular(16),
        border: Border.all(color: const Color(0x334FC3F7)),
      ),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          Row(
            children: [
              const Icon(Icons.location_on, color: Color(0xFF4FC3F7), size: 20),
              const SizedBox(width: 8),
              Expanded(
                child: Text(
                  _ville,
                  style: const TextStyle(fontSize: 16, fontWeight: FontWeight.w500),
                  maxLines: 1,
                  overflow: TextOverflow.ellipsis,
                ),
              ),
              Text(_heure, style: const TextStyle(color: Colors.grey, fontSize: 13)),
            ],
          ),
          const SizedBox(height: 12),
          Row(
            children: [
              _statTile('Vitesse', '${_vitesse.toStringAsFixed(1)} km/h'),
              const SizedBox(width: 12),
              _statTile('Points', '${_track.length}'),
              const SizedBox(width: 12),
              _statTile('Lat', _currentPos?.latitude.toStringAsFixed(5) ?? '–'),
              const SizedBox(width: 12),
              _statTile('Lon', _currentPos?.longitude.toStringAsFixed(5) ?? '–'),
            ],
          ),
        ],
      ),
    );
  }

  Widget _statTile(String label, String value) {
    return Expanded(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(label, style: const TextStyle(color: Colors.grey, fontSize: 12)),
          const SizedBox(height: 2),
          Text(value, style: const TextStyle(color: Colors.white, fontSize: 14)),
        ],
      ),
    );
  }
}

// Marqueur pulsant (inchangé)
class _PulsingMarker extends StatefulWidget {
  const _PulsingMarker();
  @override
  State<_PulsingMarker> createState() => _PulsingMarkerState();
}

class _PulsingMarkerState extends State<_PulsingMarker>
    with SingleTickerProviderStateMixin {
  late final AnimationController _ctrl;
  late final Animation<double> _anim;

  @override
  void initState() {
    super.initState();
    _ctrl = AnimationController(vsync: this, duration: const Duration(milliseconds: 1500))
      ..repeat(reverse: true);
    _anim = Tween<double>(begin: 0.6, end: 1.0).animate(
      CurvedAnimation(parent: _ctrl, curve: Curves.easeInOut),
    );
  }

  @override
  void dispose() {
    _ctrl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return AnimatedBuilder(
      animation: _anim,
      builder: (_, __) => Stack(
        alignment: Alignment.center,
        children: [
          Container(
            width: 44 * _anim.value,
            height: 44 * _anim.value,
            decoration: BoxDecoration(
              shape: BoxShape.circle,
              color: const Color(0xFF4FC3F7).withOpacity(0.3),
            ),
          ),
          Container(
            width: 16,
            height: 16,
            decoration: const BoxDecoration(
              shape: BoxShape.circle,
              color: Color(0xFF4FC3F7),
            ),
          ),
        ],
      ),
    );
  }
}