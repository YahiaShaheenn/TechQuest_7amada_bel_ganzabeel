# Smart IoT Multi-Factor Safe Lock

**Third Place — TechQuest Competition 2026**  
Team 20 · 7mada belganzabeel

[Interactive website](https://tech-quest-beryl.vercel.app/) · [Open presentation](https://rawcdn.githack.com/YahiaShaheenn/TechQuest_7amada_bel_ganzabeel/49ddf2230c61c20e22fe2dd2fe521d130633fc2a/Presentation/techquest_2026_presentation_final.html) · [Arduino firmware](TechQuest_SafeLock_Team20/) · [Technical report](Technical%20Reports/Smart_IoT_Multi_Factor_Safe_Lock_Technical_Report.pdf) · [Project media](#project-media) · [Contributors](#contributors)

An ESP32-based safe lock that combines local access control, physical tamper detection, electrical fault supervision, persistent security state, and remote monitoring. The project was developed during a four-hour embedded systems competition and extended with a dual-core firmware architecture, controlled wireless firmware updates, and an interactive web demonstration.

The system is designed to keep local access control independent of network availability and to recover saved security information after a controller restart. It is an engineering prototype, not a certified commercial safe.

![Physical smart-safe prototype and connected hardware](Media/2_Safe_Demo_and_Actuation_Image.jpeg)

## Project overview

Access requires a four-digit PIN entered through three push buttons, followed by an environmental verification stage using an LDR. An MPU6050 monitors abnormal motion, while the firmware supervises the analog input and shared I2C bus for electrical and communication faults. A positional servo operates the latch, with an OLED, RGB LED, and passive buzzer providing local feedback. MQTT reports the current state to the competition portal.

The security logic takes precedence over normal authentication. Detected faults trigger a lock command and a latched alarm; repeated authentication failures trigger a timed lockout. Critical security information is retained in ESP32 non-volatile storage.

## Features

| Area | Implementation |
| --- | --- |
| Access control | Four-digit PIN, fresh LDR sample verification, input timeouts, automatic and manual relocking |
| Tamper detection | Three-axis acceleration magnitude, orientation change, angular velocity, latched motion alarms |
| Electrical supervision | Raw ADC range checks, I2C acknowledgment monitoring, bounded bus timeouts, stale MPU6050 data detection |
| Signal processing | Integer exponential moving average (EMA), two-threshold hysteresis, MPU6050 baseline calibration |
| Local interface | Masked PIN input, status and countdown screens, RGB state indication, non-blocking acoustic feedback |
| Persistence | NVS state restoration, persistent failed-attempt counter, alarm and fault retention, write caching |
| Connectivity | MQTT telemetry, event-driven and periodic publishing, independent Wi-Fi and broker reconnection |
| Runtime architecture | Dual-core FreeRTOS tasks, one-slot telemetry queue, critical sections, task watchdog |
| Offline operation | Local authentication without Wi-Fi, bounded offline event history, latest-state synchronization |
| Maintenance | Administrator-authorized ArduinoOTA, password authentication, time-limited availability, progress reporting |

## System architecture

```mermaid
flowchart LR
    B[Push buttons] --> S
    L[LDR / ADC1] --> S
    M[MPU6050 / I2C] --> S
    subgraph ESP32[FireBeetle 2 ESP32-E]
        S[Core 1: Security FSM]
        NVS[(NVS / Flash)]
        Q[One-slot telemetry queue]
        N[Core 0: Network and OTA]
        W[Task watchdog]
        S <--> NVS
        S --> Q --> N
        N -->|Protected network status| S
        S -. Feed .-> W
        N -. Feed .-> W
    end
    S --> A[SG90 servo]
    S --> H[OLED / RGB / buzzer]
    N -->|MQTT status| MB[HiveMQ broker]
    MB --> P[Competition portal]
    U[Authorized update computer] -->|OTA via Wi-Fi| N
```

### Firmware and FreeRTOS

| Task | Core | Priority | Stack | Nominal delay after iteration |
| --- | ---: | ---: | ---: | ---: |
| `security_fsm` | 1 | 2 | 8 KB | 5 ms |
| `net_ota` | 0 | 1 | 8 KB | 20 ms |

The security task owns the FSM, sensor polling, authentication, physical outputs, OLED, and persistence. The network task manages Wi-Fi, MQTT, offline event recording, and OTA. Separating the tasks reduces the effect of potentially blocking network operations on local security processing.

A FreeRTOS queue with capacity one transfers the latest telemetry snapshot. The producer overwrites the previous snapshot; the consumer reads it without removing it. Critical sections protect separately shared network status and maintenance authorization. This favors current-state reporting over guaranteed delivery of every intermediate event.

The application uses a 10-second task watchdog with panic handling enabled. Both application tasks register and periodically feed it. OTA progress callbacks also feed the watchdog during active firmware transfer. The normal task delays and sensor intervals are scheduling targets, not measured worst-case execution guarantees.

### State machine

```mermaid
stateDiagram-v2
    [*] --> Boot
    Boot --> LOCKED: Default / saved locked
    Boot --> UNLOCKED: Saved unlocked and healthy
    Boot --> TAMPER_ALARM: Saved alarm, attempt limit or fault
    LOCKED --> PIN_ENTRY: Button press
    PIN_ENTRY --> SENSOR_CHECK: Correct PIN
    PIN_ENTRY --> LOCKED: Wrong PIN below limit / input timeout
    PIN_ENTRY --> TAMPER_ALARM: Attempt limit reached
    SENSOR_CHECK --> UNLOCKED: Fresh sample and valid light condition
    SENSOR_CHECK --> LOCKED: Verification timeout below limit
    SENSOR_CHECK --> TAMPER_ALARM: Attempt limit reached
    UNLOCKED --> LOCKED: Button press / 30 s timeout
    LOCKED --> TAMPER_ALARM: Detected fault
    PIN_ENTRY --> TAMPER_ALARM: Detected fault
    SENSOR_CHECK --> TAMPER_ALARM: Detected fault
    UNLOCKED --> TAMPER_ALARM: Detected fault
    TAMPER_ALARM --> LOCKED: 30 s elapsed and wiring healthy
```

`LOCKOUT` is also defined in the firmware, but its entry behavior is mapped to `TAMPER_ALARM`. `ACCESS_DENIED` is a transient UI/telemetry indication, not an independent persistent FSM state. Authorized OTA maintenance is handled as a separate mode while the normal state remains `LOCKED`.

### Sensor processing and fault supervision

The LDR is connected to ADC1 so analog sampling does not depend on ADC2 availability while Wi-Fi is active. The raw ADC value is checked for electrical faults before filtering. Valid samples are processed using:

```text
filtered = (3 × previous_filtered + raw_sample) / 4
```

The environmental condition becomes valid above 2500 and clears below 2200. Hysteresis prevents unstable decisions near the threshold, while the EMA reduces noise. PIN verification requires a subsequent sensor polling cycle before the environmental condition is accepted.

The OLED and MPU6050 share a 400 kHz I2C bus. Communication is supervised using address probes, transaction timeouts, and consecutive-failure counters. The MPU6050 also undergoes measurement validation and stale-data checks. Motion is evaluated through acceleration magnitude, tilt relative to a calibrated gravity vector, and bias-corrected gyroscope readings.

| Parameter | Value |
| --- | --- |
| ADC valid raw range | 10–4085, inclusive |
| EMA weighting | 75% previous, 25% new |
| Analog hysteresis | Enable >2500; clear <2200 |
| Sensor polling | 60 ms nominal |
| I2C transaction timeout | 25 ms |
| I2C failure confirmation | 2 consecutive failed polls |
| Shock threshold | >1.85 g total acceleration |
| Tilt threshold | >30° relative to baseline |
| Rotation threshold | >120°/s |
| Tilt / rotation confirmation | 2 consecutive abnormal polls |
| Stale-data threshold | 25 identical six-axis comparisons |

Electrical and motion faults are evaluated ahead of ordinary FSM transitions during normal operation. The emergency path commands the servo directly to its locked position rather than waiting for the gradual motion sequence.

### Persistence and competition surprise challenges

The competition introduced power-loss recovery and anti-bypass requirements. Both were implemented using `Preferences.h` and the ESP32 NVS partition.

| Stored key | Purpose |
| --- | --- |
| `safe_state` | Saved stable security state |
| `failed_attempts` | Authentication failure counter |
| `tamper_alert` | Persisted alarm flag |
| `fault_code` | Recorded fault classification |
| `boots` | Controller boot counter |

On startup, the controller initially commands the locked position, reads NVS, and performs sensor checks. A saved alarm, exhausted attempt limit, or detected wire fault takes priority. Otherwise, a saved `UNLOCKED` state is restored as required by the competition. All other cases resume locked operation.

After three failed attempts, the controller enters a 30-second alarm and lockout. A restart during a persisted alarm begins a new 30-second lockout rather than clearing the penalty. Recovery requires expiry of the timer and healthy supervised wiring.

The persistence module caches the last written values to avoid redundant flash writes. NVS retains saved information, not electrical power; it cannot maintain actuator operation during an outage.

## Hardware

| Component | Purpose |
| --- | --- |
| FireBeetle 2 ESP32-E V1.0 (ESP32-WROOM-32E) | Main controller with Wi-Fi and dual-core processing |
| Three push buttons | Four-digit sequence input, internal pull-ups |
| LDR and resistor network | Environmental verification and supervised analog input |
| MPU6050 | Six-axis motion sensing |
| SSD1306 0.96-inch OLED, 128 × 64 | Local status, authentication, countdowns, diagnostics |
| SG90 positional servo | Prototype locking actuator |
| Passive buzzer | Event-specific tones and alarm patterns |
| RGB LED and onboard LED | Visual state indicators |
| Resistors and decoupling capacitor | Signal biasing, current limiting and supply stabilization |

### GPIO assignment

| Signal | ESP32 GPIO | Notes |
| --- | --- | --- |
| Button 1 / 2 / 3 | 16 / 17 / 13 | Active low, `INPUT_PULLUP` |
| LDR | 34 | ADC1, input only |
| I2C SDA / SCL | 21 / 22 | OLED `0x3C`, MPU6050 `0x68` |
| Servo | 18 | 50 Hz control; 0° locked, 90° unlocked |
| Passive buzzer | 19 | PWM-generated tones |
| RGB red / green / blue | 25 / 26 / 27 | Common cathode by default |
| Onboard status LED | 2 | Digital output |

The hardware design separates the 5 V servo supply branch from the 3.3 V logic and sensor rail while maintaining a common ground. The design specifies a 470 µF local decoupling capacitor near the servo supply. Verify the actual wiring, resistor network, capacitor polarity, module ratings, and available supply current before powering a reproduction. A servo must not be powered from a GPIO pin.

Normal servo movement is scheduled in 1° steps at a nominal 8 ms interval. Emergency locking bypasses that ramp. Reported servo angles represent requested positions, not independently measured latch positions.

## IoT and telemetry

The submitted competition configuration uses HiveMQ over MQTT. The controller publishes state information to the competition portal; remote telemetry does not authorize unlocking.

| Setting | Value |
| --- | --- |
| Broker | `broker.hivemq.com` |
| Port | `1883` |
| Topic | `techquest2026/smartsafe/team-20/status` |
| Periodic interval | 3 seconds |
| Event updates | On significant state changes |
| Reconnection backoff | 2 s, 4 s, 8 s, then up to 15 s |
| Offline buffer | 16 events, overwrite oldest |

Example of the official five-field payload (illustrative values):

```json
{
  "safe_state": "LOCKED",
  "tamper_alert": false,
  "failed_attempts": 0,
  "ambient_sensor_value": 1800,
  "servo_angle": 0
}
```

The network task maintains independent Wi-Fi and MQTT reconnection timers. During disconnection, local security processing continues. Captured offline events are kept in a bounded RAM ring buffer for diagnostics. The latest snapshot is synchronized when connectivity returns; historical events are not replayed as live status. The buffer is not a durable audit log and can miss intermediate events due to latest-state queue semantics.

An optional HTTPS telemetry fallback is present in the source and disabled by default (`USE_HTTP_PUSH = 0`). The competition MQTT transport is unencrypted and uses a public broker; use a private authenticated broker and TLS for deployment outside the competition.

## Wireless firmware maintenance

ArduinoOTA is enabled only after local administrator authorization, subject to the monitored security conditions and Wi-Fi availability. The controller issues a lock command and exposes a password-protected update service for a limited maintenance window.

- The authorization window is 120 seconds to begin the update; a button press or a detected tamper condition cancels waiting mode.
- Start, progress, completion, and error callbacks update shared status for display on the OLED.
- Watchdog feeding during transfer reduces the risk of treating a progressing update as a software hang.
- During active flashing, the firmware maintains the lock command and pauses normal sensor and authentication processing. This is a known limitation.

OTA requires an appropriate flash partition scheme and a reachable network path between the development computer and the ESP32. The implementation does not provide signed firmware, Secure Boot, or validated automatic rollback. Do not expose the update service to an untrusted network.

## Interactive website

The team developed a browser-based simulator to demonstrate the safe without requiring the physical hardware. It complements the firmware and allows a viewer to interact with the access sequence and observe how the security logic responds.

The demonstration design covers virtual PIN entry, ambient-light adjustment, lock and alarm states, and simulated tampering. The simulator specification also describes phone-motion input with a manual fallback, fault injection, virtual power cycling, telemetry visualization, and simulated OTA. These are browser demonstrations, not commands to the physical safe or proof that every firmware behavior was hardware-tested.

The website was designed as a mobile-first interactive experience, with the safe, latch, status indicators, and engineering information represented through browser-rendered graphics. The simulator is distinct from the official MQTT competition portal.

[Launch the interactive website](https://tech-quest-beryl.vercel.app/). The separate simulator source is not included in this repository.

## Technical presentation

The project was defended through an animated engineering presentation built around the relationship between problems, design decisions, and their consequences. Rather than simply listing features, the presentation explained why each layer was introduced, from authentication and sensor reliability to network independence, FreeRTOS, watchdog recovery, NVS, and OTA.

The visual direction uses technical vector drawings, schematic-style annotations, animated data paths, and morphing transitions. The interactive website was used alongside the presentation to communicate the system's behavior. The team received positive feedback on both the software implementation and the presentation.

- [Open the interactive HTML presentation](https://rawcdn.githack.com/YahiaShaheenn/TechQuest_7amada_bel_ganzabeel/49ddf2230c61c20e22fe2dd2fe521d130633fc2a/Presentation/techquest_2026_presentation_final.html) — browser-rendered copy of the repository HTML, served through raw.githack.
- [Final HTML presentation source](Presentation/techquest_2026_presentation_final.html) — download and open in a browser.

## Project media

The following photographs document the competition prototype, its breadboard assembly, alarm display, and actuator demonstration.

| Alarm and lockout display | Actuator demonstration |
| --- | --- |
| ![OLED tamper alarm and lockout countdown](Media/1_Safe_Demo_and_Actuation_Image.jpeg) | ![Physical servo actuation demonstration](Media/4_Safe_Demo_and_Actuation_Image.jpeg) |

| Prototype assembly | Additional alarm-state photograph |
| --- | --- |
| ![Breadboard prototype and peripherals](Media/2_Safe_Demo_and_Actuation_Image.jpeg) | ![OLED alarm countdown and circuit](Media/3_Safe_Demo_and_Actuation_Image.jpeg) |

### MQTT telemetry

![Official competition portal showing Team 20 MQTT telemetry](Media/Online_MQTT_Telemetry_Screenshot.jpg)

The screenshot documents the competition portal's telemetry display. [Browse original media files](Media/).

## Source code organization

The firmware is available in the [Arduino sketch directory](TechQuest_SafeLock_Team20/). The current repository has the following layout:

```text
README.md
TechQuest_SafeLock_Team20/
├── TechQuest_SafeLock_Team20.ino
├── config.h
├── buttons.cpp / buttons.h
├── sensors.cpp / sensors.h
├── actuators.cpp / actuators.h
├── oled_ui.cpp / oled_ui.h
├── surprise.cpp / surprise.h
└── iot_ota.cpp / iot_ota.h
Media/                       # Four prototype photos and MQTT screenshot
Presentation/                # Final HTML deck
Technical Reports/           # Combined report and 14 individual reports
```

| Module | Responsibility | Main entry points |
| --- | --- | --- |
| [Main sketch](TechQuest_SafeLock_Team20/TechQuest_SafeLock_Team20.ino) | Initialization, FSM, authentication, task orchestration | `setup()`, `securityTask()`, `enter()`, `recordFailure()` |
| [`config.h`](TechQuest_SafeLock_Team20/config.h) | Pin mappings, thresholds, timings, local credentials | Compile-time configuration |
| [`buttons`](TechQuest_SafeLock_Team20/buttons.cpp) | Debouncing and press events | `buttonsBegin()`, `buttonsPoll()` |
| [`sensors`](TechQuest_SafeLock_Team20/sensors.cpp) | ADC, I2C, MPU6050, calibration, fault and motion detection | `sensorsBegin()`, `sensorsUpdate()`, `wireFault()` |
| [`actuators`](TechQuest_SafeLock_Team20/actuators.cpp) | Servo, buzzer and RGB control | `actuatorsBegin()`, `actuatorsUpdate()`, `servoSlamLocked()` |
| [`oled_ui`](TechQuest_SafeLock_Team20/oled_ui.cpp) | Display rendering and refresh management | `oledBegin()`, `oledUpdate()` |
| [`surprise`](TechQuest_SafeLock_Team20/surprise.cpp) | Persistent security information and startup recovery | `surpriseBegin()`, `surprisePersist()` |
| [`iot_ota`](TechQuest_SafeLock_Team20/iot_ota.cpp) | Queue, network task, MQTT, offline events and maintenance | `iotOtaBegin()`, `networkOtaTask()`, `iotOtaSendSnapshot()` |

### Engineering ownership

The original firmware README defines three subsystem responsibilities:

| Workstream | Primary modules |
| --- | --- |
| Firmware / FSM / RTOS | Main sketch, `buttons`, `surprise`, configuration, task scheduling and recovery |
| Hardware / Power / Faults | `sensors`, `actuators`, wiring, peripheral selection and fault supervision |
| IoT / OTA / HMI | `iot_ota`, `oled_ui`, MQTT telemetry, connectivity, maintenance and local interface |

The workstreams share interfaces and configuration; state decisions, sensor supervision, and telemetry are integrated rather than independent programs.

## Build and run

### Requirements

The original firmware README records the following development environment and library versions:

| Dependency | Version |
| --- | --- |
| Arduino ESP32 core | 3.3.12 |
| Adafruit SSD1306 | 2.5.17 |
| Adafruit GFX Library | 1.13.0 |
| Adafruit BusIO | 1.17.4 |
| ESP32Servo | 6.0.0 |
| PubSubClient | 2.8 |

`Wire`, `WiFi`, `ArduinoOTA`, `HTTPClient`, `WiFiClientSecure`, `Preferences`, and the ESP-IDF watchdog interface are supplied by the ESP32 Arduino core.

### Setup

1. Install Arduino IDE and the ESP32 board package. Select **FireBeetle 2 ESP32-E** and an OTA-capable partition scheme if wireless updates are required.
2. Install the libraries listed above using the Library Manager.
3. Open [`TechQuest_SafeLock_Team20/TechQuest_SafeLock_Team20.ino`](TechQuest_SafeLock_Team20/TechQuest_SafeLock_Team20.ino). Keep the accompanying `.cpp` and `.h` files in the same sketch directory.
4. Wire the components according to the GPIO table and the hardware report. Confirm voltage levels, common ground, and power capacity before connecting the actuator.
5. Configure `config.h` locally with your own Wi-Fi credentials, PINs, OTA password, and MQTT broker/topic. Adjust sensor thresholds for the actual hardware as required.
6. Upload the firmware over USB. Open the Serial Monitor at **115200 baud** to inspect boot, sensor, network, and recovery diagnostics.
7. Complete startup calibration with the MPU6050 stationary. Verify normal authentication and relocking before fault and recovery testing.

### Credentials and public repository hygiene

The checked-in competition configuration contains hardcoded Wi-Fi credentials and access codes. Do not reuse these values. Replace them with local test values, rotate any real credentials already exposed, and check the Git history for earlier copies. Prefer a gitignored local secrets header with a committed example configuration. The README intentionally does not publish access codes or passwords.

Use a private broker or a unique test topic when reproducing the system; do not publish test messages to the competition team's live topic.

## Validation and limitations

The team demonstrated the prototype during the competition and confirmed the three-failed-attempt lockout behavior. The submitted source includes power-loss recovery, watchdog supervision, offline logging, and OTA. Full hardware verification of watchdog reset, OTA, and the offline buffer was not completed at the time of the competition.

A reproduction should independently test:

| Test | Expected behavior |
| --- | --- |
| Valid PIN and valid environmental condition | Unlock command; automatic relock after 30 s |
| Invalid PIN or environmental timeout | Deny access and record the applicable failure |
| Three failed attempts | Lock command and 30 s alarm; keypad ignored |
| Analog / I2C fault or abnormal motion | Security alarm overrides normal access control |
| Power cycle with saved unlocked state | Restore unlocked state if no higher-priority alarm or fault exists |
| Power cycle during a saved alarm | Restore alarm and restart the lockout interval |
| Wi-Fi or MQTT unavailable | Local control continues; latest state synchronized after reconnection |
| Task becomes unresponsive | Watchdog panic/recovery according to runtime configuration |
| Authorized / unauthorized OTA request | Update service available only during authorized maintenance |

These are expected behaviors and a verification checklist, not a record of completed test results. The competition's 500 ms fault-response target requires end-to-end measurement; a firmware command or internal diagnostic timestamp is not proof of mechanical closure.

Other limitations include a prototype-grade actuator without independent latch-position feedback, a non-identity-based environmental verification factor, individually written NVS keys rather than an atomic multi-key transaction, and incomplete protection during active firmware flashing. A production design would require stronger mechanical security, encrypted and authenticated communication, signed updates, power-loss protection, and systematic reliability testing.

## Documentation and project materials

[Complete technical report (PDF)](Technical%20Reports/Smart_IoT_Multi_Factor_Safe_Lock_Technical_Report.pdf) · [Browse all reports](Technical%20Reports/) · [Open presentation](https://rawcdn.githack.com/YahiaShaheenn/TechQuest_7amada_bel_ganzabeel/49ddf2230c61c20e22fe2dd2fe521d130633fc2a/Presentation/techquest_2026_presentation_final.html) · [Presentation HTML source](Presentation/techquest_2026_presentation_final.html) · [Media](Media/)

The submitted documentation is also available as 14 individual PDF reports and worksheets.

| No. | Report |
| --- | --- |
| 01 | [System architecture](Technical%20Reports/01_system_architecture.pdf) |
| 02 | [GPIO assignment and wiring](Technical%20Reports/02_gpio_assignment_and_wiring.pdf) |
| 03 | [Analog circuit and hysteresis](Technical%20Reports/03_analog_circuit_and_hysteresis.pdf) |
| 04 | [State machine and authentication](Technical%20Reports/04_state_machine_and_authentication.pdf) |
| 05 | [Pushbutton debouncing](Technical%20Reports/05_pushbutton_debouncing.pdf) |
| 06 | [Fault supervision and recovery](Technical%20Reports/06_fault_supervision_and_recovery.pdf) |
| 07 | [Actuators and local interface](Technical%20Reports/07_actuators_and_local_interface.pdf) |
| 08 | [Persistent security and task architecture](Technical%20Reports/08_persistent_security_and_task_architecture.pdf) |
| 09 | [Network telemetry and reconnection](Technical%20Reports/09_network_telemetry_and_reconnection.pdf) |
| 10 | [OTA, diagnostics and limitations](Technical%20Reports/10_ota_diagnostics_and_limitations.pdf) |
| 11 | [Component selection](Technical%20Reports/11_component_selection.pdf) |
| 12 | [Bench verification worksheet](Technical%20Reports/12_bench_verification_worksheet.pdf) |
| 13 | [Integration verification worksheet](Technical%20Reports/13_integration_verification_worksheet.pdf) |
| 14 | [Build and delivery checklist](Technical%20Reports/14_build_and_delivery_checklist.pdf) |

The firmware source is the reference for the implemented behavior and current configuration. The reports document design rationale, wiring, verification plans and delivery materials; worksheets should not be interpreted as proof that every test was completed.

## Contributors

Team 20 — 7mada belganzabeel

- [Omar Mohamed El-Gabalawy](https://github.com/omargabalawy5-ai)
- [Yahia Ahmed Shaheen](https://github.com/YahiaShaheenn)
- [Mohamed Hazem Tawfik](https://github.com/The-Mastermind-of-this-gen)

The project was developed collaboratively across embedded firmware, hardware integration, IoT communication, the interactive website, technical documentation, and the jury presentation.

[Repository contributors](https://github.com/YahiaShaheenn/TechQuest_7amada_bel_ganzabeel/graphs/contributors)

## Competition result

Third place at TechQuest Competition 2026. The team was selected among 20 participating teams from approximately 351 individual applicants. During the four-hour implementation round, a soldering fault on the supplied MPU6050 caused persistent security alarms and required extensive debugging. After resolving the hardware fault, the team completed the main implementation and surprise challenges and was the second team to submit.

The experience reinforced the importance of diagnosing hardware and software together, designing predictable failure behavior, and communicating engineering decisions clearly under time constraints.

## License

No project license has been specified. Third-party libraries remain subject to their respective licenses. Agree on a license with all contributors before authorizing reuse or redistribution of the project's original source.
