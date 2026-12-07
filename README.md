# BusSim

An open-source environment for building, executing and verifying communication
sequences over a generic 16-bit bus interface.

BusSim brings together, in a single environment:

- a microcontroller that presents bus signals and data (address / data,
  RD, WR and interrupt lines) according to a sequence definition, and
- a PC application for editing sequences, running them on the device and
  judging the result from the execution log (EXECLOG) the device returns.

The design is based on public specifications, so that verification can be
left as a procedure that a successor can re-run as-is, on the desk and on
the bench.

**Status: version 0.5.3, under development.** The PC-to-device round trip
(sequence transfer, execution and EXECLOG collection) is verified with a
device-internal receiver; the coupling test against the counterpart
receiver over the physical bus is in preparation.

## Components

| Directory | Contents |
|---|---|
| `pc-app-csharp/` | PC application (BusSim.App GUI, BusSim.Cli, BusSim.Core), C# / .NET 8 |
| `fw-engine/` | Sequence execution engine (C, shared by host tests and firmware) |
| `fw-ra8d-backend/` | Bus presentation backend for the simulator device |
| `fw-transfer/` | PC-device transfer protocol (sequence wire format, EXECLOG) and host-side interop checks |
| `fw-ra8p-receiver/` | Counterpart receiver firmware core |
| `fw-ra8p-simulator/`, `fw-ra8d-sender/`, `fw-comm-test/`, `fw-txn/` | Supporting firmware modules and tests |
| `bussim_sim/` | e2 studio project for the simulator device (sources and configuration; FSP-generated code is not included and is regenerated from `configuration.xml`) |
| `bussim_sim_stub/` | e2 studio project for the unit test with the receiver stub inside the simulator device (the form verified on the real board) |
| `docs/` | Design documents (English) and test evidence (`docs/evidence/`) |
| `tools/` | pyModeS decoder notes, Wireshark dissector, sigrok notes, pcap utilities |
| `samples/` | Sample sequence definitions |
| `site/` | The project website (https://bussim.org) |
| `licenses/` | License texts of BusSim and of the OSS used with it |

## Hardware

- Simulator device: a board carrying a Renesas RA8D1 microcontroller
  (FreeRTOS, FSP 5.1.0).
- Counterpart receiver: a board carrying a Renesas RA8P1 microcontroller.
- PC: Windows, running the PC application; connected to the device over
  LAN (UDP).

Renesas FSP is distributed under Renesas' own license terms, is not open
source, and is not included in this repository.

## Building

- PC application: Visual Studio 2026 / .NET 8. Open
  `pc-app-csharp/BusSim.sln`.
- Firmware: e2 studio with FSP 5.1.0. Import `bussim_sim/` (or
  `bussim_sim_stub/`); the FSP generated code is produced from
  `configuration.xml` on first build. FSP itself is obtained from
  Renesas; it is the one prerequisite not included in this repository.

## License

BusSim is released under the Apache License 2.0; see `LICENSE`.
Third-party software used with BusSim (FreeRTOS Kernel, Scapy, pyModeS,
tcpreplay, Wireshark, sigrok, Python, .NET) remains under its own
licenses; see the Licenses page at https://bussim.org/licenses.html and
the texts under `licenses/`.
