# Smart Trash Bin IoT (Tempat Sampah Pintar Pemilah Organik & Anorganik)

Sistem IoT modular 3 komponen untuk pemilahan sampah otomatis berbasis **ESP32 (PlatformIO)**, **Computer Vision (Python + Ultralytics YOLO)**, dan **Node-RED Dashboard 2.0 + SQLite**.

---

## Arsitektur Sistem

```
+-------------------+      MQTT (1883)       +------------------------+
|  ESP32 DevKit     | <====================> |  Mosquitto MQTT Broker |
|  - Push Button    |                        +------------------------+
|  - 2x IR Sensor   |                           ^                  ^
|  - Traffic LED    |                           |                  |
|  - Buzzer 5V      |                           v                  v
+-------------------+               +----------------+    +---------------------+
                                    | Python + YOLO  |    | Node-RED + SQLite   |
                                    | - Webcam       |    | - Dashboard 2.0 UI  |
                                    | - YOLOv8       |    | - SweetAlert2 Popup |
                                    +----------------+    +---------------------+
```

### Struktur Proyek

```
.
├── esp32_smart_trash/
│   ├── include/
│   │   ├── app_config.h          # Konfigurasi Wi-Fi, MQTT, pinout, & timing
│   │   ├── mqtt_manager.h        # Header manajer MQTT non-blocking
│   │   └── wifi_manager.h        # Header auto-reconnect Wi-Fi
│   ├── src/
│   │   ├── main.cpp              # State machine (STANDBY, SCANNING, WAITING_BIN, RESULT_OK, RESULT_WRONG)
│   │   ├── mqtt_manager.cpp      # Implementasi AsyncMqttClient + LWT + JSON
│   │   └── wifi_manager.cpp      # Implementasi event-driven Wi-Fi reconnect
│   └── platformio.ini            # Konfigurasi PlatformIO (esp32dev)
├── python_yolo_vision/
│   ├── config.json               # Pengaturan kamera, YOLO mapping, & MQTT
│   ├── main.py                   # Entry point kamera + YOLO + preview + MQTT
│   ├── mqtt_runtime.py           # Wrapper Paho-MQTT (LWT, heartbeat, trigger, result)
│   ├── requirements.txt          # Dependensi Python
│   └── trash_classifier.py       # OpenCV capture + inferensi YOLO
├── nodered/
│   └── Smart Trash Bin IoT.json  # Flow siap import untuk Node-RED Dashboard 2.0 + SQLite
└── README.md
```

---

## 1. Tabel Wiring & Pinout Perangkat Keras (ESP32 DevKit)

Gunakan pinout berikut pada **ESP32 DevKit (ESP-WROOM-32, 30/38-pin)** (konfigurasi dapat diubah di `esp32_smart_trash/include/app_config.h`):

| Komponen | Pin Komponen | Pin ESP32 | Keterangan |
| :--- | :--- | :--- | :--- |
| **IR Obstacle Sensor 1 (ORGANIK)** | `VCC` | `3V3` / `5V` (VIN) | Sesuaikan modul (FC-51: 3.3V-5V, E18-D80NK: 5V + level/resistor jika perlu) |
| | `GND` | `GND` | Ground bersama |
| | `OUT` / `DO` | `GPIO 18` | Output digital aktif `LOW` saat objek terdeteksi |
| **IR Obstacle Sensor 2 (ANORGANIK)** | `VCC` | `3V3` / `5V` (VIN) | Pasang di lubang masuk tempat sampah **ANORGANIK** |
| | `GND` | `GND` | Ground bersama |
| | `OUT` / `DO` | `GPIO 19` | Output digital aktif `LOW` saat objek terdeteksi |
| **Push Button (Tactile 4-pin)** | Kaki 1 | `GPIO 23` | Menggunakan internal `INPUT_PULLUP` ESP32 |
| | Kaki 2 (seberang) | `GND` | Aktif `LOW` saat ditekan (debounce software 50 ms) |
| **Modul Traffic Light LED** | `GND` | `GND` | Ground modul LED (resistor bawaan modul) |
| | `R` (Merah) | `GPIO 25` | Menyala saat pembuangan **TIDAK SESUAI** |
| | `Y` (Kuning) | `GPIO 26` | Menyala saat **STANDBY**, berkedip saat **SCANNING** |
| | `G` (Hijau) | `GPIO 27` | Menyala saat pembuangan **SESUAI** |
| **Buzzer Aktif 5V** | `+` (Signal/VCC) | `GPIO 32` | Berbunyi saat pembuangan **TIDAK SESUAI** |
| | `-` (GND) | `GND` | *Catatan: jika buzzer 5V kurang nyaring di 3.3V, gunakan transistor NPN (2N2222/BC547) atau modul buzzer 3.3V-5V* |

> **Catatan Pinout:** Semua GPIO di atas (`18, 19, 23, 25, 26, 27, 32`) aman dari konflik *boot strapping* maupun UART serial (`GPIO 1/3`).

---

## 2. Daftar Topik MQTT & Format Payload JSON

Default `topic_prefix` adalah `smart_trash` (dapat diubah terpusat di `app_config.h`, `config.json`, dan node `Central Config & State Bootstrap` di Node-RED).

| Topik | Arah | Retain / QoS | Contoh Payload |
| :--- | :--- | :--- | :--- |
| `smart_trash/availability/esp32` | ESP32 -> Broker | `retain=true`, `QoS 1` | `"online"` atau `"offline"` (LWT) |
| `smart_trash/availability/python` | Python -> Broker | `retain=true`, `QoS 1` | `"online"` atau `"offline"` (LWT) |
| `smart_trash/esp32/status` | ESP32 -> Node-RED | `retain=true`, `QoS 0` | `{"device":"esp32","status":"online","state":"STANDBY","led":"YELLOW","buzzer":false,"detected_type":"","wifi_rssi":-55,"uptime_ms":12500}` |
| `smart_trash/python/status` | Python -> Node-RED | `retain=true`, `QoS 0` | `{"device":"python_yolo","camera_ready":true,"model":"yolov8n.pt","last_label":"bottle","last_category":"ANORGANIK","last_confidence":0.89,"uptime_s":42,"status":"online"}` |
| `smart_trash/scan/request` | ESP32 / Dashboard -> Python | `retain=false`, `QoS 1` | `{"event":"scan_request","request_id":"req_15200_1","timestamp_ms":15200}` |
| `smart_trash/scan/result` | Python -> ESP32 & Node-RED | `retain=false`, `QoS 1` | `{"request_id":"req_15200_1","status":"ok","category":"ANORGANIK","detected_label":"bottle","confidence":0.8912,"source":"yolo"}` |
| `smart_trash/disposal/event` | ESP32 -> Node-RED | `retain=false`, `QoS 1` | `{"request_id":"req_15200_1","detected_type":"ANORGANIK","detected_label":"bottle","confidence":0.8912,"bin_used":"ORGANIK","compliance_status":"TIDAK_SESUAI","uptime_ms":19800}` |

---

## 3. Alur State Machine ESP32

1. **`STANDBY`**: LED Kuning menyala, Merah & Hijau mati, buzzer mati. Menunggu tombol tekan (`GPIO 23`).
2. **`SCANNING`**: Saat tombol ditekan, ESP32 mempublikasikan `smart_trash/scan/request` dan LED Kuning berkedip. Menunggu hasil YOLO dari Python (timeout 15 detik).
3. **`WAITING_BIN`**: Setelah menerima kategori (`ORGANIK` / `ANORGANIK`), LED Kuning menyala menunggu sampah dijatuhkan ke salah satu IR sensor (timeout 30 detik).
4. **`RESULT_OK`** *(jika `bin_used == detected_type`)*: Mengirim event `SESUAI` ke Node-RED, menyalakan **LED Hijau** (3 detik) disertai **buzzer konfirmasi singkat ("bip-bip")**, lalu kembali ke `STANDBY`.
5. **`RESULT_WRONG`** *(jika `bin_used != detected_type`)*: Mengirim event `TIDAK_SESUAI` ke Node-RED, menyalakan **LED Merah + Buzzer bunyi terus** (3,5 detik), lalu kembali ke `STANDBY`.

---

## 4. Panduan Instalasi & Menjalankan Sistem

### Langkah A: Jalankan MQTT Broker (Mosquitto Lokal)

1. Install **Eclipse Mosquitto** di Windows/Linux/macOS.
2. Pastikan broker menerima koneksi jaringan lokal (untuk ESP32 di jaringan Wi-Fi yang sama). Tambahkan pada file `mosquitto.conf`:
   ```conf
   listener 1883 0.0.0.0
   allow_anonymous true
   ```
3. Jalankan Mosquitto:
   ```bash
   mosquitto -c mosquitto.conf -v
   ```
4. Cek IP lokal laptop/PC Anda (`ipconfig` di Windows atau `ip a` di Linux), misalnya `192.168.1.100`.

### Langkah B: Upload Firmware ESP32 (VSCode + PlatformIO)

1. Buka folder `esp32_smart_trash/` di VSCode (dengan ekstensi **PlatformIO IDE** terpasang).
2. Edit file `esp32_smart_trash/include/app_config.h`:
   - Ubah `WIFI_SSID` dan `WIFI_PASSWORD` sesuai jaringan Wi-Fi Anda.
   - Ubah `MQTT_HOST` sesuai IP laptop/PC yang menjalankan Mosquitto (contoh: `IPAddress(192, 168, 1, 100)`).
3. Build dan upload firmware via terminal PlatformIO atau tombol Upload di toolbar:
   ```bash
   cd esp32_smart_trash
   pio run -t upload
   pio device monitor -b 115200
   ```

### Langkah C: Jalankan Computer Vision Python + YOLO

1. Masuk ke folder `python_yolo_vision/`, buat virtual environment (disarankan), lalu install dependensi:
   ```bash
   cd python_yolo_vision
   python -m venv .venv
   # Windows PowerShell:
   .venv\Scripts\Activate.ps1
   # Linux/macOS:
   # source .venv/bin/activate

   pip install -r requirements.txt
   ```
2. Sesuaikan `python_yolo_vision/config.json` jika perlu (misal `camera.index`, `mqtt.host`, atau `yolo.model_path` jika memakai model custom seperti `best.pt`).
3. Jalankan program:
   ```bash
   python main.py
   ```
   *Opsional:* Gunakan `python main.py --no-preview` untuk mode tanpa jendela preview OpenCV. Saat jendela preview terbuka, Anda juga bisa menekan tombol **`s`** untuk simulasi scan lokal dan **`q`** untuk keluar.

### Langkah D: Setup & Import Flow Node-RED Dashboard 2.0 + SQLite

1. Pastikan Node-RED sudah terpasang (`npm install -g node-red`), lalu install palet yang dibutuhkan melalui **Menu -> Manage palette -> Install** (atau via terminal di folder `~/.node-red`):
   ```bash
   cd ~/.node-red
   npm install @flowfuse/node-red-dashboard node-red-node-sqlite
   ```
2. Jalankan Node-RED:
   ```bash
   node-red
   ```
3. Buka editor Node-RED di browser (`http://127.0.0.1:1880`), lalu pilih **Menu -> Import** dan pilih file `nodered/Smart Trash Bin IoT.json`.
4. Klik **Deploy**. Tabel SQLite `disposal_logs` pada file database `smart_trash.db` akan otomatis dibuat saat startup.
5. Buka Dashboard 2.0 melalui URL:
   - Halaman Monitoring Publik: `http://127.0.0.1:1880/smart-trash-bin/monitor`
   - Halaman Panel Admin (PIN default: `1234`, dapat diubah di node `Central Config & State Bootstrap` pada `adminPin`): `http://127.0.0.1:1880/smart-trash-bin/admin`
