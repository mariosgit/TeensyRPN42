// BRICKS: a small falling-bricks game, outside Free42.
// Open: SHIFT, then hold DOWN for 1 s (a short press stays SHIFT DOWN). EXIT = back to the calculator.
//
// The field lies on its side to use the wide OLED: bricks enter on the right and fall to the left.
//   UP / DOWN   move the brick up / down (hold = repeat)
//   SHIFT       rotate; hold it = fall faster
//   +/-         turn the display 180 deg (starts turned: calculator held upside down)
//   ENTER = drop, R/S = pause (extras)
// UP / DOWN follow the keys' place on the board: the upper one moves the brick up either way.
// A column filled from top to bottom (10 cells) disappears. Pieces have 3 or 4 cells.
// Best score in RTC backup register 5 (kept while 3V3 is up).
#ifdef ENV_RPN42

#include "rpn42.h"

#include <Arduino.h>
#include <U8g2lib.h>

namespace rpn42 {

static U8G2 &oled() { return *static_cast<U8G2 *>(oledHandle()); }

// ---------------------------------------------------------------- field
static const uint8_t LANES = 10, COLS = 34, CELL = 6;
static const int FX = 1, FY = 2;            // screen position of the field's left / top edge
static const int PX = FX + COLS * CELL + 4; // side panel
static const uint16_t FULL = (1 << LANES) - 1;
static uint16_t field[COLS];                // bit l = lane l taken; column 0 = entry side (right)
static bool turned = true;                  // display turned 180 deg (U8G2_R0 instead of the board's R2)

static int cellX(int col) { return FX + (COLS - 1 - col) * CELL; } // fall direction right -> left

// Cells as (x = along the fall, y = lane) in a size x size box
struct Shape {
    uint8_t n, size;
    int8_t c[4][2];
};
static const Shape SHAPES[] = {
    {3, 3, {{0, 1}, {1, 1}, {2, 1}}},         // bar 3
    {3, 2, {{0, 0}, {0, 1}, {1, 1}}},         // corner
    {4, 4, {{0, 1}, {1, 1}, {2, 1}, {3, 1}}}, // bar 4
    {4, 2, {{0, 0}, {1, 0}, {0, 1}, {1, 1}}}, // block
    {4, 3, {{0, 1}, {1, 1}, {2, 1}, {1, 0}}}, // tee
    {4, 3, {{0, 1}, {1, 1}, {2, 1}, {2, 0}}}, // hook
    {4, 3, {{0, 1}, {1, 1}, {2, 1}, {0, 0}}}, // hook, mirrored
    {4, 3, {{0, 1}, {1, 1}, {1, 0}, {2, 0}}}, // step
    {4, 3, {{0, 0}, {1, 0}, {1, 1}, {2, 1}}}, // step, mirrored
};
static const uint8_t NSHAPES = sizeof SHAPES / sizeof SHAPES[0];

struct Piece {
    uint8_t shape;
    int8_t c[4][2];
    int8_t x, y;
};
static Piece cur;
static uint8_t nextShape = 0;

// ---------------------------------------------------------------- state
enum State : uint8_t { G_PLAY, G_PAUSE, G_OVER };
static bool active = false;
static State state = G_PLAY;
static uint32_t score = 0, best = 0;
static uint16_t lines = 0;
static uint8_t level = 1;
static bool dirty = true;
static uint32_t tFall = 0, tDraw = 0, tOver = 0, tFlash = 0;
static bool flashing = false;
static uint32_t rnd = 1;

static const uint8_t K_ENTER = 13, K_TURN = 15, K_UP = 18, K_DOWN = 23, K_SHIFT = 28, K_EXIT = 33, K_RS = 36;
static bool heldUp = false, heldDown = false, heldShift = false, repUp = false, repDown = false;
static uint32_t tUp = 0, tDown = 0, tShift = 0;

static uint32_t random32()
{
    rnd ^= rnd << 13;
    rnd ^= rnd >> 17;
    rnd ^= rnd << 5;
    return rnd;
}

static uint8_t pickShape(uint8_t prev)
{
    uint8_t s = random32() % NSHAPES;
    if (s == prev) // fewer repeats
        s = random32() % NSHAPES;
    return s;
}

static const uint32_t BEST_MAGIC = 0xB5000000;
static void loadBest()
{
    uint32_t v = bkpRead(5);
    best = (v & 0xFF000000) == BEST_MAGIC ? v & 0xFFFFFF : 0;
}

static bool fits(const int8_t (*c)[2], uint8_t n, int x, int y)
{
    for (uint8_t i = 0; i < n; i++) {
        int col = x + c[i][0], lane = y + c[i][1];
        if (col < 0 || col >= COLS || lane < 0 || lane >= LANES || (field[col] >> lane & 1))
            return false;
    }
    return true;
}

static uint8_t cellsOf(const Piece &p) { return SHAPES[p.shape].n; }

static bool spawn()
{
    const Shape &s = SHAPES[nextShape];
    cur.shape = nextShape;
    memcpy(cur.c, s.c, sizeof cur.c);
    cur.x = 0;
    cur.y = (LANES - s.size) / 2;
    nextShape = pickShape(nextShape);
    tFall = millis();
    return fits(cur.c, s.n, cur.x, cur.y);
}

static uint16_t fallMs()
{
    if (heldShift && millis() - tShift >= 250)
        return 35; // SHIFT held: fast
    int ms = 650 - (level - 1) * 60;
    return ms < 70 ? 70 : ms;
}

// ---------------------------------------------------------------- LEDs (only sent on changes)
static int8_t ledOfCode(uint8_t code)
{
    for (uint8_t r = 0; r < 7; r++)
        for (uint8_t c = 0; c < 6; c++)
            if (keyCode(r, c) == code)
                return keyLed(r, c);
    return -1;
}

static void ledsPlay()
{
    ledFill(0, 0, 0);
    const uint8_t keys[] = {K_UP, K_DOWN, K_SHIFT};
    for (uint8_t k : keys) {
        int8_t l = ledOfCode(k);
        if (l >= 0)
            ledSet(l, 0, 18, 30);
    }
    int8_t l = ledOfCode(K_ENTER); // drop
    if (l >= 0)
        ledSet(l, 0, 25, 0);
    l = ledOfCode(K_TURN);          // turn the display
    if (l >= 0)
        ledSet(l, 14, 8, 0);
    l = ledOfCode(K_EXIT);
    if (l >= 0)
        ledSet(l, 12, 0, 0);
    ledShow();
}

static void ledsFill(uint8_t r, uint8_t g, uint8_t b)
{
    ledFill(r, g, b);
    ledShow();
}

// ---------------------------------------------------------------- game logic
static void newGame()
{
    memset(field, 0, sizeof field);
    score = lines = 0;
    level = 1;
    rnd ^= micros() * 2654435761u;
    if (!rnd)
        rnd = 1;
    nextShape = pickShape(0xFF);
    spawn();
    state = G_PLAY;
    flashing = false;
    ledsPlay();
    dirty = true;
}

static void gameOver()
{
    state = G_OVER;
    tOver = millis();
    if (score > best) {
        best = score;
        bkpWrite(5, BEST_MAGIC | (best & 0xFFFFFF));
    }
    printf("bricks: game over, score %lu, columns %u, best %lu\r\n", (unsigned long)score, lines,
           (unsigned long)best);
    ledsFill(25, 0, 0);
    dirty = true;
}

static void lockPiece()
{
    for (uint8_t i = 0; i < cellsOf(cur); i++)
        field[cur.x + cur.c[i][0]] |= 1 << (cur.y + cur.c[i][1]);
    // remove full columns, the rest moves on towards the far side
    int w = COLS - 1;
    uint8_t cleared = 0;
    for (int r = COLS - 1; r >= 0; r--) {
        if (field[r] == FULL)
            cleared++;
        else
            field[w--] = field[r];
    }
    while (w >= 0)
        field[w--] = 0;
    if (cleared) {
        static const uint8_t PTS[5] = {0, 10, 30, 60, 100};
        score += PTS[cleared] * level;
        lines += cleared;
        level = 1 + lines / 8;
        ledsFill(40, 40, 40);
        flashing = true;
        tFlash = millis();
    }
    if (!spawn())
        gameOver();
    dirty = true;
}

static void move(int dy)
{
    if (fits(cur.c, cellsOf(cur), cur.x, cur.y + dy)) {
        cur.y += dy;
        dirty = true;
    }
}

static void rotate()
{
    const uint8_t n = cellsOf(cur), size = SHAPES[cur.shape].size;
    int8_t r[4][2];
    for (uint8_t i = 0; i < n; i++) { // clockwise on screen
        r[i][0] = size - 1 - cur.c[i][1];
        r[i][1] = cur.c[i][0];
    }
    static const int8_t KICK[][2] = {{0, 0}, {0, -1}, {0, 1}, {-1, 0}, {0, -2}, {0, 2}};
    for (auto &k : KICK)
        if (fits(r, n, cur.x + k[0], cur.y + k[1])) {
            memcpy(cur.c, r, sizeof r);
            cur.x += k[0];
            cur.y += k[1];
            dirty = true;
            return;
        }
}

static void drop()
{
    int d = 0;
    while (fits(cur.c, cellsOf(cur), cur.x + 1, cur.y)) {
        cur.x++;
        d++;
    }
    score += 2 * d;
    lockPiece();
}

static int ghostX()
{
    int x = cur.x;
    while (fits(cur.c, cellsOf(cur), x + 1, cur.y))
        x++;
    return x;
}

// ---------------------------------------------------------------- drawing
enum CellLook : uint8_t { C_BRICK, C_PIECE, C_GHOST };

static void drawCell(U8G2 &d, int px, int py, uint8_t size, CellLook look)
{
    const uint8_t s = size - 1;
    if (look == C_GHOST) {
        d.drawFrame(px, py, s, s);
    } else {
        d.drawBox(px, py, s, s);
        if (look == C_BRICK && s >= 5) { // brick texture: a dark dot in the middle
            d.setDrawColor(0);
            d.drawPixel(px + s / 2, py + s / 2);
            d.setDrawColor(1);
        }
    }
}

static void draw()
{
    U8G2 &d = oled();
    char buf[16];
    d.clearBuffer();
    d.setDrawColor(1);

    // side panel
    d.setFont(u8g2_font_6x10_tf);
    d.drawStr(PX + 1, 9, "BRICKS");
    d.setFont(u8g2_font_5x8_tf);
    snprintf(buf, sizeof buf, "SC %lu", (unsigned long)score);
    d.drawStr(PX, 19, buf);
    snprintf(buf, sizeof buf, "COL %u", lines);
    d.drawStr(PX, 28, buf);
    snprintf(buf, sizeof buf, "LV %u", level);
    d.drawStr(PX, 37, buf);
    snprintf(buf, sizeof buf, "HI %lu", (unsigned long)best);
    d.drawStr(PX, 46, buf);
    const Shape &ns = SHAPES[nextShape]; // next piece, 4 px cells, falling to the left like in the field
    for (uint8_t i = 0; i < ns.n; i++)
        drawCell(d, PX + 26 + (ns.size - 1 - ns.c[i][0]) * 4, 49 + ns.c[i][1] * 4, 4, C_PIECE);
    d.drawStr(PX, 58, "NEXT");

    // field: wall on the left, frame open on the entry side (dotted, right)
    const int w = COLS * CELL, h = LANES * CELL;
    d.drawHLine(FX - 1, FY - 1, w + 2);
    d.drawHLine(FX - 1, FY + h, w + 2);
    d.drawVLine(FX - 1, FY - 1, h + 2);
    for (int y = FY; y < FY + h; y += 2)
        d.drawPixel(FX + w + 1, y);
    for (uint8_t col = 0; col < COLS; col++)
        for (uint8_t lane = 0; lane < LANES; lane++)
            if (field[col] >> lane & 1)
                drawCell(d, cellX(col), FY + lane * CELL, CELL, C_BRICK);
    if (state != G_OVER) {
        const int gx = ghostX();
        for (uint8_t i = 0; i < cellsOf(cur); i++) {
            const int lane = cur.y + cur.c[i][1];
            if (gx != cur.x)
                drawCell(d, cellX(gx + cur.c[i][0]), FY + lane * CELL, CELL, C_GHOST);
            drawCell(d, cellX(cur.x + cur.c[i][0]), FY + lane * CELL, CELL, C_PIECE);
        }
    }

    if (state != G_PLAY) { // message box over the field
        const char *l1 = state == G_PAUSE ? "PAUSE" : "GAME OVER";
        const char *l2 = state == G_PAUSE ? "R/S: go on" : "key: again  EXIT: back";
        d.setFont(u8g2_font_6x10_tf);
        const int bw = d.getStrWidth(l2) + 12, bx = FX + (w - bw) / 2;
        d.setDrawColor(0);
        d.drawBox(bx, 16, bw, 32);
        d.setDrawColor(1);
        d.drawFrame(bx, 16, bw, 32);
        d.drawStr(FX + (w - d.getStrWidth(l1)) / 2, 29, l1);
        d.drawStr(FX + (w - d.getStrWidth(l2)) / 2, 42, l2);
    }
    d.sendBuffer();
}

static void applyTurn() { oled().setDisplayRotation(turned ? U8G2_R0 : U8G2_R2); }

// ---------------------------------------------------------------- API
bool gameActive() { return active; }

void gameEnter()
{
    active = true;
    heldUp = heldDown = heldShift = false;
    loadBest();
    applyTurn();
    newGame();
    printf("bricks: UP/DOWN move, SHIFT rotate (hold: faster), +/- turn display, ENTER drop, R/S pause, EXIT back\r\n");
}

static void gameLeave()
{
    active = false;
    oled().setDisplayRotation(U8G2_R2); // the board's normal orientation (module mounted turned)
    printf("bricks: closed\r\n");
}

// Returns false when the game was closed.
bool gameKey(const KeyEvent &ev)
{
    const uint8_t code = keyCode(ev.row, ev.col);
    if (!code)
        return active;
    if (!ev.down) {
        if (code == K_UP)
            heldUp = false;
        else if (code == K_DOWN)
            heldDown = false;
        else if (code == K_SHIFT)
            heldShift = false;
        return active;
    }
    if (code == K_EXIT) {
        gameLeave();
        return false;
    }
    if (code == K_TURN) { // works in every state
        turned = !turned;
        applyTurn();
        heldUp = heldDown = false;
        dirty = true;
        return active;
    }
    if (state == G_OVER) {
        if (millis() - tOver >= 700) // not by a key still pressed from the last brick
            newGame();
        return active;
    }
    if (code == K_RS) {
        state = state == G_PAUSE ? G_PLAY : G_PAUSE;
        tFall = millis();
        dirty = true;
        return active;
    }
    if (state == G_PAUSE)
        return active;
    const uint32_t now = millis();
    const int8_t up = turned ? 1 : -1; // lane direction of the upper key (UP) on the board
    switch (code) {
    case K_UP: move(up); heldUp = true; repUp = false; tUp = now; break;
    case K_DOWN: move(-up); heldDown = true; repDown = false; tDown = now; break;
    case K_SHIFT: rotate(); heldShift = true; tShift = now; break;
    case K_ENTER: drop(); break;
    default: break;
    }
    return active;
}

void gameLoop()
{
    if (!active)
        return;
    const uint32_t now = millis();
    if (state == G_PLAY) {
        // UP / DOWN held: repeat after 170 ms, then every 60 ms
        const int8_t up = turned ? 1 : -1;
        if (heldUp && now - tUp >= (repUp ? 60u : 170u)) {
            move(up);
            tUp = now;
            repUp = true;
        }
        if (heldDown && now - tDown >= (repDown ? 60u : 170u)) {
            move(-up);
            tDown = now;
            repDown = true;
        }
        if (now - tFall >= fallMs()) {
            tFall = now;
            if (fits(cur.c, cellsOf(cur), cur.x + 1, cur.y)) {
                cur.x++;
                if (heldShift && now - tShift >= 250)
                    score++;
                dirty = true;
            } else
                lockPiece();
        }
    }
    if (flashing && now - tFlash >= 120) {
        flashing = false;
        if (state == G_PLAY)
            ledsPlay();
    }
    if (dirty && now - tDraw >= 15) {
        tDraw = now;
        dirty = false;
        draw();
    }
}

} // namespace rpn42

#endif // ENV_RPN42
