"""Host-side checks for the esp32-ctrl app API protocol helpers."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

HARNESS = r'''
#define APP_API_NO_USB_DESC
#include <stdio.h>
#include <string.h>
#include "app_esp32_proto.h"
#include "app_api.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

int main(void)
{
    char buf[512];
    int n = AppEsp32ProtoBuildRequest("ping", 1, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(strcmp(buf, "{\"id\":\"1\",\"cmd\":\"ping\"}\n") == 0);
    CHECK(n == (int)strlen(buf));

    n = AppEsp32ProtoBuildRequest("gpio write 2 1", 4294967295u, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(strcmp(buf, "{\"id\":\"4294967295\",\"cmd\":\"gpio write 2 1\"}\n") == 0);

    n = AppEsp32ProtoBuildRequest("say \"hi\" \\ \n\t\x01", 7, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(strcmp(buf, "{\"id\":\"7\",\"cmd\":\"say \\\"hi\\\" \\\\ \\n\\t\\u0001\"}\n") == 0);

    CHECK(AppEsp32ProtoBuildRequest("ping", 1, buf, 10) == -1);

    CHECK(AppEsp32ProtoIsEvent("{\"event\":\"ready\",\"baud\":115200}"));
    CHECK(!AppEsp32ProtoIsEvent("{\"id\":\"1\",\"ok\":true}"));
    CHECK(AppEsp32ProtoMatchesId("{\"id\":\"12\",\"ok\":true}", 12));
    CHECK(!AppEsp32ProtoMatchesId("{\"id\":\"120\",\"ok\":true}", 12));
    CHECK(!AppEsp32ProtoMatchesId("{\"id\":\"12\",\"ok\":true}", 1));
    CHECK(!AppEsp32ProtoMatchesId("{\"event\":\"x\"}", 1));

    const char* json =
        "{\"id\":\"3\",\"ok\":true,\"value\":5,\"rssi\":-62,"
        "\"nested\":{\"value\":9,\"s\":\"nope\"},"
        "\"s\":\"a\\\"b\\\\c\\n\\u0041\\u00e9\","
        "\"arr\":[1,{\"value\":7},126],\"flag\":false,\"t\":true}";
    int v = 0;
    CHECK(AppEsp32JsonInt(json, "value", &v) == 1 && v == 5);
    CHECK(AppEsp32JsonInt(json, "rssi", &v) == 1 && v == -62);
    CHECK(AppEsp32JsonInt(json, "missing", &v) == 0);
    CHECK(AppEsp32JsonInt(json, "s", &v) == 0);
    CHECK(AppEsp32JsonBool(json, "flag", &v) == 1 && v == 0);
    CHECK(AppEsp32JsonBool(json, "t", &v) == 1 && v == 1);
    CHECK(AppEsp32Ok(json));
    char s[64];
    CHECK(AppEsp32JsonStr(json, "s", s, sizeof(s)) == 1);
    CHECK(strcmp(s, "a\"b\\c\nA\xc3\xa9") == 0);
    CHECK(AppEsp32JsonStr(json, "missing", s, sizeof(s)) == 0 && s[0] == 0);
    CHECK(AppEsp32JsonStr(json, "value", s, sizeof(s)) == 0 && s[0] == 0);
    CHECK(AppEsp32JsonStr(json, "s", s, 4) < 0);

    const char* err = "{\"id\":\"4\",\"ok\":false,\"error\":\"bad pin\",\"value\":9}";
    CHECK(!AppEsp32Ok(err));
    CHECK(AppEsp32JsonStr(err, "error", s, sizeof(s)) == 1);
    CHECK(strcmp(s, "bad pin") == 0);

    const char* hex = "{\"hex\":\"00aF10ff\"}";
    uint8_t bytes[8];
    n = AppEsp32ProtoParseHex(AppEsp32ProtoFind(hex, "hex"), bytes, sizeof(bytes));
    CHECK(n == 4);
    CHECK(bytes[0] == 0x00 && bytes[1] == 0xAF && bytes[2] == 0x10 && bytes[3] == 0xFF);
    CHECK(AppEsp32ProtoParseHex("\"0\"", bytes, sizeof(bytes)) < 0);
    CHECK(AppEsp32ProtoParseHex("\"001122\"", bytes, 2) < 0);

    const char* arr = "[1, 2, 126]";
    int vals[8];
    n = AppEsp32ProtoParseIntArray(arr, vals, 8);
    CHECK(n == 3);
    CHECK(vals[0] == 1 && vals[1] == 2 && vals[2] == 126);
    CHECK(AppEsp32ProtoParseIntArray("[1, x]", vals, 8) < 0);

    int i = 0;
    CHECK(AppEsp32ProtoParseInt("-2147483648", &i) && i == (-2147483647 - 1));
    CHECK(AppEsp32ProtoParseInt("2147483648", &i) == 0);
    CHECK(AppEsp32JsonInt("{\"value\":-1}", "value", &i) && i == -1);

    if (failures) return 1;
    printf("esp32-ctrl proto tests passed\n");
    return 0;
}
'''


class Esp32CtlApiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = shutil.which("cc") or shutil.which("gcc")
        if not cls.cc:
            raise unittest.SkipTest("no host C compiler")

    def test_protocol_helpers(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "harness.c"
            exe = Path(tmp) / "harness"
            src.write_text(HARNESS)
            proc = subprocess.run(
                [
                    self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    f"-I{ROOT / 'apps_sdk'}", f"-I{ROOT}",
                    str(src), str(ROOT / "apps_sdk" / "app_esp32_proto.c"),
                    "-o", str(exe),
                ],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)

    def test_transport_and_typed_wrappers(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            (tmp / "include.h").write_text(STUB_INCLUDE)
            shutil.copy(ROOT / "apps_sdk" / "app_esp32.c", tmp / "app_esp32.c")
            src = tmp / "harness.c"
            src.write_text(TRANSPORT_HARNESS)
            exe = tmp / "harness"
            proc = subprocess.run(
                [
                    self.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    f"-I{tmp}", f"-I{ROOT / 'apps_sdk'}", f"-I{ROOT}",
                    str(src), str(tmp / "app_esp32.c"),
                    str(ROOT / "apps_sdk" / "app_esp32_proto.c"),
                    "-o", str(exe),
                ],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)


if __name__ == "__main__":
    unittest.main()


STUB_INCLUDE = r'''
#ifndef _APP_ESP32_TEST_INCLUDE_H
#define _APP_ESP32_TEST_INCLUDE_H

#include <stdint.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef int Bool;
#define True 1
#define False 0
#define UART_PARITY_NONE 0
#define GPIO_FNC_UART 2

#define APP_API_NO_USB_DESC
#include "app_api.h"

void UART_Init(int uart, u32 baudrate, u8 word, u8 parity, u8 stop, Bool flow);
void GPIO_Fnc(int pin, int fnc);
void GPIO_PullUp(int pin);
void WaitUs(u32 us);
Bool UART_RecvReady(int uart);
char UART_RecvChar(int uart);
void UART_SendCharWait(int uart, char data);
u32 Time(void);
int AppPermission(uint32_t perms, const char* reason);

#endif
'''

TRANSPORT_HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include "include.h"

static char rx[8192];
static int rx_len, rx_pos;
static char tx[8192];
static int tx_len;
static u32 mock_us;
static const char* mock_suffix = "\"ok\":true}";
static const char* mock_event;
static char last_req[2048];
static int events_seen;
static char last_event[256];
static int cmd_count;

static void rx_push(const char* s)
{
    while (*s && rx_len < (int)sizeof(rx) - 1) rx[rx_len++] = *s++;
}

void UART_Init(int uart, u32 baudrate, u8 word, u8 parity, u8 stop, Bool flow)
{
    (void)uart; (void)baudrate; (void)word; (void)parity; (void)stop; (void)flow;
}
void GPIO_Fnc(int pin, int fnc) { (void)pin; (void)fnc; }
void GPIO_PullUp(int pin) { (void)pin; }
void WaitUs(u32 us) { mock_us += us; }
Bool UART_RecvReady(int uart)
{
    (void)uart;
    return rx_pos < rx_len;
}
char UART_RecvChar(int uart)
{
    (void)uart;
    char c = rx[rx_pos++];
    if (rx_pos >= rx_len) { rx_pos = 0; rx_len = 0; }
    return c;
}
void UART_SendCharWait(int uart, char data)
{
    (void)uart;
    if (tx_len < (int)sizeof(tx) - 1) tx[tx_len++] = data;
    if (data != '\n') return;
    tx[tx_len] = 0;
    strcpy(last_req, tx);
    cmd_count++;
    tx_len = 0;

    char id[16];
    int n = 0;
    const char* p = strstr(last_req, "\"id\":\"");
    if (p) {
        p += 6;
        while (*p && *p != '"' && n < 15) id[n++] = *p++;
    }
    id[n] = 0;
    if (mock_event) {
        rx_push(mock_event);
        rx_push("\r\n");
    }
    rx_push("{\"id\":\"");
    rx_push(id);
    rx_push("\",");
    rx_push(mock_suffix);
    rx_push("\r\n");
}
u32 Time(void)
{
    mock_us += 1000;
    return mock_us;
}
int AppPermission(uint32_t perms, const char* reason)
{
    (void)perms; (void)reason;
    return 1;
}
static void on_event(const char* json)
{
    events_seen++;
    strncpy(last_event, json, sizeof(last_event) - 1);
    last_event[sizeof(last_event) - 1] = 0;
}

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    CHECK(AppEsp32Init() == APP_ESP32_OK);
    CHECK(AppEsp32Ping(1000) == 1);
    CHECK(strcmp(last_req, "{\"id\":\"1\",\"cmd\":\"ping\"}\n") == 0);

    char resp[512];
    mock_suffix = "\"ok\":true,\"value\":42}";
    int n = AppEsp32Command("gpio read 2", resp, sizeof(resp), 1000);
    CHECK(n > 0);
    CHECK(AppEsp32Ok(resp));
    CHECK(strcmp(last_req, "{\"id\":\"2\",\"cmd\":\"gpio read 2\"}\n") == 0);

    AppEsp32SetEventHandler(on_event);
    mock_event = "{\"event\":\"ready\",\"baud\":115200}";
    int v = 0;
    CHECK(AppEsp32GpioRead(4, &v) == APP_ESP32_OK && v == 42);
    CHECK(events_seen == 1);
    CHECK(strcmp(last_event, "{\"event\":\"ready\",\"baud\":115200}") == 0);
    mock_event = 0;

    mock_suffix = "\"ok\":true,\"value\":1}";
    CHECK(AppEsp32GpioMode(2, "out") == APP_ESP32_OK);
    CHECK(strcmp(last_req, "{\"id\":\"4\",\"cmd\":\"gpio mode 2 \\\"out\\\"\"}\n") == 0);

    mock_suffix = "\"ok\":false,\"error\":\"bad pin\"}";
    CHECK(AppEsp32GpioWrite(2, 1) == APP_ESP32_ERR_REMOTE);
    CHECK(strcmp(AppEsp32LastError(), "bad pin") == 0);

    mock_suffix = "\"ok\":true,\"hex\":\"01020304\"}";
    uint8_t bytes[8];
    CHECK(AppEsp32I2cRead(0x3C, 0, bytes, 4) == 4);
    CHECK(bytes[0] == 1 && bytes[3] == 4);
    CHECK(strcmp(last_req, "{\"id\":\"6\",\"cmd\":\"bus i2c read 60 0 4\"}\n") == 0);

    mock_suffix = "\"ok\":true,\"count\":2,\"addresses\":[60,104]}";
    uint8_t addrs[8];
    CHECK(AppEsp32I2cScan(addrs, 8) == 2);
    CHECK(addrs[0] == 60 && addrs[1] == 104);
    CHECK(strcmp(last_req, "{\"id\":\"7\",\"cmd\":\"bus i2c scan\"}\n") == 0);

    mock_suffix =
        "\"ok\":true,\"count\":2,\"networks\":["
        "{\"ssid\":\"One\",\"rssi\":-40,\"channel\":1,\"bssid\":\"aa:bb:cc:dd:ee:ff\",\"auth\":\"wpa2_psk\"},"
        "{\"ssid\":\"Two \\\"X\\\"\",\"rssi\":-70,\"channel\":6,\"bssid\":\"11:22:33:44:55:66\",\"auth\":\"open\"}]}";
    AppEsp32WifiNet nets[4];
    CHECK(AppEsp32WifiScan(nets, 4, 1000) == 2);
    CHECK(strcmp(nets[0].ssid, "One") == 0 && nets[0].rssi == -40);
    CHECK(strcmp(nets[1].ssid, "Two \"X\"") == 0 && nets[1].channel == 6);
    CHECK(strcmp(nets[1].auth, "open") == 0);

    mock_suffix = "\"ok\":true,\"connected\":true,\"ssid\":\"My Net\",\"timeout_ms\":1000}";
    CHECK(AppEsp32WifiConnect("My Net", "p\"w", 1000) == 0);
    CHECK(strstr(last_req, "wifi connect") != 0);
    mock_suffix = "\"ok\":true,\"connected\":false,\"timeout_ms\":1}";
    CHECK(AppEsp32WifiConnect("open", "", 1) == 1);

    mock_suffix = "\"ok\":true,\"connected\":true,\"mode\":\"sta\",\"status\":3,\"ip\":\"10.0.0.5\"}";
    AppEsp32WifiStatus st;
    CHECK(AppEsp32WifiGetStatus(&st) == APP_ESP32_OK);
    CHECK(st.connected == 1 && st.status == 3 && strcmp(st.mode, "sta") == 0);
    CHECK(strcmp(st.ip, "10.0.0.5") == 0);

    mock_suffix = "\"ok\":true,\"name\":\"esp32-ctrl\",\"version\":\"1.1.0\",\"author\":\"martinsuii\",\"repo\":\"https://github.com/martinsuii/esp32-ctrl\",\"credits\":\"x\"}";
    AppEsp32Credits cr;
    CHECK(AppEsp32CreditsGet(&cr) == APP_ESP32_OK);
    CHECK(strcmp(cr.name, "esp32-ctrl") == 0 && strcmp(cr.version, "1.1.0") == 0);
    CHECK(strcmp(cr.author, "martinsuii") == 0);
    CHECK(strstr(last_req, "credits") != 0);

    mock_suffix = "\"ok\":true,\"hostname\":\"my-esp32\",\"host\":\"my-esp32.local\",\"ip\":\"10.0.0.5\",\"running\":true}";
    CHECK(AppEsp32MdnsStart("my-esp32") == APP_ESP32_OK);
    CHECK(strstr(last_req, "mdns start") != 0);

    mock_suffix = "\"ok\":true,\"running\":true,\"hostname\":\"my-esp32\",\"host\":\"my-esp32.local\",\"ip\":\"10.0.0.5\",\"instance\":\"PicoPad\",\"services\":[]}";
    AppEsp32MdnsStatus ms;
    CHECK(AppEsp32MdnsGetStatus(&ms) == APP_ESP32_OK);
    CHECK(ms.running == 1 && strcmp(ms.hostname, "my-esp32") == 0);
    CHECK(strcmp(ms.host, "my-esp32.local") == 0 && strcmp(ms.instance, "PicoPad") == 0);

    mock_suffix = "\"ok\":true,\"service\":\"_http\",\"proto\":\"_tcp\",\"port\":80}";
    CHECK(AppEsp32MdnsServiceAdd("http", "tcp", 80) == APP_ESP32_OK);
    CHECK(strstr(last_req, "mdns service add") != 0);

    mock_suffix = "\"ok\":true,\"service\":\"_http\",\"proto\":\"_tcp\",\"key\":\"path\",\"value\":\"a b\"}";
    CHECK(AppEsp32MdnsServiceTxt("http", "tcp", "path", "a b") == APP_ESP32_OK);

    mock_suffix =
        "\"ok\":true,\"count\":2,\"results\":["
        "{\"hostname\":\"peer\",\"instance\":\"Peer App\",\"address\":\"10.0.0.9\",\"port\":8080,\"txt\":[{\"key\":\"path\",\"value\":\"/\"}]},"
        "{\"hostname\":\"two\",\"instance\":\"Two\",\"address\":\"10.0.0.10\",\"port\":81,\"txt\":[]}]}";
    AppEsp32MdnsResult mr[4];
    CHECK(AppEsp32MdnsQuery("_http", "_tcp", mr, 4) == 2);
    CHECK(strcmp(mr[0].hostname, "peer") == 0 && mr[0].port == 8080);
    CHECK(strcmp(mr[1].address, "10.0.0.10") == 0);

    mock_suffix = "\"ok\":true,\"host\":\"peer.local\",\"ip\":\"10.0.0.9\"}";
    char ip[16];
    CHECK(AppEsp32MdnsResolve("peer.local", 500, ip, sizeof(ip)) == APP_ESP32_OK);
    CHECK(strcmp(ip, "10.0.0.9") == 0);

    mock_suffix = "\"ok\":true,\"instance\":\"Pad\"}";
    CHECK(AppEsp32MdnsSetInstance("Pad") == APP_ESP32_OK);
    mock_suffix = "\"ok\":true,\"running\":false}";
    CHECK(AppEsp32MdnsStop() == APP_ESP32_OK);

    mock_suffix = "\"ok\":true,\"bytes\":2,\"rx\":\"aabb\"}";
    uint8_t t[2] = { 0x12, 0x34 };
    uint8_t r[2];
    CHECK(AppEsp32SpiTransfer(t, r, 2) == 2 && r[0] == 0xAA && r[1] == 0xBB);

    mock_suffix = "\"ok\":true}";
    int before = events_seen;
    rx_push("{\"event\":\"gpio.irq\",\"pin\":4,\"level\":1,\"count\":1}\r\n");
    char ev[256];
    int en = AppEsp32PollEvent(ev, sizeof(ev), 0);
    CHECK(en > 0);
    CHECK(strstr(ev, "gpio.irq") != 0);
    CHECK(events_seen == before);   // PollEvent returns it without invoking the callback

    mock_suffix = "\"ok\":true,\"channel\":6,\"stream\":false}";
    CHECK(AppEsp32MonStart(6) == APP_ESP32_OK);
    CHECK(strstr(last_req, "wifi mon start 6") != 0);

    mock_suffix = "\"ok\":true,\"armed\":true,\"warning\":\"x\"}";
    CHECK(AppEsp32MonArm() == APP_ESP32_OK);
    CHECK(strstr(last_req, "wifi mon arm") != 0);

    mock_suffix = "\"ok\":true,\"decode\":true}";
    CHECK(AppEsp32MonDecode(1) == APP_ESP32_OK);
    CHECK(strstr(last_req, "wifi mon decode on") != 0);

    mock_suffix =
        "\"ok\":true,\"active\":true,\"channel\":6,\"hopping\":false,"
        "\"dwell_ms\":250,\"stream\":true,\"maxlen\":0,\"filter_mask\":3,"
        "\"csi\":false,\"decode\":true,\"armed\":true,\"beacon_active\":false,"
        "\"total\":10,\"mgmt\":7,\"ctrl\":1,\"data\":2,\"misc\":0,\"dropped\":1,"
        "\"beacon_seen\":2,\"probe_req_seen\":1,\"probe_resp_seen\":1,"
        "\"auth_seen\":1,\"deauth_seen\":1,\"disassoc_seen\":1,"
        "\"aps\":1,\"clients\":2}";
    AppEsp32MonStats mst;
    CHECK(AppEsp32MonStatsGet(&mst) == APP_ESP32_OK);
    CHECK(mst.active == 1 && mst.channel == 6 && mst.armed == 1 && mst.decode == 1);
    CHECK(mst.filter_mask == 3 && mst.dropped == 1 && mst.beacon_seen == 2);
    CHECK(mst.aps == 1 && mst.clients == 2 && mst.deauth_seen == 1);

    mock_suffix =
        "\"ok\":true,\"count\":1,\"aps\":["
        "{\"bssid\":\"aa:bb:cc:dd:ee:ff\",\"ssid\":\"Lab\",\"channel\":6,"
        "\"rssi\":-55,\"last_seen_ms\":1000,\"age_ms\":50,"
        "\"beacons\":4,\"deauths\":1}]}";
    AppEsp32MonAp aps[4];
    CHECK(AppEsp32MonAps(aps, 4) == 1);
    CHECK(strcmp(aps[0].ssid, "Lab") == 0);
    CHECK(strcmp(aps[0].bssid, "aa:bb:cc:dd:ee:ff") == 0);
    CHECK(aps[0].channel == 6 && aps[0].rssi == -55);
    CHECK(aps[0].beacons == 4 && aps[0].deauths == 1);
    CHECK(strstr(last_req, "wifi mon aps") != 0);

    mock_suffix =
        "\"ok\":true,\"count\":2,\"clients\":["
        "{\"mac\":\"11:22:33:44:55:66\",\"bssid\":\"aa:bb:cc:dd:ee:ff\","
        "\"rssi\":-60,\"last_seen_ms\":900,\"age_ms\":100,\"packets\":5,\"deauths\":1},"
        "{\"mac\":\"22:33:44:55:66:77\",\"bssid\":\"\","
        "\"rssi\":-80,\"last_seen_ms\":800,\"age_ms\":200,\"packets\":2,\"deauths\":0}],"
        "\"filter_bssid\":\"aa:bb:cc:dd:ee:ff\"}";
    AppEsp32MonClient cls[4];
    CHECK(AppEsp32MonClients("aa:bb:cc:dd:ee:ff", cls, 4) == 2);
    CHECK(strcmp(cls[0].mac, "11:22:33:44:55:66") == 0 && cls[0].packets == 5);
    CHECK(cls[0].deauths == 1 && cls[0].rssi == -60);
    CHECK(strcmp(cls[1].bssid, "") == 0 && cls[1].rssi == -80);
    CHECK(strstr(last_req, "wifi mon clients \\\"aa:bb:cc:dd:ee:ff\\\"") != 0);

    mock_suffix = "\"ok\":true,\"cleared\":true}";
    CHECK(AppEsp32MonClear() == APP_ESP32_OK);
    CHECK(strstr(last_req, "wifi mon clear") != 0);

    mock_suffix =
        "\"ok\":true,\"bssid\":\"aa:bb:cc:dd:ee:ff\","
        "\"client\":\"ff:ff:ff:ff:ff:ff\",\"count\":3,\"sent\":3,"
        "\"failed\":0,\"reason\":7,\"channel\":6}";
    AppEsp32MonDeauthResult dr;
    CHECK(AppEsp32MonDeauth("aa:bb:cc:dd:ee:ff", "broadcast",
                            3, -1, 0, 6, &dr) == APP_ESP32_OK);
    CHECK(dr.sent == 3 && dr.failed == 0 && dr.reason == 7 && dr.channel == 6);
    CHECK(strstr(last_req,
        "wifi mon deauth \\\"aa:bb:cc:dd:ee:ff\\\" \\\"broadcast\\\" 3 7 20 6") != 0);
    CHECK(AppEsp32MonDeauth("aa:bb:cc:dd:ee:ff", "broadcast",
                            200, 7, 1000, 0, 0) == APP_ESP32_ERR_PARSE);

    mock_suffix =
        "\"ok\":true,\"ssid\":\"Lab AP\",\"bssid\":\"02:11:22:33:44:55\","
        "\"interval_ms\":100,\"count\":10,\"channel\":6}";
    AppEsp32MonBeaconStatus bs;
    CHECK(AppEsp32MonBeaconStart("Lab AP", "-", 100, 10, &bs) == APP_ESP32_OK);
    CHECK(bs.running == 1 && bs.remaining == 10 && bs.sent == 0);
    CHECK(strcmp(bs.ssid, "Lab AP") == 0);
    CHECK(strcmp(bs.bssid, "02:11:22:33:44:55") == 0);
    CHECK(strstr(last_req, "wifi mon beacon start \\\"Lab AP\\\" - 100 10") != 0);

    mock_suffix =
        "\"ok\":true,\"running\":true,\"ssid\":\"Lab AP\","
        "\"bssid\":\"02:11:22:33:44:55\",\"interval_ms\":100,"
        "\"remaining\":-1,\"sent\":7,\"channel\":6}";
    AppEsp32MonBeaconStatus bs2;
    CHECK(AppEsp32MonBeaconStatusGet(&bs2) == APP_ESP32_OK);
    CHECK(bs2.running == 1 && bs2.remaining == -1 && bs2.sent == 7);
    CHECK(bs2.channel == 6);

    mock_suffix = "\"ok\":true,\"stopped\":true,\"sent\":12}";
    int beacon_sent = 0;
    CHECK(AppEsp32MonBeaconStop(&beacon_sent) == APP_ESP32_OK);
    CHECK(beacon_sent == 12);

    mock_suffix = "\"ok\":true,\"armed\":false,\"beacon_active\":false}";
    CHECK(AppEsp32MonDisarm() == APP_ESP32_OK);
    mock_suffix = "\"ok\":true}";
    CHECK(AppEsp32MonStop() == APP_ESP32_OK);

    mock_suffix =
        "\"ok\":true,\"insecure\":false,\"mode\":\"ca\","
        "\"ca_path\":\"/ca.pem\",\"ca_loaded\":true}";
    AppEsp32TlsStatus ts;
    CHECK(AppEsp32TlsGetStatus(&ts) == APP_ESP32_OK);
    CHECK(ts.insecure == 0 && ts.ca_loaded == 1);
    CHECK(strcmp(ts.mode, "ca") == 0 && strcmp(ts.ca_path, "/ca.pem") == 0);
    CHECK(strstr(last_req, "net tls status") != 0);

    mock_suffix =
        "\"ok\":true,\"insecure\":false,\"mode\":\"ca_error\","
        "\"ca_path\":\"/bad.pem\",\"ca_loaded\":false,"
        "\"ca_error\":\"CA file does not look like a PEM certificate\"}";
    CHECK(AppEsp32TlsGetStatus(&ts) == APP_ESP32_OK);
    CHECK(ts.ca_loaded == 0 && strcmp(ts.mode, "ca_error") == 0);
    CHECK(strstr(ts.ca_error, "PEM certificate") != 0);

    mock_suffix = "\"ok\":true,\"path\":\"/ca.pem\",\"bytes\":1200}";
    int ca_bytes = 0;
    CHECK(AppEsp32TlsSetCa("/ca.pem", &ca_bytes) == APP_ESP32_OK);
    CHECK(ca_bytes == 1200);
    CHECK(strstr(last_req, "net tls ca \\\"/ca.pem\\\"") != 0);

    mock_suffix = "\"ok\":true,\"cleared\":true}";
    CHECK(AppEsp32TlsClear() == APP_ESP32_OK);
    CHECK(strstr(last_req, "net tls clear") != 0);

    mock_suffix = "\"ok\":true,\"cleared\":true}";
    ca_bytes = 5;
    CHECK(AppEsp32TlsSetCa("-", &ca_bytes) == APP_ESP32_OK);
    CHECK(ca_bytes == 0);
    CHECK(strstr(last_req, "net tls ca -") != 0);

    mock_suffix = "\"ok\":true,\"insecure\":true}";
    CHECK(AppEsp32TlsSetInsecure(1) == APP_ESP32_OK);
    CHECK(strstr(last_req, "net tls insecure on") != 0);
    mock_suffix = "\"ok\":true,\"insecure\":false}";
    CHECK(AppEsp32TlsSetInsecure(0) == APP_ESP32_OK);
    CHECK(strstr(last_req, "net tls insecure off") != 0);

    // Timeout with an empty UART and no handler.
    mock_suffix = "\"ok\":true}";
    mock_event = 0;
    CHECK(AppEsp32PollEvent(ev, sizeof(ev), 0) == 0);
    char tiny[8];
    CHECK(AppEsp32Command("ping", tiny, sizeof(tiny), 100) == APP_ESP32_ERR_BUFFER);

    if (fails) return 1;
    printf("esp32-ctrl transport tests passed (%d commands)\n", cmd_count);
    return 0;
}
'''
