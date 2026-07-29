/*
 * Pulse sensor acquisition for Arduino Uno/Nano (AVR)
 *
 * Wiring: sensor signal -> A0, VCC -> 5V (or 3.3V), GND -> GND.
 * Serial: 115200 baud, CSV data at 100 Hz (signal processing stays at 200 Hz).
 *
 * Metadata and header lines begin with '#'. Every data line has:
 * time_ms,raw,filtered,baseline,ac,threshold,bpm,beat
 */

const uint8_t PULSE_PIN = A0;

const unsigned long SAMPLE_PERIOD_US = 5000UL;  // 200 Hz
const unsigned long OUTPUT_PERIOD_US = 10000UL; // 100 Hz serial output
const unsigned long REFRACTORY_MS = 250UL;      // Maximum 240 BPM
const unsigned long MIN_IBI_MS = 250UL;
const unsigned long MAX_IBI_MS = 2000UL;
const unsigned long SIGNAL_LOST_MS = 3000UL;

const uint8_t FILTER_SIZE = 5;
const uint8_t IBI_HISTORY_SIZE = 7;
const uint8_t MIN_BPM_SAMPLES = 3;
const int MIN_THRESHOLD = 8;  // ADC counts after baseline removal

int filterBuffer[FILTER_SIZE] = {0};
long filterSum = 0;
uint8_t filterIndex = 0;
uint8_t filterCount = 0;

// Fixed-point values (Q8) retain fractional precision without float overhead.
long baselineQ8 = 0;
long envelopeQ8 = 0;

unsigned long lastSampleUs = 0;
unsigned long lastOutputUs = 0;
unsigned long lastBeatMs = 0;
bool beatArmed = true;
bool beatPending = false;

unsigned int ibiHistory[IBI_HISTORY_SIZE] = {0};
uint8_t ibiIndex = 0;
uint8_t ibiCount = 0;
int bpm = 0;

int applyMovingAverage(int raw) {
  filterSum -= filterBuffer[filterIndex];
  filterBuffer[filterIndex] = raw;
  filterSum += raw;

  filterIndex = (filterIndex + 1) % FILTER_SIZE;
  if (filterCount < FILTER_SIZE) {
    filterCount++;
  }

  return filterSum / filterCount;
}

unsigned int medianIbi() {
  unsigned int sorted[IBI_HISTORY_SIZE];
  for (uint8_t i = 0; i < ibiCount; ++i) {
    sorted[i] = ibiHistory[i];
  }

  for (uint8_t i = 1; i < ibiCount; ++i) {
    unsigned int value = sorted[i];
    int j = i - 1;
    while (j >= 0 && sorted[j] > value) {
      sorted[j + 1] = sorted[j];
      --j;
    }
    sorted[j + 1] = value;
  }
  return sorted[ibiCount / 2];
}

bool addIbi(unsigned int ibi) {
  // Do not let a single movement-induced interval disturb the displayed BPM.
  if (ibiCount >= MIN_BPM_SAMPLES) {
    const unsigned int reference = medianIbi();
    unsigned int tolerance = reference / 3;
    if (tolerance < 200) {
      tolerance = 200;
    }
    const unsigned int difference = ibi > reference ? ibi - reference : reference - ibi;
    if (difference > tolerance) {
      return false;
    }
  }

  ibiHistory[ibiIndex] = ibi;
  ibiIndex = (ibiIndex + 1) % IBI_HISTORY_SIZE;
  if (ibiCount < IBI_HISTORY_SIZE) {
    ibiCount++;
  }

  // Wait for several beats before showing a rate, then use a robust median.
  if (ibiCount >= MIN_BPM_SAMPLES) {
    const int candidateBpm = 60000UL / medianIbi();
    bpm = bpm == 0 ? candidateBpm : (bpm * 7 + candidateBpm + 4) / 8;
  }
  return true;
}

void processSample(unsigned long nowMs, bool sendOutput) {
  const int raw = analogRead(PULSE_PIN);
  const int filtered = applyMovingAverage(raw);

  if (baselineQ8 == 0) {
    baselineQ8 = (long)filtered << 8;
  }

  // The baseline follows slow drift but not the pulse waveform.
  baselineQ8 += (((long)filtered << 8) - baselineQ8) / 64;
  const int baseline = baselineQ8 >> 8;
  const int ac = filtered - baseline;

  // Track the pulse envelope quickly, then let it decay slowly.
  const long absoluteAcQ8 = (long)(ac >= 0 ? ac : -ac) << 8;
  if (absoluteAcQ8 > envelopeQ8) {
    envelopeQ8 += (absoluteAcQ8 - envelopeQ8) / 4;
  } else {
    envelopeQ8 -= envelopeQ8 / 256;
  }

  const int envelope = envelopeQ8 >> 8;
  const int threshold = max(MIN_THRESHOLD, (envelope * 55) / 100);
  // Schmitt trigger: only re-arm below half threshold to prevent double hits.
  if (!beatArmed && ac <= threshold / 2) {
    beatArmed = true;
  }

  if (beatArmed && ac >= threshold && nowMs - lastBeatMs >= REFRACTORY_MS) {
    beatArmed = false;
    bool acceptedBeat = false;

    if (lastBeatMs != 0) {
      const unsigned long ibi = nowMs - lastBeatMs;
      if (ibi >= MIN_IBI_MS && ibi <= MAX_IBI_MS) {
        acceptedBeat = addIbi((unsigned int)ibi);
      } else {
        // A long gap indicates that contact was lost or reacquisition is needed.
        ibiCount = 0;
        bpm = 0;
        acceptedBeat = true;
      }
    } else {
      acceptedBeat = true;
    }
    if (acceptedBeat) {
      beatPending = true;
    }
    lastBeatMs = nowMs;
  }

  if (lastBeatMs != 0 && nowMs - lastBeatMs > SIGNAL_LOST_MS) {
    bpm = 0;
    ibiCount = 0;
    beatPending = false;
  }

  if (sendOutput) {
    Serial.print(nowMs);
    Serial.print(',');
    Serial.print(raw);
    Serial.print(',');
    Serial.print(filtered);
    Serial.print(',');
    Serial.print(baseline);
    Serial.print(',');
    Serial.print(ac);
    Serial.print(',');
    Serial.print(threshold);
    Serial.print(',');
    Serial.print(bpm);
    Serial.print(',');
    Serial.println(beatPending ? 1 : 0);
    beatPending = false;
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println(F("#PULSE,version=2,sample_hz=200,output_hz=100"));
  Serial.println(F("#time_ms,raw,filtered,baseline,ac,threshold,bpm,beat"));
}

void loop() {
  const unsigned long nowUs = micros();
  if ((unsigned long)(nowUs - lastSampleUs) < SAMPLE_PERIOD_US) {
    return;
  }

  // Keep cadence stable when a previous iteration was delayed.
  lastSampleUs += SAMPLE_PERIOD_US;
  if ((unsigned long)(nowUs - lastSampleUs) >= SAMPLE_PERIOD_US) {
    lastSampleUs = nowUs;
  }

  const bool sendOutput = (unsigned long)(nowUs - lastOutputUs) >= OUTPUT_PERIOD_US;
  if (sendOutput) {
    lastOutputUs = nowUs;
  }
  processSample(millis(), sendOutput);
}
