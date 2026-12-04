// 怪物伤害飘字：后端只负责「把一次掉血变成屏幕坐标」，前端只负责画。
// 数据来源是 diag.c 的 dmg_poll_tick（服务端拍每拍比怪物表生命）：不解析伤害事件、不猜结构偏移，
// 掉血的那只就是受击目标，伤害 = 前后生命差（1/256 定点）。
// 已知限制：服务端拍 25 次/秒，同一拍里挨的几下会合并成一个数字；伤害事件里本来就没有攻击者 / miss / 暴击标志，
// 所以这里不区分谁打的、也不区分暴击。
// Monster damage numbers: the back end only turns one life drop into a screen position, the front end only draws it.
// The source is dmg_poll_tick in diag.c (each server tick compares monster-table life): no damage-event parsing, no
// struct-offset guessing -- the monster that lost life is the target, and the damage is the life drop (1/256 fixed point).
// Known limits: the server ticks 25 times a second, so several hits within one tick merge into one number; the damage
// event carries no attacker / miss / critical flag anyway, so none of those are represented here.
#ifndef DM_DMG_H
#define DM_DMG_H
#include <stdint.h>

typedef struct {
    float sx, sy;        // 归一化屏幕坐标（最后一次掉血的位置，0..1，y 向下） | normalized screen position (position of the latest life drop, 0..1, y down)
    uint32_t id;         // 受击单位 id：同一目标连续掉血合并进同一个数字 | hit unit id: consecutive life drops on one target merge into one number
    uint32_t dmg;        // 伤害点数（已从 1/256 定点换算） | damage in points (converted from the 1/256 fixed point)
    uint32_t dmg_fixed;  // 伤害的 1/256 定点值（合并时累加它，免得每拍各自舍入堆出偏差） | the 1/256 fixed point damage (accumulated on merge so per-tick rounding does not pile up)
    int64_t born_ms;     // 最后一次掉血的时刻（合并时刷新；前端算 age 用） | time of the latest life drop (refreshed on merge; the front end derives age from it)
    int64_t first_ms;    // 这一条第一次产生的时刻（合并总时长上限用） | when this entry was first created (for the total-merge-span cap)
    int tier;            // 0 普通 / 1 精英 / 2 Boss（dm_threat_tier） | 0 normal / 1 elite / 2 boss
} dm_dmg_ev;

#define DM_DMG_SLOTS 64
#define DM_DMG_LIFE_MS 800      // 超过这么久的事件前端不再理会；1.5 秒太长——怪死后字还挂着，人一走就和尸体脱开，看着像「字跟着人跑」（用户实测反馈） | events older than this are ignored by the front end; 1.5 s was too long: after a kill the number kept hanging while the player walked away, which read as the text following the player
#define DM_DMG_MERGE_MS 400     // 同一目标这么久以内的再次掉血累加进同一条；不合并时持续掉血每拍一个数字，跟着怪在屏幕上拉出一条轨迹 | another life drop on the same target within this window adds to the same number (without it a draining monster makes one number per tick and they smear into a trail across the screen)
#define DM_DMG_MERGE_MAX_MS 1200  // 合并总时长的上限：一直掉血的怪最多攒这么久，之后另起一条，免得同一个数字永远挂在屏幕上 | cap on the total merge span: a monster that keeps draining accumulates at most this long, then a fresh number starts, so one entry never hangs on screen forever

void dm_dmg_push_xy(uint32_t id, float nx, float ny, uint32_t dmg_fixed, int tier);   // 游戏线程：记一个已投影的伤害数字 | game thread: record one projected number
int dm_dmg_take(dm_dmg_ev *out, int max);                               // 前端线程：取当前存活的全部事件 | front end: copy the live events
// 游戏线程每拍调：对每条还没过期的事件按 id 重新投影一次——镜头随玩家移动，字要留在怪物所在的世界位置，
// 而不是黏在屏幕上的一个点（用户实测：打死怪一转身，字跟着画面一起平移）。
// project 返回 0 = 这次算不出来（单位没了 / 出画面），保留上一次的坐标。
// Called on the game thread every tick: reproject every unexpired entry by its id -- the camera moves with the player and
// the number must stay where the monster is in the world, not stick to one spot on the screen (measured: after a kill,
// turning around made the number slide along with the picture). project returns 0 when it cannot tell (unit gone / off
// picture) and the previous position is kept.
void dm_dmg_reproject(int (*project)(uint32_t id, float *nx, float *ny));
int64_t dm_dmg_now_ms(void);                                            // 单调毫秒（前端算 age 用） | monotonic ms (for the front end's age)
#endif
