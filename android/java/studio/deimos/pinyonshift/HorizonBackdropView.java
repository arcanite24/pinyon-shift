package studio.deimos.pinyonshift;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.View;

/**
 * Renders the Avalonia desktop launcher's signature atmospheric backdrop:
 * diagonal emerald-to-obsidian HeroGradient, subtle top-right pine-road mark
 * watermark, and two layered Colorado mountain ridge silhouettes.
 */
final class HorizonBackdropView extends View {
    // Exact normalized ridge coordinates from MainWindow.axaml (1180 x 150 and 1180 x 92).
    private static final float[] BACK_RIDGE_X = {
            0, 0, 70, 120, 190, 260, 330, 400, 470, 560, 630, 720, 800, 880, 960, 1040, 1120, 1180, 1180
    };
    private static final float[] BACK_RIDGE_Y = {
            150, 96, 62, 84, 40, 78, 52, 86, 48, 82, 58, 90, 50, 80, 44, 76, 54, 70, 150
    };
    private static final float[] FRONT_RIDGE_X = {
            0, 0, 40, 60, 90, 120, 170, 230, 290, 340, 400, 470, 540, 600, 660, 740, 820, 880, 950,
            1020, 1090, 1140, 1180, 1180
    };
    private static final float[] FRONT_RIDGE_Y = {
            92, 64, 44, 56, 30, 52, 38, 60, 34, 56, 42, 66, 36, 58, 44, 64, 32, 54, 40,
            62, 38, 52, 44, 92
    };

    private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint markPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Paint backRidgePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint frontRidgePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path backPath = new Path();
    private final Path frontPath = new Path();
    private final RectF markDest = new RectF();
    private Bitmap markBitmap;

    HorizonBackdropView(Context context) {
        super(context);
        int markId = context.getResources().getIdentifier(
                "launcher_mark", "drawable", context.getPackageName());
        if (markId != 0) {
            markBitmap = BitmapFactory.decodeResource(context.getResources(), markId);
        }
        markPaint.setAlpha(15); // ~5.8% opacity matching Avalonia's 0.05 watermark
        backRidgePaint.setStyle(Paint.Style.FILL);
        frontRidgePaint.setStyle(Paint.Style.FILL);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w <= 0 || h <= 0) return;

        bgPaint.setShader(new LinearGradient(
                0f, 0f, w, h,
                new int[] {0xFF1B4229, 0xFF0E2016, 0xFF0A0F0C},
                new float[] {0f, 0.55f, 1f},
                Shader.TileMode.CLAMP));

        glowPaint.setShader(new RadialGradient(
                w * 0.18f, h * 0.25f, Math.max(w, h) * 0.65f,
                new int[] {0x1A5CD08A, 0x000A0F0C},
                new float[] {0f, 1f},
                Shader.TileMode.CLAMP));

        if (markBitmap != null && markBitmap.getHeight() > 0) {
            float targetH = h * 0.78f;
            float aspect = (float) markBitmap.getWidth() / (float) markBitmap.getHeight();
            float targetW = targetH * aspect;
            float rightMargin = w * 0.04f;
            float topMargin = h * 0.04f;
            markDest.set(w - targetW - rightMargin, topMargin, w - rightMargin, topMargin + targetH);
        }

        float backHeight = Math.max(h * 0.34f, 120f);
        float backTop = h - backHeight;
        buildRidgePath(backPath, BACK_RIDGE_X, BACK_RIDGE_Y, 1180f, 150f, w, backTop, backHeight);
        backRidgePaint.setShader(new LinearGradient(
                0f, backTop, 0f, h,
                0x8C1E4A30, 0x8C0A0F0C,
                Shader.TileMode.CLAMP));

        float frontHeight = Math.max(h * 0.20f, 72f);
        float frontTop = h - frontHeight;
        buildRidgePath(frontPath, FRONT_RIDGE_X, FRONT_RIDGE_Y, 1180f, 92f, w, frontTop, frontHeight);
        frontRidgePaint.setShader(new LinearGradient(
                0f, frontTop, 0f, h,
                0xE6123321, 0xE60A0F0C,
                Shader.TileMode.CLAMP));
    }

    private static void buildRidgePath(
            Path path, float[] xs, float[] ys, float refW, float refH,
            float w, float top, float height) {
        path.reset();
        for (int i = 0; i < xs.length; i++) {
            float x = (xs[i] / refW) * w;
            float y = top + (ys[i] / refH) * height;
            if (i == 0) path.moveTo(x, y);
            else path.lineTo(x, y);
        }
        path.close();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        canvas.drawRect(0f, 0f, getWidth(), getHeight(), bgPaint);
        canvas.drawRect(0f, 0f, getWidth(), getHeight(), glowPaint);
        if (markBitmap != null && !markDest.isEmpty()) {
            canvas.drawBitmap(markBitmap, null, markDest, markPaint);
        }
        canvas.drawPath(backPath, backRidgePaint);
        canvas.drawPath(frontPath, frontRidgePaint);
    }
}
