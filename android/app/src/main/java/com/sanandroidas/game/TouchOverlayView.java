package com.sanandroidas.game;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.View;

// Draws the fixed gamepad overlay: thin white strokes over dark
// semi-transparent discs, no color fills (the knob is gray by design).
// Input-only visuals: every touch is routed in
// GameActivity.dispatchTouchEvent, so this view is NOT clickable/focusable
// and never consumes touches (menu taps fall through to the mouse bridge
// while the overlay is hidden). All shapes are drawn here; no Rockstar or
// DuckStation code or assets are used.
final class TouchOverlayView extends View {
    private final TouchControls controls;
    private final android.widget.TextView fpsView;  // parked below L1 while the overlay is up
    private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint disc = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glyph = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint knob = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint label = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final RectF rect = new RectF();
    private float opacity = 0.70f;

    TouchOverlayView(Context context, TouchControls controls, android.widget.TextView fpsView) {
        super(context);
        this.controls = controls;
        this.fpsView = fpsView;
        setFocusable(false);
        setClickable(false);
        ring.setStyle(Paint.Style.STROKE);
        ring.setStrokeWidth(3f);
        ring.setColor(0xFFFFFFFF);
        disc.setStyle(Paint.Style.FILL);
        disc.setColor(0xFF000000);
        glyph.setStyle(Paint.Style.STROKE);
        glyph.setStrokeWidth(3.5f);
        glyph.setStrokeCap(Paint.Cap.ROUND);
        glyph.setStrokeJoin(Paint.Join.ROUND);
        glyph.setColor(0xFFFFFFFF);
        knob.setStyle(Paint.Style.FILL);
        knob.setColor(0xFF888888);
        label.setColor(0xFFFFFFFF);
        label.setTextAlign(Paint.Align.CENTER);
    }

    void setOpacity(float o) {
        opacity = o < 0.25f ? 0.25f : (o > 1.0f ? 1.0f : o);
        refresh();
    }

    void refresh() {
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (getVisibility() != VISIBLE) {
            return;
        }
        // Quest item 4: while the overlay is up the FPS counter sits just
        // below L1 (Button 1: x 0.081, y 0.393, box half-height r + a 2%-of-h
        // gap) instead of top-left over the radar; the layout's params are
        // only touched when they change, then restored when hidden.
        parkFps();
        int a = Math.round(opacity * 255);
        for (int i = 0; i < controls.buttonCount(); i++) {
            float x = controls.buttonX(i);
            float y = controls.buttonY(i);
            float r = controls.buttonR(i);
            if (r <= 0 || !controls.active(i)) {
                continue;
            }
            if (TouchControls.isTab(i)) {
                drawTab(canvas, x, y, r, i == TouchControls.COUNT, controls.buttonDown(i), a);
                continue;
            }
            if (TouchControls.isShoulder(i)) {
                drawShoulder(canvas, x, y, r, controls.buttonDown(i), a);
            } else if (!TouchControls.isBare(i)) {
                drawPad(canvas, x, y, r, controls.buttonDown(i), a);
            }
            drawGlyph(canvas, controls.buttonId(i), controls.buttonLabel(i), x, y, r, a);
        }
        // Fixed stick: always visible; knob follows while held.
        float bx = controls.stickBaseX();
        float by = controls.stickBaseY();
        float br = controls.stickBaseR();
        if (br > 0 && !controls.cutscene()) {
            boolean held = controls.hasStick();
            disc.setAlpha(a / 3);
            canvas.drawCircle(bx, by, br, disc);
            ring.setAlpha(held ? a : a * 2 / 3);
            ring.setStrokeWidth(held ? 4f : 3f);
            canvas.drawCircle(bx, by, br, ring);
            ring.setStrokeWidth(3f);
            knob.setAlpha(held ? a : a * 2 / 3);
            canvas.drawCircle(controls.stickKnobX(), controls.stickKnobY(), br * 0.60f, knob);
        }
        // Camera drag: one faint ring at the grab point while held.
        if (controls.hasCam()) {
            ring.setAlpha(a / 4);
            canvas.drawCircle(controls.camBaseX(), controls.camBaseY(), 24f, ring);
        }
    }

    // Reused params: only the gravity + margins change (quest item 4).
    private final android.widget.FrameLayout.LayoutParams fpsBelowL1 =
            new android.widget.FrameLayout.LayoutParams(android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                    android.widget.FrameLayout.LayoutParams.WRAP_CONTENT, android.view.Gravity.TOP
                            | android.view.Gravity.START);
    private final android.widget.FrameLayout.LayoutParams fpsTopLeft =
            new android.widget.FrameLayout.LayoutParams(android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                    android.widget.FrameLayout.LayoutParams.WRAP_CONTENT, android.view.Gravity.TOP
                            | android.view.Gravity.START);
    private boolean fpsParked = false;

    private void parkFps() {
        if (fpsView == null) {
            return;
        }
        if (!fpsParked) {
            // Below L1's rounded rect (centre y 0.393h, half-height r =
            // CR[1]*min(w,h)), plus the same 2%-of-h gap the HUD math uses.
            android.view.ViewParent p = getParent();
            int h = getHeight() > 0 ? getHeight() : (p instanceof android.view.View ? ((android.view.View) p)
                    .getHeight() : 0);
            int w = getWidth() > 0 ? getWidth() : (p instanceof android.view.View ? ((android.view.View) p).getWidth()
                    : 0);
            if (h <= 0 || w <= 0) {
                return;
            }
            float r = TouchControls.CR[1] * Math.min(w, h);
            fpsBelowL1.topMargin = Math.round(0.393f * h + r + 0.02f * h);
            fpsBelowL1.leftMargin = Math.round(0.081f * w - 2 * r - 0.02f * h);
            if (fpsBelowL1.leftMargin < 0) {
                fpsBelowL1.leftMargin = 0;
            }
            fpsView.setLayoutParams(fpsBelowL1);
            fpsParked = true;
        }
    }

    void unparkFps() {
        if (fpsView != null && fpsParked) {
            fpsView.setLayoutParams(fpsTopLeft);
            fpsParked = false;
        }
    }

    // prev/next: a box with one pointed side (the user's reference icon),
    // half width 1.4r, half height r; left = point on the left.
    private void drawTab(Canvas canvas, float x, float y, float r, boolean left, boolean down, int a) {
        float hw = 1.4f * r, tip = 0.8f * r, s = left ? -1f : 1f;
        path.reset();
        path.moveTo(x + s * hw, y);                 // tip
        path.lineTo(x + s * (hw - tip), y - r);
        path.lineTo(x - s * hw, y - r);
        path.lineTo(x - s * hw, y + r);
        path.lineTo(x + s * (hw - tip), y + r);
        path.close();
        disc.setAlpha(down ? a / 2 : a / 3);
        canvas.drawPath(path, disc);
        ring.setAlpha(down ? a : a * 3 / 4);
        canvas.drawPath(path, ring);
    }

    // L1/L2/R1/R2: wide rounded rectangle, half width 2r, half height r.
    private void drawShoulder(Canvas canvas, float x, float y, float r, boolean down, int a) {
        rect.set(x - 2 * r, y - r, x + 2 * r, y + r);
        disc.setAlpha(down ? a / 2 : a / 3);
        canvas.drawRoundRect(rect, r * 0.6f, r * 0.6f, disc);
        ring.setAlpha(down ? a : a * 3 / 4);
        canvas.drawRoundRect(rect, r * 0.6f, r * 0.6f, ring);
    }

    private void drawPad(Canvas canvas, float x, float y, float r, boolean down, int a) {
        disc.setAlpha(down ? a / 2 : a / 3);
        canvas.drawCircle(x, y, r, disc);
        ring.setAlpha(down ? a : a * 3 / 4);
        canvas.drawCircle(x, y, r, ring);
    }

    // One glyph per button id, centered at (x, y) within radius r. Shoulders
    // carry a text label; faces carry PlayStation-style line symbols.
    private void drawGlyph(Canvas canvas, String id, String text, float x, float y, float r, int a) {
        glyph.setAlpha(a);
        boolean bare = id.equals("select") || id.equals("center") || id.equals("start");
        float s = bare ? r * 1.0f : r * 0.5f;
        path.reset();
        if (text != null) {
            label.setAlpha(a);
            // Short shoulder tags stay big; the NPC answers' words shrink to fit.
            label.setTextSize(text.length() <= 2 ? r : (text.length() <= 3 ? r * 0.75f : r * 0.55f));
            // Center on the button, not on a fixed fraction of r: the old
            // y + 0.36r baseline only fit 2-char tags and left SKIP / RECRUIT
            // visibly low. Font metrics keep every label centered regardless
            // of its size (Align.CENTER already handles the horizontal axis).
            Paint.FontMetrics fm = label.getFontMetrics();
            canvas.drawText(text, x, y - (fm.ascent + fm.descent) / 2f, label);
        } else if (id.equals("tri")) {
            path.moveTo(x, y - s);
            path.lineTo(x + s * 0.9f, y + s * 0.7f);
            path.lineTo(x - s * 0.9f, y + s * 0.7f);
            path.close();
            canvas.drawPath(path, glyph);
        } else if (id.equals("sq")) {
            canvas.drawRect(x - s * 0.75f, y - s * 0.75f, x + s * 0.75f, y + s * 0.75f, glyph);
        } else if (id.equals("cir")) {
            canvas.drawCircle(x, y, s * 0.85f, glyph);
        } else if (id.equals("cross")) {
            canvas.drawLine(x - s * 0.7f, y - s * 0.7f, x + s * 0.7f, y + s * 0.7f, glyph);
            canvas.drawLine(x - s * 0.7f, y + s * 0.7f, x + s * 0.7f, y - s * 0.7f, glyph);
        } else if (id.equals("select")) {
            float w = s * 1.1f, h = s * 0.55f;
            rect.set(x - w, y - h, x + w, y + h);
            canvas.drawRoundRect(rect, h * 0.5f, h * 0.5f, glyph);
        } else if (id.equals("center")) {
            canvas.drawCircle(x, y, s * 0.8f, glyph);
            glyph.setStyle(Paint.Style.FILL);
            canvas.drawCircle(x, y, s * 0.22f, glyph);
            glyph.setStyle(Paint.Style.STROKE);
        } else if (id.equals("start")) {
            path.moveTo(x - s * 0.6f, y - s * 0.7f);
            path.lineTo(x + s * 0.7f, y);
            path.lineTo(x - s * 0.6f, y + s * 0.7f);
            path.close();
            canvas.drawPath(path, glyph);
        }
    }
}
