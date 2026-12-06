# Third-Party Notices

BusSim itself is licensed under the Apache License 2.0 (see `LICENSE`).
This file lists the third-party software BusSim uses, and how each item
is used. License texts are published at https://bussim.org/licenses/ .

![BusSim and external OSS: architecture and license boundaries](docs/figures/oss-ecosystem.png)

## Included in the device firmware

| Component | Version | License | Use |
|---|---|---|---|
| FreeRTOS Kernel | V10.6.1 | MIT License | The RTOS of the device firmware. The kernel itself is unmodified; only the project configuration file (FreeRTOSConfig.h) carries project settings. Obtained as the copy bundled with Renesas FSP 5.1.0. |

## Used on the PC side only (external tools, not linked into BusSim)

These tools run as independent programs on the PC. None of them is
linked into, or distributed as part of, the BusSim firmware or the
BusSim PC application.

| Component | Version | License | Use |
|---|---|---|---|
| Scapy | environment-dependent | GPL-2.0-only | Reading pcap files and extracting/conversion of traffic data |
| pyModeS | 3.7.0 | GPL-3.0 | Mode S message decoding checks. Helper scripts in this repository that call pyModeS are distributed under GPL-3.0. |
| tcpreplay | environment-dependent | GPL-3.0 | Replaying pcap files onto the network |
| Wireshark / TShark | 4.2.2 | GPL-2.0-or-later | LAN observation, with the BusSim Lua dissector below |
| sigrok (sigrok-cli / PulseView / libsigrok) | 0.7.2 / 0.5.2 | GPL-3.0-or-later | Recording bus waveforms with a logic analyzer |
| Python | 3.12 series | PSF License Version 2 | Runtime for the PC-side tools above |
| .NET | 8 (LTS) | MIT License | Development/runtime base of the PC application (net8.0) |

## Components in this repository under their own license

| Component | License | Note |
|---|---|---|
| Wireshark Lua dissector (`tools/wireshark/bussim_seq.lua`) | GPL-2.0-or-later | A dissector loaded by Wireshark/TShark; licensed to match Wireshark itself. |

## Not open source, not redistributed

Renesas FSP 5.1.0 (Renesas Software License) is used to build the
device firmware and is part of the built firmware binary. FSP source
code is not included in this repository and is not redistributed;
obtain FSP from Renesas Electronics.
