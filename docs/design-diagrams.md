# 16-Bit Parallel Bus Verification Environment "BusSim" — Basic Design Specification

This document consists strictly of the generic OSS scope suitable for public release; internal-only application specifics and performance estimates are excluded.

## 1. Purpose and Architectural Principles

### 1.1 Background and Objectives

- Objective: Enable hardware-free unit verification of receiving units over a handshake-driven 16-bit parallel bus prior to counterpart hardware availability, quantify burst processing limits under high-density loads, and automate unattended regression testing via CI/CD pipelines.
- Design Principle (Thin Device Side): Offload general-purpose capabilities (pcap parsing, packet capture, physical waveform probing, RTOS/driver infrastructure) to external OSS and MCU platforms. BusSim focuses strictly on its core domain: sequence generation, UDP frame transfer, 16-bit bus presentation, microsecond timestamping, and mechanical pass/fail judgment.

## 2. System Boundary and Component Architecture

### 2.1 System Boundary Diagram

![System boundary diagram](figures/bussim-diagram-1-boundary-en.svg)

### 2.2 Boundary Definition Table

| Boundary category | Scope / components | Technologies & concrete instances | Boundary interface & responsibilities |
|---|---|---|---|
| In-house (PC side) | BusSim.App / Cli / Core | C# / .NET 8 (WPF) | Sequence editing, template expansion, UDP transfer, EXECLOG aggregation, and mechanical pass/fail judgment. |
| In-house (MCU side) | engine / backend_ra8d / table_builder / ra8d_udp_shim & glue | C language | Handles sequence execution (engine), 16-bit bus presentation & RD IRQ (backend_ra8d), table construction (table_builder), and UDP RX, session management, & EXECLOG generation/TX (ra8d_udp_shim & glue). |
| External platform (MCU) | Renesas FSP drivers / FreeRTOS | g_ext_irq_rd, g_ext_irq_notify, etc. / FreeRTOS API | Avoids custom abstract HAL wrappers; directly interfaces with concrete Renesas FSP driver instances (external IRQs, GPIO, timers) and FreeRTOS APIs as external boundaries. |
| External OSS (tooling) | Data preparation, packet & waveform analysis | Scapy / tcpreplay / pyModeS / Wireshark / sigrok | Offloads pcap extraction/replay, Mode S decoding checks, LAN packet inspection (Lua dissector), and physical waveform recording. |
| Boundary 1 (PC ↔ MCU) | Network interface boundary | LAN / UDP (port 5000) | Logical boundary exchanging proprietary transfer frames and execution logs (EXECLOG). |
| Boundary 2 (MCU ↔ DUT) | Hardware bus boundary | 16-bit parallel bus | Electrical and logical handshake boundary (DATA[15:0], FLAG, RD, WR, IRQ). |

## 3. Basic Design UML Diagrams

### 3.1 UML Class Diagram (C Language: Concrete MCU Module Architecture)

![UML class diagram](figures/bussim-diagram-5-class-en.svg)

### 3.2 Use Case, Activity, and Sequence Diagrams

![Use case diagram](figures/bussim-diagram-2-usecase-en.svg)

![Activity diagram](figures/bussim-diagram-3-activity-en.svg)

![Sequence diagram](figures/bussim-diagram-4-sequence-en.svg)

### 3.3 Architectural Highlights of the Basic Design Diagrams

| Diagram type | Key architectural takeaways |
|---|---|
| System boundary diagram | Keeps pcap parsing and protocol decoding completely outside the MCU firmware to maintain loose coupling with external OSS. Separates PC and device responsibilities strictly via the UDP:5000 transfer protocol and file formats. |
| UML class diagram (C) | Separation of concerns: ra8d_udp_shim and glue (fw-transfer/ra8d_app) handle UDP reception, session handling, and EXECLOG generation/TX; table_builder constructs sequence tables; engine drives sequence execution; and backend_ra8d handles 16-bit bus presentation and RD interrupts via rd_irq_callback (FSP instance g_ext_irq_rd). Concrete platform boundaries: hardware-dependent logic binds directly to Renesas FSP driver instances (g_ext_irq_rd, g_ext_irq_notify, etc.) and FreeRTOS APIs without artificial HAL wrappers. |
| Use case diagram | Both interactive GUI execution (BusSim.App) and unattended CLI regression testing (BusSim.Cli) share the same judgment engine in BusSim.Core. Provides a hardware-free unit verification path via host-interop stubs prior to bench integration. |
| Activity diagram | Organizes dual test-data preparation paths: parameter-driven templates and real-world pcap extraction/decoding. Defines operational branching for root-cause analysis and retries based on CLI exit codes (0 = pass, 2 = incomplete, 3 = judgment fail, 4 = no evidence). |
| Sequence diagram | Defines the demand-driven handshake chronologically: SECTOR notification and FLAG assertion (simultaneously driving W0), followed by word-by-word advancement on each RD de-assertion edge, culminating in EXECLOG return and automated judgment. |

## 4. Hardware Bus Timing Specifications and Anomaly Detection

### 4.1 Normal Execution Timing Specification (7-Word Transaction & Consecutive Burst)

![Timing chart](figures/bussim-timing-chart-en.png)

- Signal polarity (current implementation): Both SECTOR and FLAG are driven active-LOW.
- Handshake operation: When FLAG is asserted LOW (presentation start), the first data word W0 is output immediately. Thereafter, each RD de-assertion edge (rising edge) from the counterpart receiver advances the bus sequentially through W1 → W2 → … → W6.
- Completion & consecutive burst: Upon completion of the 7th word (W6) RD read cycle, FLAG returns HIGH. Subsequent messages assert FLAG LOW consecutively within the same active SECTOR window to reproduce high-density burst concentration.
- EXECLOG latency measurement interval: Elapsed time from FLAG assertion (falling edge) to completion of the 7th word (W6) RD cycle (design target: e.g. ≤ 50 µs).

### 4.2 Anomalous Scenarios and EXECLOG Mapping

![Anomaly comparison chart](figures/bussim-anomaly-chart-en.png)

| Scenario | Physical bus behavior | EXECLOG recording & judgment outcome |
|---|---|---|
| Normal execution | All 7 words (W0–W6) complete within the design limit (e.g. 50 µs), and FLAG returns HIGH. | PASS (exit code 0): completed counts match, zero losses, latency within threshold. |
| Anomaly 1: RD excessive latency | Widened RD intervals from the receiver extend the FLAG active-LOW duration beyond the design limit. | Judgment FAIL (exit code 3): recorded and judged as excessive response latency in EXECLOG. |
| Anomaly 2: sector overrun | A new SECTOR notification arrives before the 7-word presentation completes, crossing the sector boundary. | Judgment FAIL (exit code 3): no dedicated overrun field; manifests as incomplete counts, losses, or latency violations in EXECLOG. |
| Anomaly 3: RD stall (incomplete) | RD pulses stop midway at W3; subsequent words do not advance and FLAG remains LOW until cleared at the next sector notification (per the conceptual diagram). | Incomplete (exit code 2): recorded in EXECLOG as a stall at W3 / incomplete presentation. |

## 5. CI/CD Unattended Regression Testing Specification

### 5.1 CLI Command Syntax and Exit Codes

Project files (.json) created in BusSim.App are executed headlessly via positional arguments in BusSim.Cli on a self-hosted runner:

```
BusSim.Cli device <host> <project.json> [port] [timeout] [verify-stage6min]
```

(The `[timeout]` argument is in seconds.)

| Exit code | Status | CI/CD pipeline handling & action |
|---|---|---|
| 0 | PASS | Test succeeded; proceed to next pipeline stage. |
| 2 | INCOMPLETE | Incomplete execution due to receiver halt (e.g. RD stall). Fail immediately and archive logs. |
| 3 | JUDGMENT FAIL | Latency, loss, or count criteria not met. Fail build as a firmware regression. |
| 4 | NO EVIDENCE | Insufficient EXECLOG data (e.g. UDP packet drop). Treat as test-bench environment issue and trigger automated retry. |

## 6. Design Review Checklist

- Pin assignment & signal polarity: Verify electrical (3.3V CMOS) and logical alignment for DATA[15:0], FLAG (active-LOW), RD, and SECTOR (active-LOW).
- Judgment criteria: Confirm allowable latency per 7-word transaction (e.g. 50 µs) and intra-sector burst capacity limits.
- Test bench topology: Confirm physical wiring between the self-hosted runner PC, the Renesas RA8D evaluation board, and the logic analyzer (sigrok), along with network isolation for UDP:5000.
- Repository snapshot pinning: Since BusSim is currently under active development, pin the exact commit/snapshot used for regression verification baselines.
