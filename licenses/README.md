# License texts

Full license texts for BusSim itself and for the open-source software
BusSim uses. BusSim's own license file is placed at the repository root
as `LICENSE` at release time.

| File | License | Applies to |
|---|---|---|
| Apache-2.0.txt | Apache License 2.0 | BusSim itself |
| MIT-FreeRTOS.txt | MIT License | FreeRTOS Kernel V10.6.1 (bundled with Renesas FSP 5.1.0; embedded in the firmware, kernel unmodified) |
| GPL-2.0.txt | GNU General Public License v2 | Scapy (GPL-2.0-only), Wireshark / TShark 4.2.2 (GPL-2.0-or-later) — PC-side tools |
| GPL-3.0.txt | GNU General Public License v3 | pyModeS 3.7.0, tcpreplay, sigrok suite (GPL-3.0-or-later) — PC-side tools |
| PSF-2.0.txt | Python Software Foundation License Version 2 | Python 3.12 — runtime for the PC-side tools |
| MIT-dotnet.txt | MIT License | .NET 8 — the PC application's runtime and build base |

The GPL tools run on the PC side only; nothing GPL-licensed is embedded
in the device firmware. Renesas FSP is not open-source software and is
not covered by this folder; it is not included in the public repository.
