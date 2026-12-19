// PicoPad example app — esp32-ctrl control link
// A: ping + sys info   Y: I2C scan   B: ESP32 WiFi scan   X: exit

#include "include.h"

static AppEsp32WifiNet g_nets[8];
static int g_events;

static void OnEvent(const char* json)
{
    (void)json;
    g_events++;
}

static void DrawHome(const char* line1, const char* line2)
{
    DrawClear();
    DrawText2("ESP32-CTRL", 10, 10, COL_YELLOW);
    DrawRect(10, 36, WIDTH - 20, 1, COL_GRAY);
    DrawText("UART0 GP0/GP1 @ 115200", 12, 50, COL_LTGRAY);
    if (line1) DrawText(line1, 12, 80, COL_WHITE);
    if (line2) DrawText(line2, 12, 102, COL_LTGRAY);
    DrawText("A: ping/info  Y: I2C", 12, 190, COL_GRAY);
    DrawText("B: WiFi scan  X: exit", 12, 204, COL_GRAY);
    DispUpdate();
}

static void DoInfo(void)
{
    if (AppEsp32Init() != APP_ESP32_OK)
    {
        DrawHome("Permission denied", NULL);
        return;
    }
    if (!AppEsp32Ping(2000))
    {
        DrawHome("No reply (check wiring)", NULL);
        return;
    }

    char resp[512];
    if (AppEsp32Command("sys info", resp, sizeof(resp), 3000) < 0 ||
        !AppEsp32Ok(resp))
    {
        DrawHome("Ping OK, sys info failed", AppEsp32LastError());
        return;
    }

    char model[24];
    char heap[24];
    int free_heap = 0;
    if (!AppEsp32JsonStr(resp, "model", model, sizeof(model))) strcpy(model, "ESP32");
    if (!AppEsp32JsonInt(resp, "free_heap", &free_heap)) free_heap = 0;
    strcpy(heap, "heap ");
    {
        char num[12];
        DecNum(num, (u32)free_heap, 0);
        strcat(heap, num);
    }
    AppEsp32Credits cr;
    if (AppEsp32CreditsGet(&cr) == APP_ESP32_OK && cr.version[0])
    {
        char ver[24];
        strcpy(ver, "esp32-ctrl ");
        strncat(ver, cr.version, sizeof(ver) - StrLen(ver) - 1);
        DrawHome("Ping OK", ver);
    }
    else DrawHome("Ping OK", model);
    DrawText(heap, 12, 124, COL_GREEN);
    DispUpdate();
}

static void DoI2c(void)
{
    uint8_t addrs[16];
    int n = AppEsp32I2cScan(addrs, (int)sizeof(addrs));
    DrawHome("I2C scan", NULL);
    if (n < 0)
    {
        DrawText("I2C failed", 12, 124, COL_RED);
        DrawText(AppEsp32LastError(), 12, 144, COL_LTGRAY);
        DispUpdate();
        return;
    }
    char line[32];
    strcpy(line, "devices: ");
    {
        char num[12];
        DecNum(num, (u32)n, 0);
        strcat(line, num);
    }
    DrawText(line, 12, 124, COL_GREEN);
    for (int i = 0; i < n && i < 8; i++)
    {
        char a[8];
        strcpy(a, "0x");
        static const char hex[] = "0123456789ABCDEF";
        a[2] = hex[(addrs[i] >> 4) & 15];
        a[3] = hex[addrs[i] & 15];
        a[4] = 0;
        DrawText(a, 16 + i * 34, 144, COL_WHITE);
    }
    DispUpdate();
}

static void DoWifi(void)
{
    int n = AppEsp32WifiScan(g_nets, 8, 0);
    DrawHome("ESP32 WiFi scan", NULL);
    if (n < 0)
    {
        DrawText("Scan failed", 12, 124, COL_RED);
        DrawText(AppEsp32LastError(), 12, 144, COL_LTGRAY);
        DispUpdate();
        return;
    }
    char line[32];
    strcpy(line, "networks: ");
    {
        char num[12];
        DecNum(num, (u32)n, 0);
        strcat(line, num);
    }
    DrawText(line, 12, 120, COL_GREEN);
    for (int i = 0; i < n && i < 5; i++)
        DrawText(g_nets[i].ssid, 16, 140 + i * 12, COL_WHITE);
    DispUpdate();
}

void AppMain(void)
{
    AppEsp32SetEventHandler(OnEvent);
    DrawHome("A to start", NULL);

    while (1)
    {
        u8 k = KeyGet();
        if (k == KEY_X) return;
        if (k == KEY_A) DoInfo();
        else if (k == KEY_Y) DoI2c();
        else if (k == KEY_B) DoWifi();
        WaitMs(20);
    }
}
