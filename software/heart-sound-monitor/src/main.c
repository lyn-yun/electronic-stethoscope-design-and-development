#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#pragma comment(lib, "winmm.lib")

#ifdef SWAP_INPUT_CHANNELS
#define APP_TITLE L"智能电子听诊器 | 生理音监测系统（左右声道对调 · 降噪增强版）"
#else
#define APP_TITLE L"智能电子听诊器 | 生理音监测系统（降噪增强版）"
#endif
#define SAMPLE_RATE 44100
#define BLOCK_SAMPLES 512
#define RING_SAMPLES (SAMPLE_RATE * 4)
#define DISPLAY_SAMPLES (SAMPLE_RATE / 2)
#define FFT_SIZE 1024
#define WAVE_BUFFERS 8
#define WAVE_BUFFER_BYTES (BLOCK_SAMPLES * 2 * sizeof(int16_t))
#define EVENT_LOG_COUNT 32
#define EVENT_MARKER_COUNT 12
#define RECORD_RING_SAMPLES (SAMPLE_RATE * 8)
#define PI 3.14159265358979323846
#define POWERLINE_FREQ_HZ 50.0f
#define POWERLINE_HARMONICS 4
#define POWERLINE_NOTCH_RADIUS 0.9985f

typedef struct { float l, r; } Stereo;
typedef struct { float re, im; } Complex;
typedef struct { float x[128], w[128]; int cursor; } Nlms;
typedef struct { float x1, x2, y1, y2; } BiquadState;
typedef struct {
    float dcX, dcY, gain, bandX, bandY, bandLow;
    BiquadState notch[POWERLINE_HARMONICS];
} ChannelFilter;
typedef struct { float l, r, clean; } RecordSample;

typedef struct {
    const wchar_t *name;
    const char *logName;
    int lowHz, highHz;
    float defaultThreshold;
} SoundProfile;

static const SoundProfile SOUND_PROFILES[] = {
    {L"心音", "心音", 20, 250, 450.0f},
    {L"肺音", "肺音", 100, 1000, 380.0f},
    {L"肠鸣音", "肠鸣音", 80, 1200, 320.0f}
};
#define SOUND_PROFILE_COUNT ((int)(sizeof(SOUND_PROFILES) / sizeof(SOUND_PROFILES[0])))

typedef struct {
    float clean[DISPLAY_SAMPLES], ref[DISPLAY_SAMPLES];
    float rSpec[FFT_SIZE / 2], lSpec[FFT_SIZE / 2];
    float rRms, lRms, rPeak, lPeak, bpm;
    unsigned long events, overflow;
    DWORD eventTick[EVENT_MARKER_COUNT];
    char log[EVENT_LOG_COUNT][96];
    int logCount;
    bool active;
} Display;

typedef struct {
    HWND window;
    HWND deviceCombo;
    HWND typeCombo;
    HFONT uiFont;
    HBRUSH comboBrush;
    CRITICAL_SECTION displayLock;
    Stereo ring[RING_SAMPLES];
    volatile LONG writeIndex, readIndex, overflow;
    HANDLE wake, stop, worker;
    HANDLE recordWake, recordThread;
    HWAVEIN wave;
    WAVEHDR headers[WAVE_BUFFERS];
    int16_t waveData[WAVE_BUFFERS][BLOCK_SAMPLES * 2];
    int device, soundType, denoisePreset, logScroll;
    bool running, simulation, recording, frozen, adjustingThreshold;
    bool nlmsOn, notchOn, bandpassOn, agcOn, spectralOn;
    float cleanMix, threshold;
    Display display;
    DWORD monitoringStartedAt, recordingStartedAt;
    DWORD monitoringElapsedMs, recordingElapsedMs;
    volatile LONG profileVersion;
    RecordSample recordRing[RECORD_RING_SAMPLES];
    volatile LONG recordWriteIndex, recordReadIndex, recordOverflow;
    FILE *rawFile, *cleanFile;
    char recordDirectory[MAX_PATH];
    unsigned long rawBytes, cleanBytes;
    MMRESULT captureResult;
} App;

typedef struct {
    RECT plots[4];
    RECT side, status, input, processing, recordButton;
    RECT monitorButton, freezeButton, folderButton, log;
} UiLayout;

static App g = { 0 };
static const float DENOISE_MIXES[] = {0.25f, 0.55f, 0.85f};

static COLORREF rgb(int r, int gg, int b) { return RGB(r, gg, b); }
static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static RECT inset(RECT r, int n) { r.left += n; r.top += n; r.right -= n; r.bottom -= n; return r; }
static int width(RECT r) { return r.right - r.left; }
static int height(RECT r) { return r.bottom - r.top; }

static void set_denoise_preset(int preset) {
    if (preset < 0) preset = 0;
    if (preset > 2) preset = 2;
    g.denoisePreset = preset;
    g.cleanMix = DENOISE_MIXES[preset];
}

static void format_duration(DWORD milliseconds, wchar_t *textValue, size_t count) {
    unsigned long seconds = milliseconds / 1000;
    swprintf_s(textValue, count, L"%02lu:%02lu:%02lu", seconds / 3600,
               (seconds / 60) % 60, seconds % 60);
}

static void get_layout(HWND hwnd, UiLayout *ui) {
    RECT cr;
    int w, h, sideWidth, plotRight, top = 78, bottom, gap = 10, plotHeight, i;
    GetClientRect(hwnd, &cr);
    w = width(cr); h = height(cr); bottom = h - 18;
    sideWidth = w >= 1500 ? 390 : 360;
    plotRight = w - sideWidth - 30;
    plotHeight = (bottom - top - gap * 3) / 4;
    for (i = 0; i < 4; ++i) {
        ui->plots[i] = (RECT){18, top + i * (plotHeight + gap), plotRight, top + i * (plotHeight + gap) + plotHeight};
    }
    ui->side = (RECT){plotRight + 12, top, w - 18, bottom};
    ui->status = (RECT){ui->side.left, top, ui->side.right, top + 130};
    ui->input = (RECT){ui->side.left, ui->status.bottom + 12, ui->side.right, ui->status.bottom + 242};
    ui->processing = (RECT){ui->side.left, ui->input.bottom + 12, ui->side.right, ui->input.bottom + 167};
    ui->recordButton = (RECT){ui->side.left, ui->processing.bottom + 14, ui->side.right, ui->processing.bottom + 52};
    {
        int actionTop = ui->recordButton.bottom + 10;
        int actionWidth = (width(ui->side) - 16) / 3;
        ui->monitorButton = (RECT){ui->side.left, actionTop, ui->side.left + actionWidth, actionTop + 34};
        ui->freezeButton = (RECT){ui->monitorButton.right + 8, actionTop, ui->monitorButton.right + 8 + actionWidth, actionTop + 34};
        ui->folderButton = (RECT){ui->freezeButton.right + 8, actionTop, ui->side.right, actionTop + 34};
        ui->log = (RECT){ui->side.left, actionTop + 46, ui->side.right, ui->side.bottom};
    }
}

static void layout_children(HWND hwnd) {
    UiLayout ui;
    get_layout(hwnd, &ui);
    if (g.deviceCombo) SetWindowPos(g.deviceCombo, HWND_TOP, ui.input.left + 16, ui.input.top + 43,
                                    width(ui.input) - 32, 230, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (g.typeCombo) SetWindowPos(g.typeCombo, HWND_TOP, ui.input.left + 16, ui.input.top + 97,
                                  width(ui.input) - 32, 180, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void selected_device_name(wchar_t *name, size_t count) {
    WAVEINCAPSW caps;
    if (g.device < 0) {
        wcscpy_s(name, count, L"内置模拟信号");
    } else if (waveInGetDevCapsW((UINT_PTR)g.device, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
        wcscpy_s(name, count, caps.szPname);
    } else {
        swprintf_s(name, count, L"音频输入设备 #%d", g.device + 1);
    }
}

static void refresh_device_combo(void) {
    UINT i, count = waveInGetNumDevs();
    int index;
    WAVEINCAPSW caps;
    if (!g.deviceCombo) return;
    SendMessageW(g.deviceCombo, CB_RESETCONTENT, 0, 0);
    index = (int)SendMessageW(g.deviceCombo, CB_ADDSTRING, 0, (LPARAM)L"内置模拟信号（演示与离线检查）");
    SendMessageW(g.deviceCombo, CB_SETITEMDATA, index, (LPARAM)-1);
    for (i = 0; i < count; ++i) {
        if (waveInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            index = (int)SendMessageW(g.deviceCombo, CB_ADDSTRING, 0, (LPARAM)caps.szPname);
            SendMessageW(g.deviceCombo, CB_SETITEMDATA, index, (LPARAM)i);
        }
    }
    if (g.device >= (int)count) g.device = -1;
    SendMessageW(g.deviceCombo, CB_SETCURSEL, g.device + 1, 0);
}

static void refresh_type_combo(void) {
    int i, index;
    if (!g.typeCombo) return;
    SendMessageW(g.typeCombo, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < SOUND_PROFILE_COUNT; ++i) {
        wchar_t label[80];
        swprintf_s(label, 80, L"%s  ·  %d-%d Hz", SOUND_PROFILES[i].name,
                   SOUND_PROFILES[i].lowHz, SOUND_PROFILES[i].highHz);
        index = (int)SendMessageW(g.typeCombo, CB_ADDSTRING, 0, (LPARAM)label);
        SendMessageW(g.typeCombo, CB_SETITEMDATA, index, i);
    }
    SendMessageW(g.typeCombo, CB_SETCURSEL, g.soundType, 0);
}

static void ring_push(float l, float r) {
    LONG w = g.writeIndex;
    LONG next = (w + 1) % RING_SAMPLES;
    if (next == g.readIndex) { InterlockedIncrement(&g.overflow); return; }
    g.ring[w].l = l; g.ring[w].r = r;
    InterlockedExchange(&g.writeIndex, next);
}

static bool ring_pop(Stereo *s) {
    LONG r = g.readIndex;
    if (r == g.writeIndex) return false;
    *s = g.ring[r];
    InterlockedExchange(&g.readIndex, (r + 1) % RING_SAMPLES);
    return true;
}

static void record_push(float l, float r, float clean) {
    LONG w, next;
    if (!g.recording) return;
    w = g.recordWriteIndex; next = (w + 1) % RECORD_RING_SAMPLES;
    if (next == g.recordReadIndex) { InterlockedIncrement(&g.recordOverflow); return; }
    g.recordRing[w] = (RecordSample){ l, r, clean };
    InterlockedExchange(&g.recordWriteIndex, next);
    SetEvent(g.recordWake);
}

static bool record_pop(RecordSample *sample) {
    LONG r = g.recordReadIndex;
    if (r == g.recordWriteIndex) return false;
    *sample = g.recordRing[r];
    InterlockedExchange(&g.recordReadIndex, (r + 1) % RECORD_RING_SAMPLES);
    return true;
}

static int16_t pcm16(float value) {
    return (int16_t)(clampf(value, -1.0f, 0.999969f) * 32768.0f);
}

static void write_wav_header(FILE *file, unsigned channels, unsigned dataBytes) {
    unsigned char header[44] = {
        'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ',
        16,0,0,0, 1,0, 0,0, 0,0,0,0, 0,0,0,0, 0,0, 16,0,
        'd','a','t','a', 0,0,0,0
    };
    unsigned rate = SAMPLE_RATE, byteRate = SAMPLE_RATE * channels * sizeof(int16_t);
    unsigned short blockAlign = (unsigned short)(channels * sizeof(int16_t));
    unsigned riffSize = 36 + dataBytes;
    memcpy(header + 4, &riffSize, 4); memcpy(header + 22, &channels, 2);
    memcpy(header + 24, &rate, 4); memcpy(header + 28, &byteRate, 4);
    memcpy(header + 32, &blockAlign, 2); memcpy(header + 40, &dataBytes, 4);
    fseek(file, 0, SEEK_SET); fwrite(header, 1, sizeof(header), file);
}

static void close_recording_files(void) {
    if (g.rawFile) { write_wav_header(g.rawFile, 2, g.rawBytes); fclose(g.rawFile); g.rawFile = NULL; }
    if (g.cleanFile) { write_wav_header(g.cleanFile, 1, g.cleanBytes); fclose(g.cleanFile); g.cleanFile = NULL; }
}

static bool start_recording(void) {
    SYSTEMTIME st; char metadataPath[MAX_PATH], rawPath[MAX_PATH], cleanPath[MAX_PATH]; FILE *metadata;
    if (g.recording) return true;
    GetLocalTime(&st); CreateDirectoryA("Recordings", NULL);
    sprintf_s(g.recordDirectory, sizeof(g.recordDirectory), "Recordings\\session_%04d%02d%02d_%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (!CreateDirectoryA(g.recordDirectory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    sprintf_s(rawPath, sizeof(rawPath), "%s\\raw_stereo.wav", g.recordDirectory);
    sprintf_s(cleanPath, sizeof(cleanPath), "%s\\clean_mono.wav", g.recordDirectory);
    sprintf_s(metadataPath, sizeof(metadataPath), "%s\\session.json", g.recordDirectory);
    fopen_s(&g.rawFile, rawPath, "wb"); fopen_s(&g.cleanFile, cleanPath, "wb");
    if (!g.rawFile || !g.cleanFile) { close_recording_files(); return false; }
    write_wav_header(g.rawFile, 2, 0); write_wav_header(g.cleanFile, 1, 0);
    fopen_s(&metadata, metadataPath, "wb");
    if (metadata) { fprintf(metadata, "{\n  \"sample_rate\": %d,\n  \"raw_channels\": 2,\n  \"clean_channels\": 1,\n  \"sound_type\": \"%s\",\n  \"band_hz\": [%d, %d],\n  \"event_threshold_rms\": %.0f,\n  \"denoise_mix\": %.2f,\n  \"channel_mapping\": {\"left\": \"environment_reference\", \"right\": \"primary_microphone\"}\n}\n",
                            SAMPLE_RATE, SOUND_PROFILES[g.soundType].logName, SOUND_PROFILES[g.soundType].lowHz,
                            SOUND_PROFILES[g.soundType].highHz, g.threshold, g.cleanMix); fclose(metadata); }
    g.rawBytes = g.cleanBytes = 0; g.recordWriteIndex = g.recordReadIndex = 0; g.recordOverflow = 0;
    g.recordingElapsedMs = 0; g.recordingStartedAt = GetTickCount(); g.recording = true;
    return true;
}

static void stop_recording(void) {
    if (g.recording) g.recordingElapsedMs = GetTickCount() - g.recordingStartedAt;
    g.recording = false;
    SetEvent(g.recordWake);
}

static DWORD WINAPI record_thread(void *unused) {
    (void)unused;
    while (WaitForSingleObject(g.stop, 0) != WAIT_OBJECT_0) {
        RecordSample sample;
        WaitForSingleObject(g.recordWake, 100);
        while (record_pop(&sample)) {
            int16_t raw[2] = { pcm16(sample.l), pcm16(sample.r) }, clean = pcm16(sample.clean);
            if (g.rawFile) { fwrite(raw, sizeof(raw), 1, g.rawFile); g.rawBytes += sizeof(raw); }
            if (g.cleanFile) { fwrite(&clean, sizeof(clean), 1, g.cleanFile); g.cleanBytes += sizeof(clean); }
        }
        if (!g.recording && g.recordReadIndex == g.recordWriteIndex && (g.rawFile || g.cleanFile)) close_recording_files();
    }
    while (g.recordReadIndex != g.recordWriteIndex) { RecordSample sample; if (!record_pop(&sample)) break; if (g.rawFile) { int16_t raw[2] = { pcm16(sample.l), pcm16(sample.r) }; fwrite(raw, sizeof(raw), 1, g.rawFile); g.rawBytes += sizeof(raw); } if (g.cleanFile) { int16_t clean = pcm16(sample.clean); fwrite(&clean, sizeof(clean), 1, g.cleanFile); g.cleanBytes += sizeof(clean); } }
    close_recording_files();
    return 0;
}

static void CALLBACK wave_callback(HWAVEIN hwi, UINT msg, DWORD_PTR instance, DWORD_PTR p1, DWORD_PTR p2) {
    WAVEHDR *header = (WAVEHDR *)p1;
    int16_t *pcm;
    unsigned i, count;
    (void)hwi; (void)instance; (void)p2;
    if (msg != WIM_DATA || !g.running) return;
    pcm = (int16_t *)header->lpData;
    count = header->dwBytesRecorded / (sizeof(int16_t) * 2);
    for (i = 0; i < count; ++i) {
#ifdef SWAP_INPUT_CHANNELS
        /* 硬件 L/R 接线与标准映射相反时，入口处交换两个 PCM 声道。 */
        ring_push(pcm[i * 2 + 1] / 32768.0f, pcm[i * 2] / 32768.0f);
#else
        ring_push(pcm[i * 2] / 32768.0f, pcm[i * 2 + 1] / 32768.0f);
#endif
    }
    waveInAddBuffer(g.wave, header, sizeof(*header));
    SetEvent(g.wake);
}

static float biquad(float x, BiquadState *s, float b0, float b1, float b2, float a1, float a2) {
    float y = b0*x + b1*s->x1 + b2*s->x2 - a1*s->y1 - a2*s->y2;
    s->x2=s->x1; s->x1=x; s->y2=s->y1; s->y1=y; return y;
}

static float powerline_notch(float x, BiquadState *state, float frequency) {
    float omega = 2.0f * (float)PI * frequency / SAMPLE_RATE;
    float cosine = cosf(omega);
    float radius = POWERLINE_NOTCH_RADIUS;

    /* 零点精确放在工频及其谐波，极点半径决定窄带抑制宽度。 */
    return biquad(x, state, 1.0f, -2.0f * cosine, 1.0f,
                  -2.0f * radius * cosine, radius * radius);
}

static float filter_sample(float x, ChannelFilter *f) {
    const SoundProfile *profile = &SOUND_PROFILES[g.soundType];
    float y = x - f->dcX + 0.995f * f->dcY;
    int harmonic;
    f->dcX = x; f->dcY = y;
    if (g.notchOn) {
        for (harmonic = 0; harmonic < POWERLINE_HARMONICS; ++harmonic) {
            y = powerline_notch(y, &f->notch[harmonic],
                                POWERLINE_FREQ_HZ * (harmonic + 1));
        }
    }
    if (g.bandpassOn) {
        float highAlpha = expf(-2.0f * (float)PI * profile->lowHz / SAMPLE_RATE);
        float lowAlpha = 1.0f - expf(-2.0f * (float)PI * profile->highHz / SAMPLE_RATE);
        float highPassed = highAlpha * (f->bandY + y - f->bandX);
        f->bandX = y; f->bandY = highPassed;
        f->bandLow += lowAlpha * (highPassed - f->bandLow);
        y = f->bandLow;
    }
    return y;
}

static float nlms_process(Nlms *n, float ref, float desired) {
    float estimate = 0.0f, energy = 0.00001f, error, mu = .055f;
    int i, p = n->cursor;
    n->x[p] = ref;
    for (i=0; i<128; ++i) { int j=(p-i+128)%128; estimate += n->w[i]*n->x[j]; energy += n->x[j]*n->x[j]; }
    error = desired - estimate;
    for (i=0; i<128; ++i) { int j=(p-i+128)%128; n->w[i] += mu*error*n->x[j]/energy; }
    n->cursor = (p+1)%128;
    return error;
}

static void fft(Complex *a) {
    int i,j,k,n=FFT_SIZE;
    for(i=1,j=0;i<n;i++){ int bit=n>>1; for(;j&bit;bit>>=1)j^=bit; j^=bit; if(i<j){Complex t=a[i];a[i]=a[j];a[j]=t;} }
    for (int len=2;len<=n;len<<=1) { float ang=-2.0f*(float)PI/len, wr0=cosf(ang), wi0=sinf(ang); for(i=0;i<n;i+=len){float wr=1,wi=0;for(j=0;j<len/2;j++){Complex u=a[i+j],v={a[i+j+len/2].re*wr-a[i+j+len/2].im*wi,a[i+j+len/2].re*wi+a[i+j+len/2].im*wr};a[i+j]=(Complex){u.re+v.re,u.im+v.im};a[i+j+len/2]=(Complex){u.re-v.re,u.im-v.im};float nw=wr*wr0-wi*wi0;wi=wr*wi0+wi*wr0;wr=nw;}}}
    (void)k;
}

static void make_spectrum(const float *samples, float *out) {
    Complex a[FFT_SIZE]; int i;
    for (i=0;i<FFT_SIZE;i++) { float win=.5f-.5f*cosf(2.0f*(float)PI*i/(FFT_SIZE-1)); a[i]=(Complex){samples[DISPLAY_SAMPLES-FFT_SIZE+i]*win,0}; }
    fft(a);
    for(i=0;i<FFT_SIZE/2;i++) { float d=20.0f*log10f(sqrtf(a[i].re*a[i].re+a[i].im*a[i].im)/(FFT_SIZE*.5f)+1e-7f); out[i]=clampf((d+90.0f)/90.0f,0,1); }
}

static void add_event(Display *d, float rms, DWORD now) {
    SYSTEMTIME st; char text[96];
    GetLocalTime(&st);
    if (d->logCount == EVENT_LOG_COUNT) { memmove(d->log, d->log+1, sizeof(d->log)-sizeof(d->log[0])); d->logCount--; }
    sprintf_s(text, sizeof(text), "%02d:%02d:%02d  %s候选事件  RMS %.0f", st.wHour, st.wMinute, st.wSecond,
              SOUND_PROFILES[g.soundType].logName, rms*32768.0f);
    strcpy_s(d->log[d->logCount++], sizeof(d->log[0]), text);
    d->eventTick[d->events % EVENT_MARKER_COUNT] = now;
    d->events++;
}

static DWORD WINAPI process_thread(void *unused) {
    float cleanHistory[DISPLAY_SAMPLES]={0}, refHistory[DISPLAY_SAMPLES]={0};
    Nlms nlms={0}; ChannelFilter fr={0}, fl={0};
    int fill=0, hop=0; float energy=0, lastEnvelope=0, bpmEstimate=0; DWORD lastEvent=0;
    LONG profileVersion = g.profileVersion;
    (void)unused;
    while (WaitForSingleObject(g.stop, 0) != WAIT_OBJECT_0) {
        Stereo s;
        WaitForSingleObject(g.wake, 30);
        while (ring_pop(&s)) {
            if (profileVersion != g.profileVersion) {
                ZeroMemory(&nlms, sizeof(nlms)); ZeroMemory(&fr, sizeof(fr)); ZeroMemory(&fl, sizeof(fl));
                energy = lastEnvelope = 0; lastEvent = 0; bpmEstimate = 0; profileVersion = g.profileVersion;
            }
            float l=filter_sample(s.l,&fl), raw=filter_sample(s.r,&fr);
            float cancelled=g.nlmsOn ? nlms_process(&nlms,l,raw) : raw;
            float clean=raw*(1.0f-g.cleanMix)+cancelled*g.cleanMix;
            if(g.agcOn){ float a=fabsf(clean); fr.gain=.9995f*fr.gain+.0005f*(.12f/(a+.003f)); fr.gain=clampf(fr.gain,.4f,5.f); clean=clampf(clean*fr.gain,-.98f,.98f); }
            record_push(s.l, s.r, clean);
            cleanHistory[fill]=clean; refHistory[fill]=l; fill=(fill+1)%DISPLAY_SAMPLES;
            energy=.9993f*energy+.0007f*clean*clean;
            { float env=sqrtf(energy); DWORD now=GetTickCount(); if(env>g.threshold/32768.f && env>lastEnvelope*1.25f && now-lastEvent>450){DWORD interval=lastEvent?now-lastEvent:0;if(interval>=450&&interval<=1800){float instant=60000.0f/interval;bpmEstimate=bpmEstimate>0?.78f*bpmEstimate+.22f*instant:instant;}lastEvent=now;EnterCriticalSection(&g.displayLock);add_event(&g.display,env,now);LeaveCriticalSection(&g.displayLock);}lastEnvelope=.9998f*lastEnvelope+.0002f*env;}
            if(++hop>=256) {
                Display next; int i; float rr=0,ll=0,rp=0,lp=0;
                hop=0; ZeroMemory(&next,sizeof(next));
                for(i=0;i<DISPLAY_SAMPLES;i++){int j=(fill+i)%DISPLAY_SAMPLES;next.clean[i]=cleanHistory[j];next.ref[i]=refHistory[j];rr+=next.clean[i]*next.clean[i];ll+=next.ref[i]*next.ref[i];if(fabsf(next.clean[i])>rp)rp=fabsf(next.clean[i]);if(fabsf(next.ref[i])>lp)lp=fabsf(next.ref[i]);}
                next.rRms=sqrtf(rr/DISPLAY_SAMPLES);next.lRms=sqrtf(ll/DISPLAY_SAMPLES);next.rPeak=rp;next.lPeak=lp;
                make_spectrum(next.clean,next.rSpec); make_spectrum(next.ref,next.lSpec);
                EnterCriticalSection(&g.displayLock);
                if(g.spectralOn){for(i=0;i<FFT_SIZE/2;i++){next.rSpec[i]=.72f*g.display.rSpec[i]+.28f*next.rSpec[i];next.lSpec[i]=.72f*g.display.lSpec[i]+.28f*next.lSpec[i];}}
                next.events=g.display.events; next.overflow=g.overflow; next.logCount=g.display.logCount; memcpy(next.log,g.display.log,sizeof(next.log)); memcpy(next.eventTick,g.display.eventTick,sizeof(next.eventTick));
                next.bpm = clampf(bpmEstimate, 0, 180);
                next.active=g.running;
                if (!g.frozen) g.display=next;
                LeaveCriticalSection(&g.displayLock);
                InvalidateRect(g.window,NULL,FALSE);
            }
        }
    }
    return 0;
}

static DWORD WINAPI simulation_thread(void *unused) {
    float t=0; (void)unused;
    while(WaitForSingleObject(g.stop,0)!=WAIT_OBJECT_0){ if(g.running && g.simulation){int i;for(i=0;i<BLOCK_SAMPLES;i++){float beat=fmodf(t,.82f),heart=0,noise; if(beat<.055f)heart=.32f*sinf(2.f*(float)PI*72.f*t)*expf(-beat*50.f); else if(beat>.28f&&beat<.33f)heart=.20f*sinf(2.f*(float)PI*92.f*t)*expf(-(beat-.28f)*55.f); noise=.06f*sinf(2.f*(float)PI*50.f*t)+.035f*sinf(2.f*(float)PI*175.f*t)+.02f*sinf(2.f*(float)PI*8.f*t); ring_push(noise+.012f*sinf(2.f*(float)PI*370.f*t),heart+noise);t+=1.f/(float)SAMPLE_RATE;}SetEvent(g.wake);} Sleep(10); }
    return 0;
}

static HANDLE gSimThread;
static void stop_capture(void) { int i; if(g.running)g.monitoringElapsedMs=GetTickCount()-g.monitoringStartedAt;g.running=false;if(g.wave){waveInStop(g.wave);waveInReset(g.wave);for(i=0;i<WAVE_BUFFERS;i++)waveInUnprepareHeader(g.wave,&g.headers[i],sizeof(WAVEHDR));waveInClose(g.wave);g.wave=NULL;} }
static void start_capture(void) {
    WAVEFORMATEX fmt={WAVE_FORMAT_PCM,2,SAMPLE_RATE,SAMPLE_RATE*4,4,16,0}; MMRESULT r; int i;
    g.monitoringElapsedMs=0;g.monitoringStartedAt=GetTickCount();g.running=true;g.captureResult=MMSYSERR_NOERROR;
    if(g.device<0){g.simulation=true;SetEvent(g.wake);return;}
    g.simulation=false; r=waveInOpen(&g.wave,g.device,&fmt,(DWORD_PTR)wave_callback,0,CALLBACK_FUNCTION);
    if(r!=MMSYSERR_NOERROR){g.captureResult=r;g.simulation=true;g.wave=NULL;SetEvent(g.wake);return;}
    for(i=0;i<WAVE_BUFFERS;i++){ZeroMemory(&g.headers[i],sizeof(WAVEHDR));g.headers[i].lpData=(LPSTR)g.waveData[i];g.headers[i].dwBufferLength=WAVE_BUFFER_BYTES;waveInPrepareHeader(g.wave,&g.headers[i],sizeof(WAVEHDR));waveInAddBuffer(g.wave,&g.headers[i],sizeof(WAVEHDR));}
    waveInStart(g.wave);
}

static void fill_rect(HDC dc, RECT r, COLORREF c) { HBRUSH b=CreateSolidBrush(c); FillRect(dc,&r,b); DeleteObject(b); }
static void text(HDC dc, int x, int y, const wchar_t *s, COLORREF c, HFONT font) { SetBkMode(dc,TRANSPARENT);SetTextColor(dc,c);SelectObject(dc,font);TextOutW(dc,x,y,s,(int)wcslen(s)); }
static HFONT font(int pt, int weight) { HDC dc=GetDC(NULL); int dpi=GetDeviceCaps(dc,LOGPIXELSY); ReleaseDC(NULL,dc); return CreateFontW(-MulDiv(pt,dpi,72),0,0,0,weight,0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI"); }
static void card(HDC dc, RECT r, const wchar_t *title) { HPEN p=CreatePen(PS_SOLID,1,rgb(54,60,73)), oldPen; HBRUSH b=CreateSolidBrush(rgb(35,38,46)), oldBrush; oldPen=(HPEN)SelectObject(dc,p);oldBrush=(HBRUSH)SelectObject(dc,b);RoundRect(dc,r.left,r.top,r.right,r.bottom,8,8);SelectObject(dc,oldPen);SelectObject(dc,oldBrush);DeleteObject(p);DeleteObject(b);{HFONT f=font(9,FW_BOLD);text(dc,r.left+14,r.top+10,title,rgb(155,165,181),f);DeleteObject(f);} }
static void line(HDC dc,int x1,int y1,int x2,int y2,COLORREF c,int w){HPEN p=CreatePen(PS_SOLID,w,c);HPEN old=(HPEN)SelectObject(dc,p);MoveToEx(dc,x1,y1,NULL);LineTo(dc,x2,y2);SelectObject(dc,old);DeleteObject(p);}

static void draw_vu(HDC dc, RECT r, float rms, float peak, COLORREF accent) { int seg=20,i,lit=(int)(rms*18*20);fill_rect(dc,r,rgb(24,27,33));for(i=0;i<seg;i++){RECT s={r.left+i*width(r)/seg+1,r.top,r.left+(i+1)*width(r)/seg-1,r.bottom};COLORREF c=i<13?rgb(46,190,130):(i<17?rgb(230,180,75):rgb(220,81,91));fill_rect(dc,s,i<lit?c:rgb(49,54,64));}line(dc,r.left+(int)(peak*width(r)),r.top,r.left+(int)(peak*width(r)),r.bottom,accent,1);}
static void draw_plot(HDC dc, RECT r, const wchar_t *title, const float *data, bool spectrum, COLORREF color,
                      float rms, float peak, int bandLow, int bandHigh, const DWORD *eventTicks) {
    int i, pointCount;
    RECT plot=inset(r,12);
    HFONT small=font(8,FW_NORMAL), heading=font(9,FW_SEMIBOLD);
    wchar_t metric[80], axis[32];
    POINT *points;
    HPEN pen, oldPen;
    card(dc,r,title); plot.top+=28; plot.bottom-=24;
    if (spectrum) {
        RECT band = {plot.left + width(plot) * bandLow / 1500, plot.top,
                     plot.left + width(plot) * bandHigh / 1500, plot.bottom};
        fill_rect(dc, band, rgb(25, 49, 43));
    }
    for(i=0;i<=8;i++)line(dc,plot.left+i*width(plot)/8,plot.top,plot.left+i*width(plot)/8,plot.bottom,rgb(43,49,59),1);
    for(i=0;i<=4;i++)line(dc,plot.left,plot.top+i*height(plot)/4,plot.right,plot.top+i*height(plot)/4,rgb(43,49,59),1);
    if(spectrum){
        pointCount = 1500 * FFT_SIZE / SAMPLE_RATE + 1;
        points=(POINT*)HeapAlloc(GetProcessHeap(),0,sizeof(POINT)*pointCount);
        for(i=0;i<pointCount;i++){points[i].x=plot.left+i*width(plot)/(pointCount-1);points[i].y=plot.bottom-(int)(data[i]*height(plot));}
        pen=CreatePen(PS_SOLID,2,color);oldPen=(HPEN)SelectObject(dc,pen);Polyline(dc,points,pointCount);SelectObject(dc,oldPen);DeleteObject(pen);HeapFree(GetProcessHeap(),0,points);
        text(dc,plot.left,plot.bottom+4,L"0",rgb(125,136,153),small);
        text(dc,plot.left+width(plot)/3-12,plot.bottom+4,L"500",rgb(125,136,153),small);
        text(dc,plot.left+width(plot)*2/3-16,plot.bottom+4,L"1000",rgb(125,136,153),small);
        text(dc,plot.right-34,plot.bottom+4,L"1500 Hz",rgb(125,136,153),small);
    } else {
        int mid=(plot.top+plot.bottom)/2;
        pointCount = width(plot) > 2 ? width(plot) : 2;
        points=(POINT*)HeapAlloc(GetProcessHeap(),0,sizeof(POINT)*pointCount);
        for(i=0;i<pointCount;i++){int sample=i*(DISPLAY_SAMPLES-1)/(pointCount-1);points[i].x=plot.left+i;points[i].y=mid-(int)(data[sample]*height(plot)*1.45f);}
        pen=CreatePen(PS_SOLID,2,color);oldPen=(HPEN)SelectObject(dc,pen);Polyline(dc,points,pointCount);SelectObject(dc,oldPen);DeleteObject(pen);HeapFree(GetProcessHeap(),0,points);
        line(dc,plot.left,mid,plot.right,mid,rgb(70,78,91),1);
        if (eventTicks) {
            DWORD now = GetTickCount(), windowMs = DISPLAY_SAMPLES * 1000 / SAMPLE_RATE;
            for (i = 0; i < EVENT_MARKER_COUNT; ++i) {
                DWORD age = eventTicks[i] ? now - eventTicks[i] : windowMs + 1;
                if (age <= windowMs) {
                    int markerX = plot.right - (int)((double)age * width(plot) / windowMs);
                    POINT triangle[3] = {{markerX, plot.top + 2}, {markerX - 6, plot.top + 12}, {markerX + 6, plot.top + 12}};
                    HBRUSH markerBrush = CreateSolidBrush(rgb(231, 78, 86)), oldBrush = (HBRUSH)SelectObject(dc, markerBrush);
                    HPEN markerPen = CreatePen(PS_SOLID, 1, rgb(231, 78, 86)), oldMarkerPen = (HPEN)SelectObject(dc, markerPen);
                    Polygon(dc, triangle, 3);
                    SelectObject(dc, oldMarkerPen); SelectObject(dc, oldBrush); DeleteObject(markerPen); DeleteObject(markerBrush);
                    line(dc, markerX, plot.top + 13, markerX, plot.bottom, rgb(93, 58, 64), 1);
                }
            }
        }
        swprintf_s(axis,32,L"%.1f 秒窗口",(double)DISPLAY_SAMPLES/SAMPLE_RATE);
        text(dc,plot.left,plot.bottom+4,axis,rgb(125,136,153),small);
    }
    swprintf_s(metric,80,L"RMS %.1f dBFS   峰值 %.1f",20*log10f(rms+1e-6f),20*log10f(peak+1e-6f));
    { SIZE z; SelectObject(dc,heading);GetTextExtentPoint32W(dc,metric,(int)wcslen(metric),&z);text(dc,r.right-z.cx-14,r.top+10,metric,color,heading); }
    {RECT vu={r.left+14,r.bottom-11,r.right-14,r.bottom-5};draw_vu(dc,vu,rms,peak,color);}
    DeleteObject(small);DeleteObject(heading);
}

static void button(HDC dc, RECT r, const wchar_t *label, bool primary) { fill_rect(dc,r,primary?rgb(207,80,89):rgb(47,53,64));HPEN p=CreatePen(PS_SOLID,1,primary?rgb(236,112,119):rgb(77,86,102));SelectObject(dc,p);SelectObject(dc,GetStockObject(NULL_BRUSH));RoundRect(dc,r.left,r.top,r.right,r.bottom,6,6);DeleteObject(p);{HFONT f=font(9,FW_BOLD);SIZE z;GetTextExtentPoint32W(dc,label,(int)wcslen(label),&z);text(dc,r.left+(width(r)-z.cx)/2,r.top+(height(r)-z.cy)/2,label,rgb(242,244,247),f);DeleteObject(f);}}
static void toggle(HDC dc, int x, int y, const wchar_t *label, bool on) { RECT r={x,y,x+34,y+18};HBRUSH b=CreateSolidBrush(on?rgb(41,170,128):rgb(65,70,81)),old=(HBRUSH)SelectObject(dc,b);HPEN p=CreatePen(PS_SOLID,1,on?rgb(41,170,128):rgb(65,70,81)),oldPen=(HPEN)SelectObject(dc,p);RoundRect(dc,r.left,r.top,r.right,r.bottom,18,18);SelectObject(dc,on?GetStockObject(WHITE_BRUSH):GetStockObject(LTGRAY_BRUSH));Ellipse(dc,on?x+18:x+2,y+2,on?x+32:x+16,y+16);SelectObject(dc,oldPen);SelectObject(dc,old);DeleteObject(p);DeleteObject(b);{HFONT f=font(9,FW_NORMAL);text(dc,x+43,y+1,label,rgb(220,224,231),f);DeleteObject(f);}}
static void segment_button(HDC dc, RECT r, const wchar_t *label, bool active) {HFONT f=font(8,active?FW_BOLD:FW_NORMAL);SIZE z;fill_rect(dc,r,active?rgb(42,123,105):rgb(42,47,57));line(dc,r.left,r.top,r.right,r.top,active?rgb(70,202,165):rgb(67,75,89),1);SelectObject(dc,f);GetTextExtentPoint32W(dc,label,(int)wcslen(label),&z);text(dc,r.left+(width(r)-z.cx)/2,r.top+(height(r)-z.cy)/2,label,active?rgb(244,247,249):rgb(178,188,202),f);DeleteObject(f);}

static void draw_ui(HWND hwnd, HDC target) {
    RECT cr;
    HDC dc;
    HBITMAP bmp, oldBmp;
    Display d;
    UiLayout ui;
    int w,h;
    HFONT titleFont,normal,small;
    wchar_t deviceName[MAXPNAMELEN], s[128], plotTitle[128];
    const SoundProfile *profile = &SOUND_PROFILES[g.soundType];
    DWORD now = GetTickCount(), monitoringMs = g.running ? now - g.monitoringStartedAt : g.monitoringElapsedMs;
    DWORD recordingMs = g.recording ? now - g.recordingStartedAt : g.recordingElapsedMs;
    wchar_t monitoringText[16], recordingText[16];
    GetClientRect(hwnd,&cr);w=width(cr);h=height(cr);get_layout(hwnd,&ui);
    bmp=CreateCompatibleBitmap(target,w,h);dc=CreateCompatibleDC(target);oldBmp=(HBITMAP)SelectObject(dc,bmp);fill_rect(dc,cr,rgb(15,18,22));
    EnterCriticalSection(&g.displayLock);d=g.display;LeaveCriticalSection(&g.displayLock);
    titleFont=font(15,FW_SEMIBOLD);normal=font(9,FW_NORMAL);small=font(8,FW_NORMAL);
    text(dc,22,15,L"智能电子听诊器",rgb(239,242,246),titleFont);
    text(dc,22,40,L"生理音实时监测  ·  双麦克风自适应降噪",rgb(137,149,166),normal);
    selected_device_name(deviceName,MAXPNAMELEN);
    { SIZE z; COLORREF stateColor=g.captureResult?rgb(236,174,75):(g.running?rgb(53,214,164):rgb(143,153,168));
      swprintf_s(s,128,L"%s  ·  %s",deviceName,g.captureResult?L"已回退模拟":(g.running?(g.simulation?L"模拟输入":L"实时输入"):L"待机"));
      GetTextExtentPoint32W(dc,s,(int)wcslen(s),&z);fill_rect(dc,(RECT){w-z.cx-43,26,w-z.cx-33,36},stateColor);text(dc,w-z.cx-25,22,s,stateColor,normal); }
    line(dc,18,65,w-18,65,rgb(46,52,62),1);
    format_duration(monitoringMs,monitoringText,16);format_duration(recordingMs,recordingText,16);

    swprintf_s(plotTitle,128,L"主麦克风 R  ·  净化%s波形",profile->name);
    draw_plot(dc,ui.plots[0],plotTitle,d.clean,false,rgb(53,214,164),d.rRms,d.rPeak,profile->lowHz,profile->highHz,d.eventTick);
    swprintf_s(plotTitle,128,L"频谱  ·  主麦克风 R（%d-%d Hz）",profile->lowHz,profile->highHz);
    draw_plot(dc,ui.plots[1],plotTitle,d.rSpec,true,rgb(231,188,89),d.rRms,d.rPeak,profile->lowHz,profile->highHz,NULL);
    draw_plot(dc,ui.plots[2],L"参考麦克风 L  ·  环境与生理频段噪声",d.ref,false,rgb(78,167,224),d.lRms,d.lPeak,profile->lowHz,profile->highHz,NULL);
    draw_plot(dc,ui.plots[3],L"频谱  ·  参考麦克风 L（0-1500 Hz）",d.lSpec,true,rgb(78,167,224),d.lRms,d.lPeak,profile->lowHz,profile->highHz,NULL);

    card(dc,ui.status,L"实时状态");
    fill_rect(dc,(RECT){ui.status.left+16,ui.status.top+39,ui.status.left+27,ui.status.top+50},g.recording?rgb(231,94,103):(g.running?rgb(53,214,164):rgb(103,110,124)));
    text(dc,ui.status.left+36,ui.status.top+36,g.recording?L"正在录音":(g.running?L"监测中":L"待机"),rgb(230,234,240),normal);
    swprintf_s(s,128,L"%3.0f",d.bpm);{HFONT big=font(22,FW_BOLD);text(dc,ui.status.left+16,ui.status.top+65,s,rgb(53,214,164),big);DeleteObject(big);}
    text(dc,ui.status.left+100,ui.status.top+79,g.soundType==0?L"BPM":L"事件/分",rgb(137,149,166),g.soundType==0?normal:small);
    swprintf_s(s,128,L"事件 %lu   溢出 %lu   丢样 %ld",d.events,d.overflow,g.recordOverflow);text(dc,ui.status.left+150,ui.status.top+58,s,rgb(178,188,202),small);
    swprintf_s(s,128,L"监测 %s   录音 %s",monitoringText,recordingText);text(dc,ui.status.left+150,ui.status.top+81,s,g.recording?rgb(231,116,122):rgb(178,188,202),small);
    swprintf_s(s,128,L"%s  %d-%d Hz   ·   %s",profile->name,profile->lowHz,profile->highHz,g.frozen?L"已冻结":L"实时波形");text(dc,ui.status.left+150,ui.status.top+104,s,g.frozen?rgb(231,188,89):rgb(137,149,166),small);

    card(dc,ui.input,L"采集与检测");
    text(dc,ui.input.left+16,ui.input.top+29,L"音频输入设备",rgb(151,162,179),small);
    {SIZE z;const wchar_t *format=L"44.1 kHz · 16 bit · 2 ch";SelectObject(dc,small);GetTextExtentPoint32W(dc,format,(int)wcslen(format),&z);text(dc,ui.input.right-z.cx-16,ui.input.top+29,format,rgb(119,131,148),small);}
    text(dc,ui.input.left+16,ui.input.top+83,L"生理音类型与处理频段",rgb(151,162,179),small);
    text(dc,ui.input.left+16,ui.input.top+137,L"事件检测灵敏度",rgb(151,162,179),small);
    {float sensitivity=clampf((1200.0f-g.threshold)/1000.0f,0,1);int sliderLeft=ui.input.left+16,sliderRight=ui.input.right-16,sliderY=ui.input.top+163;SIZE z;
     swprintf_s(s,128,L"%s  ·  %.0f RMS",sensitivity>.67f?L"高":(sensitivity>.34f?L"中":L"低"),g.threshold);SelectObject(dc,small);GetTextExtentPoint32W(dc,s,(int)wcslen(s),&z);text(dc,ui.input.right-z.cx-16,ui.input.top+137,s,rgb(231,188,89),small);
     line(dc,sliderLeft,sliderY,sliderRight,sliderY,rgb(67,74,88),4);line(dc,sliderLeft,sliderY,sliderLeft+(int)(sensitivity*(sliderRight-sliderLeft)),sliderY,rgb(231,188,89),4);
     {int knobX=sliderLeft+(int)(sensitivity*(sliderRight-sliderLeft));HBRUSH knob=CreateSolidBrush(rgb(244,218,142)),old=(HBRUSH)SelectObject(dc,knob);Ellipse(dc,knobX-5,sliderY-5,knobX+5,sliderY+5);SelectObject(dc,old);DeleteObject(knob);}}
    text(dc,ui.input.left+16,ui.input.top+179,L"双麦降噪强度",rgb(151,162,179),small);
    {int segmentWidth=(width(ui.input)-32)/3;RECT first={ui.input.left+16,ui.input.top+198,ui.input.left+16+segmentWidth,ui.input.top+224};RECT second={first.right,first.top,first.right+segmentWidth,first.bottom};RECT third={second.right,first.top,ui.input.right-16,first.bottom};
     segment_button(dc,first,L"保真 25%",g.denoisePreset==0);segment_button(dc,second,L"均衡 55%",g.denoisePreset==1);segment_button(dc,third,L"强力 85%",g.denoisePreset==2);}

    card(dc,ui.processing,L"信号处理");
    toggle(dc,ui.processing.left+16,ui.processing.top+40,L"双麦自适应抵消",g.nlmsOn);
    toggle(dc,ui.processing.left+190,ui.processing.top+40,L"工频陷波 50-200Hz",g.notchOn);
    toggle(dc,ui.processing.left+16,ui.processing.top+70,L"心音带通",g.bandpassOn);
    toggle(dc,ui.processing.left+190,ui.processing.top+70,L"AGC 平滑增益",g.agcOn);
    toggle(dc,ui.processing.left+16,ui.processing.top+100,L"频谱稳定",g.spectralOn);
    swprintf_s(s,128,L"处理链：去直流  ·  %s  ·  %s",g.notchOn?L"陷波开启":L"陷波关闭",g.bandpassOn?L"频段约束开启":L"频段约束关闭");text(dc,ui.processing.left+16,ui.processing.top+133,s,rgb(119,131,148),small);

    button(dc,ui.recordButton,g.recording?L"停止录音（正在保存原始与净化音频）":L"开始录音（原始双通道 + 净化心音）",g.recording);
    button(dc,ui.monitorButton,g.running?L"停止监测":L"开始监测",false);
    button(dc,ui.freezeButton,g.frozen?L"继续波形":L"冻结波形",false);
    button(dc,ui.folderButton,L"录音目录",false);

    swprintf_s(s,128,L"%s候选事件",profile->name);card(dc,ui.log,s);
    if(d.logCount==0) text(dc,ui.log.left+14,ui.log.top+37,L"暂无事件",rgb(112,123,140),normal);
    else {int i,maxRows=(height(ui.log)-42)/20,maxOffset,startIndex;if(maxRows<1)maxRows=1;maxOffset=d.logCount>maxRows?d.logCount-maxRows:0;if(g.logScroll>maxOffset)g.logScroll=maxOffset;startIndex=d.logCount-1-g.logScroll;for(i=0;i<maxRows&&startIndex-i>=0;i++){wchar_t ws[96];MultiByteToWideChar(CP_UTF8,0,d.log[startIndex-i],-1,ws,96);text(dc,ui.log.left+14,ui.log.top+35+i*20,ws,rgb(231,188,89),normal);}if(maxOffset>0){RECT track={ui.log.right-10,ui.log.top+34,ui.log.right-5,ui.log.bottom-10};int thumbHeight=height(track)*maxRows/d.logCount;if(thumbHeight<20)thumbHeight=20;{int thumbTop=track.bottom-thumbHeight-g.logScroll*(height(track)-thumbHeight)/maxOffset;fill_rect(dc,track,rgb(45,50,60));fill_rect(dc,(RECT){track.left,thumbTop,track.right,thumbTop+thumbHeight},rgb(104,116,134));}}}

    BitBlt(target,0,0,w,h,dc,0,0,SRCCOPY);
    SelectObject(dc,oldBmp);DeleteObject(bmp);DeleteObject(titleFont);DeleteObject(normal);DeleteObject(small);DeleteDC(dc);
}

static bool inside(int x,int y,RECT r){return x>=r.left&&x<r.right&&y>=r.top&&y<r.bottom;}
static LRESULT CALLBACK wndproc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_PAINT){PAINTSTRUCT ps;HDC dc=BeginPaint(hwnd,&ps);draw_ui(hwnd,dc);EndPaint(hwnd,&ps);return 0;}
    if(msg==WM_ERASEBKGND)return 1;
    if(msg==WM_SIZE){layout_children(hwnd);InvalidateRect(hwnd,NULL,FALSE);return 0;}
    if(msg==WM_TIMER){InvalidateRect(hwnd,NULL,FALSE);return 0;}
    if(msg==WM_GETMINMAXINFO){MINMAXINFO *mm=(MINMAXINFO*)lp;mm->ptMinTrackSize.x=1180;mm->ptMinTrackSize.y=900;return 0;}
    if(msg==WM_CTLCOLORLISTBOX){HDC dc=(HDC)wp;SetBkColor(dc,rgb(31,36,44));SetTextColor(dc,rgb(232,235,240));return (LRESULT)g.comboBrush;}
    if(msg==WM_DRAWITEM){DRAWITEMSTRUCT *di=(DRAWITEMSTRUCT*)lp;if((di->CtlID==1001||di->CtlID==1002)&&di->itemID!=(UINT)-1){wchar_t label[128];COLORREF bg=(di->itemState&ODS_SELECTED)?rgb(42,123,105):rgb(31,36,44);SendMessageW(di->hwndItem,CB_GETLBTEXT,di->itemID,(LPARAM)label);fill_rect(di->hDC,di->rcItem,bg);SetBkMode(di->hDC,TRANSPARENT);SetTextColor(di->hDC,rgb(238,241,245));SelectObject(di->hDC,g.uiFont);{RECT tr=di->rcItem;tr.left+=10;DrawTextW(di->hDC,label,-1,&tr,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);}if(di->itemState&ODS_FOCUS)DrawFocusRect(di->hDC,&di->rcItem);return TRUE;}}
    if(msg==WM_COMMAND&&LOWORD(wp)==1001&&HIWORD(wp)==CBN_SELCHANGE){int selected=(int)SendMessageW(g.deviceCombo,CB_GETCURSEL,0,0);bool resume=g.running;stop_capture();g.device=(int)SendMessageW(g.deviceCombo,CB_GETITEMDATA,selected,0);g.captureResult=MMSYSERR_NOERROR;g.simulation=g.device<0;if(resume)start_capture();InvalidateRect(hwnd,NULL,FALSE);return 0;}
    if(msg==WM_COMMAND&&LOWORD(wp)==1002&&HIWORD(wp)==CBN_SELCHANGE){int selected=(int)SendMessageW(g.typeCombo,CB_GETCURSEL,0,0);int profile=(int)SendMessageW(g.typeCombo,CB_GETITEMDATA,selected,0);if(profile>=0&&profile<SOUND_PROFILE_COUNT){g.soundType=profile;g.threshold=SOUND_PROFILES[profile].defaultThreshold;g.logScroll=0;InterlockedIncrement(&g.profileVersion);EnterCriticalSection(&g.displayLock);g.display.events=0;g.display.logCount=0;g.display.bpm=0;ZeroMemory(g.display.eventTick,sizeof(g.display.eventTick));LeaveCriticalSection(&g.displayLock);}InvalidateRect(hwnd,NULL,FALSE);return 0;}
    if(msg==WM_LBUTTONDOWN){
        int x=LOWORD(lp),y=HIWORD(lp);UiLayout ui;get_layout(hwnd,&ui);
        if(inside(x,y,ui.recordButton)){if(g.recording)stop_recording();else start_recording();}
        else if(inside(x,y,ui.monitorButton)){if(g.running)stop_capture();else start_capture();}
        else if(inside(x,y,ui.freezeButton))g.frozen=!g.frozen;
        else if(inside(x,y,ui.folderButton)){CreateDirectoryW(L"Recordings",NULL);ShellExecuteW(hwnd,L"open",L"Recordings",NULL,NULL,SW_SHOWNORMAL);}
        else if(inside(x,y,(RECT){ui.processing.left+12,ui.processing.top+34,ui.processing.left+180,ui.processing.top+62}))g.nlmsOn=!g.nlmsOn;
        else if(inside(x,y,(RECT){ui.processing.left+184,ui.processing.top+34,ui.processing.right-10,ui.processing.top+62}))g.notchOn=!g.notchOn;
        else if(inside(x,y,(RECT){ui.processing.left+12,ui.processing.top+64,ui.processing.left+180,ui.processing.top+92}))g.bandpassOn=!g.bandpassOn;
        else if(inside(x,y,(RECT){ui.processing.left+184,ui.processing.top+64,ui.processing.right-10,ui.processing.top+92}))g.agcOn=!g.agcOn;
        else if(inside(x,y,(RECT){ui.processing.left+12,ui.processing.top+94,ui.processing.left+180,ui.processing.top+122}))g.spectralOn=!g.spectralOn;
        else if(inside(x,y,(RECT){ui.input.left+10,ui.input.top+150,ui.input.right-10,ui.input.top+174})){float sensitivity=clampf((float)(x-(ui.input.left+16))/(float)(width(ui.input)-32),0,1);g.adjustingThreshold=true;SetCapture(hwnd);g.threshold=1200.0f-1000.0f*sensitivity;}
        else if(inside(x,y,(RECT){ui.input.left+16,ui.input.top+194,ui.input.right-16,ui.input.top+226})){int preset=(x-(ui.input.left+16))*3/(width(ui.input)-32);set_denoise_preset(preset);}
        InvalidateRect(hwnd,NULL,FALSE);return 0;
    }
    if(msg==WM_MOUSEMOVE&&g.adjustingThreshold){UiLayout ui;int x=(short)LOWORD(lp);float sensitivity;get_layout(hwnd,&ui);sensitivity=clampf((float)(x-(ui.input.left+16))/(float)(width(ui.input)-32),0,1);g.threshold=1200.0f-1000.0f*sensitivity;InvalidateRect(hwnd,NULL,FALSE);return 0;}
    if(msg==WM_LBUTTONUP&&g.adjustingThreshold){g.adjustingThreshold=false;ReleaseCapture();return 0;}
    if(msg==WM_MOUSEWHEEL){POINT point={(short)LOWORD(lp),(short)HIWORD(lp)};UiLayout ui;int maxRows,maxOffset;ScreenToClient(hwnd,&point);get_layout(hwnd,&ui);if(inside(point.x,point.y,ui.log)){EnterCriticalSection(&g.displayLock);maxRows=(height(ui.log)-42)/20;if(maxRows<1)maxRows=1;maxOffset=g.display.logCount>maxRows?g.display.logCount-maxRows:0;LeaveCriticalSection(&g.displayLock);g.logScroll+=GET_WHEEL_DELTA_WPARAM(wp)>0?1:-1;if(g.logScroll<0)g.logScroll=0;if(g.logScroll>maxOffset)g.logScroll=maxOffset;InvalidateRect(hwnd,NULL,FALSE);}return 0;}
    if(msg==WM_DESTROY){KillTimer(hwnd,1);stop_capture();stop_recording();SetEvent(g.stop);SetEvent(g.wake);SetEvent(g.recordWake);WaitForSingleObject(g.worker,1000);WaitForSingleObject(g.recordThread,1000);if(g.uiFont)DeleteObject(g.uiFont);if(g.comboBrush)DeleteObject(g.comboBrush);PostQuitMessage(0);return 0;}return DefWindowProcW(hwnd,msg,wp,lp);
}

int WINAPI wWinMain(HINSTANCE inst,HINSTANCE prev,PWSTR cmd,int show) {
    WNDCLASSW wc={0};
    MSG m;
    HANDLE sim;
    RECT workArea;
    int windowWidth, windowHeight;
    (void)prev;(void)cmd;

    SetProcessDPIAware();
    SystemParametersInfoW(SPI_GETWORKAREA,0,&workArea,0);
    windowWidth=width(workArea)-40; if(windowWidth>1500)windowWidth=1500;
    windowHeight=height(workArea)-40; if(windowHeight>1000)windowHeight=1000;

    InitializeCriticalSection(&g.displayLock);
    g.device=-1;g.simulation=true;g.nlmsOn=true;g.notchOn=true;g.bandpassOn=true;
    g.agcOn=true;g.spectralOn=true;g.soundType=0;g.threshold=SOUND_PROFILES[0].defaultThreshold;set_denoise_preset(1);

    wc.hInstance=inst;wc.lpszClassName=L"HeartSoundMonitor";wc.lpfnWndProc=wndproc;
    wc.hCursor=LoadCursor(NULL,IDC_ARROW);wc.hbrBackground=(HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.hIcon=LoadIcon(NULL,IDI_APPLICATION);RegisterClassW(&wc);
    g.window=CreateWindowExW(0,wc.lpszClassName,APP_TITLE,WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
        workArea.left+20,workArea.top+20,windowWidth,windowHeight,NULL,NULL,inst,NULL);
    g.uiFont=font(9,FW_NORMAL);g.comboBrush=CreateSolidBrush(rgb(31,36,44));
    g.deviceCombo=CreateWindowExW(0,L"COMBOBOX",L"",
        WS_CHILD|WS_VISIBLE|WS_TABSTOP|CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL,
        0,0,100,230,g.window,(HMENU)1001,inst,NULL);
    g.typeCombo=CreateWindowExW(0,L"COMBOBOX",L"",
        WS_CHILD|WS_VISIBLE|WS_TABSTOP|CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_VSCROLL,
        0,0,100,180,g.window,(HMENU)1002,inst,NULL);
    SendMessageW(g.deviceCombo,WM_SETFONT,(WPARAM)g.uiFont,TRUE);
    SendMessageW(g.typeCombo,WM_SETFONT,(WPARAM)g.uiFont,TRUE);
    SendMessageW(g.deviceCombo,CB_SETITEMHEIGHT,(WPARAM)-1,28);
    SendMessageW(g.deviceCombo,CB_SETITEMHEIGHT,0,28);
    SendMessageW(g.typeCombo,CB_SETITEMHEIGHT,(WPARAM)-1,28);
    SendMessageW(g.typeCombo,CB_SETITEMHEIGHT,0,28);
    refresh_device_combo();refresh_type_combo();layout_children(g.window);SetTimer(g.window,1,250,NULL);

    g.wake=CreateEventW(NULL,FALSE,FALSE,NULL);g.recordWake=CreateEventW(NULL,FALSE,FALSE,NULL);
    g.stop=CreateEventW(NULL,TRUE,FALSE,NULL);g.worker=CreateThread(NULL,0,process_thread,NULL,0,NULL);
    g.recordThread=CreateThread(NULL,0,record_thread,NULL,0,NULL);sim=CreateThread(NULL,0,simulation_thread,NULL,0,NULL);
    gSimThread=sim;start_capture();ShowWindow(g.window,show);UpdateWindow(g.window);
    while(GetMessageW(&m,NULL,0,0)){TranslateMessage(&m);DispatchMessageW(&m);}

    WaitForSingleObject(sim,1000);CloseHandle(sim);CloseHandle(g.recordThread);CloseHandle(g.worker);
    CloseHandle(g.recordWake);CloseHandle(g.wake);CloseHandle(g.stop);DeleteCriticalSection(&g.displayLock);
    return 0;
}
