// ****************************************************************************
//
//              PicoDeck custom app — esp32-ctrl serial API
//
//   Talks to the esp32-ctrl firmware over UART0 (GP0/GP1, 115200 8N1). The
//   firmware is a line-oriented JSON CLI; this file adds request/response
//   matching, async event dispatch, and typed helpers for common subsystems.
//   The generic AppEsp32Command() reaches every command in esp32-ctrl/docs.md.
//
// ****************************************************************************

#include "include.h"
#include "app_esp32_proto.h"

#define ESP_UART       0
#define ESP_TX_PIN     APP_ESP32_TX_PIN
#define ESP_RX_PIN     APP_ESP32_RX_PIN
#define ESP_BAUD       APP_ESP32_BAUD

#define CMD_MAX        1200
#define RSP_MAX        4096
#define TX_MAX         4096
#define ERR_MAX        48

static Bool  g_inited;
static u32   g_req_id;
static char  g_cmd[CMD_MAX];
static char  g_rsp[RSP_MAX];
static char  g_tx[TX_MAX];
static char  g_last_error[ERR_MAX];
static AppEsp32EventHandler g_event_cb;
static int   g_vals[128];

// ---------------------------------------------------------------------------
// Transport
// ---------------------------------------------------------------------------

static void ZeroMem(void* ptr, u32 n)
{
    u8* p = (u8*)ptr;
    while (n--) *p++ = 0;
}

static void CopyText(char* out, int max, const char* s)
{
    if (!out || max <= 0) return;
    int i = 0;
    if (s)
        for (; s[i] && i < max - 1; i++) out[i] = s[i];
    out[i] = 0;
}

static void UpdateLastError(const char* rsp)
{
    int ok = 0;
    if (AppEsp32JsonBool(rsp, "ok", &ok) && ok)
    {
        g_last_error[0] = 0;
        return;
    }
    if (AppEsp32JsonStr(rsp, "error", g_last_error, ERR_MAX) != 1 ||
        !g_last_error[0])
        CopyText(g_last_error, ERR_MAX, "error");
}

int AppEsp32Init(void)
{
    if (g_inited) return APP_ESP32_OK;
    if (!AppPermission(APP_PERM_ESP32, "control the ESP32 serial link"))
        return APP_ESP32_ERR_DENIED;

    UART_Init(ESP_UART, ESP_BAUD, 8, UART_PARITY_NONE, 1, False);
    GPIO_Fnc(ESP_TX_PIN, GPIO_FNC_UART);
    GPIO_Fnc(ESP_RX_PIN, GPIO_FNC_UART);
    GPIO_PullUp(ESP_RX_PIN);
    // Let the pin mux settle, then drop any spurious byte latched during the
    // switch (as recommended by the UART init sequence).
    WaitUs(50);
    while (UART_RecvReady(ESP_UART)) (void)UART_RecvChar(ESP_UART);

    g_req_id = 0;
    g_last_error[0] = 0;
    g_inited = True;
    return APP_ESP32_OK;
}

const char* AppEsp32LastError(void)
{
    return g_last_error;
}

// Read one line (CR stripped, LF terminated) into out.
// Returns length >= 0, APP_ESP32_ERR_TIMEOUT, or APP_ESP32_ERR_BUFFER when
// the line was longer than the buffer (the prefix is still NUL-terminated).
static int ReadLine(char* out, int max, u32 timeout_ms)
{
    if (!out || max < 2) return APP_ESP32_ERR_BUFFER;
    u32 start = Time();
    u32 limit = timeout_ms ? timeout_ms : 1500u;
    int len = 0;
    Bool started = False;
    Bool over = False;
    out[0] = 0;

    for (;;)
    {
        if (UART_RecvReady(ESP_UART))
        {
            char c = UART_RecvChar(ESP_UART);
            started = True;
            if (c == '\r') continue;
            if (c == '\n')
            {
                if (over)
                {
                    out[max - 1] = 0;
                    return APP_ESP32_ERR_BUFFER;
                }
                out[len] = 0;
                return len;
            }
            if (!over)
            {
                if (len < max - 1) out[len++] = c;
                else over = True;
            }
        }
        else
        {
            if (!started && timeout_ms == 0)
            {
                out[0] = 0;
                return APP_ESP32_ERR_TIMEOUT;
            }
            if (((u32)(Time() - start) / 1000u) >= limit)
            {
                out[0] = 0;
                return APP_ESP32_ERR_TIMEOUT;
            }
        }
    }
}

int AppEsp32Command(const char* cmd, char* response, int max, u32 timeout_ms)
{
    if (!cmd || !response) return APP_ESP32_ERR_PARSE;
    if (max < 24) return APP_ESP32_ERR_BUFFER;
    response[0] = 0;

    int ir = AppEsp32Init();
    if (ir < 0) return ir;
    if (timeout_ms == 0) timeout_ms = APP_ESP32_DEFAULT_TIMEOUT_MS;

    g_req_id++;
    if (g_req_id == 0) g_req_id = 1;
    uint32_t id = g_req_id;

    int n = AppEsp32ProtoBuildRequest(cmd, id, g_tx, TX_MAX);
    if (n < 0) return APP_ESP32_ERR_TOOLONG;
    for (int i = 0; i < n; i++)
        UART_SendCharWait(ESP_UART, g_tx[i]);

    u32 start = Time();
    for (;;)
    {
        u32 elapsed = (u32)(Time() - start) / 1000u;
        if (elapsed >= timeout_ms) return APP_ESP32_ERR_TIMEOUT;
        u32 rem = timeout_ms - elapsed;

        int r = ReadLine(response, max, rem);
        if (r == APP_ESP32_ERR_TIMEOUT) return APP_ESP32_ERR_TIMEOUT;
        if (r < 0 && r != APP_ESP32_ERR_BUFFER) return r;

        if (AppEsp32ProtoIsEvent(response))
        {
            if (g_event_cb) g_event_cb(response);
            continue;
        }
        if (AppEsp32ProtoMatchesId(response, id))
        {
            if (r == APP_ESP32_ERR_BUFFER) return APP_ESP32_ERR_BUFFER;
            response[r] = 0;
            UpdateLastError(response);
            return r;
        }
        // Late reply for an earlier timed-out request, or a blank line.
        if (r == APP_ESP32_ERR_BUFFER)
        {
            if (AppEsp32ProtoMatchesId(response, id))
                return APP_ESP32_ERR_BUFFER;
            continue;
        }
    }
}

int AppEsp32Ping(u32 timeout_ms)
{
    if (AppEsp32Init() < 0) return 0;
    int n = AppEsp32Command("ping", g_rsp, RSP_MAX,
                            timeout_ms ? timeout_ms : APP_ESP32_DEFAULT_TIMEOUT_MS);
    if (n < 0) return 0;
    return AppEsp32Ok(g_rsp) ? 1 : 0;
}

void AppEsp32SetEventHandler(AppEsp32EventHandler handler)
{
    g_event_cb = handler;
}

int AppEsp32PollEvent(char* out, int max, u32 timeout_ms)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    if (max < 24) return APP_ESP32_ERR_BUFFER;
    int ir = AppEsp32Init();
    if (ir < 0) return ir;

    u32 start = Time();
    for (;;)
    {
        u32 elapsed = (u32)(Time() - start) / 1000u;
        if (timeout_ms > 0 && elapsed >= timeout_ms) return 0;
        u32 rem = (timeout_ms > 0) ? (timeout_ms - elapsed) : 0;

        int r = ReadLine(out, max, rem);
        if (r == APP_ESP32_ERR_TIMEOUT) return 0;
        if (r < 0 && r != APP_ESP32_ERR_BUFFER) return r;

        if (AppEsp32ProtoIsEvent(out))
            return (r == APP_ESP32_ERR_BUFFER) ? APP_ESP32_ERR_BUFFER : r;
        if (timeout_ms == 0) return 0;
    }
}

// ---------------------------------------------------------------------------
// Command builders
// ---------------------------------------------------------------------------

static int CatChar(int* o, char c)
{
    if (*o >= CMD_MAX - 1) return APP_ESP32_ERR_TOOLONG;
    g_cmd[(*o)++] = c;
    g_cmd[*o] = 0;
    return 0;
}

static int CatStr(int* o, const char* s)
{
    if (!s) s = "";
    while (*s)
    {
        if (*o >= CMD_MAX - 1) return APP_ESP32_ERR_TOOLONG;
        g_cmd[(*o)++] = *s++;
    }
    g_cmd[*o] = 0;
    return 0;
}

static int CatInt(int* o, int v)
{
    char tmp[12];
    int n = 0;
    uint32_t u;
    if (v < 0)
    {
        if (CatChar(o, '-')) return APP_ESP32_ERR_TOOLONG;
        u = (uint32_t)(-(v + 1)) + 1u;
    }
    else u = (uint32_t)v;
    if (u == 0) tmp[n++] = '0';
    else
    {
        char rev[12];
        int r = 0;
        while (u && r < 10)
        {
            rev[r++] = (char)('0' + (u % 10u));
            u /= 10u;
        }
        while (r > 0) tmp[n++] = rev[--r];
    }
    for (int i = 0; i < n; i++)
        if (CatChar(o, tmp[i])) return APP_ESP32_ERR_TOOLONG;
    return 0;
}

static int CatUInt(int* o, uint32_t u)
{
    char rev[12];
    int r = 0;
    if (u == 0) return CatChar(o, '0');
    while (u && r < 10)
    {
        rev[r++] = (char)('0' + (u % 10u));
        u /= 10u;
    }
    while (r > 0)
        if (CatChar(o, rev[--r])) return APP_ESP32_ERR_TOOLONG;
    return 0;
}

// Quote one argv token for esp32-ctrl's CLI (supports \" \\ \n \t escapes).
static int CatQuoted(int* o, const char* s)
{
    if (!s) s = "";
    if (CatChar(o, '"')) return APP_ESP32_ERR_TOOLONG;
    while (*s)
    {
        char c = *s++;
        if (c == '"' || c == '\\')
        {
            if (CatChar(o, '\\') || CatChar(o, c)) return APP_ESP32_ERR_TOOLONG;
        }
        else if (c == '\n')
        {
            if (CatChar(o, '\\') || CatChar(o, 'n')) return APP_ESP32_ERR_TOOLONG;
        }
        else if (c == '\t')
        {
            if (CatChar(o, '\\') || CatChar(o, 't')) return APP_ESP32_ERR_TOOLONG;
        }
        else if (CatChar(o, c)) return APP_ESP32_ERR_TOOLONG;
    }
    return CatChar(o, '"');
}

static int CatHex(int* o, const void* data, int len)
{
    static const char hex[] = "0123456789abcdef";
    const uint8_t* p = (const uint8_t*)data;
    for (int i = 0; i < len; i++)
    {
        if (CatChar(o, hex[(p[i] >> 4) & 15]) ||
            CatChar(o, hex[p[i] & 15])) return APP_ESP32_ERR_TOOLONG;
    }
    return 0;
}

static int CmdReset(void)
{
    g_cmd[0] = 0;
    return 0;
}

static int RunTyped(u32 timeout_ms)
{
    int n = AppEsp32Command(g_cmd, g_rsp, RSP_MAX,
                            timeout_ms ? timeout_ms : APP_ESP32_DEFAULT_TIMEOUT_MS);
    if (n < 0) return n;
    return AppEsp32Ok(g_rsp) ? APP_ESP32_OK : APP_ESP32_ERR_REMOTE;
}

static int FieldInt(const char* key, int* out)
{
    return AppEsp32JsonInt(g_rsp, key, out) ? 0 : APP_ESP32_ERR_PARSE;
}

static void FieldStrOpt(const char* key, char* out, int max)
{
    if (AppEsp32JsonStr(g_rsp, key, out, max) != 1 && max > 0)
        out[0] = 0;
}

#define CAT(s) do { int _e = CatStr(&o, (s)); if (_e) return _e; } while (0)
#define CATC(c) do { int _e = CatChar(&o, (c)); if (_e) return _e; } while (0)
#define CATI(v) do { int _e = CatInt(&o, (v)); if (_e) return _e; } while (0)
#define CATU(v) do { int _e = CatUInt(&o, (v)); if (_e) return _e; } while (0)
#define CATQ(s) do { int _e = CatQuoted(&o, (s)); if (_e) return _e; } while (0)

// ---------------------------------------------------------------------------
// GPIO
// ---------------------------------------------------------------------------

int AppEsp32GpioMode(int pin, const char* mode)
{
    if (!mode) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("gpio mode "); CATI(pin); CATC(' '); CATQ(mode);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32GpioWrite(int pin, int value)
{
    int o = CmdReset();
    CAT("gpio write "); CATI(pin); CATC(' '); CATI(value ? 1 : 0);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32GpioRead(int pin, int* value)
{
    if (!value) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("gpio read "); CATI(pin);
    int r = RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
    if (r) return r;
    return FieldInt("value", value);
}

int AppEsp32GpioToggle(int pin, int* value)
{
    int o = CmdReset();
    CAT("gpio toggle "); CATI(pin);
    int r = RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
    if (r) return r;
    if (!value) return APP_ESP32_OK;
    return FieldInt("value", value);
}

int AppEsp32GpioPwm(int pin, int freq_hz, int duty, int resolution_bits)
{
    int o = CmdReset();
    CAT("gpio pwm "); CATI(pin); CATC(' '); CATI(freq_hz); CATC(' '); CATI(duty);
    if (resolution_bits > 0) { CATC(' '); CATI(resolution_bits); }
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32GpioPwmStop(int pin)
{
    int o = CmdReset();
    CAT("gpio pwmstop "); CATI(pin);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32GpioAdc(int pin, int atten, int* raw, int* mv)
{
    int o = CmdReset();
    CAT("gpio adc "); CATI(pin);
    if (atten >= 0) { CATC(' '); CATI(atten); }
    int r = RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
    if (r) return r;
    int a = 0, b = 0;
    r = FieldInt("raw", &a);
    if (!r) r = FieldInt("mv", &b);
    if (!r) { if (raw) *raw = a; if (mv) *mv = b; }
    return r;
}

int AppEsp32GpioDac(int pin, int value)
{
    int o = CmdReset();
    CAT("gpio dac "); CATI(pin); CATC(' '); CATI(value);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32GpioTouch(int pin, int* value)
{
    if (!value) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("gpio touch "); CATI(pin);
    int r = RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
    if (r) return r;
    return FieldInt("value", value);
}

int AppEsp32GpioPulse(int pin, int duration_ms, const char* edge, int* count)
{
    if (!count) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("gpio pulse "); CATI(pin); CATC(' '); CATI(duration_ms);
    CATC(' '); CATQ(edge ? edge : "falling");
    u32 timeout = (duration_ms > 0) ? (u32)duration_ms + 3000u
                                    : APP_ESP32_DEFAULT_TIMEOUT_MS;
    int r = RunTyped(timeout);
    if (r) return r;
    return FieldInt("count", count);
}

int AppEsp32GpioIrqWatch(int pin, const char* edge, const char* pull)
{
    if (!edge) edge = "change";
    int o = CmdReset();
    CAT("gpio irq watch "); CATI(pin); CATC(' '); CATQ(edge);
    if (pull && pull[0]) { CATC(' '); CATQ(pull); }
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32GpioIrqUnwatch(int pin)
{
    int o = CmdReset();
    CAT("gpio irq unwatch "); CATI(pin);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

// ---------------------------------------------------------------------------
// I2C, SPI, UART
// ---------------------------------------------------------------------------

int AppEsp32I2cInit(int sda, int scl, uint32_t freq_hz)
{
    int o = CmdReset();
    CAT("bus i2c init "); CATI(sda); CATC(' '); CATI(scl);
    CATC(' '); CATU(freq_hz);
    return RunTyped(3000u);
}

int AppEsp32I2cScan(uint8_t* addresses, int max)
{
    if (!addresses || max <= 0) return APP_ESP32_ERR_PARSE;
    if (max > (int)(sizeof(g_vals) / sizeof(g_vals[0])))
        max = (int)(sizeof(g_vals) / sizeof(g_vals[0]));
    int o = CmdReset();
    CAT("bus i2c scan");
    int r = RunTyped(8000u);
    if (r) return r;
    const char* v = AppEsp32ProtoFind(g_rsp, "addresses");
    if (!v) return APP_ESP32_ERR_PARSE;
    int n = AppEsp32ProtoParseIntArray(v, g_vals, max);
    if (n < 0) return APP_ESP32_ERR_PARSE;
    for (int i = 0; i < n; i++)
    {
        int a = g_vals[i];
        if (a < 0 || a > 255) return APP_ESP32_ERR_PARSE;
        addresses[i] = (uint8_t)a;
    }
    return n;
}

int AppEsp32I2cRead(int addr, int reg, void* out, int len)
{
    if (!out || len < 1 || len > 256) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus i2c read "); CATI(addr); CATC(' '); CATI(reg); CATC(' '); CATI(len);
    int r = RunTyped(3000u);
    if (r) return r;
    const char* v = AppEsp32ProtoFind(g_rsp, "hex");
    if (!v) return APP_ESP32_ERR_PARSE;
    int n = AppEsp32ProtoParseHex(v, (uint8_t*)out, len);
    return (n < 0) ? APP_ESP32_ERR_PARSE : n;
}

int AppEsp32I2cWrite(int addr, int reg, const void* data, int len)
{
    if (!data || len < 1 || len > 256) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus i2c write "); CATI(addr); CATC(' '); CATI(reg); CATC(' ');
    {
        int e = CatHex(&o, data, len);
        if (e) return e;
    }
    int r = RunTyped(3000u);
    if (r) return r;
    int bytes = 0;
    if (FieldInt("bytes", &bytes)) bytes = len;
    return bytes;
}

int AppEsp32I2cRawRead(int addr, void* out, int len)
{
    if (!out || len < 1 || len > 256) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus i2c rawread "); CATI(addr); CATC(' '); CATI(len);
    int r = RunTyped(3000u);
    if (r) return r;
    const char* v = AppEsp32ProtoFind(g_rsp, "hex");
    if (!v) return APP_ESP32_ERR_PARSE;
    int n = AppEsp32ProtoParseHex(v, (uint8_t*)out, len);
    return (n < 0) ? APP_ESP32_ERR_PARSE : n;
}

int AppEsp32I2cRawWrite(int addr, const void* data, int len)
{
    if (!data || len < 1 || len > 256) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus i2c rawwrite "); CATI(addr); CATC(' ');
    {
        int e = CatHex(&o, data, len);
        if (e) return e;
    }
    int r = RunTyped(3000u);
    if (r) return r;
    int bytes = 0;
    if (FieldInt("bytes", &bytes)) bytes = len;
    return bytes;
}

int AppEsp32SpiInit(int sck, int miso, int mosi, int cs,
                    uint32_t freq_hz, int mode, int lsb)
{
    int o = CmdReset();
    CAT("bus spi init "); CATI(sck); CATC(' '); CATI(miso); CATC(' ');
    CATI(mosi); CATC(' '); CATI(cs); CATC(' '); CATU(freq_hz);
    CATC(' '); CATI(mode); CATC(' '); CATI(lsb ? 1 : 0);
    return RunTyped(3000u);
}

int AppEsp32SpiCs(int value)
{
    int o = CmdReset();
    CAT("bus spi cs "); CATI(value ? 1 : 0);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

#define ESP_BUS_MAX 512

int AppEsp32SpiTransfer(const void* tx, void* rx, int len)
{
    if (!tx || len < 1 || len > ESP_BUS_MAX) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus spi transfer ");
    {
        int e = CatHex(&o, tx, len);
        if (e) return e;
    }
    int r = RunTyped(5000u);
    if (r) return r;
    if (!rx)
    {
        int bytes = len;
        (void)FieldInt("bytes", &bytes);
        return bytes;
    }
    const char* v = AppEsp32ProtoFind(g_rsp, "rx");
    if (!v) return APP_ESP32_ERR_PARSE;
    int n = AppEsp32ProtoParseHex(v, (uint8_t*)rx, len);
    return (n < 0) ? APP_ESP32_ERR_PARSE : n;
}

int AppEsp32SpiWrite(const void* tx, int len)
{
    if (!tx || len < 1 || len > ESP_BUS_MAX) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus spi write ");
    {
        int e = CatHex(&o, tx, len);
        if (e) return e;
    }
    int r = RunTyped(5000u);
    if (r) return r;
    int bytes = len;
    (void)FieldInt("bytes", &bytes);
    return bytes;
}

int AppEsp32UartInit(int port, int tx, int rx, int baud, int rxbuf)
{
    int o = CmdReset();
    CAT("bus uart init "); CATI(port); CATC(' '); CATI(tx); CATC(' ');
    CATI(rx); CATC(' '); CATI(baud);
    if (rxbuf > 0) { CATC(' '); CATI(rxbuf); }
    return RunTyped(3000u);
}

int AppEsp32UartWrite(int port, const void* data, int len)
{
    if (!data || len < 1 || len > ESP_BUS_MAX) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("bus uart writehex "); CATI(port); CATC(' ');
    {
        int e = CatHex(&o, data, len);
        if (e) return e;
    }
    int r = RunTyped(5000u);
    if (r) return r;
    int bytes = len;
    (void)FieldInt("bytes", &bytes);
    return bytes;
}

int AppEsp32UartRead(int port, void* out, int max)
{
    if (!out || max < 1) return APP_ESP32_ERR_PARSE;
    if (max > ESP_BUS_MAX) max = ESP_BUS_MAX;
    int o = CmdReset();
    CAT("bus uart read "); CATI(port); CATC(' '); CATI(max);
    int r = RunTyped(3000u);
    if (r) return r;
    const char* v = AppEsp32ProtoFind(g_rsp, "hex");
    if (!v) return APP_ESP32_ERR_PARSE;
    int n = AppEsp32ProtoParseHex(v, (uint8_t*)out, max);
    return (n < 0) ? APP_ESP32_ERR_PARSE : n;
}

int AppEsp32UartEnd(int port)
{
    int o = CmdReset();
    CAT("bus uart end "); CATI(port);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

// ---------------------------------------------------------------------------
// Peripherals
// ---------------------------------------------------------------------------

int AppEsp32Rgb(int pin, int r, int g, int b)
{
    int o = CmdReset();
    CAT("periph rgb "); CATI(pin); CATC(' '); CATI(r); CATC(' ');
    CATI(g); CATC(' '); CATI(b);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32Tone(int pin, int freq_hz, int duration_ms)
{
    int o = CmdReset();
    CAT("periph tone "); CATI(pin); CATC(' '); CATI(freq_hz);
    CATC(' '); CATI(duration_ms);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32ToneStop(int pin)
{
    int o = CmdReset();
    CAT("periph notone "); CATI(pin);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32Servo(int pin, int angle)
{
    int o = CmdReset();
    CAT("periph servo "); CATI(pin); CATC(' '); CATI(angle);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}

int AppEsp32ServoStop(int pin)
{
    int o = CmdReset();
    CAT("periph servostop "); CATI(pin);
    return RunTyped(APP_ESP32_DEFAULT_TIMEOUT_MS);
}


// ---------------------------------------------------------------------------
// ESP32 mDNS (esp32-ctrl >= 1.1.0) and credits
// ---------------------------------------------------------------------------

int AppEsp32MdnsStart(const char* hostname)
{
    int o = CmdReset();
    CAT("mdns start");
    if (hostname && hostname[0]) { CATC(' '); CATQ(hostname); }
    return RunTyped(5000u);
}

int AppEsp32MdnsStop(void)
{
    int o = CmdReset();
    CAT("mdns stop");
    return RunTyped(3000u);
}

int AppEsp32MdnsReset(const char* hostname)
{
    int o = CmdReset();
    CAT("mdns reset");
    if (hostname && hostname[0]) { CATC(' '); CATQ(hostname); }
    return RunTyped(5000u);
}

int AppEsp32MdnsSetInstance(const char* name)
{
    if (!name) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("mdns instance "); CATQ(name);
    return RunTyped(3000u);
}

int AppEsp32MdnsGetStatus(AppEsp32MdnsStatus* out)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    ZeroMem(out, (u32)sizeof(*out));
    int o = CmdReset();
    CAT("mdns status");
    int r = RunTyped(3000u);
    if (r) return r;
    int v = 0;
    if (AppEsp32JsonBool(g_rsp, "running", &v)) out->running = v;
    FieldStrOpt("hostname", out->hostname, (int)sizeof(out->hostname));
    FieldStrOpt("host", out->host, (int)sizeof(out->host));
    FieldStrOpt("ip", out->ip, (int)sizeof(out->ip));
    FieldStrOpt("instance", out->instance, (int)sizeof(out->instance));
    return APP_ESP32_OK;
}

int AppEsp32MdnsServiceAdd(const char* service, const char* proto, int port)
{
    if (!service || !proto) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("mdns service add "); CATQ(service); CATC(' '); CATQ(proto);
    CATC(' '); CATI(port);
    return RunTyped(3000u);
}

int AppEsp32MdnsServiceTxt(const char* service, const char* proto,
                           const char* key, const char* value)
{
    if (!service || !proto || !key) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("mdns service txt "); CATQ(service); CATC(' '); CATQ(proto);
    CATC(' '); CATQ(key); CATC(' '); CATQ(value ? value : "");
    return RunTyped(3000u);
}

int AppEsp32MdnsQuery(const char* service, const char* proto,
                      AppEsp32MdnsResult* out, int max)
{
    if (!service || !proto || !out || max <= 0) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("mdns query "); CATQ(service); CATC(' '); CATQ(proto);
    int r = RunTyped(12000u);
    if (r) return r;

    const char* p = AppEsp32ProtoFind(g_rsp, "results");
    if (!p || *p != '[') return APP_ESP32_ERR_PARSE;
    p++;
    int count = 0;
    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ']') return count;
        if (*p == ',') { p++; continue; }
        if (*p != '{') return APP_ESP32_ERR_PARSE;
        if (count < max)
        {
            AppEsp32MdnsResult* n = &out[count];
            ZeroMem(n, (u32)sizeof(*n));
            if (AppEsp32JsonStr(p, "hostname", n->hostname,
                                (int)sizeof(n->hostname)) < 0)
                n->hostname[0] = 0;
            if (AppEsp32JsonStr(p, "instance", n->instance,
                                (int)sizeof(n->instance)) < 0)
                n->instance[0] = 0;
            if (AppEsp32JsonStr(p, "address", n->address,
                                (int)sizeof(n->address)) < 0)
                n->address[0] = 0;
            (void)AppEsp32JsonInt(p, "port", &n->port);
            count++;
        }
        p = AppEsp32ProtoSkipValue(p);
        if (!p || !*p) return APP_ESP32_ERR_PARSE;
    }
    return APP_ESP32_ERR_PARSE;
}

int AppEsp32MdnsResolve(const char* hostname, uint32_t timeout_ms,
                        char* ip, int ip_max)
{
    if (!hostname || !ip || ip_max <= 0) return APP_ESP32_ERR_PARSE;
    if (timeout_ms == 0) timeout_ms = 2000u;
    if (timeout_ms > 10000u) timeout_ms = 10000u;

    int o = CmdReset();
    CAT("mdns resolve "); CATQ(hostname); CATC(' '); CATU(timeout_ms);
    int n = AppEsp32Command(g_cmd, g_rsp, RSP_MAX, timeout_ms + 4000u);
    if (n < 0) return n;
    if (!AppEsp32Ok(g_rsp)) return APP_ESP32_ERR_REMOTE;
    if (AppEsp32JsonStr(g_rsp, "ip", ip, ip_max) != 1)
    {
        ip[0] = 0;
        return APP_ESP32_ERR_PARSE;
    }
    return APP_ESP32_OK;
}

int AppEsp32CreditsGet(AppEsp32Credits* out)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    ZeroMem(out, (u32)sizeof(*out));
    int o = CmdReset();
    CAT("credits");
    int r = RunTyped(3000u);
    if (r) return r;
    FieldStrOpt("name", out->name, (int)sizeof(out->name));
    FieldStrOpt("version", out->version, (int)sizeof(out->version));
    FieldStrOpt("author", out->author, (int)sizeof(out->author));
    FieldStrOpt("repo", out->repo, (int)sizeof(out->repo));
    return APP_ESP32_OK;
}

// ---------------------------------------------------------------------------
// ESP32 WiFi
// ---------------------------------------------------------------------------

int AppEsp32WifiGetStatus(AppEsp32WifiStatus* out)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    ZeroMem(out, (u32)sizeof(*out));
    int o = CmdReset();
    CAT("wifi status");
    int r = RunTyped(5000u);
    if (r) return r;

    int v = 0;
    if (AppEsp32JsonBool(g_rsp, "connected", &v)) out->connected = v;
    if (AppEsp32JsonInt(g_rsp, "status", &v)) out->status = v;
    if (AppEsp32JsonInt(g_rsp, "rssi", &v)) out->rssi = v;
    if (AppEsp32JsonInt(g_rsp, "channel", &v)) out->channel = v;
    if (AppEsp32JsonInt(g_rsp, "txpower", &v)) out->txpower = v;
    if (AppEsp32JsonBool(g_rsp, "monitor_active", &v)) out->monitor_active = v;
    if (AppEsp32JsonInt(g_rsp, "ap_clients", &v)) out->ap_clients = v;
    FieldStrOpt("mode", out->mode, (int)sizeof(out->mode));
    FieldStrOpt("ssid", out->ssid, (int)sizeof(out->ssid));
    FieldStrOpt("bssid", out->bssid, (int)sizeof(out->bssid));
    FieldStrOpt("ip", out->ip, (int)sizeof(out->ip));
    FieldStrOpt("gateway", out->gateway, (int)sizeof(out->gateway));
    FieldStrOpt("subnet", out->subnet, (int)sizeof(out->subnet));
    FieldStrOpt("dns", out->dns, (int)sizeof(out->dns));
    FieldStrOpt("hostname", out->hostname, (int)sizeof(out->hostname));
    FieldStrOpt("ap_ssid", out->ap_ssid, (int)sizeof(out->ap_ssid));
    FieldStrOpt("ap_ip", out->ap_ip, (int)sizeof(out->ap_ip));
    return APP_ESP32_OK;
}

int AppEsp32WifiScan(AppEsp32WifiNet* out, int max, u32 timeout_ms)
{
    if (!out || max <= 0) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("wifi scan");
    int r = RunTyped(timeout_ms ? timeout_ms : 15000u);
    if (r) return r;

    const char* p = AppEsp32ProtoFind(g_rsp, "networks");
    if (!p || *p != '[') return APP_ESP32_ERR_PARSE;
    p++;
    int count = 0;
    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ']') return count;
        if (*p == ',') { p++; continue; }
        if (*p != '{') return APP_ESP32_ERR_PARSE;

        if (count < max)
        {
            AppEsp32WifiNet* n = &out[count];
            ZeroMem(n, (u32)sizeof(*n));
            if (AppEsp32JsonStr(p, "ssid", n->ssid, (int)sizeof(n->ssid)) < 0)
                n->ssid[0] = 0;
            (void)AppEsp32JsonInt(p, "rssi", &n->rssi);
            (void)AppEsp32JsonInt(p, "channel", &n->channel);
            if (AppEsp32JsonStr(p, "bssid", n->bssid, (int)sizeof(n->bssid)) < 0)
                n->bssid[0] = 0;
            if (AppEsp32JsonStr(p, "auth", n->auth, (int)sizeof(n->auth)) < 0)
                n->auth[0] = 0;
            count++;
        }
        p = AppEsp32ProtoSkipValue(p);
        if (!p || !*p) return APP_ESP32_ERR_PARSE;
    }
    return APP_ESP32_ERR_PARSE;
}

int AppEsp32WifiConnect(const char* ssid, const char* pass, u32 timeout_ms)
{
    if (!ssid) return APP_ESP32_ERR_PARSE;
    if (timeout_ms > 120000u) timeout_ms = 120000u;
    int o = CmdReset();
    CAT("wifi connect "); CATQ(ssid); CATC(' '); CATQ(pass ? pass : "");
    CATC(' '); CATU(timeout_ms);

    u32 serial_timeout = timeout_ms + 5000u;
    int n = AppEsp32Command(g_cmd, g_rsp, RSP_MAX, serial_timeout);
    if (n < 0) return n;
    if (!AppEsp32Ok(g_rsp)) return APP_ESP32_ERR_REMOTE;

    int connected = 0;
    if (!AppEsp32JsonBool(g_rsp, "connected", &connected))
        return APP_ESP32_ERR_PARSE;
    return connected ? APP_ESP32_OK : 1;
}

int AppEsp32WifiDisconnect(void)
{
    int o = CmdReset();
    CAT("wifi disconnect");
    return RunTyped(5000u);
}

int AppEsp32WifiMode(const char* mode)
{
    if (!mode) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("wifi mode "); CATQ(mode);
    return RunTyped(5000u);
}

// ---------------------------------------------------------------------------
// ESP32 WiFi monitor + sniffer (esp32-ctrl >= 1.1.1)
// ---------------------------------------------------------------------------

int AppEsp32MonStart(int channel)
{
    if (channel > 14) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("wifi mon start");
    if (channel > 0) { CATC(' '); CATI(channel); }
    return RunTyped(5000u);
}

int AppEsp32MonStop(void)
{
    int o = CmdReset();
    CAT("wifi mon stop");
    return RunTyped(5000u);
}

int AppEsp32MonStatsGet(AppEsp32MonStats* out)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    ZeroMem(out, (u32)sizeof(*out));
    int o = CmdReset();
    CAT("wifi mon stats");
    int r = RunTyped(3000u);
    if (r) return r;

    int v = 0;
    if (AppEsp32JsonBool(g_rsp, "active", &v)) out->active = v;
    if (AppEsp32JsonBool(g_rsp, "hopping", &v)) out->hopping = v;
    if (AppEsp32JsonBool(g_rsp, "stream", &v)) out->stream = v;
    if (AppEsp32JsonBool(g_rsp, "csi", &v)) out->csi = v;
    if (AppEsp32JsonBool(g_rsp, "decode", &v)) out->decode = v;
    if (AppEsp32JsonBool(g_rsp, "armed", &v)) out->armed = v;
    if (AppEsp32JsonBool(g_rsp, "beacon_active", &v)) out->beacon_active = v;
    (void)AppEsp32JsonInt(g_rsp, "channel", &out->channel);
    (void)AppEsp32JsonInt(g_rsp, "dwell_ms", &out->dwell_ms);
    (void)AppEsp32JsonInt(g_rsp, "maxlen", &out->maxlen);
    (void)AppEsp32JsonInt(g_rsp, "filter_mask", &out->filter_mask);
    (void)AppEsp32JsonInt(g_rsp, "total", &out->total);
    (void)AppEsp32JsonInt(g_rsp, "mgmt", &out->mgmt);
    (void)AppEsp32JsonInt(g_rsp, "ctrl", &out->ctrl);
    (void)AppEsp32JsonInt(g_rsp, "data", &out->data);
    (void)AppEsp32JsonInt(g_rsp, "misc", &out->misc);
    (void)AppEsp32JsonInt(g_rsp, "dropped", &out->dropped);
    (void)AppEsp32JsonInt(g_rsp, "beacon_seen", &out->beacon_seen);
    (void)AppEsp32JsonInt(g_rsp, "probe_req_seen", &out->probe_req_seen);
    (void)AppEsp32JsonInt(g_rsp, "probe_resp_seen", &out->probe_resp_seen);
    (void)AppEsp32JsonInt(g_rsp, "auth_seen", &out->auth_seen);
    (void)AppEsp32JsonInt(g_rsp, "deauth_seen", &out->deauth_seen);
    (void)AppEsp32JsonInt(g_rsp, "disassoc_seen", &out->disassoc_seen);
    (void)AppEsp32JsonInt(g_rsp, "aps", &out->aps);
    (void)AppEsp32JsonInt(g_rsp, "clients", &out->clients);
    return APP_ESP32_OK;
}

int AppEsp32MonArm(void)
{
    int o = CmdReset();
    CAT("wifi mon arm");
    return RunTyped(3000u);
}

int AppEsp32MonDisarm(void)
{
    int o = CmdReset();
    CAT("wifi mon disarm");
    return RunTyped(3000u);
}

int AppEsp32MonDecode(int on)
{
    int o = CmdReset();
    CAT("wifi mon decode ");
    CAT(on ? "on" : "off");
    return RunTyped(3000u);
}

int AppEsp32MonAps(AppEsp32MonAp* out, int max)
{
    if (!out || max <= 0) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("wifi mon aps");
    int r = RunTyped(3000u);
    if (r) return r;

    const char* p = AppEsp32ProtoFind(g_rsp, "aps");
    if (!p || *p != '[') return APP_ESP32_ERR_PARSE;
    p++;
    int count = 0;
    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ']') return count;
        if (*p == ',') { p++; continue; }
        if (*p != '{') return APP_ESP32_ERR_PARSE;

        if (count < max)
        {
            AppEsp32MonAp* a = &out[count];
            ZeroMem(a, (u32)sizeof(*a));
            if (AppEsp32JsonStr(p, "bssid", a->bssid, (int)sizeof(a->bssid)) < 0)
                a->bssid[0] = 0;
            if (AppEsp32JsonStr(p, "ssid", a->ssid, (int)sizeof(a->ssid)) < 0)
                a->ssid[0] = 0;
            (void)AppEsp32JsonInt(p, "channel", &a->channel);
            (void)AppEsp32JsonInt(p, "rssi", &a->rssi);
            (void)AppEsp32JsonInt(p, "last_seen_ms", &a->last_seen_ms);
            (void)AppEsp32JsonInt(p, "age_ms", &a->age_ms);
            (void)AppEsp32JsonInt(p, "beacons", &a->beacons);
            (void)AppEsp32JsonInt(p, "deauths", &a->deauths);
            count++;
        }
        p = AppEsp32ProtoSkipValue(p);
        if (!p || !*p) return APP_ESP32_ERR_PARSE;
    }
    return APP_ESP32_ERR_PARSE;
}

int AppEsp32MonClients(const char* bssid, AppEsp32MonClient* out, int max)
{
    if (!out || max <= 0) return APP_ESP32_ERR_PARSE;
    int o = CmdReset();
    CAT("wifi mon clients");
    if (bssid && bssid[0]) { CATC(' '); CATQ(bssid); }
    int r = RunTyped(3000u);
    if (r) return r;

    const char* p = AppEsp32ProtoFind(g_rsp, "clients");
    if (!p || *p != '[') return APP_ESP32_ERR_PARSE;
    p++;
    int count = 0;
    while (*p)
    {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ']') return count;
        if (*p == ',') { p++; continue; }
        if (*p != '{') return APP_ESP32_ERR_PARSE;

        if (count < max)
        {
            AppEsp32MonClient* c = &out[count];
            ZeroMem(c, (u32)sizeof(*c));
            if (AppEsp32JsonStr(p, "mac", c->mac, (int)sizeof(c->mac)) < 0)
                c->mac[0] = 0;
            if (AppEsp32JsonStr(p, "bssid", c->bssid, (int)sizeof(c->bssid)) < 0)
                c->bssid[0] = 0;
            (void)AppEsp32JsonInt(p, "rssi", &c->rssi);
            (void)AppEsp32JsonInt(p, "last_seen_ms", &c->last_seen_ms);
            (void)AppEsp32JsonInt(p, "age_ms", &c->age_ms);
            (void)AppEsp32JsonInt(p, "packets", &c->packets);
            (void)AppEsp32JsonInt(p, "deauths", &c->deauths);
            count++;
        }
        p = AppEsp32ProtoSkipValue(p);
        if (!p || !*p) return APP_ESP32_ERR_PARSE;
    }
    return APP_ESP32_ERR_PARSE;
}

int AppEsp32MonClear(void)
{
    int o = CmdReset();
    CAT("wifi mon clear");
    return RunTyped(3000u);
}

int AppEsp32MonDeauth(const char* bssid, const char* client, int count,
                      int reason, int interval_ms, int channel,
                      AppEsp32MonDeauthResult* out)
{
    if (!bssid || !client || !bssid[0] || !client[0])
        return APP_ESP32_ERR_PARSE;
    if (count <= 0) count = 1;
    if (reason < 0) reason = 7;
    if (interval_ms <= 0) interval_ms = 20;
    if (count > 200 || reason > 65535 || interval_ms < 10 || interval_ms > 1000 ||
        channel < 0 || channel > 14)
        return APP_ESP32_ERR_PARSE;
    if ((u32)(count - 1) * (u32)interval_ms > 10000u)
        return APP_ESP32_ERR_PARSE;

    int o = CmdReset();
    CAT("wifi mon deauth "); CATQ(bssid); CATC(' '); CATQ(client);
    CATC(' '); CATI(count); CATC(' '); CATI(reason);
    CATC(' '); CATI(interval_ms);
    if (channel > 0) { CATC(' '); CATI(channel); }

    u32 timeout = (u32)(count - 1) * (u32)interval_ms + 5000u;
    int n = AppEsp32Command(g_cmd, g_rsp, RSP_MAX, timeout);
    if (n < 0) return n;
    if (!AppEsp32Ok(g_rsp)) return APP_ESP32_ERR_REMOTE;

    if (out)
    {
        ZeroMem(out, (u32)sizeof(*out));
        FieldStrOpt("bssid", out->bssid, (int)sizeof(out->bssid));
        FieldStrOpt("client", out->client, (int)sizeof(out->client));
        (void)AppEsp32JsonInt(g_rsp, "count", &out->count);
        (void)AppEsp32JsonInt(g_rsp, "sent", &out->sent);
        (void)AppEsp32JsonInt(g_rsp, "failed", &out->failed);
        (void)AppEsp32JsonInt(g_rsp, "reason", &out->reason);
        (void)AppEsp32JsonInt(g_rsp, "channel", &out->channel);
    }
    return APP_ESP32_OK;
}

int AppEsp32MonBeaconStart(const char* ssid, const char* bssid,
                           int interval_ms, int count,
                           AppEsp32MonBeaconStatus* out)
{
    if (!ssid || !ssid[0] || count < 0) return APP_ESP32_ERR_PARSE;
    if (interval_ms <= 0) interval_ms = 100;
    if (interval_ms < 50 || interval_ms > 5000 || count > 100000)
        return APP_ESP32_ERR_PARSE;

    int o = CmdReset();
    CAT("wifi mon beacon start "); CATQ(ssid); CATC(' ');
    if (bssid && bssid[0] && !(bssid[0] == '-' && !bssid[1])) CATQ(bssid);
    else CATC('-');
    CATC(' '); CATI(interval_ms); CATC(' '); CATI(count);

    int n = AppEsp32Command(g_cmd, g_rsp, RSP_MAX, 5000u);
    if (n < 0) return n;
    if (!AppEsp32Ok(g_rsp)) return APP_ESP32_ERR_REMOTE;

    if (out)
    {
        ZeroMem(out, (u32)sizeof(*out));
        out->running = 1;
        out->remaining = (count == 0) ? -1 : count;
        out->sent = 0;
        FieldStrOpt("ssid", out->ssid, (int)sizeof(out->ssid));
        FieldStrOpt("bssid", out->bssid, (int)sizeof(out->bssid));
        (void)AppEsp32JsonInt(g_rsp, "interval_ms", &out->interval_ms);
        (void)AppEsp32JsonInt(g_rsp, "channel", &out->channel);
    }
    return APP_ESP32_OK;
}

int AppEsp32MonBeaconStop(int* sent)
{
    int o = CmdReset();
    CAT("wifi mon beacon stop");
    int r = RunTyped(3000u);
    if (r) return r;
    if (sent)
    {
        *sent = 0;
        (void)AppEsp32JsonInt(g_rsp, "sent", sent);
    }
    return APP_ESP32_OK;
}

int AppEsp32MonBeaconStatusGet(AppEsp32MonBeaconStatus* out)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    ZeroMem(out, (u32)sizeof(*out));
    int o = CmdReset();
    CAT("wifi mon beacon status");
    int r = RunTyped(3000u);
    if (r) return r;

    int v = 0;
    if (AppEsp32JsonBool(g_rsp, "running", &v)) out->running = v;
    FieldStrOpt("ssid", out->ssid, (int)sizeof(out->ssid));
    FieldStrOpt("bssid", out->bssid, (int)sizeof(out->bssid));
    (void)AppEsp32JsonInt(g_rsp, "interval_ms", &out->interval_ms);
    (void)AppEsp32JsonInt(g_rsp, "remaining", &out->remaining);
    (void)AppEsp32JsonInt(g_rsp, "sent", &out->sent);
    (void)AppEsp32JsonInt(g_rsp, "channel", &out->channel);
    return APP_ESP32_OK;
}

// ---------------------------------------------------------------------------
// ESP32 TLS settings (esp32-ctrl >= 1.1.2)
// ---------------------------------------------------------------------------

int AppEsp32TlsGetStatus(AppEsp32TlsStatus* out)
{
    if (!out) return APP_ESP32_ERR_PARSE;
    ZeroMem(out, (u32)sizeof(*out));
    int o = CmdReset();
    CAT("net tls status");
    int r = RunTyped(3000u);
    if (r) return r;

    int v = 0;
    if (AppEsp32JsonBool(g_rsp, "insecure", &v)) out->insecure = v;
    if (AppEsp32JsonBool(g_rsp, "ca_loaded", &v)) out->ca_loaded = v;
    FieldStrOpt("mode", out->mode, (int)sizeof(out->mode));
    FieldStrOpt("ca_path", out->ca_path, (int)sizeof(out->ca_path));
    FieldStrOpt("ca_error", out->ca_error, (int)sizeof(out->ca_error));
    return APP_ESP32_OK;
}

int AppEsp32TlsSetCa(const char* path, int* bytes_out)
{
    int o = CmdReset();
    if (!path || !path[0])
    {
        CAT("net tls clear");
        int r = RunTyped(3000u);
        if (r) return r;
        if (bytes_out) *bytes_out = 0;
        return APP_ESP32_OK;
    }
    if (path[0] == '-' && !path[1])
    {
        CAT("net tls ca -");
        int r = RunTyped(3000u);
        if (r) return r;
        if (bytes_out) *bytes_out = 0;
        return APP_ESP32_OK;
    }

    CAT("net tls ca "); CATQ(path);
    int r = RunTyped(3000u);
    if (r) return r;
    if (bytes_out)
    {
        *bytes_out = 0;
        (void)AppEsp32JsonInt(g_rsp, "bytes", bytes_out);
    }
    return APP_ESP32_OK;
}

int AppEsp32TlsClear(void)
{
    int o = CmdReset();
    CAT("net tls clear");
    return RunTyped(3000u);
}

int AppEsp32TlsSetInsecure(int on)
{
    int o = CmdReset();
    CAT("net tls insecure ");
    CAT(on ? "on" : "off");
    return RunTyped(3000u);
}
