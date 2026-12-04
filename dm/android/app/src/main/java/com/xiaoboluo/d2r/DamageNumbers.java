package com.xiaoboluo.d2r;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.Choreographer;
import android.view.View;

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
    private final float[] data = new float[32 * 4];
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FAKE_BOLD_TEXT_FLAG);
    private int count;
    private boolean running;

    DamageNumbers(Context context) {
        super(context);
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setShadowLayer(3.5f, 0f, 1.5f, 0xD0000000);
    }

    void start() { if (!running) { running = true; Choreographer.getInstance().postFrameCallback(this); } }
    void stop() { running = false; count = 0; invalidate(); }

    @Override public void doFrame(long ns) {
        if (!running) return;
        int n = DmActivity.nativeDamageEvents(data);
        if (n != count || n > 0) { count = n; invalidate(); }
        Choreographer.getInstance().postFrameCallback(this);
    }

    @Override protected void onDraw(Canvas c) {
        if (count <= 0) return;
        float w = getWidth(), h = getHeight();
        for (int i = 0; i < count; i++) {
            float sx = data[i * 4], sy = data[i * 4 + 1];
            float dmg = data[i * 4 + 2], age = data[i * 4 + 3];
            if (age >= LIFE_MS || dmg <= 0) continue;
            float t = age / 1000f;
            // 800 毫秒内上飘约屏高 5%，最后 0.3 秒淡出 | rises ~5% of the screen height over 800 ms, fades over the last 0.3 s
            float x = sx * w, y = sy * h - t * h * 0.065f;
            int a = (int) (255 * Math.min(1f, (LIFE_MS - age) / 300f));
            float size = h * 0.024f * (1f + Math.min(1f, dmg / 800f) * 0.8f);
            paint.setTextSize(size);
            // 档位没有单独传，这里按伤害大小分色：>=800 金、>=300 亮白、其余白
            // The tier is not passed separately; colour by damage: >= 800 gold, >= 300 bright, else white
            int colour = dmg >= 800 ? 0xFFC7B377 : dmg >= 300 ? 0xFFF2F2F2 : 0xFFFFFFFF;
            paint.setColor((colour & 0x00FFFFFF) | (a << 24));
            c.drawText(String.valueOf((int) dmg), x, y, paint);
        }
    }
}
