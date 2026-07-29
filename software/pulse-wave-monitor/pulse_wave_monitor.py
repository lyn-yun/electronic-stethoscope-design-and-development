"""Desktop pulse-wave viewer for the Arduino PulseMonitor sketch.

Requires Python 3.10+ and pyserial. No third-party GUI or plotting package is
needed. Run this file directly or use Run_PulseWaveMonitor.bat.
"""

from __future__ import annotations

import csv
import ctypes
import math
import queue
import random
import threading
import time
from collections import deque
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
import tkinter as tk
from tkinter import filedialog, ttk

import serial
from serial.tools import list_ports


def enable_windows_dpi_awareness() -> None:
    """Prevent Windows bitmap-scaling the Tk interface on high-DPI displays."""
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(2)
    except (AttributeError, OSError):
        try:
            ctypes.windll.user32.SetProcessDPIAware()
        except (AttributeError, OSError):
            pass


enable_windows_dpi_awareness()

APP_DIR = Path(__file__).resolve().parent
RECORDINGS_DIR = APP_DIR / "recordings"
SAMPLE_HZ = 200.0


@dataclass
class Sample:
    timestamp: float
    raw: float
    filtered: float
    baseline: float
    ac: float
    threshold: float
    bpm: int
    beat: bool
    display: float


class VisualFilter:
    """Causal high-pass plus low-pass filter for display-only smoothing."""

    def __init__(self) -> None:
        self.baseline: float | None = None
        self.low_pass = 0.0
        self.cutoff_hz = 8.0

    def reset(self) -> None:
        self.baseline = None
        self.low_pass = 0.0

    def process(self, value: float, dt: float) -> float:
        dt = min(max(dt, 0.001), 0.05)
        if self.baseline is None:
            self.baseline = value

        # 0.35 Hz high-pass removes sensor offset and slow finger movement.
        dc_alpha = 1.0 - math.exp(-2.0 * math.pi * 0.35 * dt)
        self.baseline += dc_alpha * (value - self.baseline)
        high_pass = value - self.baseline

        # The adjustable low-pass suppresses high-frequency ADC noise.
        lp_alpha = 1.0 - math.exp(-2.0 * math.pi * self.cutoff_hz * dt)
        self.low_pass += lp_alpha * (high_pass - self.low_pass)
        return self.low_pass


class SerialReader(threading.Thread):
    def __init__(self, port: str, data_queue: queue.Queue, event_queue: queue.Queue):
        super().__init__(daemon=True)
        self.port = port
        self.data_queue = data_queue
        self.event_queue = event_queue
        self.stop_event = threading.Event()
        self.connection: serial.Serial | None = None

    def stop(self) -> None:
        self.stop_event.set()
        if self.connection is not None:
            try:
                self.connection.close()
            except serial.SerialException:
                pass

    def run(self) -> None:
        try:
            self.connection = serial.Serial(self.port, 115200, timeout=0.25)
            self.connection.reset_input_buffer()
            self.event_queue.put(("connected", self.port))

            while not self.stop_event.is_set():
                line = self.connection.readline().decode("ascii", errors="ignore").strip()
                if not line or line.startswith("#"):
                    continue
                fields = line.split(",")
                if len(fields) != 8:
                    continue
                try:
                    values = [float(field) for field in fields]
                except ValueError:
                    continue
                try:
                    self.data_queue.put_nowait(values)
                except queue.Full:
                    try:
                        self.data_queue.get_nowait()
                    except queue.Empty:
                        pass
        except (serial.SerialException, OSError) as exc:
            self.event_queue.put(("error", str(exc)))
        finally:
            if self.connection is not None and self.connection.is_open:
                self.connection.close()
            self.event_queue.put(("stopped", self.port))


class PulseWaveMonitor(tk.Tk):
    BG = "#f4f7f8"
    SURFACE = "#ffffff"
    BORDER = "#d7dfe2"
    TEXT = "#152126"
    MUTED = "#607078"
    TEAL = "#087e8b"
    TEAL_LIGHT = "#bce7e8"
    RED = "#d14b4b"
    GREEN = "#27864a"
    AMBER = "#b57613"

    def __init__(self) -> None:
        super().__init__()
        self.title("脉搏波形监测")
        self.geometry("1240x760")
        self.minsize(980, 620)
        self.configure(bg=self.BG)

        self.samples: deque[Sample] = deque(maxlen=5000)
        self.data_queue: queue.Queue = queue.Queue(maxsize=2000)
        self.event_queue: queue.Queue = queue.Queue()
        self.reader: SerialReader | None = None
        self.demo_running = False
        self.paused = False
        self.record_file = None
        self.record_writer = None
        self.filter = VisualFilter()
        self.last_source_timestamp: float | None = None
        self.last_plot_time = 0.0
        self.last_quality_time = 0.0
        self.demo_phase = 0.0
        self.demo_last_time = time.monotonic()

        self.port_var = tk.StringVar(value="演示信号")
        self.connection_var = tk.StringVar(value="等待连接")
        self.bpm_var = tk.StringVar(value="--")
        self.quality_var = tk.StringVar(value="等待数据")
        self.cutoff_var = tk.DoubleVar(value=8.0)
        self.window_var = tk.StringVar(value="10 s")
        self.overlay_var = tk.BooleanVar(value=True)
        self.filter_var = tk.BooleanVar(value=True)
        self.recording_var = tk.StringVar(value="录制 CSV")

        self._configure_style()
        self._build_ui()
        self.refresh_ports()
        self.protocol("WM_DELETE_WINDOW", self.on_close)
        self.after(25, self.poll_data)

    def _configure_style(self) -> None:
        style = ttk.Style(self)
        style.theme_use("clam")
        style.configure("TFrame", background=self.BG)
        style.configure("Surface.TFrame", background=self.SURFACE)
        style.configure("TLabel", background=self.BG, foreground=self.TEXT, font=("Microsoft YaHei UI", 10))
        style.configure("Title.TLabel", background=self.BG, foreground=self.TEXT, font=("Microsoft YaHei UI", 20, "bold"))
        style.configure("Subtle.TLabel", background=self.BG, foreground=self.MUTED, font=("Microsoft YaHei UI", 9))
        style.configure("Surface.TLabel", background=self.SURFACE, foreground=self.TEXT, font=("Microsoft YaHei UI", 10))
        style.configure("Metric.TLabel", background=self.SURFACE, foreground=self.TEXT, font=("Segoe UI Semibold", 32))
        style.configure("MetricCaption.TLabel", background=self.SURFACE, foreground=self.MUTED, font=("Microsoft YaHei UI", 9))
        style.configure("TButton", font=("Microsoft YaHei UI", 9, "bold"), padding=(11, 7), background=self.SURFACE)
        style.map("TButton", background=[("active", "#e8f1f2")])
        style.configure("Accent.TButton", foreground="white", background=self.TEAL)
        style.map("Accent.TButton", background=[("active", "#056974")])
        style.configure("TCombobox", padding=6)
        style.configure("TCheckbutton", background=self.SURFACE, foreground=self.TEXT, font=("Microsoft YaHei UI", 9))
        style.map("TCheckbutton", background=[("active", self.SURFACE)])
        style.configure("Horizontal.TScale", background=self.SURFACE)

    def _build_ui(self) -> None:
        outer = ttk.Frame(self, padding=(24, 20, 24, 22))
        outer.pack(fill="both", expand=True)
        outer.columnconfigure(0, weight=1)
        outer.rowconfigure(2, weight=1)

        header = ttk.Frame(outer)
        header.grid(row=0, column=0, sticky="ew")
        header.columnconfigure(0, weight=1)
        ttk.Label(header, text="脉搏波形监测", style="Title.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(header, text="串口实时波形与心率显示", style="Subtle.TLabel").grid(row=1, column=0, sticky="w", pady=(2, 0))
        self.status_label = ttk.Label(header, textvariable=self.connection_var, style="Subtle.TLabel")
        self.status_label.grid(row=0, column=1, rowspan=2, sticky="e")

        controls = ttk.Frame(outer, style="Surface.TFrame", padding=14)
        controls.grid(row=1, column=0, sticky="ew", pady=(18, 14))
        controls.columnconfigure(1, weight=1)
        ttk.Label(controls, text="数据源", style="Surface.TLabel").grid(row=0, column=0, sticky="w")
        self.port_combo = ttk.Combobox(controls, textvariable=self.port_var, state="readonly", width=31)
        self.port_combo.grid(row=0, column=1, sticky="ew", padx=(8, 8))
        ttk.Button(controls, text="刷新", command=self.refresh_ports).grid(row=0, column=2, padx=(0, 8))
        self.connect_button = ttk.Button(controls, text="连接", style="Accent.TButton", command=self.toggle_connection)
        self.connect_button.grid(row=0, column=3)
        ttk.Separator(controls, orient="vertical").grid(row=0, column=4, sticky="ns", padx=16)
        self.pause_button = ttk.Button(controls, text="暂停", command=self.toggle_pause)
        self.pause_button.grid(row=0, column=5, padx=(0, 8))
        ttk.Button(controls, text="清除", command=self.clear_samples).grid(row=0, column=6, padx=(0, 8))
        ttk.Button(controls, textvariable=self.recording_var, command=self.toggle_recording).grid(row=0, column=7)

        body = ttk.Frame(outer)
        body.grid(row=2, column=0, sticky="nsew")
        body.columnconfigure(0, weight=1)
        body.columnconfigure(1, minsize=250)
        body.rowconfigure(0, weight=1)

        plot_surface = ttk.Frame(body, style="Surface.TFrame", padding=12)
        plot_surface.grid(row=0, column=0, sticky="nsew", padx=(0, 14))
        plot_surface.columnconfigure(0, weight=1)
        plot_surface.rowconfigure(1, weight=1)

        plot_title = ttk.Frame(plot_surface, style="Surface.TFrame")
        plot_title.grid(row=0, column=0, sticky="ew", pady=(0, 8))
        plot_title.columnconfigure(0, weight=1)
        ttk.Label(plot_title, text="实时脉搏波形", style="Surface.TLabel", font=("Microsoft YaHei UI", 11, "bold")).grid(row=0, column=0, sticky="w")
        ttk.Label(plot_title, text="处理后", style="Surface.TLabel", foreground=self.TEAL).grid(row=0, column=1, padx=(0, 12))
        ttk.Label(plot_title, text="原始参考", style="Surface.TLabel", foreground=self.RED).grid(row=0, column=2)

        self.canvas = tk.Canvas(plot_surface, highlightthickness=0, bg="#fbfcfc", cursor="crosshair")
        self.canvas.grid(row=1, column=0, sticky="nsew")
        self.canvas.bind("<Configure>", lambda event: self.draw_plot())

        side = ttk.Frame(body, style="Surface.TFrame", padding=16)
        side.grid(row=0, column=1, sticky="ns")
        ttk.Label(side, text="实时指标", style="Surface.TLabel", font=("Microsoft YaHei UI", 11, "bold")).pack(anchor="w")
        ttk.Label(side, textvariable=self.bpm_var, style="Metric.TLabel").pack(anchor="w", pady=(13, 0))
        ttk.Label(side, text="BPM", style="MetricCaption.TLabel").pack(anchor="w")
        ttk.Separator(side, orient="horizontal").pack(fill="x", pady=18)
        ttk.Label(side, text="信号质量", style="MetricCaption.TLabel").pack(anchor="w")
        self.quality_label = ttk.Label(side, textvariable=self.quality_var, style="Surface.TLabel", font=("Microsoft YaHei UI", 11, "bold"))
        self.quality_label.pack(anchor="w", pady=(5, 0))
        ttk.Separator(side, orient="horizontal").pack(fill="x", pady=18)

        ttk.Label(side, text="显示滤波", style="Surface.TLabel", font=("Microsoft YaHei UI", 11, "bold")).pack(anchor="w")
        ttk.Checkbutton(side, text="启用平滑", variable=self.filter_var, command=self.reset_filter).pack(anchor="w", pady=(8, 2))
        self.cutoff_caption = ttk.Label(side, text="低通截止频率：8 Hz", style="MetricCaption.TLabel")
        self.cutoff_caption.pack(anchor="w", pady=(10, 0))
        cutoff = ttk.Scale(side, from_=3.0, to=15.0, variable=self.cutoff_var, command=self.on_cutoff_change)
        cutoff.pack(fill="x", pady=(3, 12))
        ttk.Label(side, text="数值低时更平滑；数值高时保留更多脉搏细节。", style="MetricCaption.TLabel", wraplength=210).pack(anchor="w")
        ttk.Separator(side, orient="horizontal").pack(fill="x", pady=18)

        ttk.Label(side, text="显示设置", style="Surface.TLabel", font=("Microsoft YaHei UI", 11, "bold")).pack(anchor="w")
        ttk.Checkbutton(side, text="显示原始参考", variable=self.overlay_var, command=self.draw_plot).pack(anchor="w", pady=(8, 8))
        window_row = ttk.Frame(side, style="Surface.TFrame")
        window_row.pack(fill="x")
        ttk.Label(window_row, text="时间窗", style="Surface.TLabel").pack(side="left")
        ttk.Combobox(window_row, textvariable=self.window_var, values=("5 s", "10 s", "20 s"), state="readonly", width=7).pack(side="right")

    def refresh_ports(self) -> None:
        choices = ["演示信号"]
        choices.extend(f"{item.device} - {item.description}" for item in list_ports.comports())
        self.port_combo["values"] = choices
        if self.port_var.get() not in choices:
            self.port_var.set(choices[0])

    def toggle_connection(self) -> None:
        if self.reader is not None or self.demo_running:
            self.stop_connection()
            return

        self.clear_samples()
        source = self.port_var.get()
        if source == "演示信号":
            self.demo_running = True
            self.connection_var.set("演示信号正在采集")
            self.connect_button.configure(text="断开")
            return

        port = source.split(" - ", 1)[0]
        self.reader = SerialReader(port, self.data_queue, self.event_queue)
        self.reader.start()
        self.connect_button.configure(text="断开")
        self.connection_var.set(f"正在打开 {port}...")

    def stop_connection(self) -> None:
        self.demo_running = False
        if self.reader is not None:
            self.reader.stop()
            self.reader = None
        self.connect_button.configure(text="连接")
        self.connection_var.set("已断开")

    def toggle_pause(self) -> None:
        self.paused = not self.paused
        self.pause_button.configure(text="继续" if self.paused else "暂停")
        if self.paused:
            self.connection_var.set("显示已暂停")
        elif self.reader is not None or self.demo_running:
            self.connection_var.set("正在采集")

    def clear_samples(self) -> None:
        self.samples.clear()
        self.filter.reset()
        self.last_source_timestamp = None
        self.bpm_var.set("--")
        self.quality_var.set("等待数据")
        self.draw_plot()

    def reset_filter(self) -> None:
        self.filter.reset()

    def on_cutoff_change(self, _value: str) -> None:
        value = round(self.cutoff_var.get())
        self.cutoff_var.set(value)
        self.filter.cutoff_hz = float(value)
        self.cutoff_caption.configure(text=f"低通截止频率：{value} Hz")

    def toggle_recording(self) -> None:
        if self.record_file is not None:
            self.record_file.close()
            self.record_file = None
            self.record_writer = None
            self.recording_var.set("录制 CSV")
            self.connection_var.set("录制文件已保存")
            return

        default_name = f"pulse_{datetime.now():%Y%m%d_%H%M%S}.csv"
        RECORDINGS_DIR.mkdir(exist_ok=True)
        destination = filedialog.asksaveasfilename(
            initialdir=RECORDINGS_DIR,
            initialfile=default_name,
            defaultextension=".csv",
            filetypes=(("CSV files", "*.csv"),),
            title="保存脉搏记录",
        )
        if not destination:
            return
        self.record_file = open(destination, "w", newline="", encoding="utf-8")
        self.record_writer = csv.writer(self.record_file)
        self.record_writer.writerow(("time_s", "raw", "filtered", "baseline", "ac", "threshold", "bpm", "beat", "display"))
        self.recording_var.set("停止录制")
        self.connection_var.set("正在录制")

    def poll_data(self) -> None:
        self.process_events()
        if self.demo_running and not self.paused:
            self.generate_demo_samples()
        if not self.paused:
            for _ in range(180):
                try:
                    values = self.data_queue.get_nowait()
                except queue.Empty:
                    break
                self.append_values(values)

        now = time.monotonic()
        if now - self.last_plot_time >= 0.08:
            self.draw_plot()
            self.last_plot_time = now
        self.after(25, self.poll_data)

    def process_events(self) -> None:
        while True:
            try:
                kind, detail = self.event_queue.get_nowait()
            except queue.Empty:
                return
            if kind == "connected":
                self.connection_var.set(f"正在从 {detail} 采集")
            elif kind == "error":
                self.connection_var.set(f"连接错误：{detail}")
                self.reader = None
                self.connect_button.configure(text="连接")
            elif kind == "stopped" and self.reader is not None:
                self.connection_var.set("已断开")

    def generate_demo_samples(self) -> None:
        now = time.monotonic()
        elapsed = min(now - self.demo_last_time, 0.1)
        count = max(1, int(elapsed * SAMPLE_HZ))
        self.demo_last_time = now
        for _ in range(count):
            self.demo_phase += 1.0 / SAMPLE_HZ
            cycle = self.demo_phase % 0.82
            pulse = 0.0
            if cycle < 0.19:
                pulse = 82.0 * math.sin(math.pi * cycle / 0.19) ** 2
            pulse += 12.0 * math.exp(-((cycle - 0.34) / 0.045) ** 2)
            drift = 14.0 * math.sin(self.demo_phase * 2.0 * math.pi * 0.12)
            raw = 515.0 + drift + pulse + random.uniform(-5.0, 5.0)
            baseline = 515.0 + drift
            ac = raw - baseline
            beat = cycle < 0.005
            self.append_values((self.demo_phase * 1000.0, raw, raw, baseline, ac, 22.0, 73.0, 1.0 if beat else 0.0))

    def append_values(self, values: list[float] | tuple[float, ...]) -> None:
        source_ms, raw, filtered, baseline, ac, threshold, bpm, beat = values
        source_time = source_ms / 1000.0
        if self.last_source_timestamp is None:
            timestamp = 0.0
            dt = 1.0 / SAMPLE_HZ
        else:
            dt = source_time - self.last_source_timestamp
            if dt <= 0.0 or dt > 0.1:
                dt = 1.0 / SAMPLE_HZ
            timestamp = self.samples[-1].timestamp + dt if self.samples else 0.0
        self.last_source_timestamp = source_time

        processed = self.filter.process(filtered, dt) if self.filter_var.get() else ac
        sample = Sample(timestamp, raw, filtered, baseline, ac, threshold, int(bpm), bool(beat), processed)
        self.samples.append(sample)
        if sample.bpm > 0:
            self.bpm_var.set(str(sample.bpm))
        now = time.monotonic()
        if now - self.last_quality_time >= 0.25:
            self.update_quality()
            self.last_quality_time = now

        if self.record_writer is not None:
            self.record_writer.writerow((
                f"{sample.timestamp:.3f}", sample.raw, sample.filtered, sample.baseline,
                sample.ac, sample.threshold, sample.bpm, int(sample.beat), f"{sample.display:.3f}",
            ))

    def update_quality(self) -> None:
        if len(self.samples) < 80:
            return
        recent = list(self.samples)[-400:]
        span = max(item.display for item in recent) - min(item.display for item in recent)
        if span >= 35:
            text, color = "良好", self.GREEN
        elif span >= 14:
            text, color = "偏弱", self.AMBER
        else:
            text, color = "未检测到清晰脉搏", self.RED
        self.quality_var.set(text)
        self.quality_label.configure(foreground=color)

    def draw_plot(self) -> None:
        canvas = self.canvas
        canvas.delete("all")
        width = canvas.winfo_width()
        height = canvas.winfo_height()
        if width < 120 or height < 120:
            return

        left, top, right, bottom = 64, 18, width - 18, height - 34
        plot_width, plot_height = right - left, bottom - top
        canvas.create_rectangle(left, top, right, bottom, outline="#dfe7e9", fill="#fbfcfc")
        for index in range(1, 5):
            y = top + plot_height * index / 5
            canvas.create_line(left, y, right, y, fill="#e8eeef")
        window_s = float(self.window_var.get().split()[0])
        for index in range(1, int(window_s)):
            x = left + plot_width * index / window_s
            canvas.create_line(x, top, x, bottom, fill="#f0f3f4")
            if index % 2 == 0:
                canvas.create_text(x, bottom + 17, text=f"-{int(window_s - index)}秒", fill=self.MUTED, font=("Microsoft YaHei UI", 8))
        canvas.create_text(right, bottom + 17, text="现在", anchor="e", fill=self.MUTED, font=("Microsoft YaHei UI", 8))

        if not self.samples:
            canvas.create_text((left + right) / 2, (top + bottom) / 2, text="请选择串口并连接，或使用演示信号", fill=self.MUTED, font=("Microsoft YaHei UI", 11))
            return

        latest = self.samples[-1].timestamp
        oldest = latest - window_s
        visible = [item for item in self.samples if item.timestamp >= oldest]
        if len(visible) < 2:
            return
        values = [item.display for item in visible]
        ordered = sorted(values)
        low = ordered[max(0, int(len(ordered) * 0.03) - 1)]
        high = ordered[min(len(ordered) - 1, int(len(ordered) * 0.97))]
        if high - low < 8.0:
            midpoint = (high + low) / 2.0
            low, high = midpoint - 4.0, midpoint + 4.0
        pad = (high - low) * 0.16
        low -= pad
        high += pad

        def point(item: Sample, value: float) -> tuple[float, float]:
            x = left + ((item.timestamp - oldest) / window_s) * plot_width
            y = bottom - ((value - low) / (high - low)) * plot_height
            return x, y

        stride = max(1, len(visible) // max(1, int(plot_width * 0.85)))
        primary = []
        raw = []
        for item in visible[::stride]:
            x, y = point(item, item.display)
            primary.extend((x, y))
            if self.overlay_var.get():
                raw_x, raw_y = point(item, item.ac)
                raw.extend((raw_x, raw_y))
        if len(raw) >= 4:
            canvas.create_line(*raw, fill="#e9a7a7", width=1)
        if len(primary) >= 4:
            canvas.create_line(*primary, fill=self.TEAL, width=2)
        for item in visible:
            if item.beat:
                x, _ = point(item, item.display)
                if left <= x <= right:
                    canvas.create_line(x, top, x, bottom, fill=self.TEAL_LIGHT, width=1)

        for index in range(5):
            value = high - (high - low) * index / 4
            y = top + plot_height * index / 4
            canvas.create_text(left - 8, y, text=f"{value:.0f}", anchor="e", fill=self.MUTED, font=("Segoe UI", 8))
        canvas.create_text(left, top - 8, text="ADC 计数（已去基线）", anchor="w", fill=self.MUTED, font=("Microsoft YaHei UI", 8))

    def on_close(self) -> None:
        self.stop_connection()
        if self.record_file is not None:
            self.record_file.close()
        self.destroy()


if __name__ == "__main__":
    PulseWaveMonitor().mainloop()
