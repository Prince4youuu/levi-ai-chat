package levi.phone;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.InputType;
import android.util.DisplayMetrics;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.net.URLEncoder;
import java.util.ArrayList;
import java.util.List;

/**
 * Floating phone: a real Android overlay window (WindowManager) drawn above Minecraft, containing a home screen
 * of app tiles and a real WebView browser. Touch, scrolling, video and typing all work natively.
 * Needs "Display over other apps" for the host app (the launcher / Minecraft package).
 */
public final class PhoneOverlay {
    private static final String UA =
            "Mozilla/5.0 (Linux; Android 13; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36";
    private static final String UA_DESKTOP =
            "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36";
    private static final String DEFAULT_APPS =
            "# Virtual Phone apps - one per line:  Name|link|#color\n"
            + "# link = a website (https://...) or an installed app (app:com.package.name)\n"
            + "# Long-press a tile on the phone to remove it. The star button adds the current page.\n"
            + "YouTube|https://m.youtube.com|#DC2626\n"
            + "YT Music|https://music.youtube.com|#EF4444\n"
            + "Instagram|https://www.instagram.com|#C026D3\n"
            + "ChatGPT|https://chatgpt.com|#10A37F\n"
            + "Google|https://www.google.com|#2563EB\n"
            + "Crunchyroll|https://www.crunchyroll.com|#F97316\n"
            + "WhatsApp|https://web.whatsapp.com|#16A34A\n"
            + "Spotify|https://open.spotify.com|#15803D\n";
    private static final int[] PALETTE = {0xFF2563EB, 0xFFDB2777, 0xFF16A34A, 0xFFF59E0B, 0xFF7C3AED, 0xFF0891B2, 0xFFEA580C};

    private static Handler main;
    private static Context ctx;
    private static WindowManager wm;
    private static float dp = 1f;

    private static FrameLayout root, content;
    private static WindowManager.LayoutParams lp;
    private static TextView bubble;
    private static WindowManager.LayoutParams blp;
    private static LinearLayout homeBox;
    private static ScrollView homeScroll;
    private static EditText urlBox;
    private static TextView titleTv;
    private static WebView web;
    private static View customView;
    private static WebChromeClient.CustomViewCallback customCb;

    private static boolean built, rootAttached, bubbleAttached, minimized, winFocusable, webShown, desktop;
    private static int sizeIdx = 1;
    private static String appsPath = "";
    private static volatile String status = "idle";

    private PhoneOverlay() {}

    // ------------------------------------------------------------ public API (any thread)
    public static String status() { return status; }

    /** Show the phone (builds it the first time). */
    public static void show(final String appsFile) { ui(new Runnable() { @Override public void run() { doShow(appsFile); } }); }
    public static void hide() { ui(new Runnable() { @Override public void run() { doHide(); } }); }
    public static void toggle(final String appsFile) {
        ui(new Runnable() {
            @Override public void run() {
                if (built && rootAttached && root.getVisibility() == View.VISIBLE) doHide(); else doShow(appsFile);
            }
        });
    }
    public static void destroy() {
        ui(new Runnable() {
            @Override public void run() {
                try {
                    if (root != null && rootAttached) wm.removeView(root);
                    if (bubble != null && bubbleAttached) wm.removeView(bubble);
                    if (web != null) { web.loadUrl("about:blank"); web.destroy(); }
                } catch (Throwable ignored) {}
                web = null; root = null; bubble = null; built = false; rootAttached = false; bubbleAttached = false;
            }
        });
    }

    // ------------------------------------------------------------ plumbing
    private static void ui(Runnable r) {
        if (main == null) main = new Handler(Looper.getMainLooper());
        main.post(r);
    }
    private static void toast(final String t) {
        ui(new Runnable() { @Override public void run() { try { Toast.makeText(ctx, t, Toast.LENGTH_LONG).show(); } catch (Throwable ignored) {} } });
    }
    private static int px(float v) { return Math.round(v * dp); }

    private static boolean ensureCtx() {
        if (ctx != null) return true;
        try {
            Object app = Class.forName("android.app.ActivityThread").getMethod("currentApplication").invoke(null);
            ctx = (Context) app;
            wm = (WindowManager) ctx.getSystemService(Context.WINDOW_SERVICE);
            dp = ctx.getResources().getDisplayMetrics().density;
            return ctx != null && wm != null;
        } catch (Throwable t) {
            status = "error: no app context " + t;
            return false;
        }
    }

    private static boolean canOverlay() {
        try { return Build.VERSION.SDK_INT < 23 || Settings.canDrawOverlays(ctx); } catch (Throwable t) { return false; }
    }

    private static void askPermission() {
        status = "need-permission";
        toast("Allow 'Display over other apps' for this app, then turn Virtual Phone off and on again.");
        try {
            Intent i = new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + ctx.getPackageName()));
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(i);
        } catch (Throwable t) {
            status = "error: " + t;
        }
    }

    // ------------------------------------------------------------ show / hide
    private static void doShow(String appsFile) {
        try {
            if (!ensureCtx()) return;
            if (appsFile != null && !appsFile.isEmpty()) appsPath = appsFile;
            if (!canOverlay()) { askPermission(); return; }
            if (!built) build();
            if (bubbleAttached) { wm.removeView(bubble); bubbleAttached = false; }
            minimized = false;
            if (!rootAttached) { wm.addView(root, lp); rootAttached = true; }
            root.setVisibility(View.VISIBLE);
            status = "ready";
        } catch (Throwable t) {
            status = "error: " + t;
            toast("Phone error: " + t);
        }
    }

    private static void doHide() {
        try {
            setWinFocusable(false);
            if (root != null && rootAttached) root.setVisibility(View.GONE);   // stays attached so music keeps playing
            if (bubble != null && bubbleAttached) { wm.removeView(bubble); bubbleAttached = false; }
        } catch (Throwable t) { status = "error: " + t; }
    }

    private static void minimize() {
        try {
            setWinFocusable(false);
            root.setVisibility(View.GONE);
            minimized = true;
            if (bubble == null) buildBubble();
            if (!bubbleAttached) { wm.addView(bubble, blp); bubbleAttached = true; }
        } catch (Throwable t) { status = "error: " + t; }
    }

    private static void restore() {
        try {
            if (bubbleAttached) { wm.removeView(bubble); bubbleAttached = false; }
            minimized = false;
            root.setVisibility(View.VISIBLE);
        } catch (Throwable t) { status = "error: " + t; }
    }

    // ------------------------------------------------------------ building the window
    private static GradientDrawable rounded(int color, float radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(radiusDp * dp);
        return g;
    }

    private static TextView label(String t, float sp, int color) {
        TextView v = new TextView(ctx);
        v.setText(t);
        v.setTextSize(sp);
        v.setTextColor(color);
        return v;
    }

    private static TextView button(String t, View.OnClickListener c) {
        TextView v = label(t, 13, Color.WHITE);
        v.setGravity(Gravity.CENTER);
        v.setPadding(px(9), px(4), px(9), px(4));
        v.setBackground(rounded(0xFF334155, 8));
        v.setOnClickListener(c);
        return v;
    }

    private static LinearLayout.LayoutParams wrap(int l, int t, int r, int b) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(px(l), px(t), px(r), px(b));
        return p;
    }

    private static void computeSize() {
        DisplayMetrics dm = ctx.getResources().getDisplayMetrics();
        int shortSide = Math.min(dm.widthPixels, dm.heightPixels);
        int longSide = Math.max(dm.widthPixels, dm.heightPixels);
        float[] frac = {0.62f, 0.82f, 0.96f};
        int h = Math.round(shortSide * frac[sizeIdx]);
        int w = Math.round(h * 0.58f);
        lp.width = w;
        lp.height = h;
        if (lp.x == 0 && lp.y == 0) {
            lp.x = longSide - w - px(14);
            lp.y = Math.max(0, (shortSide - h) / 2);
        }
        lp.x = Math.max(0, Math.min(lp.x, longSide - w));
        lp.y = Math.max(0, Math.min(lp.y, shortSide - h));
    }

    private static void build() {
        lp = new WindowManager.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Build.VERSION.SDK_INT >= 26 ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY : 2002,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.softInputMode = WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN;
        computeSize();

        root = new FrameLayout(ctx);
        GradientDrawable body = rounded(0xFF0B0F18, 20);
        body.setStroke(px(2), 0xFF4B5563);
        root.setBackground(body);
        root.setPadding(px(4), px(4), px(4), px(4));

        LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        root.addView(col, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // title bar = drag handle
        LinearLayout bar = new LinearLayout(ctx);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackground(rounded(0xFF161C2A, 14));
        bar.setPadding(px(8), px(3), px(4), px(3));
        titleTv = label("Virtual Phone", 12, 0xFFE5E7EB);
        bar.addView(titleTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        bar.addView(button("\u2013", new View.OnClickListener() { @Override public void onClick(View v) { minimize(); } }), wrap(2, 0, 2, 0));
        bar.addView(button("S", new View.OnClickListener() { @Override public void onClick(View v) { cycleSize(); } }), wrap(2, 0, 2, 0));
        bar.addView(button("x", new View.OnClickListener() { @Override public void onClick(View v) { doHide(); } }), wrap(2, 0, 2, 0));
        bar.setOnTouchListener(new View.OnTouchListener() {
            float sx, sy; int ox, oy;
            @Override public boolean onTouch(View v, MotionEvent e) {
                switch (e.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN: sx = e.getRawX(); sy = e.getRawY(); ox = lp.x; oy = lp.y; return true;
                    case MotionEvent.ACTION_MOVE:
                        lp.x = ox + Math.round(e.getRawX() - sx);
                        lp.y = oy + Math.round(e.getRawY() - sy);
                        clampPos();
                        try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
                        return true;
                    default: return true;
                }
            }
        });
        col.addView(bar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // toolbar
        LinearLayout tb = new LinearLayout(ctx);
        tb.setOrientation(LinearLayout.HORIZONTAL);
        tb.setGravity(Gravity.CENTER_VERTICAL);
        tb.setPadding(0, px(4), 0, px(4));
        tb.addView(button("<", new View.OnClickListener() { @Override public void onClick(View v) { goBack(); } }), wrap(0, 0, 3, 0));
        tb.addView(button("H", new View.OnClickListener() { @Override public void onClick(View v) { showHome(); } }), wrap(0, 0, 3, 0));
        urlBox = new EditText(ctx);
        urlBox.setSingleLine(true);
        urlBox.setTextSize(12);
        urlBox.setTextColor(Color.WHITE);
        urlBox.setHintTextColor(0xFF94A3B8);
        urlBox.setHint("Search or type a link");
        urlBox.setBackground(rounded(0xFF1F2937, 10));
        urlBox.setPadding(px(8), px(4), px(8), px(4));
        urlBox.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        urlBox.setImeOptions(EditorInfo.IME_ACTION_GO);
        urlBox.setOnTouchListener(new View.OnTouchListener() {
            @Override public boolean onTouch(View v, MotionEvent e) {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) { setWinFocusable(true); showIme(urlBox); }
                return false;
            }
        });
        urlBox.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override public boolean onEditorAction(TextView v, int actionId, android.view.KeyEvent ev) {
                openUrl(urlBox.getText().toString());
                hideIme();
                setWinFocusable(false);
                return true;
            }
        });
        tb.addView(urlBox, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        tb.addView(button("*", new View.OnClickListener() { @Override public void onClick(View v) { addCurrent(); } }), wrap(3, 0, 0, 0));
        tb.addView(button("PC", new View.OnClickListener() { @Override public void onClick(View v) { toggleDesktop(); } }), wrap(3, 0, 0, 0));
        col.addView(tb, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // content: home grid or web page
        content = new FrameLayout(ctx);
        content.setBackground(rounded(0xFF111827, 12));
        homeScroll = new ScrollView(ctx);
        homeBox = new LinearLayout(ctx);
        homeBox.setOrientation(LinearLayout.VERTICAL);
        homeBox.setPadding(px(8), px(10), px(8), px(10));
        homeScroll.addView(homeBox, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        content.addView(homeScroll, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        col.addView(content, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        buildHome();
        built = true;
    }

    private static void buildBubble() {
        bubble = label("P", 20, Color.WHITE);
        bubble.setGravity(Gravity.CENTER);
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(0xFF2563EB);
        g.setStroke(px(2), Color.WHITE);
        bubble.setBackground(g);
        blp = new WindowManager.LayoutParams(px(46), px(46),
                Build.VERSION.SDK_INT >= 26 ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY : 2002,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                PixelFormat.TRANSLUCENT);
        blp.gravity = Gravity.TOP | Gravity.START;
        blp.x = lp.x;
        blp.y = lp.y;
        bubble.setOnTouchListener(new View.OnTouchListener() {
            float sx, sy; int ox, oy; boolean moved;
            @Override public boolean onTouch(View v, MotionEvent e) {
                switch (e.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN: sx = e.getRawX(); sy = e.getRawY(); ox = blp.x; oy = blp.y; moved = false; return true;
                    case MotionEvent.ACTION_MOVE:
                        if (Math.abs(e.getRawX() - sx) > px(6) || Math.abs(e.getRawY() - sy) > px(6)) moved = true;
                        if (moved) { blp.x = ox + Math.round(e.getRawX() - sx); blp.y = oy + Math.round(e.getRawY() - sy); try { wm.updateViewLayout(bubble, blp); } catch (Throwable ignored) {} }
                        return true;
                    case MotionEvent.ACTION_UP:
                        if (!moved) { lp.x = blp.x; lp.y = blp.y; clampPos(); try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {} restore(); }
                        return true;
                    default: return true;
                }
            }
        });
    }

    private static void clampPos() {
        DisplayMetrics dm = ctx.getResources().getDisplayMetrics();
        int longSide = Math.max(dm.widthPixels, dm.heightPixels), shortSide = Math.min(dm.widthPixels, dm.heightPixels);
        lp.x = Math.max(0, Math.min(lp.x, longSide - lp.width));
        lp.y = Math.max(0, Math.min(lp.y, shortSide - lp.height));
    }

    private static void cycleSize() {
        sizeIdx = (sizeIdx + 1) % 3;
        lp.x = 0; lp.y = 0;   // recentre on the right edge
        computeSize();
        try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
        toast(new String[]{"Small", "Medium", "Large"}[sizeIdx] + " phone");
    }

    // ------------------------------------------------------------ keyboard / focus
    private static void setWinFocusable(boolean f) {
        if (lp == null || root == null || !rootAttached || winFocusable == f) return;
        winFocusable = f;
        if (f) lp.flags &= ~WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE; else lp.flags |= WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE;
        try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
    }
    private static void showIme(final View target) {
        target.postDelayed(new Runnable() {
            @Override public void run() {
                try {
                    target.requestFocus();
                    ((InputMethodManager) ctx.getSystemService(Context.INPUT_METHOD_SERVICE)).showSoftInput(target, InputMethodManager.SHOW_IMPLICIT);
                } catch (Throwable ignored) {}
            }
        }, 150);
    }
    private static void hideIme() {
        try { ((InputMethodManager) ctx.getSystemService(Context.INPUT_METHOD_SERVICE)).hideSoftInputFromWindow(root.getWindowToken(), 0); } catch (Throwable ignored) {}
    }

    /** Called from page JavaScript when a text field gains / loses focus. */
    public static final class Bridge {
        @JavascriptInterface public void focus(final boolean on) {
            ui(new Runnable() {
                @Override public void run() {
                    if (on) { setWinFocusable(true); if (web != null) showIme(web); }
                    else { hideIme(); setWinFocusable(false); }
                }
            });
        }
    }

    // ------------------------------------------------------------ home screen (apps list from a text file)
    private static final class AppItem { String name, link; int color; }

    private static List<AppItem> readApps() {
        List<AppItem> out = new ArrayList<AppItem>();
        try {
            File f = new File(appsPath);
            if (!f.exists()) {
                File p = f.getParentFile();
                if (p != null) p.mkdirs();
                Writer w = new OutputStreamWriter(new FileOutputStream(f), "UTF-8");
                w.write(DEFAULT_APPS);
                w.close();
            }
            BufferedReader r = new BufferedReader(new FileReader(f));
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#")) continue;
                String[] p = line.split("\\|");
                if (p.length < 2) continue;
                AppItem a = new AppItem();
                a.name = p[0].trim();
                a.link = p[1].trim();
                a.color = PALETTE[Math.abs(a.name.hashCode()) % PALETTE.length];
                if (p.length > 2) { try { a.color = Color.parseColor(p[2].trim()); } catch (Throwable ignored) {} }
                out.add(a);
            }
            r.close();
        } catch (Throwable t) {
            status = "apps file: " + t;
        }
        return out;
    }

    private static void writeApps(List<AppItem> items) {
        try {
            StringBuilder sb = new StringBuilder();
            String[] head = DEFAULT_APPS.split("\n");
            for (String h : head) if (h.startsWith("#")) sb.append(h).append('\n');
            for (AppItem a : items) sb.append(a.name).append('|').append(a.link).append('|').append(String.format("#%06X", a.color & 0xFFFFFF)).append('\n');
            Writer w = new OutputStreamWriter(new FileOutputStream(new File(appsPath)), "UTF-8");
            w.write(sb.toString());
            w.close();
        } catch (Throwable t) { status = "apps file: " + t; }
    }

    private static void buildHome() {
        homeBox.removeAllViews();
        final List<AppItem> apps = readApps();
        final int cols = 3;
        LinearLayout row = null;
        for (int i = 0; i < apps.size(); i++) {
            if (i % cols == 0) {
                row = new LinearLayout(ctx);
                row.setOrientation(LinearLayout.HORIZONTAL);
                homeBox.addView(row, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            }
            final AppItem a = apps.get(i);
            LinearLayout tile = new LinearLayout(ctx);
            tile.setOrientation(LinearLayout.VERTICAL);
            tile.setGravity(Gravity.CENTER_HORIZONTAL);
            tile.setPadding(px(2), px(6), px(2), px(6));
            TextView icon = label(a.name.isEmpty() ? "?" : a.name.substring(0, 1).toUpperCase(), 22, Color.WHITE);
            icon.setGravity(Gravity.CENTER);
            icon.setBackground(rounded(a.color, 14));
            tile.addView(icon, new LinearLayout.LayoutParams(px(48), px(48)));
            TextView nm = label(a.name, 10, 0xFFE5E7EB);
            nm.setGravity(Gravity.CENTER);
            nm.setSingleLine(true);
            tile.addView(nm, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            tile.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { launch(a); } });
            tile.setOnLongClickListener(new View.OnLongClickListener() {
                @Override public boolean onLongClick(View v) {
                    List<AppItem> cur = readApps();
                    for (int k = 0; k < cur.size(); k++) if (cur.get(k).name.equals(a.name) && cur.get(k).link.equals(a.link)) { cur.remove(k); break; }
                    writeApps(cur);
                    buildHome();
                    toast("Removed " + a.name);
                    return true;
                }
            });
            row.addView(tile, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        if (row != null) {   // pad the last row so tiles keep their width
            int rem = apps.size() % cols;
            if (rem != 0) for (int k = rem; k < cols; k++) row.addView(new View(ctx), new LinearLayout.LayoutParams(0, 1, 1f));
        }
        TextView hint = label("Tap an app. Long-press to remove. Open a site, then tap * to add it here. Edit phone_apps.txt for app:com.package shortcuts.", 9, 0xFF94A3B8);
        hint.setPadding(px(6), px(12), px(6), 0);
        homeBox.addView(hint);
    }

    private static void launch(AppItem a) {
        if (a.link.startsWith("app:")) { launchPackage(a.link.substring(4).trim(), a.name); return; }
        openUrl(a.link);
    }

    private static void launchPackage(String pkg, String name) {
        try {
            PackageManager pm = ctx.getPackageManager();
            Intent i = pm.getLaunchIntentForPackage(pkg);
            if (i == null) {
                i = new Intent(Intent.ACTION_MAIN);
                i.addCategory(Intent.CATEGORY_LAUNCHER);
                i.setPackage(pkg);
            }
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | 0x00001000);   // + LAUNCH_ADJACENT
            ctx.startActivity(i);
        } catch (Throwable t) {
            toast(name + " is not installed or cannot open");
        }
    }

    private static void showHome() {
        setWinFocusable(false);
        hideIme();
        showWeb(false);
        titleTv.setText("Virtual Phone");
        urlBox.setText("");
    }

    private static void goBack() {
        if (webShown && web != null && web.canGoBack()) web.goBack(); else showHome();
    }

    private static void addCurrent() {
        if (!webShown || web == null) { toast("Open a website first"); return; }
        String u = web.getUrl();
        if (u == null || !u.startsWith("http")) { toast("Open a website first"); return; }
        String t = web.getTitle();
        if (t == null || t.trim().isEmpty()) t = Uri.parse(u).getHost();
        if (t == null) t = "Site";
        t = t.trim();
        if (t.length() > 14) t = t.substring(0, 14);
        List<AppItem> cur = readApps();
        AppItem a = new AppItem();
        a.name = t.replace('|', ' ');
        a.link = u;
        a.color = PALETTE[Math.abs(t.hashCode()) % PALETTE.length];
        cur.add(a);
        writeApps(cur);
        buildHome();
        toast("Added " + a.name + " to home");
    }

    // ------------------------------------------------------------ browser
    private static void ensureWeb() {
        if (web != null) return;
        web = new WebView(ctx);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setUserAgentString(UA);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_ALWAYS_ALLOW);
        CookieManager cm = CookieManager.getInstance();
        cm.setAcceptCookie(true);
        cm.setAcceptThirdPartyCookies(web, true);
        web.addJavascriptInterface(new Bridge(), "LeviPhone");
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, String u) {
                return u == null || !(u.startsWith("http://") || u.startsWith("https://") || u.startsWith("about:"));
            }
            @Override public void onPageFinished(WebView v, String u) {
                if (u != null && !u.startsWith("about:") && !winFocusable) urlBox.setText(u);
                v.evaluateJavascript(
                        "(function(){if(window.__lp)return;window.__lp=1;"
                        + "function ed(e){var t=e&&e.tagName;return t==='INPUT'||t==='TEXTAREA'||(e&&e.isContentEditable);}"
                        + "document.addEventListener('focusin',function(e){if(ed(e.target))LeviPhone.focus(true);},true);"
                        + "document.addEventListener('focusout',function(){setTimeout(function(){if(!ed(document.activeElement))LeviPhone.focus(false);},250);},true);})()", null);
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override public void onReceivedTitle(WebView v, String t) { if (webShown && t != null) titleTv.setText(t); }
            @Override public void onShowCustomView(View view, CustomViewCallback cb) {
                if (customView != null) { cb.onCustomViewHidden(); return; }
                customView = view; customCb = cb;
                content.addView(view, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            }
            @Override public void onHideCustomView() {
                if (customView == null) return;
                content.removeView(customView);
                customView = null;
                if (customCb != null) customCb.onCustomViewHidden();
                customCb = null;
            }
        });
        content.addView(web, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        web.setVisibility(View.GONE);
    }

    private static void showWeb(boolean on) {
        webShown = on;
        if (on) ensureWeb();
        if (web != null) web.setVisibility(on ? View.VISIBLE : View.GONE);
        homeScroll.setVisibility(on ? View.GONE : View.VISIBLE);
    }

    private static String normalize(String s) {
        if (s == null) return null;
        s = s.trim();
        if (s.isEmpty()) return null;
        if (s.startsWith("http://") || s.startsWith("https://")) return s;
        if (s.indexOf(' ') < 0 && s.indexOf('.') > 0) return "https://" + s;
        try { return "https://www.google.com/search?q=" + URLEncoder.encode(s, "UTF-8"); } catch (Exception e) { return null; }
    }

    private static void openUrl(String u) {
        String n = normalize(u);
        if (n == null) return;
        showWeb(true);
        urlBox.setText(n);
        web.loadUrl(n);
    }

    private static void toggleDesktop() {
        if (web == null) { toast("Open a website first"); return; }
        desktop = !desktop;
        web.getSettings().setUserAgentString(desktop ? UA_DESKTOP : UA);
        web.reload();
        toast(desktop ? "Desktop site" : "Mobile site");
    }
}
