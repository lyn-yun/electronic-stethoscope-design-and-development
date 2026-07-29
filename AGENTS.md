# Project notes for AI coding agents

- Primary host app: `software/heart-sound-monitor` (single-file C Win32, CMake).
- Do not claim clinical diagnostic capability; keep educational disclaimers.
- Wireless audio uses KCX 2.4G proprietary audio link, not Bluetooth A2DP.
- Channel map default: R = primary heart sound, L = ambient reference (see SWAP_INPUT_CHANNELS build).
- Prefer UTF-8 source; MSVC needs `/utf-8`.
- Large report DOCX lives under `docs/report/`; prefer editing `docs/report/final-report.md` for text changes.
