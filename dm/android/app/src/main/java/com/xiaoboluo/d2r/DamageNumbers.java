package com.xiaoboluo.d2r;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.Choreographer;
import android.view.View;

import java.util.HashMap;
import java.util.Iterator;
import java.util.Map;

// 怪物伤害飘字（宿主 dm/host/dm_dmg.c）：服务端拍每拍比怪物表生命，掉血的那只就是受击目标，宿主用游戏自己的
// 「单位 → 屏幕」把它的位置投影成归一化屏幕坐标；这里每帧取一次画成上飘 + 淡出的数字。
// 伤害是 1/256 定点，宿主已经换算成整数点。字号随伤害加大（伤害事件里没有暴击标志，用伤害大小近似「这一下很重」）。
// Monster damage numbers (host dm/host/dm_dmg.c): each server tick compares monster-table life, the monster that lost
// life is the target, and the host projects its position into normalized screen coordinates with the game's own
// "unit -> screen"; this view takes them once per frame and draws a rising, fading number. Damage is 1/256 fixed point;
// the host already converted it to integer points. The font grows with the damage (the damage event carries no critical
// flag, so damage size stands in for "this hit was heavy").
final class DamageNumbers extends View implements Choreographer.FrameCallback {
    private static final int LIFE_MS = 800;   // 1.5 秒太长：怪死后字还挂着，人一走就和尸体脱开，看着像「字跟着人跑」 | 1.5 s was too long: after a kill the number hung on while the player walked away
    // 后端 25 次/秒重投影、画面 60fps：直接画目标位置会一跳一跳（用户实测「跑动时抖动、像掉帧」）。
    // 这里按单位 id 记住每条字的「当前显示位置」，每帧朝目标位置追一段，跑动时就顺了。
    // The host reprojects 25 times a second while the picture runs at 60 fps, so drawing the target position directly
    // makes the number jump (measured: "shakes when running, like dropped frames"). Keyed by unit id, each number keeps
    // its displayed position and eases toward the target every frame, which smooths running out.
    private static final float EASE = 0.45f;
    private final float[] data = new float[32 * 5];
    private final HashMap<Integer, float[]> shown = new HashMap<>();
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FAKE_BOLD_TEXT_FLAG);
    private int count;
    private boolean running;

    DamageNumbers(Context context) {
        super(context);
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setShadowLayer(3.5f, 0f, 1.5f, 0xD0000000);
    }

    void start() { if (!running) { running = true; Choreographer.getInstance().postFrameCallback(this); } }
    void stop() { running = false; count = 0; shown.clear(); invalidate(); }

    @Override public void doFrame(long ns) {
        if (!running) return;
        int n = DmActivity.nativeDamageEvents(data);
        if (n != count || n > 0) { count = n; invalidate(); }
        Choreographer.getInstance().postFrameCallback(this);
    }

    @Override protected void onDraw(Canvas c) {
        if (count <= 0) { if (!shown.isEmpty()) shown.clear(); return; }
        float w = getWidth(), h = getHeight();
        for (int i = 0; i < count; i++) {
            int id = (int) data[i * 5 + 4];
            float tx = data[i * 5], ty = data[i * 5 + 1];
            float dmg = data[i * 5 + 2], age = data[i * 5 + 3];
            if (age >= LIFE_MS || dmg <= 0) continue;
            // 朝目标位置插值（同一只怪的上一次显示位置 → 这一次的目标位置） | ease toward the target position
            float[] cur = shown.get(id);
            if (cur == null) { cur = new float[]{tx, ty}; shown.put(id, cur); }
            else { cur[0] += (tx - cur[0]) * EASE; cur[1] += (ty - cur[1]) * EASE; }
            float t = age / 1000f;
            // 800 毫秒内上飘约屏高 5%，最后 0.3 秒淡出 | rises ~5% of the screen height over 800 ms, fades over the last 0.3 s
            float x = cur[0] * w, y = cur[1] * h - t * h * 0.065f;
            int a = (int) (255 * Math.min(1f, (LIFE_MS - age) / 300f));
            float size = h * 0.024f * (1f + Math.min(1f, dmg / 800f) * 0.8f);
            paint.setTextSize(size);
            // 档位没有单独传，这里按伤害大小分色：>=800 金、>=300 亮白、其余白
            // The tier is not passed separately; colour by damage: >= 800 gold, >= 300 bright, else white
            int colour = dmg >= 800 ? 0xFFC7B377 : dmg >= 300 ? 0xFFF2F2F2 : 0xFFFFFFFF;
            paint.setColor((colour & 0x00FFFFFF) | (a << 24));
            c.drawText(String.valueOf((int) dmg), x, y, paint);
        }
        // 消失的字把记录清掉，免得越攒越多 | drop the records of numbers that are gone
        if (shown.size() > count) {
            for (Iterator<Map.Entry<Integer, float[]>> it = shown.entrySet().iterator(); it.hasNext(); ) {
                int id = it.next().getKey();
                boolean alive = false;
                for (int i = 0; i < count && !alive; i++) if ((int) data[i * 5 + 4] == id && data[i * 5 + 3] < LIFE_MS) alive = true;
                if (!alive) it.remove();
            }
        }
    }
}
