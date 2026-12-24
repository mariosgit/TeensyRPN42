// Serial console (USB CDC + J4): command line with line editing, help, log on/off, keypad mode
// and program import. Modelled on ../mbAMP2Cube's console.
//   ?  / h / help   help          ESC    log off / on (key events, battery, ...)
//   Ctrl-C          drop the line, leave keypad or import mode
//   uppercase key   (at the start of a line) immediate tool command (consoleAddKey): B = DFU, T = time,
//                   P / I = raw program transfer (tools/dfu_upload.py, settime.py, rpn42_prog.py)
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace rpn42 {

static const uint32_t ESC_TIMEOUT_MS = 30; // ESC alone vs. an escape sequence (arrow keys)
static const size_t IMPORT_MAX = 16 * 1024;
static const int MAX_CMDS = 24;

struct Cmd {
    const char *name, *alias, *usage, *help;
    ConsoleFn fn;
};
static Cmd cmds[MAX_CMDS];
static int ncmds = 0;
struct KeyCmd {
    char key;
    const char *help;
    ConsoleFn fn;
};
static KeyCmd keyCmds[8];
static int nkeys = 0;

enum class Mode : uint8_t { Line, Keypad, Import };
static Mode mode = Mode::Line;
static char line[80];
static int len = 0;
static bool logOn = true;

enum class Esc : uint8_t { None, Pending, Sequence };
static Esc esc = Esc::None;
static uint32_t tEsc = 0;

static KeypadFn keypadFn = nullptr;
static ImportFn importFn = nullptr;
static char *imp = nullptr; // import buffer
static size_t impLen = 0, impLineStart = 0;
static unsigned impLines = 0;

static const char *const PROMPT = "rpn42> ";

// ---------------------------------------------------------------- output
static void prompt()
{
    if (mode == Mode::Line)
        printf("%s%.*s", PROMPT, len, line);
}

void consoleLog(const char *fmt, ...)
{
    if (!logOn || mode == Mode::Import)
        return;
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (mode == Mode::Line) {
        printf("\r\x1b[K%s\r\n", buf); // log line above the prompt, then the prompt again
        prompt();
    } else
        printf("%s\r\n", buf);
}

static void setLog(bool on)
{
    logOn = on;
    printf(on ? "\r\n[log on, ESC to stop]\r\n" : "\r\n[log off, ESC to resume]\r\n");
    prompt();
}

void consoleHelp()
{
    printf("\r\nTeensyRPN42 Free42 console\r\n");
    printf("  %-22s %s\r\n", "? | h | help", "this help");
    printf("  %-22s %s\r\n", "ESC", "log off / on (keys, battery, power)");
    printf("  %-22s %s\r\n", "Ctrl-C", "drop the line / leave keys or import mode");
    for (int i = 0; i < ncmds; i++)
        printf("  %-22s %s\r\n", cmds[i].usage, cmds[i].help);
    printf("tool commands (uppercase, at the start of a line, act at once):\r\n");
    for (int i = 0; i < nkeys; i++) {
        char k[4] = {keyCmds[i].key, 0};
        printf("  %-22s %s\r\n", k, keyCmds[i].help);
    }
}

// ---------------------------------------------------------------- registration
void consoleAdd(const char *name, const char *alias, const char *usage, const char *help, ConsoleFn fn)
{
    if (ncmds < MAX_CMDS)
        cmds[ncmds++] = {name, alias, usage ? usage : name, help, fn};
}

void consoleAddKey(char key, const char *help, ConsoleFn fn)
{
    if (nkeys < (int)(sizeof keyCmds / sizeof keyCmds[0]))
        keyCmds[nkeys++] = {key, help, fn};
}

// ---------------------------------------------------------------- modes
void consoleKeypad(KeypadFn fn)
{
    keypadFn = fn;
    mode = Mode::Keypad;
    printf("keypad mode: terminal keys = calculator keys, ESC or Ctrl-C to leave\r\n"
           "  q w e r t y = top row   a s d f g h = 2nd row   Enter ENTER   c x<>y  v +/-  b E\r\n"
           "  Backspace <-   arrows UP/DOWN   Tab SHIFT   o EXIT   0-9 . + - * /   digits as on the keys\r\n");
}

void consoleImport(ImportFn fn)
{
    free(imp);
    imp = (char *)malloc(IMPORT_MAX);
    if (!imp) {
        printf("import: out of memory\r\n");
        return;
    }
    importFn = fn;
    impLen = impLineStart = 0;
    impLines = 0;
    mode = Mode::Import;
    printf("import: paste the program listing now; it ends at the line with END\r\n"
           "        (Ctrl-D: import what was pasted so far, Ctrl-C: cancel)\r\n");
}

static void leaveMode(const char *msg)
{
    mode = Mode::Line;
    free(imp);
    imp = nullptr;
    printf("%s\r\n", msg);
    prompt();
}

static void importFinish()
{
    imp[impLen] = 0;
    printf("\r\nimport: %u lines, %u bytes\r\n", impLines, (unsigned)impLen);
    ImportFn fn = importFn;
    char *buf = imp;
    imp = nullptr; // the callback owns nothing; freed below
    mode = Mode::Line;
    if (fn)
        fn(buf);
    free(buf);
    prompt();
}

// Line "END", ".END." or "42 END" (line number, any case) ends the import.
static bool isEndLine(const char *s, size_t n)
{
    size_t i = 0;
    while (i < n && (s[i] == ' ' || s[i] == '\t'))
        i++;
    while (i < n && s[i] >= '0' && s[i] <= '9')
        i++;
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '>' || s[i] == 0x19))
        i++;
    size_t e = n;
    while (e > i && (s[e - 1] == ' ' || s[e - 1] == '\t'))
        e--;
    char w[8];
    size_t wl = e - i;
    if (wl == 0 || wl >= sizeof w)
        return false;
    for (size_t k = 0; k < wl; k++)
        w[k] = toupper((unsigned char)s[i + k]);
    w[wl] = 0;
    return !strcmp(w, "END") || !strcmp(w, ".END.");
}

static void importChar(char c)
{
    if (c == 0x03) {
        leaveMode("^C\r\nimport cancelled");
        return;
    }
    if (c == 0x04) {
        printf("^D");
        importFinish();
        return;
    }
    if (c == 0x1B)
        return;
    if (c == '\r' || c == '\n') {
        // CR LF / LF CR / single CR or LF: one line end
        if (impLen > impLineStart || (impLen > 0 && imp[impLen - 1] != '\n')) {
            bool end = isEndLine(imp + impLineStart, impLen - impLineStart);
            if (impLen > impLineStart)
                impLines++;
            imp[impLen++] = '\n';
            impLineStart = impLen;
            printf("\r\n");
            if (end)
                importFinish();
        }
        return;
    }
    if (impLen >= IMPORT_MAX - 2) {
        leaveMode("\r\nimport: too long (16 KB max), cancelled");
        return;
    }
    if ((unsigned char)c >= 0x20 || c == '\t') {
        imp[impLen++] = c;
        putchar(c);
    }
}

// ---------------------------------------------------------------- command line
static void execute(char *s)
{
    while (*s == ' ')
        s++;
    char *args = s;
    while (*args && *args != ' ')
        args++;
    if (*args)
        *args++ = 0;
    while (*args == ' ')
        args++;
    char *end = args + strlen(args);
    while (end > args && end[-1] == ' ')
        *--end = 0;
    if (!*s)
        return;
    if (!strcmp(s, "help") || !strcmp(s, "h") || !strcmp(s, "?")) {
        consoleHelp();
        return;
    }
    for (int i = 0; i < ncmds; i++)
        if (!strcmp(s, cmds[i].name) || (cmds[i].alias && !strcmp(s, cmds[i].alias))) {
            cmds[i].fn(args);
            return;
        }
    printf("unknown command '%s', ? for help\r\n", s);
}

static bool immediate(char c)
{
    for (int i = 0; i < nkeys; i++)
        if (keyCmds[i].key == c) {
            printf("%c\r\n", c); // own line: tools read the answer line by line
            keyCmds[i].fn("");
            return true;
        }
    return false;
}

static void lineChar(char c)
{
    switch (c) {
    case '\r':
    case '\n':
        printf("\r\n");
        line[len] = 0;
        len = 0;
        execute(line);
        prompt();
        break;
    case '\b':
    case 0x7F:
        if (len) {
            len--;
            printf("\b \b");
        }
        break;
    case 0x03:
        len = 0;
        printf("^C\r\n");
        prompt();
        break;
    case 0x15: // Ctrl-U: clear the line
        len = 0;
        printf("\r\x1b[K");
        prompt();
        break;
    default:
        if (len == 0 && c == '?') {
            printf("?\r\n");
            consoleHelp();
            prompt();
        } else if (len == 0 && c >= 'A' && c <= 'Z' && immediate(c)) {
            prompt();
        } else if (c >= 0x20 && c < 0x7F && len < (int)sizeof line - 1) {
            line[len++] = c;
            putchar(c);
        }
        break;
    }
}

static void keypadChar(int c)
{
    if (c == 0x03) {
        leaveMode("^C\r\nkeypad mode off");
        return;
    }
    if (keypadFn)
        keypadFn(c);
}

// c: a byte, or 0x100 + final byte of an escape sequence (0x141 = up, 0x142 = down, ...)
static void dispatch(int c)
{
    switch (mode) {
    case Mode::Line:
        if (c < 0x100)
            lineChar((char)c);
        break;
    case Mode::Keypad: keypadChar(c); break;
    case Mode::Import:
        if (c < 0x100)
            importChar((char)c);
        break;
    }
}

static void escAlone()
{
    if (mode == Mode::Keypad)
        leaveMode("\r\nkeypad mode off");
    else if (mode == Mode::Line)
        setLog(!logOn);
}

void consolePoll()
{
    int c;
    while ((c = serialRead()) >= 0) {
        if (esc == Esc::Pending) {
            if (c == '[' || c == 'O') {
                esc = Esc::Sequence;
                continue;
            }
            esc = Esc::None;
            escAlone();
        } else if (esc == Esc::Sequence) {
            if (c >= 0x40 && c <= 0x7E) {
                esc = Esc::None;
                dispatch(0x100 + c);
            }
            continue;
        }
        if (c == 0x1B && mode != Mode::Import) {
            esc = Esc::Pending;
            tEsc = millis();
            continue;
        }
        dispatch(c);
    }
    if (esc == Esc::Pending && millis() - tEsc >= ESC_TIMEOUT_MS) {
        esc = Esc::None;
        escAlone();
    }
}

void consoleBegin()
{
    printf("? for help\r\n");
    prompt();
}

} // namespace rpn42

#endif // ENV_RPN42
