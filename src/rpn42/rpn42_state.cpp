// Free42 state (programs, variables, stack, flags, settings) in flash, so it survives resets,
// firmware uploads and a battery change.
//
// Free42 saves and loads its state through fopen/fread/fwrite/fseek. The newlib syscalls below
// give it one "file" (any name): written into a RAM buffer (the unused 64 KB CCM RAM), committed
// to flash on fclose; read straight from flash. rename/remove are no-ops.
//
// Flash: sectors 10 and 11 (128 KB each, 0x080C0000 / 0x080E0000), used alternately: a new state
// goes into the sector not holding the newest valid one, header written last, so a power cut
// during a save keeps the previous state. Unchanged state is not written again (wear).
// A DFU upload only erases the sectors the firmware needs, so the state stays.
//
// Saved on OFF (also auto off) and before the DFU reboot; loaded at start-up. Holding <- while
// starting = Memory Clear. If loading crashes, the board resets (HardFault) and starts clear.
// Service menu CLR: erase the saved state + reset.
//
// Programs (HP-42S raw format, like Free42's Import/Export): a name ending in ".raw" is a second
// kind of "file" that stays in the RAM buffer. Terminal 'P' exports all programs as hex,
// 'I<hex>.' imports; tools/rpn42_prog.py turns that into .raw files on the computer.
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <Free42lib.h>
#include <common/core_main.h>
#include <common/core_display.h>

extern "C" uint32_t _sidata, _sdata, _edata; // linker script: flash image of .data

namespace rpn42 {

static const uint32_t SECT_ADDR[2] = {0x080C0000, 0x080E0000};
static const uint32_t SECT_NUM[2] = {FLASH_SECTOR_10, FLASH_SECTOR_11};
static const uint32_t SECT_SIZE = 128 * 1024;
static const uint32_t REC_MAGIC = 0x53323446; // "F42S"
static const uint32_t LOAD_MAGIC = 0x4C4F4144; // "LOAD" in BKP4R while core_init reads the state
static const char *const STATE_NAME = "rpn42.f42";

struct RecHeader {
    uint32_t magic, seq, len, crc;
};

static uint8_t *const BUF = (uint8_t *)0x10000000; // CCM RAM, not used by the linker script
static const uint32_t BUF_SIZE = 64 * 1024;
static const uint32_t MAX_LEN = BUF_SIZE < SECT_SIZE - sizeof(RecHeader) ? BUF_SIZE : SECT_SIZE - sizeof(RecHeader);

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFF;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320 & -(c & 1));
    }
    return ~c;
}

static const RecHeader *hdr(int s) { return (const RecHeader *)SECT_ADDR[s]; }
static const uint8_t *data(int s) { return (const uint8_t *)(SECT_ADDR[s] + sizeof(RecHeader)); }

static bool valid(int s)
{
    const RecHeader *h = hdr(s);
    return h->magic == REC_MAGIC && h->len >= 8 && h->len <= MAX_LEN && crc32(data(s), h->len) == h->crc;
}

static int newest() // sector index with the newest valid state, -1 = none
{
    bool v0 = valid(0), v1 = valid(1);
    if (v0 && v1)
        return (int32_t)(hdr(1)->seq - hdr(0)->seq) > 0 ? 1 : 0;
    return v0 ? 0 : v1 ? 1 : -1;
}

static bool flashFits() // firmware image must end before sector 10
{
    uint32_t end = (uint32_t)&_sidata + ((uint32_t)&_edata - (uint32_t)&_sdata);
    return end <= SECT_ADDR[0];
}

static void flushCaches()
{
    __HAL_FLASH_DATA_CACHE_DISABLE();
    __HAL_FLASH_INSTRUCTION_CACHE_DISABLE();
    __HAL_FLASH_DATA_CACHE_RESET();
    __HAL_FLASH_INSTRUCTION_CACHE_RESET();
    __HAL_FLASH_INSTRUCTION_CACHE_ENABLE();
    __HAL_FLASH_DATA_CACHE_ENABLE();
}

// 0 = written, 1 = unchanged (skipped), -1 = error
static int commit(const uint8_t *p, uint32_t len)
{
    if (!flashFits() || len < 8 || len > MAX_LEN)
        return -1;
    const int cur = newest();
    if (cur >= 0 && hdr(cur)->len == len && memcmp(data(cur), p, len) == 0)
        return 1;
    const int dst = cur == 0 ? 1 : 0;
    const uint32_t seq = cur >= 0 ? hdr(cur)->seq + 1 : 1, crc = crc32(p, len);

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR | FLASH_FLAG_PGAERR |
                           FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
    FLASH_EraseInitTypeDef er = {};
    er.TypeErase = FLASH_TYPEERASE_SECTORS;
    er.Sector = SECT_NUM[dst];
    er.NbSectors = 1;
    er.VoltageRange = FLASH_VOLTAGE_RANGE_3; // 2.7..3.6 V, 32-bit parallelism
    uint32_t bad = 0;
    bool ok = HAL_FLASHEx_Erase(&er, &bad) == HAL_OK; // ~1-2 s; the CPU stalls meanwhile
    const uint32_t base = SECT_ADDR[dst] + sizeof(RecHeader);
    for (uint32_t i = 0; ok && i < len; i += 4) {
        uint32_t w = 0xFFFFFFFF;
        memcpy(&w, p + i, len - i < 4 ? len - i : 4);
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, base + i, w) == HAL_OK;
    }
    // header last, magic last of all: an interrupted save is never valid
    const uint32_t h[3] = {seq, len, crc};
    for (int i = 0; ok && i < 3; i++)
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, SECT_ADDR[dst] + 4 + 4 * i, h[i]) == HAL_OK;
    if (ok)
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, SECT_ADDR[dst], REC_MAGIC) == HAL_OK;
    HAL_FLASH_Lock();
    flushCaches();
    return ok && valid(dst) ? 0 : -1;
}

// ---------------------------------------------------------------- the one "file"
static const int STATE_FD = 3;
static bool fOpen = false, fWrite = false, fOverflow = false, fRaw = false;
static uint32_t fPos = 0, fLen = 0;
static uint32_t rawLen = 0;           // program data in BUF (".raw" file)
static const uint8_t *fSrc = nullptr; // read: flash data
static int lastCommit = -2;           // result of the last fclose after writing (-2: none)

static int fileOpen(const char *name, int flags)
{
    if (fOpen) {
        errno = EMFILE;
        return -1;
    }
    size_t nl = name ? strlen(name) : 0;
    fRaw = nl >= 4 && strcmp(name + nl - 4, ".raw") == 0;
    fWrite = (flags & O_ACCMODE) != O_RDONLY;
    fPos = 0;
    fOverflow = false;
    if (fWrite) {
        fLen = 0;
    } else if (fRaw) {
        fSrc = BUF;
        fLen = rawLen;
    } else {
        int s = newest();
        if (s < 0) {
            errno = ENOENT;
            return -1;
        }
        fSrc = data(s);
        fLen = hdr(s)->len;
    }
    fOpen = true;
    return STATE_FD;
}

static int fileWrite(const char *p, int n)
{
    if (!fWrite)
        return -1;
    if (fPos + n > BUF_SIZE) {
        fOverflow = true;
        errno = ENOSPC;
        return -1;
    }
    memcpy(BUF + fPos, p, n);
    fPos += n;
    if (fPos > fLen)
        fLen = fPos;
    return n;
}

static int fileRead(char *p, int n)
{
    if (fWrite)
        return -1;
    if (fPos >= fLen)
        return 0;
    if ((uint32_t)n > fLen - fPos)
        n = fLen - fPos;
    memcpy(p, fSrc + fPos, n);
    fPos += n;
    return n;
}

static int fileSeek(int off, int dir)
{
    int32_t base = dir == SEEK_SET ? 0 : dir == SEEK_CUR ? (int32_t)fPos : (int32_t)fLen;
    int32_t np = base + off;
    if (np < 0) {
        errno = EINVAL;
        return -1;
    }
    fPos = np;
    return np;
}

static int fileClose()
{
    if (!fOpen)
        return -1;
    fOpen = false;
    if (fWrite && fRaw)
        rawLen = fOverflow ? 0 : fLen;
    else if (fWrite)
        lastCommit = fOverflow ? -1 : commit(BUF, fLen);
    return 0;
}

// ---------------------------------------------------------------- API
bool stateHeader(int32_t &version, uint32_t &len)
{
    if (!flashFits())
        return false;
    int s = newest();
    if (s < 0)
        return false;
    int32_t magic;
    memcpy(&magic, data(s), 4);
    memcpy(&version, data(s) + 4, 4);
    len = hdr(s)->len;
    return magic == 0x466b3432; // FREE42_MAGIC "24kF"
}

void stateLoad(bool skip)
{
    int32_t ver = 0;
    uint32_t len = 0;
    if (!flashFits())
        printf("state: firmware reaches into the state sectors, no saving!\r\n");
    if (bkpRead(4) == LOAD_MAGIC) {
        printf("state: loading crashed last time -> Memory Clear\r\n");
        skip = true;
    }
    if (!skip && stateHeader(ver, len)) {
        bkpWrite(4, LOAD_MAGIC);
        core_init(1, ver, STATE_NAME, 0); // load_state2() reads magic + version itself: offset 0
        bkpWrite(4, 0);
        printf("state: loaded %lu bytes (v%ld)\r\n", (unsigned long)len, (long)ver);
    } else {
        core_init(0, 0, NULL, 0);
        printf("state: %s\r\n", skip ? "Memory Clear" : "none saved yet");
    }
}

void stateSave(const char *why)
{
    uint32_t t0 = millis();
    lastCommit = -2;
    core_save_state(STATE_NAME);
    const char *res = lastCommit == 0 ? "written" : lastCommit == 1 ? "unchanged" : "FAILED";
    printf("state (%s): %lu bytes %s, %lu ms\r\n", why, (unsigned long)fLen, res, (unsigned long)(millis() - t0));
}

void stateClear()
{
    printf("state: Memory Clear, erasing the saved state and restarting\r\n");
    Serial.flush();
    delay(50);
    // a zero magic word makes a record invalid; flash bits can go 1 -> 0 without an erase
    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR | FLASH_FLAG_PGAERR |
                           FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
    for (int s = 0; s < 2; s++)
        if (hdr(s)->magic == REC_MAGIC)
            HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, SECT_ADDR[s], 0);
    HAL_FLASH_Lock();
    flushCaches();
    NVIC_SystemReset(); // the next start finds no state -> core_init(0) = Memory Clear
}

// ---------------------------------------------------------------- programs over the terminal
// Output: one line per program, then  RAW BEGIN <len> <crc32>  / hex lines /  RAW END
void progExport()
{
    char *list = core_list_programs();
    if (!list) {
        printf("RAW ERROR out of memory\r\n");
        return;
    }
    int count = (list[0] << 24) | (list[1] << 16) | (list[2] << 8) | list[3];
    int *idx = (int *)malloc(sizeof(int) * (count > 0 ? count : 1));
    int n = 0;
    const char *name = list + 4;
    for (int i = 0; i < count; i++) {
        int4 size = core_program_size(i);
        printf("program %d: %s, %ld bytes%s\r\n", i + 1, name, (long)size, size ? "" : " (empty, skipped)");
        if (size && idx)
            idx[n++] = i;
        name += strlen(name) + 1;
    }
    free(list);
    rawLen = 0;
    if (idx && n)
        core_export_programs(n, idx, "export.raw");
    free(idx);
    if (!rawLen) {
        printf("RAW ERROR nothing exported\r\n");
        return;
    }
    printf("RAW BEGIN %lu %08lx\r\n", (unsigned long)rawLen, (unsigned long)crc32(BUF, rawLen));
    char line[2 * 32 + 3];
    for (uint32_t i = 0; i < rawLen; i += 32) {
        uint32_t k = 0, m = rawLen - i < 32 ? rawLen - i : 32;
        for (uint32_t j = 0; j < m; j++, k += 2)
            snprintf(line + k, 3, "%02x", BUF[i + j]);
        line[k++] = '\r';
        line[k++] = '\n';
        line[k] = 0;
        fwrite(line, 1, k, stdout); // same path as printf (USB + J4), keeps the order
    }
    printf("RAW END\r\n");
}

// Called after 'I': hex digits (whitespace ignored) up to '.', 2 s idle timeout.
// The programs are added after the existing ones (like Free42's Import), then the state is saved.
bool progImport()
{
    uint32_t n = 0, t0 = millis();
    int hi = -1;
    bool done = false, bad = false;
    while (!done && millis() - t0 < 2000) {
        if (!Serial.available())
            continue;
        int c = Serial.read();
        t0 = millis();
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (c == '.')
            done = true;
        else if (v >= 0) {
            if (hi < 0)
                hi = v;
            else if (n < BUF_SIZE) {
                BUF[n++] = hi << 4 | v;
                hi = -1;
            } else
                bad = true;
        } else if (c != ' ' && c != '\r' && c != '\n' && c != '\t')
            bad = true;
    }
    if (!done || bad || hi >= 0 || n == 0) {
        printf("RAW ERROR import: %s\r\n", !done ? "timeout (end with '.')" : n == 0 ? "no data" : "bad hex / too long");
        return false;
    }
    rawLen = n;
    printf("RAW IMPORT %lu %08lx\r\n", (unsigned long)n, (unsigned long)crc32(BUF, n));
    core_import_programs(0, "import.raw");
    redisplay();
    stateSave("import");
    return true;
}

} // namespace rpn42

// ---------------------------------------------------------------- newlib syscalls (weak in the core)
extern "C" {

int _open(const char *name, int flags, ...)
{
    return rpn42::fileOpen(name, flags);
}

int _close(int file) { return file == rpn42::STATE_FD ? rpn42::fileClose() : -1; }

int _read(int file, char *ptr, int len) { return file == rpn42::STATE_FD ? rpn42::fileRead(ptr, len) : 0; }

int _lseek(int file, int ptr, int dir) { return file == rpn42::STATE_FD ? rpn42::fileSeek(ptr, dir) : 0; }

int _fstat(int file, struct stat *st)
{
    memset(st, 0, sizeof *st);
    st->st_mode = file == rpn42::STATE_FD ? S_IFREG : S_IFCHR;
    return 0;
}

int _isatty(int file) { return file == rpn42::STATE_FD ? 0 : 1; }

int _link(const char *a, const char *b) { (void)a; (void)b; return 0; }  // rename = link + unlink
int _unlink(const char *a) { (void)a; return 0; }
int _rename(const char *a, const char *b) { (void)a; (void)b; return 0; }

int rpn42_state_write(const char *ptr, int len) { return rpn42::fileWrite(ptr, len); }

// A crash (e.g. while loading a damaged state) resets instead of hanging; the LOAD marker in
// BKP4R then makes the next start skip the saved state.
void HardFault_Handler(void) { NVIC_SystemReset(); }

} // extern "C"

#endif // ENV_RPN42
