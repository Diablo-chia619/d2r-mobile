// 怪物伤害飘字后端：把「一次掉血」变成归一化屏幕坐标存进环形缓冲，前端每帧取走自己画。
// Monster damage-number back end: turn one life drop into a normalized screen position in a ring buffer; the front
// end copies them every frame and draws.
#include "dm_dmg.h"
#include <pthread.h>
#include <string.h>
#include <time.h>

static dm_dmg_ev g_ev[DM_DMG_SLOTS];
static int g_slot;                       // 下一个要写的槽（只在游戏线程写） | next slot to write (game thread only)
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

int64_t dm_dmg_now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// 游戏线程（diag.c 的 dmg_poll_tick，服务端拍）调：坐标已经由它用游戏自己的「单位 → 屏幕」投影好了，本函数只做定点换算与入队。
// dmg_fixed 是伤害的 1/256 定点值；tier 0 普通 / 1 精英 / 2 Boss。
// Called on the game thread (dmg_poll_tick in diag.c, the server tick): diag.c has already projected the position with the
// game's own "unit -> screen", so this only converts the fixed point and enqueues. dmg_fixed is the 1/256 fixed point damage.
void dm_dmg_push_xy(uint32_t id, float nx, float ny, uint32_t dmg_fixed, int tier) {
    if (!dmg_fixed) return;
    if (!(nx > -0.2f && nx < 1.2f && ny > -0.2f && ny < 1.2f)) return;   // 画面外不记 | off-picture, skip
    int64_t t = dm_dmg_now_ms();
    pthread_mutex_lock(&g_mu);
    // 同一只怪 MERGE_MS 内又掉血：伤害累加、跟到它现在的位置、计时重置——持续掉血（毒 / 燃烧 / 被佣兵连续打）只留一个数字在怪身上。
    // 不合并时每一拍都推一条（25 次/秒），它们跟着怪移动，在屏幕上连成一条长轨迹（用户实测反馈）。
    // Another life drop on the same monster within MERGE_MS: accumulate the damage, follow it to its current position and
    // restart the clock -- a draining monster (poison / burn / being hit by mercenaries) keeps one number on itself.
    // Without this every tick pushes one entry (25 per second) and they follow the monster into a long trail on screen.
    for (int i = 0; i < DM_DMG_SLOTS; i++) {
        dm_dmg_ev *e = &g_ev[i];
        if (e->dmg && e->id == id && t - e->born_ms >= 0 && t - e->born_ms < DM_DMG_MERGE_MS && t - e->first_ms < DM_DMG_MERGE_MAX_MS) {
            e->dmg_fixed += dmg_fixed;
            e->dmg = (e->dmg_fixed + 128) / 256;
            e->sx = nx; e->sy = ny; e->born_ms = t; e->tier = tier < 0 ? 0 : tier;
            pthread_mutex_unlock(&g_mu);
            return;
        }
    }
    dm_dmg_ev *e = &g_ev[g_slot];
    g_slot = (g_slot + 1) % DM_DMG_SLOTS;
    e->sx = nx; e->sy = ny; e->id = id; e->dmg_fixed = dmg_fixed; e->dmg = (dmg_fixed + 128) / 256; e->born_ms = t; e->first_ms = t; e->tier = tier < 0 ? 0 : tier;
    pthread_mutex_unlock(&g_mu);
}

// 游戏线程每拍调：给每条未过期的事件重新投影（见 dm_dmg.h）。先在锁外算、再在锁内写回，
// 免得持锁去调游戏函数把前端线程（Choreographer 每帧调 dm_dmg_take）卡住。
// Called on the game thread every tick: reproject every unexpired entry (see dm_dmg.h). Computed outside the lock and
// written back under it, so the front end thread (Choreographer calls dm_dmg_take every frame) is never blocked while a
// game function runs.
void dm_dmg_reproject(int (*project)(uint32_t id, float *nx, float *ny)) {
    if (!project) return;
    int64_t t = dm_dmg_now_ms();
    enum { MAXP = DM_DMG_SLOTS };
    uint32_t ids[MAXP]; int idx[MAXP]; float pos[MAXP][2]; int n = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < DM_DMG_SLOTS && n < MAXP; i++) {
        dm_dmg_ev *e = &g_ev[i];
        if (!e->dmg || t - e->born_ms >= DM_DMG_LIFE_MS) continue;
        ids[n] = e->id; idx[n] = i; n++;
    }
    pthread_mutex_unlock(&g_mu);
    for (int i = 0; i < n; i++) { pos[i][0] = 0; pos[i][1] = 0; project(ids[i], &pos[i][0], &pos[i][1]); }
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < n; i++) if (pos[i][0] != 0 || pos[i][1] != 0) { g_ev[idx[i]].sx = pos[i][0]; g_ev[idx[i]].sy = pos[i][1]; }
    pthread_mutex_unlock(&g_mu);
}

// 前端线程调：拷出未过期的事件，返回条数。按时间先后排列。
// Called on the front end thread: copy the events that have not expired, return the count, oldest first.
int dm_dmg_take(dm_dmg_ev *out, int max) {
    if (!out || max <= 0) return 0;
    int64_t t = dm_dmg_now_ms();
    int n = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < DM_DMG_SLOTS && n < max; i++) {
        dm_dmg_ev *e = &g_ev[i];
        if (e->dmg && t - e->born_ms < DM_DMG_LIFE_MS) out[n++] = *e;
    }
    pthread_mutex_unlock(&g_mu);
    // 按出生时间升序（环形缓冲的物理顺序会绕回） | sort by birth time (the ring wraps)
    for (int i = 1; i < n; i++) {
        dm_dmg_ev k = out[i]; int j = i - 1;
        while (j >= 0 && out[j].born_ms > k.born_ms) { out[j + 1] = out[j]; j--; }
        out[j + 1] = k;
    }
    return n;
}
