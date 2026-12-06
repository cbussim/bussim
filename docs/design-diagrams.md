# BusSim System Boundary & Basic Design Diagrams

BusSim follows a strict architectural boundary: proven open-source software (OSS) and vendor platforms handle general-purpose tasks, while in-house development focuses strictly on transfer protocols, sequence execution, 16-bit bus presentation, and automated pass/fail judgment.

## System boundary

| Boundary category | Scope / components | Technologies & tools | Boundary interface & responsibilities |
|---|---|---|---|
| In-house (PC side) | BusSim.App / Cli / Core | C# / .NET 8 (WPF) | Sequence editing, template expansion, UDP frame transmission, EXECLOG aggregation, and mechanical pass/fail judgment. |
| In-house (MCU side) | engine / backend_ra8d / table_builder / ra8d_udp_shim & glue | C | Sequence execution (engine), bus presentation and RD interrupts (backend_ra8d), sequence table construction (table_builder), and UDP reception, session management and EXECLOG generation/transmission (ra8d_udp_shim & glue). |
| External platform (MCU) | Renesas FSP drivers / FreeRTOS | g_ext_irq_rd, g_ext_irq_notify, etc. / FreeRTOS API | No custom abstract HAL wrapper is provided; the concrete Renesas FSP driver instances (external interrupts, GPIO, timers) and the FreeRTOS API form the direct external boundary. |
| External OSS (tooling) | Data preparation, packet & waveform analysis | Scapy / tcpreplay / pyModeS / Wireshark / sigrok | pcap extraction and replay, Mode S decoding checks, LAN packet inspection (Lua dissector), and physical waveform capture. |
| Boundary 1 (PC ↔ MCU) | Network interface boundary | LAN / UDP (port 5000) | Logical boundary exchanging the proprietary transfer frames and execution logs (EXECLOG). |
| Boundary 2 (MCU ↔ DUT) | Hardware bus boundary | 16-bit parallel bus | Electrical and logical handshake boundary (DATA[15:0], FLAG, RD, WR, IRQ). |

## Diagrams

### 1. System boundary diagram

Defines the development boundary of the BusSim core against external OSS, the RTOS platform, and the device under test. pcap parsing and decoding are kept entirely outside the MCU firmware, and the PC and the device are separated by the UDP port 5000 transfer protocol and the file formats.

![System boundary diagram](figures/bussim-diagram-1-boundary-en.svg)

### 2. Use case diagram

Organizes the functional requirements across the actors (test engineers, CI/CD pipelines, and the device under test). Interactive execution in the GUI (BusSim.App) and unattended regression testing in the CLI (BusSim.Cli) share the same judgment function, and hardware-free unit verification via host-interop stubs is available before bench integration.

![Use case diagram](figures/bussim-diagram-2-usecase-en.svg)

### 3. Activity diagram

The end-to-end workflow from test data preparation to execution, log collection, and branching by exit code (0 = pass, 2 = incomplete, 3 = judgment fail, 4 = no evidence). Data preparation has two routes: template-based mass generation, and extraction and decoding checks of recorded pcap data.

![Activity diagram](figures/bussim-diagram-3-activity-en.svg)

### 4. Sequence diagram

The chronological interaction between the PC, the MCU, and the device under test: the SECTOR notification and the FLAG assertion, followed by the demand-driven handshake in which one word advances per RD pulse, and the EXECLOG return and automated latency/loss evaluation after all words complete.

![Sequence diagram](figures/bussim-diagram-4-sequence-en.svg)

### 5. Module diagram (C firmware)

The actual module structure of the MCU firmware and its boundary with the platform. UDP reception, session handling, and EXECLOG generation/transmission are concentrated in ra8d_udp_shim and glue (fw-transfer/ra8d_app); table_builder builds the sequence table; engine controls sequence execution; backend_ra8d presents words to the bus and handles RD interrupts (rd_irq_callback of the FSP instance g_ext_irq_rd). No fictional HAL wrapper layer is introduced: the Renesas FSP driver instances and the FreeRTOS API are the external boundary, which keeps engine and table_builder portable to host-side testing (host-interop).

![Module diagram](figures/bussim-diagram-5-class-en.svg)

### 6. Timing chart

The basic bus operation: W0 is driven at the same time as the FLAG assertion (active-LOW), and each RD de-assertion edge advances to the next word, through W6. The dimension line marks the EXECLOG measurement interval, from the FLAG assertion to the completion of the seventh word's RD. The lower half shows consecutive burst transactions within one sector. Signal polarity is configurable; the current implementation uses active-LOW for FLAG.

![Timing chart](figures/bussim-timing-chart-en.png)

### 7. Anomaly comparison chart

A concept chart comparing the normal case with three anomalous scenarios on the same time axis: RD excessive latency (the presentation exceeds the design interval and is recorded as a latency excess in the EXECLOG), sector overrun (the next SECTOR notification arrives before the presentation completes), and RD stall (RD stops mid-presentation and the presentation ends incomplete; exit code 2). Only the events themselves are drawn; no unverified recovery behaviour is depicted.

![Anomaly comparison chart](figures/bussim-anomaly-chart-en.png)
