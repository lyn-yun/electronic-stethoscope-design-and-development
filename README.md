# 电子听诊器的设计与开发

**Intelligent Electronic Stethoscope: Design, Hardware, and Physiological Signal Visualization**

四川大学 · 医学信息工程 · 陈诗睿（2024141670024）· 2026 年 7 月

> **仅供课程实验、教学与原型验证。** 本项目不是医疗器械，输出结果（BPM、事件标记、波形质量等）**不能用于临床诊断或治疗决策**。

---

## 项目概览

本仓库整理了一套**便携式电子听诊 / 生理音采集原型**的完整资料，覆盖：

| 层级 | 内容 |
|------|------|
| 电源与结构 | Type-C、TP4056 充电、锂电池、RT9013-3.3V；PCB 与 3D 外壳 |
| 音频链路 | 心音探头 + 环境参考麦；**KCX 2.4G 专用音频无线**（非通用蓝牙） |
| 上位机 | Windows 纯 C + `waveIn` 双通道采集、NLMS 降噪、FFT、录音归档 |
| 扩展实验 | AD8232 心电、PulseSensor 光电脉搏（Arduino） |
| 文档 | 实验报告（Markdown / DOCX / PDF）、模块说明书、调试照片 |

### 系统框图（逻辑）

```text
[心音探头 / 参考麦]
        │
   KCX 2.4G 发射 ──► KCX 接收 ──► USB 声卡 ──► Windows 上位机
                                                    │
                              去直流 / 50Hz 陷波 / NLMS / FFT / 录音

扩展支路：AD8232 ──► Arduino ──► 串口波形
         PulseSensor ──► Arduino ──► 串口 / Python 脉搏波界面
```

![电源与 PCB 示意](assets/figures/01_power_schematic.png)

---

## 仓库结构

```text
electronic-stethoscope-design-and-development/
├── README.md
├── LICENSE
├── assets/figures/          # README 与报告配图
├── docs/
│   ├── report/              # 实验报告 md/docx/pdf
│   └── manuals/             # 2.4G 收发模块说明书
├── hardware/
│   ├── pcb/                 # 嘉立创工程 / 原理图 PDF
│   ├── schematics/          # 原理图与布局导出图
│   ├── photos/              # 焊接、调试、配对实拍
│   └── enclosure/           # STL/3MF、SketchUp 脚本与说明
├── samples/audio/           # 示例心音 WAV（原始立体声 / 净化单声道）
└── software/
    ├── heart-sound-monitor/ # 双麦听诊上位机（C + CMake，主程序）
    ├── ecg/                 # AD8232 抗干扰采集 + ECGViewer 片段
    ├── pulse-sensor/        # PulseSensor Arduino 固件
    └── pulse-wave-monitor/  # Python 脉搏波可视化上位机
```

---

## 快速开始：心音上位机

### 环境

- Windows 10/11 x64  
- Visual Studio 2022（含 C++ 桌面开发）  
- CMake ≥ 3.20  

### 编译

在 **x64 Native Tools Command Prompt for VS 2022** 中：

```bat
cd software\heart-sound-monitor
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

运行：

```bat
build\Release\HeartSoundMonitor.exe
```

另有声道对调版本目标：`HeartSoundMonitor_LR_Swapped`（物理 R 作参考、L 作主心音）。

### 使用要点

1. 将接收端声卡识别为 Windows 录音设备；通道约定：**R = 主心音，L = 环境参考**（对调版相反）。  
2. 无硬件时可选用内置**模拟信号**验证界面与 DSP。  
3. 支持心音 / 肺音 / 肠鸣音配置、三档 NLMS 降噪、50 Hz 及谐波陷波、会话录音（`raw_stereo.wav` + `clean_mono.wav` + `session.json`）。  

详见 [`software/heart-sound-monitor/README.md`](software/heart-sound-monitor/README.md)。

---

## 硬件与调试摘要

- **电源板**：Type-C 供电/充电，TP4056 管理锂电池，RT9013 提供 3.3 V。实测电池工作电压约 **4.0 V** 时，KCX 模块工作正常（模块标称约 3.5–4.5 V）。  
- **声卡模组**：曾出现 Type-C 接入后系统无法枚举 USB 音频设备；排查至焊接短路与核心芯片损坏，更换芯片与排针后恢复枚举。  
- **结构**：约 35×35×25 mm 外壳，预留 Type-C、按键、麦线与指示；合盖时需注意内部飞线，避免反复折断。  
- **无线**：KCX 为 **2.4G 音频专用链路**，请勿写成普通蓝牙耳机协议。

更多图见 `hardware/photos/`、`hardware/schematics/`。

---

## 扩展：心电与脉搏

| 模块 | 路径 | 说明 |
|------|------|------|
| AD8232 抗干扰采集 | `software/ecg/ecg_anti_noise.ino` | 250 Hz 采样、梳状 50 Hz、IIR 高/低通 |
| ECG 桌面查看器片段 | `software/ecg/`、`software/ecg/ECGViewer/` | MFC/滤波相关源码与工程 |
| PulseSensor | `software/pulse-sensor/PulseMonitor.ino` | 200 Hz 处理 / 100 Hz 串口 CSV |
| 脉搏波 Python 界面 | `software/pulse-wave-monitor/` | 依赖见该目录 `requirements.txt` |

---

## 文档与报告

- 完整文字稿：[`docs/report/final-report.md`](docs/report/final-report.md)  
- 提交用 DOCX / PDF：见 `docs/report/`（文件名含中文）  
- 模块说明书：`docs/manuals/`  

---

## 设计说明与合规

- BPM、事件三角、SQI 类指标均为**工程估计**，受接触、运动伪影、无线链路质量影响。  
- 未做医疗器械注册；开源仅便于学习与复现实验过程。  
- 示例音频为实验场景录制，请勿当作标准病理心音库。

---

## 许可证

本仓库源码与文档默认采用 [MIT License](LICENSE)（第三方模块说明书、芯片手册版权归原厂商所有）。

## 致谢

- 课程与实验指导相关老师、同学  
- PhysioNet / 开源工具生态（若你后续链接 ECG 分析工具可在此补充）  
- 嘉立创 EDA、SketchUp、Arduino 社区  

---

**作者**：陈诗睿 · 四川大学生物医学工程学院 · 医学信息工程  
**仓库名（中文含义）**：电子听诊器的设计与开发  
**GitHub**：https://github.com/lyn-yun/electronic-stethoscope-design-and-development  

