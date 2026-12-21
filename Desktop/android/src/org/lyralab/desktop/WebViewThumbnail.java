package org.lyralab.desktop;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebView;

// Qt embeds the system WebView as a native child outside the QWidget backing
// store. Only draw the visible WebView for this URL, never the whole activity.
public final class WebViewThumbnail {
    private WebViewThumbnail() {}

    // Refuse ambiguous captures during native surface transitions, even if
    // both views have the same URL. Qt also checks the visibility generation.
    private static boolean collect(View view, WebView[] visible) {
        if (!view.isShown()) return true;
        if (view instanceof WebView) {
            if (visible[0] != null) return false;
            visible[0] = (WebView) view;
        } else if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); ++i) {
                if (!collect(group.getChildAt(i), visible)) return false;
            }
        }
        return true;
    }

    private static WebView find(Context context, String url) {
        if (!(context instanceof Activity)) return null;
        Activity activity = (Activity) context;
        WebView[] visible = new WebView[1];
        if (!collect(activity.getWindow().getDecorView(), visible)) return null;
        WebView web = visible[0];
        return web != null && url.equals(web.getUrl()) ? web : null;
    }

    public static int[] favicon(Context context, String url, int width, int height) {
        WebView web = find(context, url);
        Bitmap icon = web == null ? null : web.getFavicon();
        if (icon == null || icon.isRecycled()) return null;
        Bitmap scaled = Bitmap.createScaledBitmap(icon, width, height, true);
        try {
            int[] pixels = new int[width * height];
            scaled.getPixels(pixels, 0, width, 0, 0, width, height);
            return pixels;
        } finally {
            if (scaled != icon) scaled.recycle();
        }
    }

    public static int[] capture(Context context, String url, int width, int height) {
        WebView web = find(context, url);
        if (web == null || web.getWidth() == 0 || web.getHeight() == 0) return null;
        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas = new Canvas(bitmap);
            canvas.scale((float) width / web.getWidth(), (float) height / web.getHeight());
            canvas.translate(-web.getScrollX(), -web.getScrollY());
            web.draw(canvas);
            int[] pixels = new int[width * height];
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
            return pixels;
        } finally {
            bitmap.recycle();
        }
    }
}
