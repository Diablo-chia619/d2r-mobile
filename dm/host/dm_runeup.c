// 符文升级（自动合成）—— 实现。地址均为 3.3.94012 原映像偏移。
//
// 原版事实（读码 + 真机 dump）：
//   符文与宝石在同一张表（gems）：符文码 r01..r33 = 1..33 号；宝石码 g{品质}{种类}，品质 c = 碎裂 / f = 裂开的 /
//     s = 普通 / z = 无瑕 / p = 完美，种类 v 紫 b 蓝 g 绿 r 红 w 白(钻石) y 黄(黄玉)；骷髅 sk{c,f,u,l,z}。
//   物品表 = 数据表 +0x15c0（行数 +0x15c8，每行 0x1c0），+0x80 物品码（3 字节）。物品类号 = 行号。
//   物品单位：+4 类号、+8 id、+0xc 模式（0 存放 / 4 光标）、+0x10 数据（+0x55 页 0 背包 / 3 魔盒 / 4 储藏箱、
//     +0x9c 高级仓库叠数、+0xb0 下一件）、+0x38 位置（+0x10 x、+0x14 y）、+0x90 自己的容器。
//   拿一件到光标 = 0x19 [物品 id][u32 x][u32 y][u32 页]（17 字节）。
//   放进容器 = 原版 main+0x3bdb10(物品, 目标单位, 页 3 = 魔盒, 0xff, 0, {0})，自己找空位并发出 0x18。
//   合成 = 0x20 [1..4 魔盒 id][5 页][6 格][7 原料数 − 1] + 每 5 字节 {物品 id u32, 格字节（低 4 位 x、高 4 位 y）}。
//     真机实测 3 颗 r07 的包长 23 = 8 + 3×5，服务端 0x6e8938–0x6e8b0c 逐项核对、对不上静默丢。
//     [5] / [6] 的含义还没定（页 / 格），先按页 3、格 0 发；diag.c 的「合成读数」行会打出真实值供对照。
//   每轮只补差额：魔盒里已有的本轮原料（含上一轮的产物）不重复搬，凑够就发 0x20。
//
// Rune upgrading (automatic crafting) - implementation. Addresses are offsets in the 3.3.94012 original image.
//
// Original-game facts (code reading + real-device dumps):
//   Runes and gems share one table (gems): rune code r01..r33 = numbers 1..33; gem code g{quality}{kind}, quality
//     c = chipped / f = flawed / s = standard / z = flawless / p = perfect, kind v amethyst b sapphire g emerald
//     r ruby w diamond y topaz; skulls sk{c,f,u,l,z}.
//   Item table = data table +0x15c0 (row count +0x15c8, 0x1c0 per row), +0x80 item code (3 bytes). Class id = row number.
//   Item unit: +4 class id, +8 id, +0xc mode (0 stored / 4 cursor), +0x10 data (+0x55 page 0 inventory / 3 cube /
//     4 stash, +0x9c advanced-stash stack count, +0xb0 next), +0x38 position (+0x10 x, +0x14 y), +0x90 own container.
//   Pick one to the cursor = 0x19 [item id][u32 x][u32 y][u32 page] (17 bytes).
//   Put into a container = original main+0x3bdb10(item, target unit, page 3 = cube, 0xff, 0, {0}); it finds a free cell and sends 0x18 itself.
//   Transmute = 0x20 [1..4 cube id][5 page][6 cell][7 ingredient count - 1] + every 5 bytes {item id u32, cell byte (low 4 bits x, high 4 bits y)}.
//     Measured on device: three r07 runes give a 23-byte packet = 8 + 3x5; the server checks 0x6e8938-0x6e8b0c entry by entry and drops silently on mismatch.
//     The meaning of [5] / [6] is not settled (page / cell); they go out as page 3 / cell 0 for now, and the 「合成读数」(transmute readout) line in diag.c prints the real values.
//   Each round only tops up the shortfall: materials already in the cube (including the previous round's product) are not moved again; once complete, 0x20 goes out.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dm.h"
#include "dm_port.h"
#include "dm_cursor.h"
#include "dm_i18n.h"
#include "dm_runeup.h"
#include <stdarg.h>
#include "../host/front.h"

#define PAGE(d) (*(uint8_t *)((d) + 0x55))
enum { PG_INV = 0, PG_CUBE = 3, PG_STASH = 4 };

static uint8_t *rb(void) { static uint8_t *b; if (!b) for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].name, "main")) b = (uint8_t *)g_mod[i].base; return b; }
static uint64_t player(uint8_t *b) { return ((uint64_t (*)(uint32_t))(b + DA(0x45f9d0)))(*(uint32_t *)(b + DA(0x2d20e4c))); }
static uint64_t unit_any(uint8_t *b, uint32_t id, int type) { return ((uint64_t (*)(uint64_t, uint32_t, uint32_t, uint32_t))(b + DA(0x45f5f0)))((uint64_t)(uintptr_t)(b + DA(0x2d603a0) + type * 0x400), id & 0x7f, id, 4); }
static uint32_t shared_unit_id(uint8_t *b) {   // 共享仓库当前页的单位 id（同 dm_runeword.c） | unit id of the shared stash's current page (same as dm_runeword.c)
    uint64_t m = *(uint64_t *)(b + DA(0x2f05450)), bk = m ? *(uint64_t *)(m + 8) : 0, n = m ? *(uint64_t *)m : 0; if (!bk || !n) return 0;
    const uint64_t key = 0x8d4d18a675312bd4ull; uint64_t node = *(uint64_t *)(bk + 8 * ((n - 1) & 0x1f864eb9001295cdull));
    for (int g = 0; node && g < 64; g++, node = *(uint64_t *)node) if (*(uint64_t *)(node + 8) == key) { uint64_t a1 = *(uint64_t *)(node + 0x10), a2 = a1 ? *(uint64_t *)(a1 + 0x10) : 0; return a2 ? *(uint32_t *)a2 : 0; }
    return 0;
}
static void owners(uint8_t *b, uint64_t pl, uint64_t us[3]) { us[0] = pl; us[1] = ((uint64_t (*)(uint64_t))(b + DA(0x652650)))(pl); uint32_t sid = shared_unit_id(b); us[2] = sid ? unit_any(b, sid, 0) : 0;
    if (!us[2]) us[2] = ((uint64_t (*)(uint64_t))(b + DA(0x652780)))(pl); if (us[2] == us[1] || us[2] == pl) us[2] = 0; }
static uint64_t first_item(uint64_t u) { uint64_t c = u ? *(uint64_t *)(u + 0x90) : 0; return c && *(uint32_t *)c == 0x01020304 ? *(uint64_t *)(c + 0x10) : 0; }
static uint64_t tables(uint8_t *b, uint64_t it) { uint8_t v = *(uint8_t *)(it + 0x1bd); return v >= 1 && v <= 3 ? *(uint64_t *)(b + DA(0x2d64a18) + v * 16) : 0; }
static void send_pkt(uint8_t *b, const uint8_t *p, int n) { ((void (*)(const uint8_t *, int))(b + DA(0x2ceab0)))(p, n); }
static int grid_xy(uint64_t it, int *x, int *y) { uint64_t pp = *(uint64_t *)(it + 0x38); if (!pp) return 0; *x = *(int32_t *)(pp + 0x10); *y = *(int32_t *)(pp + 0x14); return 1; }
static uint32_t item_code(uint8_t *b, uint64_t it) { return ((uint32_t (*)(uint64_t))(b + DA(0x570260)))(it); }
static uint64_t rune_unit_item(uint8_t *b, uint32_t id) {   // 按 id 取物品指针（和 dm_runeword.c 的 unit_item 同一套原版调用） | look an item up by id (same original-game call as dm_runeword.c's unit_item)
    return ((uint64_t (*)(uint64_t, uint32_t, uint32_t, uint32_t))(b + DA(0x45f5f0)))((uint64_t)(uintptr_t)(b + DA(0x2d603a0) + 4 * 0x400), id & 0x7f, id, 4); }
static uint64_t bag_item_of_cls(uint8_t *b, uint64_t pl, int cls) {   // 背包里按类号找一件 | find one item of this class in the bag
    uint64_t inv = pl ? *(uint64_t *)(pl + 0x90) : 0;
    for (uint64_t it = inv && *(uint32_t *)inv == 0x01020304 ? *(uint64_t *)(inv + 0x10) : 0; it; ) {
        uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        if (*(uint32_t *)(it + 0xc) == 0 && PAGE(d) == PG_INV && (int)*(uint32_t *)(it + 4) == cls) return it;
        it = *(uint64_t *)(d + 0xb0); }
    (void)b; return 0;
}
static uint64_t held_item(uint64_t pl) {   // 光标上那件（物品栏 +0x40，模式 4） | the item on the cursor (inventory +0x40, mode 4)
    uint64_t inv = pl ? *(uint64_t *)(pl + 0x90) : 0, h = inv && *(uint32_t *)inv == 0x01020304 ? *(uint64_t *)(inv + 0x40) : 0;
    return h && *(uint32_t *)h == 4 ? h : 0;
}
// 安全诊断：每走一步把步骤号写进文件。崩溃之后读这个文件就知道停在哪。
// 故意不用 signal / backtrace：渲染线程里注册 signal 会让游戏直接崩（吃过一次）。
// Safe diagnostics: write the step number to a file after each step. Read it after a crash to see where it stopped.
// Deliberately no signal / backtrace: registering a signal handler on the render thread kills the game.
// 模拟点一下某个控件：取矩形中心 → 归一化 → dm_touch_set 落一根手指（下一帧抬起）
// Simulate a tap on a widget: take the rect centre, normalise it, drop a finger via dm_touch_set (lifted next frame)
static void tw_trace(const char *fmt, ...) {   // 追加写文件（LOG 会被缓冲吞掉） | append to a file (LOG gets swallowed by buffering)
    FILE *f = fopen("/data/user/0/com.xiaoboluo.d2r.own/files/dm/runeup_widgets.txt", "a"); if (!f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fputc('\n', f); fclose(f);
}
static int tap_widget_center(uint8_t *b, uint64_t root, const char *name) {
    tw_trace("== tap %s：root=%#llx", name, (unsigned long long)root);
    // 完整递归（convert 藏在 BankExpansionLayout 深处，两层扫不到）
    // Full recursion: convert sits deep inside BankExpansionLayout, a two-level scan misses it.
    uint64_t stack[1024]; int sp = 0; stack[sp++] = root;
    uint64_t w = 0;
    while (sp > 0 && !w) {
        uint64_t cur = stack[--sp]; if (!cur) continue;
        const char *nm = (const char *)*(uint64_t *)(cur + 8);
        if (nm && !strcmp(nm, name)) { w = cur; break; }
        uint64_t ch = *(uint64_t *)(cur + 0x58), n = *(uint64_t *)(cur + 0x60);
        if (!ch || n > 256) continue;
        for (uint64_t i = 0; i < n && sp < 1024; i++) { uint64_t c = *(uint64_t *)(ch + 8 * i); if (c) stack[sp++] = c; }
    }
    if (!w) { tw_trace("遍历完没找到 %s（栈上限 1024）", name);
        // 找不到：把全部可见控件名写进文件（LOG 会被 stderr 缓冲吞掉，写文件可靠）
        FILE *f = fopen("/data/user/0/com.xiaoboluo.d2r.own/files/dm/runeup_widgets.txt", "w");
        if (f) {
            int cnt = 0; sp = 0; stack[sp++] = root;
            while (sp > 0) { uint64_t cur = stack[--sp]; if (!cur) continue;
                const char *nm2 = (const char *)*(uint64_t *)(cur + 8);
                if (nm2 && *nm2) { fprintf(f, "%s\n", nm2); cnt++; }
                uint64_t ch2 = *(uint64_t *)(cur + 0x58), n2 = *(uint64_t *)(cur + 0x60);
                if (!ch2 || n2 > 256) continue;
                for (uint64_t i2 = 0; i2 < n2 && sp < 1024; i2++) { uint64_t c2 = *(uint64_t *)(ch2 + 8 * i2); if (c2) stack[sp++] = c2; } }
            fprintf(f, "--- 共 %d 个控件，找的是 %s\n", cnt, name); fclose(f);
        }
        return 0; }
    // 普通控件：位置在 +0x38 指的矩形里；这个「reshape/convert」按钮没有那个指针，
    // 矩形是内联在控件自身的 +0x70（x 低 32 位、y 高 32 位）和 +0x78（宽、高）里。
    // Ordinary widgets keep their rect behind the pointer at +0x38; this convert button has no such pointer --
    // its rect is inline: +0x70 (x in the low 32 bits, y in the high) and +0x78 (width, height).
    int x, y, ww, hh;
    tw_trace("找到控件 w=%#llx，+0x70=%#llx +0x78=%#llx +0x38=%#llx", (unsigned long long)w,
             (unsigned long long)*(uint64_t *)(w + 0x70), (unsigned long long)*(uint64_t *)(w + 0x78), (unsigned long long)*(uint64_t *)(w + 0x38));
    uint64_t pp = *(uint64_t *)(w + 0x38);
    if (pp) { x = *(int32_t *)(pp + 0x10); y = *(int32_t *)(pp + 0x14); ww = *(int32_t *)(pp + 0x18); hh = *(int32_t *)(pp + 0x1c); }
    else { uint64_t xy = *(uint64_t *)(w + 0x70), wh = *(uint64_t *)(w + 0x78);
           x = (int32_t)(xy & 0xffffffffu); y = (int32_t)(xy >> 32);
           ww = (int32_t)(wh & 0xffffffffu); hh = (int32_t)(wh >> 32); }
    if (ww <= 0 || hh <= 0 || ww > 4096 || hh > 4096) { tw_trace("rect 无效 x=%d y=%d w=%d h=%d pp=%#llx", x, y, ww, hh, (unsigned long long)pp); return 0; }
    int cx = x + ww / 2, cy = y + hh / 2;
    // 控件 rect 用的是「面板基准坐标系」1764x1486（不是屏幕像素）。实测：按钮 @589,882 + 116x116，
    // 画面是 1976x900；拿 940/900 会算出 1.04 出界，按 1486 算才是 0.633。
    // Widget rects live in the layout's own 1764x1486 space, not screen pixels: the same button reads
    // 589,882 with a 1976x900 framebuffer, and 940/900 overflows while 940/1486 lands correctly.
    int sw = 1764, sh = 1486; (void)b;
    float fx = (float)cx / (float)sw, fy = (float)cy / (float)sh;
    if (fx < 0 || fx >= 1 || fy < 0 || fy >= 1) {
        tw_trace("超界：中心 (%d,%d) / 画面 %dx%d → %.4f,%.4f（控件 %dx%d @%d,%d）", cx, cy, sw, sh, (double)fx, (double)fy, ww, hh, x, y);
        return 0; }
    dm_touch t = { 0, fx, fy };
    dm_touch_set(&t, 1);
    tw_trace("点中：%dx%d @%d,%d → 归一化 %.4f,%.4f（画面 %dx%d）", ww, hh, x, y, (double)fx, (double)fy, sw, sh);
    return 1;
}
static void dump_pkt(const uint8_t *pk, int n) {   // 把要发的包写进文件（崩溃也不丢） | write the outgoing packet to a file so a crash cannot swallow it
    FILE *f = fopen("/data/user/0/com.xiaoboluo.d2r.own/files/dm/runeup_pkt.txt", "w"); if (!f) return;
    for (int i = 0; i < n; i++) fprintf(f, "%02x ", pk[i]);
    fprintf(f, "\n长 %d\n", n); fclose(f);
}
static void step_note(int n) {
    const char *p = "/data/user/0/com.xiaoboluo.d2r.own/files/dm/runeup_step.txt";
    FILE *f = fopen(p, "w"); if (!f) return;
    fprintf(f, "%d\n", n); fclose(f);
}
void dm_pouch_notice(const char *text);
static void log_flush(void) { fflush(stderr); }   // 宿主提示通道（dm_pouch.c） | host notice channel (dm_pouch.c)
static void rune_name(uint8_t *b, uint64_t t, int no, char *out, size_t n);   // 定义在文件末尾，这里先声明 | defined at the end of the file
static const char *loc_key(uint8_t *b, const char *code) { struct { const char *p; uint64_t k; } q = { code, 3 }; const char *s = ((const char *(*)(void *))(b + DA(0x7f5630)))(&q); return s && *s ? s : code; }

// ---------- 配方表（原版 gems 表的符文升级段） ----------
// 目标号 → {原料号, 原料数, 宝石码}；1 号没有配方（El 只能掉）
// target -> {source number, source count, gem code}; number 1 has no recipe (El only drops)
typedef struct { uint8_t from, n; char gem[4]; } recipe_t;
static const recipe_t RCP[34] = {
    [2] = { 1, 3, "" }, [3] = { 2, 3, "" }, [4] = { 3, 3, "" }, [5] = { 4, 3, "" }, [6] = { 5, 3, "" },
    [7] = { 6, 3, "" }, [8] = { 7, 3, "" }, [9] = { 8, 3, "" }, [10] = { 9, 3, "" },            // El→Thul：3 个同号 | 3 of a kind
    [11] = { 10, 3, "gcy" }, [12] = { 11, 3, "gcv" }, [13] = { 12, 3, "gcb" }, [14] = { 13, 3, "gcr" },
    [15] = { 14, 3, "gcg" }, [16] = { 15, 3, "gcw" },                                          // Thul→Pul：3 个 + 碎裂宝石 | 3 plus a chipped gem
    [17] = { 16, 3, "gfy" }, [18] = { 17, 3, "gfv" }, [19] = { 18, 3, "gfb" }, [20] = { 19, 3, "gfr" },
    [21] = { 20, 3, "gfg" },                                                                   // Lum→Um：3 个 + 裂开的宝石 | 3 plus a flawed gem
    [22] = { 21, 2, "gfw" }, [23] = { 22, 2, "gsy" }, [24] = { 23, 2, "gsv" }, [25] = { 24, 2, "gsb" },
    [26] = { 25, 2, "gsr" }, [27] = { 26, 2, "gsg" }, [28] = { 27, 2, "gsw" },                  // Pul→Lo：2 个 + 普通宝石 | 2 plus a standard gem
    [29] = { 28, 2, "gly" }, [30] = { 29, 2, "gzv" }, [31] = { 30, 2, "glb" }, [32] = { 31, 2, "glr" },
    [33] = { 32, 2, "glg" },                                                                    // Sur→Zod：2 个 + 无瑕宝石 | 2 plus a flawless gem
};

// ---------- 码 → 类号（首次用到时扫一遍物品表） ----------
static int g_cls_rune[34];
static int g_cls_gem[40]; static char g_gem_code[40][4]; static int g_cls_gem_n;
static uint64_t g_tbl_seen;

static int cls_of_code(uint64_t t, const char *code) {
    uint64_t ir = t ? *(uint64_t *)(t + 0x15c0) : 0; uint32_t in = t ? *(uint32_t *)(t + 0x15c8) : 0; if (!ir) return 0;
    for (uint32_t i = 0; i < in; i++) if (!memcmp((const void *)(ir + (uint64_t)i * 0x1c0 + 0x80), code, 3)) return (int)i;
    return 0;
}
static void build_cls_cache(uint8_t *b, uint64_t t) {
    (void)b; if (!t || g_tbl_seen == t) return;
    memset(g_cls_rune, 0, sizeof g_cls_rune); memset(g_cls_gem, 0, sizeof g_cls_gem); g_cls_gem_n = 0;
    for (int i = 1; i <= 33; i++) { char c[4] = { 'r', (char)('0' + i / 10), (char)('0' + i % 10), 0 }; g_cls_rune[i] = cls_of_code(t, c); }
    for (int i = 2; i <= 33; i++) { const char *g = RCP[i].gem; if (!g[0]) continue; int have = 0;
        for (int k = 0; k < g_cls_gem_n; k++) if (!memcmp(g_gem_code[k], g, 3)) { have = 1; break; }
        if (!have && g_cls_gem_n < 40) { memcpy(g_gem_code[g_cls_gem_n], g, 4); g_cls_gem[g_cls_gem_n] = cls_of_code(t, g); g_cls_gem_n++; } }
    g_tbl_seen = t;
    LOG("符文升级：类号表建好（1 号=%d、2 号=%d、33 号=%d；%d 种宝石）", g_cls_rune[1], g_cls_rune[2], g_cls_rune[33], g_cls_gem_n);
}
static int gem_idx(const char *code) { for (int k = 0; k < g_cls_gem_n; k++) if (!memcmp(g_gem_code[k], code, 3)) return k; return -1; }
int dm_runeup_rune_no(int cls) {
    uint8_t *b = rb(); if (!b) return 0; uint64_t pl = player(b); uint64_t it = pl ? first_item(pl) : 0; if (!it) return 0;
    build_cls_cache(b, tables(b, it));
    for (int i = 1; i <= 33; i++) if (g_cls_rune[i] == cls) return i;
    return 0;
}

// ---------- 库存 ----------
typedef struct { int rune[34]; int gem[40]; } inv_t;
static void scan_inv(uint8_t *b, uint64_t pl, inv_t *v) {   // 只算现在拿得到的：背包 / 魔盒 / 个人储藏箱（箱开着）/ 高级仓库成叠 / 共享仓库 | only what is reachable now
    memset(v, 0, sizeof *v); if (!pl) return;
    int stash_open = *(uint8_t *)(b + DA(0x2d5ff60)) != 0; uint64_t us[3]; owners(b, pl, us);
    for (int o = 0; o < 3; o++) for (uint64_t it = first_item(us[o]); it; ) { uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        if (*(uint32_t *)(it + 0xc) == 0) { int pg = PAGE(d), st = *(uint8_t *)(d + 0x9c);
            if (o || pg == PG_INV || pg == PG_CUBE || (pg == PG_STASH && stash_open)) {
                int cls = (int)*(uint32_t *)(it + 4), cnt = st ? st : 1;
                for (int i = 1; i <= 33; i++) if (g_cls_rune[i] == cls) { v->rune[i] += cnt; break; }
                for (int k = 0; k < g_cls_gem_n; k++) if (g_cls_gem[k] == cls) { v->gem[k] += cnt; break; } } }
        it = *(uint64_t *)(d + 0xb0); }
}

// ---------- 计划 ----------
typedef struct { int craft[34]; int need_gem[40]; int short_rune, short_cnt, short_gem; } plan_t;
static int make_plan(uint8_t *b, uint64_t t, int to, plan_t *p) {
    step_note(33);
    memset(p, 0, sizeof *p); p->short_rune = -1; p->short_gem = -1;
    build_cls_cache(b, t);   // 必须先建符文类号缓存，否则 scan_inv 数出来全是 0 → 任何合成都报「缺料」 | must build the rune class cache first, otherwise scan_inv counts zero and every craft claims it lacks materials
    if (to < 1 || to > 33) return 1;
    step_note(34);
    uint64_t pl2 = player(b); step_note(35);
    inv_t have; scan_inv(b, pl2, &have);
    step_note(36);
    int need[34]; memset(need, 0, sizeof need); need[to] = 1;
    // 目标号「无条件造一颗」：不扣它自己的现货。语义是「消耗下层料换一颗新的」，
    // 而不是「缺了才补」——否则仓库里躺着同号符文时，点下去会被判成「材料不够」。
    // The target number is always crafted once, ignoring stock of that same rune: the intent is
    // "spend the lower runes to make a new one", not "top up a shortage" -- otherwise having one in
    // the stash made the click fail with "not enough materials".
    if (!RCP[to].from) { p->short_rune = to; p->short_cnt = 1; return 1; }
    p->craft[to] = 1;
    need[to - 1] += RCP[to].n;
    if (RCP[to].gem[0]) { int gi = gem_idx(RCP[to].gem); if (gi >= 0) p->need_gem[gi] += 1; }
    for (int i = to - 1; i >= 2; i--) {
        int d = need[i] - have.rune[i]; if (d < 0) d = 0;
        p->craft[i] = d;
        if (!d) continue;
        if (!RCP[i].from) { p->short_rune = i; p->short_cnt = d; return 1; }
        need[i - 1] += d * RCP[i].n;
        if (RCP[i].gem[0]) { int gi = gem_idx(RCP[i].gem); if (gi >= 0) p->need_gem[gi] += d; }
    }
    step_note(37);
    if (need[1] > have.rune[1]) { p->short_rune = 1; p->short_cnt = need[1] - have.rune[1]; }
    step_note(38);
    for (int k = 0; k < g_cls_gem_n && k < 40; k++) if (p->need_gem[k] > have.gem[k]) { p->short_gem = k; p->short_cnt = p->need_gem[k] - have.gem[k]; }
    step_note(39);
    if (p->short_rune >= 0) LOG("符文升级：造 %d 号失败 → 缺 %d 号 ×%d（现货 %d）；各层 need/have：%d/%d %d/%d %d/%d %d/%d",
        to, p->short_rune, p->short_cnt, p->short_rune >= 1 && p->short_rune <= 33 ? have.rune[p->short_rune] : -1,
        need[to], have.rune[to], to > 1 ? need[to-1] : 0, to > 1 ? have.rune[to-1] : 0,
        to > 2 ? need[to-2] : 0, to > 2 ? have.rune[to-2] : 0, to > 3 ? need[to-3] : 0, to > 3 ? have.rune[to-3] : 0);
    if (p->short_gem >= 0) LOG("符文升级：造 %d 号失败 → 缺宝石 %s ×%d（现货 %d）", to,
        p->short_gem < g_cls_gem_n ? g_gem_code[p->short_gem] : "?", p->short_cnt,
        p->short_gem < 40 ? have.gem[p->short_gem] : -1);
    return (p->short_rune >= 0 || p->short_gem >= 0) ? 1 : 0;
}

// ---------- 魔盒 ----------
static uint64_t find_cube(uint8_t *b, uint64_t pl, uint32_t *id) {
    *id = 0; uint64_t it = first_item(pl);
    for (int c = 0; it && c < 400; c++) { uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        uint32_t cd = item_code(b, it); if (!memcmp(&cd, "box", 3)) { *id = *(uint32_t *)(it + 8); return it; }
        it = *(uint64_t *)(d + 0xb0); }
    return 0;
}
static int cube_others(uint8_t *b, uint64_t pl) {   // 魔盒里非符文 / 非宝石的件数（别的配方材料会把这次合成抢走） | count of non-rune/non-gem items in the cube
    int n = 0; uint64_t it = first_item(pl);
    for (int c = 0; it && c < 400; c++) { uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        if (PAGE(d) == PG_CUBE) { uint32_t cd = item_code(b, it); const char *s = (const char *)&cd;
            int is_rune = s[0] == 'r' && s[1] >= '0' && s[1] <= '9';
            int is_gem = (s[0] == 'g' && strchr("cfszp", s[1])) || (s[0] == 's' && s[1] == 'k');
            if (!is_rune && !is_gem) n++; }
        it = *(uint64_t *)(d + 0xb0); }
    return n;
}
static uint64_t cube_item_of_cls(uint8_t *b, uint64_t pl, int cls) {   // 魔盒里这类号的那一件（搬回背包用） | the one item of this class inside the cube (used to move it back out)
    uint64_t it = first_item(pl);
    for (int c = 0; it && c < 400; c++) { uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        if (PAGE(d) == PG_CUBE && (int)*(uint32_t *)(it + 4) == cls) return it;
        it = *(uint64_t *)(d + 0xb0); }
    (void)b; return 0;
}
static int cube_of_cls(uint8_t *b, uint64_t pl, int cls) {   // 魔盒里这类号有几件 | how many of this class the cube holds
    int n = 0; uint64_t it = first_item(pl);
    for (int c = 0; it && c < 400; c++) { uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        if (PAGE(d) == PG_CUBE && (int)*(uint32_t *)(it + 4) == cls) n++;
        it = *(uint64_t *)(d + 0xb0); }
    return n;
}

// ---------- 挑一颗料（不在魔盒里的） ----------
// kind: 0 格子（背包 / 个人储藏箱）/ 1 共享仓库 / 2 高级仓库成叠
static int pick_material(uint8_t *b, uint64_t pl, int cls, int *kind, int *page, int *x, int *y, uint32_t *id) {
    int stash_open = *(uint8_t *)(b + DA(0x2d5ff60)) != 0; uint64_t us[3]; owners(b, pl, us);
    for (int rank = 0; rank < 4; rank++) for (int o = 0; o < 3; o++) for (uint64_t it = first_item(us[o]); it; ) { uint64_t d = *(uint64_t *)(it + 0x10); if (!d) break;
        if ((int)*(uint32_t *)(it + 4) == cls && *(uint32_t *)(it + 0xc) == 0) {
            int pg = PAGE(d), st = *(uint8_t *)(d + 0x9c), r = -1;
            if (o == 0 && pg == PG_INV) r = 0;
            else if (o == 0 && pg == PG_STASH && stash_open) r = 1;
            else if (st && o == 0) r = 2;
            else if (o) r = 3;
            if (r == rank) { *kind = st ? 2 : o ? 1 : 0; *page = pg; *id = *(uint32_t *)(it + 8); grid_xy(it, x, y); return 1; } }
        it = *(uint64_t *)(d + 0xb0); }
    return 0;
}

// ---------- 状态机 ----------
// st: 1 = 备料（凑够就发 0x20）/ 2 = 等光标 / 5 = 等结果
typedef struct {
    int st, to, m, want_rune, want_gem, wait;
    uint32_t cube;
    uint32_t pid;   // 正在搬的这一件 | the piece being moved
} job_t;
static job_t g_up;
int dm_runeup_busy(void) { return g_up.st != 0; }

static uint64_t up_tables(uint8_t *b, uint64_t pl) { uint64_t it = pl ? first_item(pl) : 0; return it ? tables(b, it) : 0; }

static void up_fail(const char *why) {
    if (g_up.st) { LOG("【红】符文升级：停（%s；造到 %d 号，目标 %d 号）", why, g_up.m, g_up.to);
        char line[200]; snprintf(line, sizeof line, "符文合成停了：%s", why); dm_pouch_notice(line); }
    g_up.st = 0;
}

void dm_runeup_pump(void) {
    if (!g_up.st) return;
    uint8_t *b = rb(); if (!b) { g_up.st = 0; return; }
    // 面板被关掉就立刻中止，不再碰物品链表 —— 2.3.0 起点空白处就能关面板，
    // 合成途中面板一关，后面的 find_cube / 物品指针全成了野指针，直接崩进程。
    // Abort as soon as the panel is gone instead of touching the item list: since 2.3.0 a tap on empty
    // space closes the panel, and carrying on with find_cube / item pointers then reads freed memory.
    if (!*(uint8_t *)(b + DA(0x2d5ff60))) { up_fail("面板关了，合成中止"); return; }
    uint64_t pl = player(b); if (!pl) { up_fail("没有玩家"); return; }
    uint64_t cube_it = find_cube(b, pl, &g_up.cube); if (!cube_it) { up_fail("魔盒不在身上"); return; }
    build_cls_cache(b, tables(b, cube_it));
    int cls_from = g_cls_rune[RCP[g_up.m].from];
    int gi = RCP[g_up.m].gem[0] ? gem_idx(RCP[g_up.m].gem) : -1;
    int cls_gem = gi >= 0 ? g_cls_gem[gi] : 0;

    step_note(40 + g_up.st);
    if (g_up.st == 2) {   // 等光标拿到 → 放进魔盒 | wait for the cursor, then put it into the cube
        // 成叠取件（0x39d724）落的是背包，不是光标；光标没有就按 id 去背包里找。
        // 之前只等光标，于是「3 颗都到了背包但一颗也放不进魔盒」，最后报拿料超时。
        // A stacked pickup (0x39d724) lands in the bag, not on the cursor, so fall back to a lookup by id.
        // 批量取件会在背包里生成多个新 id，所以按类号找任意一颗来搬，不再死认 g_up.pid。
        // A bulk pickup creates brand-new ids in the bag, so locate any rune of this class instead of the original id.
        uint64_t h = held_item(pl);
        if (!h || (int)*(uint32_t *)(h + 4) != cls_from) h = bag_item_of_cls(b, pl, cls_from);
        if (!h) { if (++g_up.wait > 120) up_fail("拿料超时"); return; }
        typedef int (*putfn)(uint64_t, uint64_t, int, int, int, void *);
        uint64_t out[4] = {0, 0, 0, 0}; int r = ((putfn)(b + DA(0x3bdb10)))(h, pl, PG_CUBE, 0xff, 0, out) & 1;
        LOG("符文升级：%u 放进魔盒 → %s", g_up.pid, r ? "已放" : "放不下");
        if (!r) { up_fail("魔盒放不下"); return; }
        g_up.st = 1; g_up.wait = 0; return;
    }

    if (g_up.st == 1) {
        step_note(411);
        int have_r = cube_of_cls(b, pl, cls_from), have_g = gi >= 0 ? cube_of_cls(b, pl, cls_gem) : 0;
        step_note(412);
        if (have_r < g_up.want_rune || have_g < g_up.want_gem) {   // 还缺 → 再搬一件 | still short -> move one more piece
            int cls = have_r < g_up.want_rune ? cls_from : cls_gem;
            int kind = 0, page = 0, x = 0, y = 0; uint32_t id = 0;
            step_note(413);
            if (!pick_material(b, pl, cls, &kind, &page, &x, &y, &id)) { up_fail("库存里挑不到料了"); return; }
            step_note(414);
            // kind 2 = 高级仓库里的成叠符文：走同一条 0x19 取件包，服务端会从叠里拆一颗出来。
            // 之前这里直接报「成叠来源未支持」，而玩家的小号符文几乎都在成叠里，所以永远合不动。
            // kind 2 = a stacked rune in the advanced stash: use the same 0x19 pickup packet; the server takes one off the stack.
            // It used to bail out with "stacked source unsupported", and since small runes almost always sit in stacks, crafting never worked.
            if (kind == 2) {   // 成叠：用原版「取 n 件到背包」一次拿够（0x63 去向 1），省掉光标那一跳
                // dm_actions.c 里实测过：main+0x39d9e0(格控件, _, 模式 0, 件数) → 子操作 2、去向 1、带件数
                // Stacked: use the original "take n into the inventory" call to grab the whole shortfall in one go,
                // skipping the cursor hop entirely (measured working in dm_actions.c: main+0x39d9e0(widget, _, 0, count)).
                uint64_t r = rune_unit_item(b, id);
                if (!r) { LOG("【红】符文升级：成叠里找不到 id %u", id); up_fail("成叠里找不到那件"); return; }
                int take = g_up.want_rune - have_r; if (take < 1) take = 1; if (take > 9) take = 9;
                static uint64_t fake[0x620 / 8]; memset(fake, 0, sizeof fake); fake[0x608 / 8] = r;
                step_note(415);
                ((void (*)(void *, int, int, int))(b + DA(0x39d9e0)))(fake, 0, 0, take);
                step_note(416);
                LOG("符文升级：成叠取 %d 件到背包（%d 号 id %u）", take, RCP[g_up.m].from, id);
                g_up.pid = id; g_up.st = 2; g_up.wait = 0; return; }
            uint8_t p[17]; memset(p, 0, sizeof p); p[0] = 0x19;
            uint32_t v[4] = { id, (uint32_t)x, (uint32_t)y, (uint32_t)page }; memcpy(p + 1, v, 16); send_pkt(b, p, 17);
            g_up.pid = id;
            LOG("符文升级：搬料 id %u（%d,%d 页 %d）→ 魔盒里符文 %d/%d、宝石 %d/%d", id, x, y, page, have_r, g_up.want_rune, have_g, g_up.want_gem);
            g_up.st = 2; g_up.wait = 0; return;
        }
        // 料齐 → 发 0x20 | materials complete -> send 0x20
        step_note(4121);
        // 料齐 → 不自己拼 0x20，改成模拟点游戏自己的「重塑」按钮（convert）。
        // 自己拼的包能到服务端（合成读数有记录），但服务端从不执行配方；点按钮走的是原版完整流程。
        // Materials ready -> do not hand-roll 0x20; simulate a tap on the game's own Transmute button (convert) instead.
        // Our hand-built packet reaches the server (the readout logs it) but the recipe is never applied; the button goes through the original flow.
        if (!dm_ui_tap_widget("convert")) { up_fail("找不到重塑按钮"); return; }
        g_up.st = 6; g_up.wait = 0; return;
    }

    if (g_up.st == 6) { step_note(46);   // 悬停之后一帧再按下 | press one frame after hovering
        dm_ui_tap_widget_press();
        g_up.st = 7; g_up.wait = 0; return; }

    if (g_up.st == 7) { step_note(47);   // 再一帧抬起，游戏才认一次完整点击 | release a frame later so the game sees one full click
        dm_ui_tap_widget_end();
        g_up.st = 5; g_up.wait = 0; return; }

    if (g_up.st == 5) { step_note(45);   // 等结果：产物出现 = 成了 | wait: the product showing up means it worked
        if (++g_up.wait > 200) { up_fail("发合成后 3 秒魔盒没变"); return; }
        if (g_up.wait < 5) return;
        if (cube_of_cls(b, pl, g_cls_rune[g_up.m]) < 1) return;
        LOG("符文升级：造出 1 颗 %d 号（魔盒里 %d 颗）", g_up.m, cube_of_cls(b, pl, g_cls_rune[g_up.m]));
        inv_t v; scan_inv(b, pl, &v);
        if (v.rune[g_up.to] >= 1) { LOG("符文升级：%d 号到手，收工", g_up.to);
            // 产物：0x19 拿到光标 → 收进背包 → 交给自动收（储藏箱旁直接进珍宝匣的符文页）
            // Product: 0x19 onto the cursor -> into the inventory -> auto-stow (straight into the trove's rune page at the stash)
            g_up.st = 8; g_up.wait = 0;
            { char rn[64] = ""; rune_name(b, tables(b, cube_it), g_up.to, rn, sizeof rn); char line[200]; snprintf(line, sizeof line, "符文合成完成：%s", rn); dm_pouch_notice(line); } return; }
        plan_t p; if (make_plan(b, tables(b, cube_it), g_up.to, &p)) { up_fail("材料不够了"); return; }
        int next = 0; for (int i = 2; i <= g_up.to; i++) if (p.craft[i] > 0) { next = i; break; }
        if (!next) { up_fail("计划里没有可造的号"); return; }
        g_up.m = next; g_up.want_rune = RCP[next].n; g_up.want_gem = RCP[next].gem[0] ? 1 : 0;
        g_up.st = 1; g_up.wait = 0;
        LOG("符文升级：下一轮造 %d 号（%d 颗 %d 号%s）", next, g_up.want_rune, RCP[next].from, g_up.want_gem ? " + 宝石" : "");
        return;
    }

    if (g_up.st == 8) {   // 产物从魔盒拿到光标 | pick the product out of the cube onto the cursor
        if (++g_up.wait < 4) return;
        uint64_t prod = cube_item_of_cls(b, pl, g_cls_rune[g_up.to]);
        if (!prod) { LOG("【红】符文升级：魔盒里找不到产物 %d 号", g_up.to); g_up.st = 0; return; }
        uint64_t pp = *(uint64_t *)(prod + 0x38);
        int x = pp ? *(int32_t *)(pp + 0x10) : 0, y = pp ? *(int32_t *)(pp + 0x14) : 0;
        uint32_t id = *(uint32_t *)(prod + 8);
        uint8_t p[17]; memset(p, 0, sizeof p); p[0] = 0x19;
        uint32_t v[4] = { id, (uint32_t)x, (uint32_t)y, (uint32_t)PG_CUBE }; memcpy(p + 1, v, 16); send_pkt(b, p, 17);
        LOG("符文升级：产物 %d 号（id %u，%d,%d 页 %d）拿到光标", g_up.to, id, x, y, PG_CUBE);
        g_up.st = 9; g_up.wait = 0; return;
    }
    if (g_up.st == 9) {   // 光标那件收进背包（原版「手上有物品按返回」那一步） | stow the cursor item into the inventory (what the original game does on Back while holding an item)
        void dm_held_stow(void); int dm_held_stow_result(void);
        if (g_up.wait == 0) { dm_held_stow(); g_up.wait = 1; return; }
        int r = dm_held_stow_result();
        if (r < 0) { if (++g_up.wait > 240) { LOG("【红】符文升级：产物 %d 号收不进背包（超时）", g_up.to); g_up.st = 0; } return; }
        if (r == 0) { LOG("【红】符文升级：产物 %d 号收不进背包（背包满？）", g_up.to); g_up.st = 0; return; }
        LOG("符文升级：产物 %d 号已收进背包", g_up.to); g_up.st = 10; g_up.wait = 0; return;
    }
    if (g_up.st == 10) {   // 产物已在背包：缺省就停在这（玩家双击一下进珍宝匣）；DM_RUNE_ABSORB=1 才自动走 0x63
        // The product is in the bag: stop here by default (the player double-taps it into the trove); only with
        // DM_RUNE_ABSORB=1 does it go through 0x63 automatically -- that call crashed the game once
        // (Break at dm_pouch_srv_tick+0x620 right after handing the fresh item to move-to-stash), so it is off by default
        static int absorb_on = -1; if (absorb_on < 0) { const char *e = getenv("DM_RUNE_ABSORB"); absorb_on = e && *e && strcmp(e, "0") != 0; }
        if (!absorb_on) { LOG("符文升级：%d 号产物已放进背包（双击进珍宝匣）", g_up.to); g_up.st = 0; return; }
        void dm_pouch_absorb(uint32_t id);
        if (++g_up.wait < 6) return;
        uint64_t prod = bag_item_of_cls(b, pl, g_cls_rune[g_up.to]);
        if (prod) { uint32_t id = *(uint32_t *)(prod + 8); dm_pouch_absorb(id); LOG("符文升级：%d 号产物（id %u）交给自动收 → 珍宝匣", g_up.to, id); g_up.st = 0; return; }
        if (g_up.wait > 240) { LOG("【红】符文升级：产物 %d 号没回到背包（4 秒）", g_up.to); g_up.st = 0; }
        return;
    }
    g_up.st = 0;
}

int dm_runeup_check(int rune_no, char *why, int cap) {
    uint8_t *b = rb(); if (!b) return 1; uint64_t pl = player(b); if (!pl) return 1;
    uint64_t t = up_tables(b, pl); build_cls_cache(b, t);
    plan_t p; if (!make_plan(b, t, rune_no, &p)) { if (why && cap > 0) why[0] = 0; return 0; }
    if (why && cap > 0) {
        char a[128] = "", c[128] = "";
        if (p.short_rune >= 0) { char c2[4] = { 'r', (char)('0' + p.short_rune / 10), (char)('0' + p.short_rune % 10), 0 };
            snprintf(a, sizeof a, dm_ui("dmRwNeedRune"), loc_key(b, c2), p.short_cnt); }
        if (p.short_gem >= 0) snprintf(c, sizeof c, dm_ui("dmRwNeedGem"), loc_key(b, g_gem_code[p.short_gem]), p.short_cnt);
        snprintf(why, cap, "%s%s%s", a, a[0] && c[0] ? " / " : "", c);
    }
    return 1;
}

int dm_runeup_start(int rune_no, char *why, int cap) {
    uint8_t *b = rb(); if (!b) return 1; uint64_t pl = player(b); if (!pl) return 1;
    LOG("符文升级：v4-force-craft 进入 start（%d 号）", rune_no);   // 标记：确认手机跑的是这一版 | marker to confirm the phone really runs this build
    step_note(30);
    uint32_t cid = 0; uint64_t cube = find_cube(b, pl, &cid); step_note(31); if (!cube) { if (why) snprintf(why, cap, "%s", dm_ui("dmRwNoCube")); return 1; }
    build_cls_cache(b, tables(b, cube));
    if (cube_others(b, pl)) { if (why) snprintf(why, cap, "%s", dm_ui("dmRwCubeBusy")); return 1; }
    step_note(32);
    plan_t p; if (make_plan(b, tables(b, cube), rune_no, &p)) { if (why) snprintf(why, cap, "%s", dm_ui("dmRwNoMat")); return 1; }
    memset(&g_up, 0, sizeof g_up); g_up.to = rune_no; g_up.cube = cid;
    int first = 0; for (int i = 2; i <= rune_no; i++) if (p.craft[i] > 0) { first = i; break; }
    if (!first) { if (why) snprintf(why, cap, "%s", dm_ui("dmRwNoMat")); return 1; }
    g_up.m = first; g_up.want_rune = RCP[first].n; g_up.want_gem = RCP[first].gem[0] ? 1 : 0; g_up.st = 1; g_up.wait = 0;
    LOG("符文升级：开始补 %d 号（第一轮造 %d 号，要 %d 颗 %d 号%s，魔盒 id%u）", rune_no, first, g_up.want_rune, RCP[first].from, g_up.want_gem ? " + 宝石" : "", cid);
    return 0;
}


static void rune_name(uint8_t *b, uint64_t t, int no, char *out, size_t n) {   // 符文名（原版串） | rune name (original game string)
    out[0] = 0; if (no < 1 || no > 33 || !t) return;
    uint64_t ir = *(uint64_t *)(t + 0x15c0); uint32_t in = *(uint32_t *)(t + 0x15c8); int cls = g_cls_rune[no];
    if (!ir || cls < 0 || (uint32_t)cls >= in) return;
    const char *c = (const char *)(ir + (uint64_t)cls * 0x1c0 + 0x80);
    struct { const char *p; uint64_t k; } q = { c, 3 }; const char *s = ((const char *(*)(void *))(b + DA(0x7f5630)))(&q);
    snprintf(out, n, "%s", s && *s ? s : c);
}

// ---------- 符文页空格：点一下记下、点第二下开始合成 ----------
// Rune page empty cell: first tap arms it, the second tap starts crafting
static int g_tap_no;
int dm_runeup_empty(int rune_no) {   // 这一号在手上/囊里/仓库一颗都没有（=符文页那格是空的） | no rune of this number anywhere reachable (= that page cell is empty)
    uint8_t *b = rb(); if (!b || rune_no < 1 || rune_no > 33) return 0;
    uint64_t pl = player(b); if (!pl) return 0;
    build_cls_cache(b, up_tables(b, pl));
    inv_t v; scan_inv(b, pl, &v);
    return v.rune[rune_no] == 0;
}
int dm_runeup_tap_empty(int rune_no) {   // 返回 1 = 这一下吃掉（第一次提示 / 开始合成 / 正在跑） | 1 = swallow this tap
    uint8_t *b = rb(); if (!b) return 0;
    if (g_up.st) { LOG("符文升级：合成还在跑，这次点击不动"); return 1; }
    char rn[64] = ""; uint64_t pl = player(b), t = pl ? up_tables(b, pl) : 0;
    rune_name(b, t, rune_no, rn, sizeof rn);
    if (g_tap_no != rune_no) {
        g_tap_no = rune_no;
        LOG("符文升级：点了空格 %d 号（%s）→ 记下，再点一次就开始合成", rune_no, rn);
        { char line[200]; snprintf(line, sizeof line, "再点一次合成 %s", rn); dm_pouch_notice(line); }
        return 1; }
    g_tap_no = 0;
    char why[200] = "";
    int r = dm_runeup_start(rune_no, why, sizeof why);
    LOG("%s符文升级：点空格 %d 号（%s）→ %s", r ? "【红】" : "", rune_no, rn, r ? why : "开始合成");
    { char line[240]; snprintf(line, sizeof line, r ? "符文合成没开始：%s" : "开始合成 %s", r ? why : rn); dm_pouch_notice(line); }
    return 1;
}

// 符文合成按钮用：从 2 号往上逐号算「还能合几个」，只写 >0 的号（缺的号不列，列表短）
// For the rune-craft button: from No.2 upward, how many of each can still be made; only numbers with >0 are written (missing ones are left out, keeping the list short)
void dm_runeup_list_text(char *out, int cap) {
    out[0] = 0; uint8_t *b = rb(); if (!b || cap < 8) return;
    uint64_t pl = player(b); if (!pl) return;
    build_cls_cache(b, up_tables(b, pl));
    inv_t v; scan_inv(b, pl, &v);
    int gem[40]; for (int k = 0; k < g_cls_gem_n && k < 40; k++) gem[k] = v.gem[k];
    int n = 0; char rn[64];
    for (int no = 2; no <= 33; no++) {
        int need = RCP[no].n, from = RCP[no].from, cnt = v.rune[from] / need;
        if (RCP[no].gem[0]) { int gi = gem_idx(RCP[no].gem); if (gi >= 0 && gem[gi] < cnt) cnt = gem[gi]; }
        if (cnt <= 0) continue;
        v.rune[from] -= cnt * need; v.rune[no] += cnt;
        if (RCP[no].gem[0]) { int gi = gem_idx(RCP[no].gem); if (gi >= 0) gem[gi] -= cnt; }
        rune_name(b, up_tables(b, pl), no, rn, sizeof rn);
        n += snprintf(out + n, cap - n, "%s%s ×%d", n ? "  " : "", rn, cnt);
        if (n >= cap - 16) break;
    }
    if (!n) snprintf(out, cap, "%s", dm_ui("dmRwNoMat"));
}

// 符文合成弹框用：每号「还能合几个」，只回 >0 的；返回条数（最多 max 条）
// For the rune-craft popup: how many of each rune number can still be made; only >0 entries; returns the count (at most max)
int dm_runeup_list(int *no_out, int *cnt_out, int max) {
    step_note(10);
    uint8_t *b = rb(); if (!b || !no_out || !cnt_out || max < 1) return 0;
    step_note(11);
    uint64_t pl = player(b); if (!pl) return 0;
    step_note(12);
    build_cls_cache(b, up_tables(b, pl));
    step_note(13);
    inv_t v; scan_inv(b, pl, &v);
    step_note(14);
    int n = 0;
    for (int no = 2; no <= 33 && n < max; no++) {
        if (!RCP[no].from) continue;
        // 和 make_plan 完全同一套：目标号无条件造一颗（不吃它自己的现货），下层逐层算缺口。
        // 需求按「一颗」展开，各层现货 / 需求取最小值 = 最多能合几颗。
        // Exactly the same shape as make_plan: the target is always crafted once (its own stock is not spent);
        // lower layers only demand the deficit. Requirement expanded for one rune; min of stock/requirement = how many fit.
        int need[34]; memset(need, 0, sizeof need); need[no] = 1;
        need[no - 1] += RCP[no].n;
        if (RCP[no].gem[0]) { int gi = gem_idx(RCP[no].gem); if (gi < 0 || v.gem[gi] < 1) continue; }
        int bad = 0;
        for (int i = no - 1; i >= 2; i--) {
            if (!need[i]) continue;
            int def = need[i] - v.rune[i]; if (def < 0) def = 0;
            if (!def) continue;
            if (!RCP[i].from) { bad = 1; break; }   // 这一层补不出来（已经是底层符文且现货不够） | cannot be produced at all
            need[i - 1] += def * RCP[i].n;
            if (RCP[i].gem[0]) { int gi = gem_idx(RCP[i].gem); if (gi < 0 || v.gem[gi] < 1) { bad = 1; break; } }
        }
        if (bad) continue;
        int cnt = 9999;
        for (int i = 1; i < no; i++) { if (!need[i]) continue; int q = v.rune[i] / need[i]; if (q < cnt) cnt = q; }
        // 宝石：一颗这颗要的那颗宝石必须有（中间层的宝石已在上面的循环里挡掉了）
        if (cnt < 1) continue;
        no_out[n] = no; cnt_out[n] = cnt; n++;
    }
    return n;
}
