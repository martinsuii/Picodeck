// ****************************************************************************
//
//                  PicoDeck — Calculator
//
//   D-pad to move, A to press a key, X to exit.
//   Supports brackets and standard operator precedence.
//
// ****************************************************************************

#include "../include.h"
#include "calculator.h"
#include "devtools.h"

#define CALC_COLS 4
#define CALC_ROWS 6
#define CALC_X0   20
#define CALC_Y0   60
#define CALC_CW   70
#define CALC_CH   24

static const char* const CalcKeys[CALC_ROWS][CALC_COLS] = {
    {"C",  "DEL", "(", ")"},
    {"7",  "8",   "9", "/"},
    {"4",  "5",   "6", "*"},
    {"1",  "2",   "3", "-"},
    {"0",  ".",   "%", "+"},
    {"=",  "",    "",  ""},
};

static char  g_entry[24];
static Bool  g_entering;
static Bool  g_error;
static float g_acc;

static void FormatFloat(char* out, float v)
{
    Bool neg = (v < 0.0f);
    if (neg) v = -v;
    long scaled = (long)(v * 100.0f + 0.5f);
    long ip = scaled / 100;
    long fp = scaled % 100;

    char tmp[16];
    int m = 0;
    if (ip == 0) tmp[m++] = '0';
    else { while (ip > 0) { tmp[m++] = (char)('0' + ip % 10); ip /= 10; } }

    int n = 0;
    if (neg) out[n++] = '-';
    while (m > 0) out[n++] = tmp[--m];
    out[n++] = '.';
    out[n++] = (char)('0' + (fp / 10) % 10);
    out[n++] = (char)('0' + fp % 10);
    out[n] = 0;
}

// ---------------------------------------------------------------------------
// Expression parser: numbers, + - * /, postfix %, unary +/-, parentheses
// ---------------------------------------------------------------------------

typedef struct {
    const char* p;
    Bool err;
} CalcParser;

static float CpExpr(CalcParser* c);

static void CpSkip(CalcParser* c)
{
    while (*c->p == ' ') c->p++;
}

static float CpPrimary(CalcParser* c)
{
    CpSkip(c);
    if (*c->p == '(')
    {
        c->p++;
        float v = CpExpr(c);
        CpSkip(c);
        if (*c->p == ')') c->p++;
        else c->err = True;
        return v;
    }

    Bool any = False;
    Bool dot = False;
    float v = 0.0f;
    float frac = 0.0f;
    float scale = 1.0f;
    while (*c->p)
    {
        char ch = *c->p;
        if (ch == '.')
        {
            if (dot) { c->err = True; break; }
            dot = True;
            any = True;
            c->p++;
            continue;
        }
        if (ch < '0' || ch > '9') break;
        any = True;
        c->p++;
        if (!dot) v = v * 10.0f + (float)(ch - '0');
        else
        {
            scale *= 0.1f;
            frac += (float)(ch - '0') * scale;
        }
    }
    if (!any) { c->err = True; return 0.0f; }
    return v + frac;
}

static float CpUnary(CalcParser* c)
{
    CpSkip(c);
    if (*c->p == '+')
    {
        c->p++;
        return CpUnary(c);
    }
    if (*c->p == '-')
    {
        c->p++;
        return -CpUnary(c);
    }
    float v = CpPrimary(c);
    CpSkip(c);
    while (!c->err && *c->p == '%')
    {
        v /= 100.0f;
        c->p++;
        CpSkip(c);
    }
    return v;
}

static float CpTerm(CalcParser* c)
{
    float v = CpUnary(c);
    while (!c->err)
    {
        CpSkip(c);
        char op = *c->p;
        if (op != '*' && op != '/') break;
        c->p++;
        float b = CpUnary(c);
        if (op == '*') v *= b;
        else v = (b == 0.0f) ? 0.0f : v / b;
    }
    return v;
}

static float CpExpr(CalcParser* c)
{
    float v = CpTerm(c);
    while (!c->err)
    {
        CpSkip(c);
        char op = *c->p;
        if (op != '+' && op != '-') break;
        c->p++;
        float b = CpTerm(c);
        if (op == '+') v += b;
        else v -= b;
    }
    return v;
}

static Bool CalcEval(const char* text, float* out)
{
    CalcParser c;
    c.p = text;
    c.err = False;
    float v = CpExpr(&c);
    CpSkip(&c);
    if (c.err || *c.p != 0) return False;
    *out = v;
    return True;
}

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------

static void CalcRender(int row, int col)
{
    DrawClear();
    DrawText2("Calculator", (WIDTH - 10 * FONTW * 2) / 2, 8, COL_YELLOW);

    // Display
    DrawRect(18, 28, WIDTH - 36, 22, RGBTO16(20, 20, 20));
    DrawFrame(18, 28, WIDTH - 36, 22, COL_GRAY);

    char shown[40];
    if (g_entering) strcpy(shown, g_entry);
    else if (g_error) strcpy(shown, "Error");
    else FormatFloat(shown, g_acc);
    u16 tcol = (!g_entering && g_error) ? RGBTO16(255, 80, 80) : COL_WHITE;
    DrawText(shown, WIDTH - 24 - (int)StrLen(shown) * FONTW, 35, tcol);

    // Keypad
    for (int r = 0; r < CALC_ROWS; r++)
    {
        for (int c = 0; c < CALC_COLS; c++)
        {
            const char* lab = CalcKeys[r][c];
            if (lab[0] == 0) continue;

            int x = CALC_X0 + c * CALC_CW;
            int y = CALC_Y0 + r * CALC_CH;
            Bool sel = (r == row && c == col);

            DrawRect(x, y, CALC_CW - 4, CALC_CH - 4,
                     sel ? RGBTO16(60, 60, 0) : RGBTO16(25, 25, 25));
            DrawFrame(x, y, CALC_CW - 4, CALC_CH - 4, COL_GRAY);
            DrawText(lab, x + (CALC_CW - 4 - (int)StrLen(lab) * FONTW) / 2,
                     y + 6, sel ? COL_YELLOW : COL_WHITE);
        }
    }

    DrawText("D-pad:Move A:Press X:Exit", 10, 226, COL_LTGRAY);
    DispUpdate();
}

static Bool CalcEmpty(int r, int c)
{
    return CalcKeys[r][c][0] == 0;
}

static void CalcAppend(char ch)
{
    if (!g_entering)
    {
        g_entry[0] = 0;
        g_entering = True;
    }
    g_error = False;
    int n = (int)StrLen(g_entry);
    if (n < (int)sizeof(g_entry) - 1)
    {
        g_entry[n] = ch;
        g_entry[n + 1] = 0;
    }
}

static void CalcAppendOp(char ch)
{
    if (!g_entering)
    {
        FormatFloat(g_entry, g_acc);
        g_entering = True;
    }
    int n = (int)StrLen(g_entry);
    if (n > 0)
    {
        char last = g_entry[n - 1];
        if (last == '+' || last == '-' || last == '*' || last == '/' ||
            last == '%')
        {
            g_entry[n - 1] = 0;
        }
    }
    CalcAppend(ch);
}

void CalculatorRun(void)
{
    g_entry[0] = 0;
    g_entering = False;
    g_error = False;
    g_acc = 0.0f;

    int row = 1, col = 0;   // start on "7"
    Bool need_redraw = True;

    while (1)
    {
        if (need_redraw)
        {
            CalcRender(row, col);
            need_redraw = False;
        }

        u8 k = KeyGet();
        if (k == NOKEY) { WaitMs(20); continue; }

        switch (k)
        {
        case KEY_UP:
            do { row = (row - 1 + CALC_ROWS) % CALC_ROWS; } while (CalcEmpty(row, col));
            need_redraw = True;
            break;
        case KEY_DOWN:
            do { row = (row + 1) % CALC_ROWS; } while (CalcEmpty(row, col));
            need_redraw = True;
            break;
        case KEY_LEFT:
            do { col = (col - 1 + CALC_COLS) % CALC_COLS; } while (CalcEmpty(row, col));
            need_redraw = True;
            break;
        case KEY_RIGHT:
            do { col = (col + 1) % CALC_COLS; } while (CalcEmpty(row, col));
            need_redraw = True;
            break;

        case KEY_A:
        {
            const char* key = CalcKeys[row][col];
            char ch = key[0];

            if (ch >= '0' && ch <= '9')
            {
                if (!g_entering) { g_entry[0] = 0; g_entering = True; }
                g_error = False;
                CalcAppend(ch);

                // Hidden calculator codes. Kept out of every list.
                if (DevCodeRun(g_entry))
                {
                    g_entry[0] = 0;
                    g_entering = False;
                    g_error = False;
                    CalcRender(row, col);
                }
            }
            else if (ch == '.')
            {
                if (!g_entering) { g_entry[0] = 0; g_entering = True; }
                g_error = False;
                Bool has_dot = False;
                for (const char* p = g_entry; *p; p++)
                    if (*p == '.') { has_dot = True; break; }
                if (!has_dot)
                {
                    int n = (int)StrLen(g_entry);
                    if (n == 0) { g_entry[0] = '0'; g_entry[1] = 0; n = 1; }
                    if (n < (int)sizeof(g_entry) - 1)
                    {
                        g_entry[n] = '.';
                        g_entry[n + 1] = 0;
                    }
                }
            }
            else if (key[0] == 'C' && key[1] == 0)
            {
                g_entry[0] = 0;
                g_entering = False;
                g_error = False;
                g_acc = 0.0f;
            }
            else if (key[0] == 'D')   // DEL
            {
                if (g_entering)
                {
                    int n = (int)StrLen(g_entry);
                    if (n > 0) g_entry[n - 1] = 0;
                    if (StrLen(g_entry) == 0) g_entering = False;
                }
            }
            else if (ch == '(' || ch == ')')
            {
                CalcAppend(ch);
                if (DevCodeRun(g_entry))
                {
                    g_entry[0] = 0;
                    g_entering = False;
                    g_error = False;
                    CalcRender(row, col);
                }
            }
            else if (ch == '%')
            {
                CalcAppendOp('%');
            }
            else if (ch == '=')
            {
                if (g_entering && g_entry[0])
                {
                    float v = 0.0f;
                    if (CalcEval(g_entry, &v)) { g_acc = v; g_error = False; }
                    else g_error = True;
                    g_entering = False;
                }
            }
            else if (ch == '+' || ch == '-' || ch == '*' || ch == '/')
            {
                CalcAppendOp(ch);
            }

            need_redraw = True;
            break;
        }

        case KEY_X:
            return;

        default:
            break;
        }
    }
}
