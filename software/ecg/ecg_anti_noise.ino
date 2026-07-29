/*
 * ============================================================
 *  ECG 心电信号采集 — 抗干扰版 v2.0
 *  适配 AD8232 / AD8233 心电模块 + Arduino (Uno/Nano/Mega/ESP32)
 * ============================================================
 *
 * 抗干扰策略 (4级数字滤波链):
 *
 *   [1] 5点移动平均 = 50Hz梳状滤波器
 *       采样率250Hz → 50Hz周期=5样本
 *       5点MA在50Hz处产生零点,天然消除工频干扰
 *
 *   [2] 一阶IIR低通  fc≈35Hz
 *       滤除肌电噪声和高频毛刺
 *
 *   [3] 一阶IIR高通  fc≈0.5Hz
 *       去除基线漂移(呼吸/运动引起)
 *
 *   [4] 精确250Hz采样率控制
 *       用micros()精确控制,避免串口饱和
 *
 * 硬件连接:
 *   AD8232 OUT  → A3  (心电信号)
 *   AD8232 LO+  → D6  (导联脱落+)
 *   AD8232 LO-  → D7  (导联脱落-)
 *   AD8232 3.3V → 3.3V
 *   AD8232 GND  → GND
 *
 * 串口输出格式 (115200bps):
 *   raw,filtered    ← CSV格式,可用于Serial Plotter/串口绘图
 *   !               ← 导联脱落告警
 * ============================================================
 */

// ── 引脚 ──────────────────────────────────────────────────
const int ECG_PIN  = A3;
const int LO_PLUS  = 6;
const int LO_MINUS = 7;

// ── 采样率 250Hz (Arduino Uno ADC 极限约 10kHz,绰绰有余) ──
const unsigned long SAMPLE_US = 4000;   // 1000000 / 250

// ╔══════════════════════════════════════════════════════════╗
// ║  滤波器 1: 5点移动平均 (50Hz 梳状陷波)                   ║
// ║  数学原理: fs=250Hz时,50Hz周期=5样本                     ║
// ║  y[n] = (x[n]+x[n-1]+x[n-2]+x[n-3]+x[n-4]) / 5          ║
// ║  频率响应: f=0,k*50Hz 处为零点                           ║
// ╚══════════════════════════════════════════════════════════╝
const int MA5_SIZE = 5;
int   ma5_buf[MA5_SIZE];
int   ma5_idx  = 0;
long  ma5_sum  = 0;
byte  ma5_fill = 0;     // 缓冲区填满前的计数

// ╔══════════════════════════════════════════════════════════╗
// ║  滤波器 2: 一阶 IIR 低通, fc ≈ 35Hz                      ║
// ║  alpha = 2π·fc·dt = 2π·35/250 ≈ 0.88                    ║
// ║  y[n] = y[n-1] + alpha * (x[n] - y[n-1])                ║
// ╚══════════════════════════════════════════════════════════╝
const float LPF_ALPHA = 0.468;    // fc=35Hz @250Hz: 2π*35/250/(1+2π*35/250)
float lpf_prev = 0;

// ╔══════════════════════════════════════════════════════════╗
// ║  滤波器 3: 一阶 IIR 高通, fc ≈ 0.5Hz                      ║
// ║  y[n] = a*(y[n-1] + x[n] - x[n-1])                      ║
// ║  a = e^(-2π·fc·dt) ≈ e^(-2π·0.5/250) ≈ 0.9875           ║
// ╚══════════════════════════════════════════════════════════╝
const float HPF_ALPHA = 0.9875;
float hpf_x_prev = 0;
float hpf_y_prev = 0;

// ── 初始化 ────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);

  pinMode(LO_PLUS,  INPUT);
  pinMode(LO_MINUS, INPUT);
  analogReference(DEFAULT);   // 5V参考电压 (或3.3V取决于板子)

  // 初始化缓冲区
  for (int i = 0; i < MA5_SIZE; i++) ma5_buf[i] = 0;

  // 预热: 采集一些样本让滤波器收敛
  for (int i = 0; i < 100; i++) {
    int raw = analogRead(ECG_PIN);
    float dummy = ma5Filter(raw);
    dummy = lowPassFilter(dummy);
    dummy = highPassFilter(dummy);
    (void)dummy;
    delayMicroseconds(SAMPLE_US);
  }

  // 也预热一下lpf/hpf初始值,让其以第一次读数为基准
  lpf_prev = analogRead(ECG_PIN);
  hpf_x_prev = lpf_prev;
  hpf_y_prev = 0;

  Serial.println("ECG_READY");
}

// ── 主循环 ────────────────────────────────────────────────
void loop() {
  static unsigned long last_us = 0;
  unsigned long now_us = micros();

  // 精确采样率控制
  if (now_us - last_us < SAMPLE_US) return;
  last_us = now_us;

  // 导联脱落检测
  if (digitalRead(LO_PLUS) == HIGH || digitalRead(LO_MINUS) == HIGH) {
    Serial.println("!");
    return;
  }

  int raw = analogRead(ECG_PIN);

  // ── 滤波链 ──
  float sig = ma5Filter(raw);       // [1] 50Hz陷波(梳状)
  sig = lowPassFilter(sig);         // [2] 35Hz低通
  sig = highPassFilter(sig);        // [3] 0.5Hz高通(去基线)

  // CSV输出: raw,filtered (兼容 Arduino Serial Plotter)
  Serial.print(raw);
  Serial.print(",");
  Serial.println(sig, 2);
}

// ═══════════════════════════════════════════════════════════
//  5点移动平均 — 同时作为 50Hz 梳状陷波器
// ═══════════════════════════════════════════════════════════
float ma5Filter(int newVal) {
  ma5_sum -= ma5_buf[ma5_idx];
  ma5_buf[ma5_idx] = newVal;
  ma5_sum += newVal;
  ma5_idx = (ma5_idx + 1) % MA5_SIZE;

  if (ma5_fill < MA5_SIZE) ma5_fill++;
  return (float)ma5_sum / ma5_fill;
}

// ═══════════════════════════════════════════════════════════
//  一阶 IIR 低通: y[n] = y[n-1] + α·(x[n] - y[n-1])
// ═══════════════════════════════════════════════════════════
float lowPassFilter(float x) {
  lpf_prev = lpf_prev + LPF_ALPHA * (x - lpf_prev);
  return lpf_prev;
}

// ═══════════════════════════════════════════════════════════
//  一阶 IIR 高通: y[n] = a·(y[n-1] + x[n] - x[n-1])
// ═══════════════════════════════════════════════════════════
float highPassFilter(float x) {
  float y = HPF_ALPHA * (hpf_y_prev + x - hpf_x_prev);
  hpf_x_prev = x;
  hpf_y_prev = y;
  return y;
}
