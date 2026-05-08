# ESP32 WiFi Presence Tracker

A smart home presence detection system built with **ESP-IDF v6.0**. This project tracks household members by detecting their smartphones on the local network using a combination of UDP "pokes" and ARP table lookups.

## 🚀 Features

- **Dual-Layer Tracking**: Combines a local Web Dashboard and Cloud reporting via MQTT (Adafruit IO).
- **Smart Wake-up (mDNS Trick)**: Sends UDP packets to port 5353 to wake up mobile WiFi chips from deep sleep, ensuring accurate detection even for locked iPhones and Androids.
- **Delta Reporting**: Only publishes to MQTT on status changes (Home/Away) to save bandwidth and stay within free-tier API limits.
- **Responsive Web UI**: A clean, locally hosted CSS dashboard for real-time status viewing within the home network.
- **Secure Configuration**: Private credentials are separated into a secrets.h file (excluded from Version Control).

## 🛠 Tech Stack

- **Framework**: ESP-IDF v6.0
- **Protocols**: WiFi, MQTT, HTTP (Web Server), UDP, ARP
- **Cloud Platform**: Adafruit IO (MQTT Broker)
- **Language**: C

## 📦 Installation & Setup

1. Clone the repository:
   git clone https://github.com/YOUR_USERNAME/esp32-wifi-presence-tracker.git
   cd esp32-wifi-presence-tracker

2. Install Dependencies:
   This project uses the ESP-IDF Component Manager for MQTT. Open the ESP-IDF Terminal and run:
   idf.py add-dependency "espressif/mqtt:*"

3. Configure Secrets:
   - Navigate to the main/ folder.
   - Rename secrets.h.example to secrets.h.
   - Fill in your WiFi SSID, Password, Adafruit IO credentials, and the static IPs of the devices.

4. Build and Flash:
   idf.py build
   idf.py -p [PORT] flash monitor

5. Important: Device Configuration
   To ensure the tracker works reliably, you must prevent the target smartphones from changing their IP addresses:
   - Static IP: In your phone's Wi-Fi settings, change the IP assignment from "DHCP" to "Static" and assign the IP address you defined in secrets.h.
   - Disable Private/Random MAC: In the Wi-Fi settings for your home network, set "MAC Address Type" to "Phone MAC" (Android) or disable "Private Wi-Fi Address" (iOS). This prevents the router from seeing the phone as a new device and changing its IP.

## ⚙️ How It Works

Smartphones often turn off their WiFi radio to save battery. Traditional "pings" usually fail when the phone is in deep sleep. 

This firmware solves this by:
1. Poking: Sending a dummy UDP packet to the mDNS port (5353).
2. ARP Lookup: Instead of waiting for a response, the ESP32 checks its own ARP table. If the phone's MAC address appears, it's a 100% confirmation the device is active.
3. Reporting: The status is updated in the local RAM for the Web Server and published to Adafruit IO only if the status has changed.

## 🔒 Security Notice

Never commit your secrets.h file! The provided .gitignore is configured to exclude it. Always use the provided .example template when sharing the project.

## 📝 License

This project is open-source and available under the MIT License.
