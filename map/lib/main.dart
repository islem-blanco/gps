import 'package:flutter/material.dart';
import 'screens/gps_map_screen.dart';

void main() => runApp(const ShifterApp());

class ShifterApp extends StatelessWidget {
  const ShifterApp({super.key});
  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      title: 'Shifter GPS',
      debugShowCheckedModeBanner: false,
      theme: ThemeData.dark(),
      home: const GpsMapScreen(),
    );
  }
}