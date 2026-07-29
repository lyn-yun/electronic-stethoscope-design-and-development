# Pulse Wave Monitor

Desktop viewer for the `PulseMonitor.ino` Arduino sketch.

## Run

Double-click `Run_PulseWaveMonitor.bat`, or run:

```bat
py pulse_wave_monitor.py
```

Select the Arduino COM port and click `Connect`. The firmware must use 115200
baud and send the eight-column CSV protocol implemented in `PulseMonitor.ino`.

`Demo signal` can be used to verify the interface before the hardware is
connected. The app stores CSV recordings in the folder chosen from the record
dialog.

## Display filtering

The Arduino already supplies a moving-average filtered signal. The desktop app
adds a display-only 0.35 Hz high-pass filter to remove slow baseline drift and
an adjustable low-pass filter (default: 8 Hz) to reduce ADC noise. These steps
do not alter the data sent by Arduino or the BPM it reports.
