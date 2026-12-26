package levi.phone;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.InputType;
import android.text.TextUtils;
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
import android.webkit.PermissionRequest;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.ProgressBar;
import android.widget.TextClock;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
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
    private static final String MARK = "# defaults-v12";
    private static final String DEFAULT_APPS =
            "# Virtual Phone apps - one per line:  Name|link|#color|desktop\n"
            + "# link = a website (https://...), an installed app (app:com.package.name) or call: (avatar voice call)\n"
            + "# add |desktop at the end to open a site in desktop mode. Long-press a tile to remove it.\n"
            + MARK + "\n"
            + "Call|call:|#7C3AED\n"
            + "AI Imagine|imagine:|#8B5CF6\n"
            + "Raven AI|gothic:|#BE185D\n"
            + "SpotyMusic|music:|#1ED760\n"
            + "App Store|store:|#10B981\n"
            + "Discord|https://discord.com/login|#5865F2|desktop\n"
            + "Discord App|app:com.discord|#4752C4\n"
            + "YouTube|https://m.youtube.com|#DC2626\n"
            + "YT Music|https://music.youtube.com|#EF4444\n"
            + "Instagram|https://www.instagram.com|#C026D3\n"
            + "ChatGPT|https://chatgpt.com|#10A37F\n"
            + "Google|https://www.google.com|#2563EB\n"
            + "Crunchyroll|https://www.crunchyroll.com|#F97316\n"
            + "WhatsApp|https://web.whatsapp.com|#16A34A|desktop\n"
            + "Spotify|https://open.spotify.com|#15803D\n"
            + "Play Store|app:com.android.vending|#0F9D58\n"
            + "Subway Surfers|https://poki.com/en/g/subway-surfers|#F59E0B\n"
            + "Chess|https://www.chess.com/play/online|#65A30D\n"
            + "Lichess|https://lichess.org|#374151\n"
            + "Games|https://poki.com|#7C3AED\n";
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
    private static FrameLayout homeFrame;
    private static LiveWall wall;
    private static boolean rootHidden;
    private static ProgressBar progBar;
    private static EditText urlBox;
    private static TextView titleTv;
    private static WebView web;
    private static View customView;
    private static WebChromeClient.CustomViewCallback customCb;

    private static boolean adBlock = true;
    private static final String[] AD_HOSTS = {
        "doubleclick.net","googlesyndication.com","googleadservices.com","adservice.google.com","pagead2.googlesyndication.com",
        "imasdk.googleapis.com","tpc.googlesyndication.com","googletagservices.com","amazon-adsystem.com","adnxs.com","adsrvr.org",
        "taboola.com","outbrain.com","criteo.com","criteo.net","pubmatic.com","rubiconproject.com","openx.net","casalemedia.com",
        "moatads.com","adsafeprotected.com","scorecardresearch.com","advertising.com","adform.net","smartadserver.com","3lift.com",
        "indexww.com","bidswitch.net","contextweb.com","yieldmo.com","teads.tv","spotxchange.com","springserve.com","adinplay.com",
        "a-ads.com","popads.net","propellerads.com","exoclick.com","juicyads.com","trafficjunky.net","mgid.com","revcontent.com",
        "ads.pubmatic.com","applovin.com","unityads.unity3d.com","adcolony.com","inmobi.com","chartboost.com","vungle.com","ads.youtube.com"};
    private static final String AD_CSS = "ins.adsbygoogle,[id^='google_ads'],[id*='div-gpt-ad'],[class*='adsbygoogle'],iframe[src*='doubleclick'],iframe[src*='googlesyndication'],"
        + "iframe[src*='/ads/'],.ad-container,.ad-banner,.ad-slot,.advert,.advertisement,[aria-label='Advertisement'],"
        + "ytd-ad-slot-renderer,ytd-promoted-sparkles-web-renderer,ytd-display-ad-renderer,ytd-banner-promo-renderer,#player-ads,.ytp-ad-overlay-container,.ytp-ad-module,"
        + "ytm-promoted-sparkles-web-renderer,ytm-companion-ad-renderer,.video-ads,.masthead-ad-control,ad-slot-renderer,.ytm-promoted-video-renderer{display:none!important}";
    private static boolean isAdUrl(String u) {
        try {
            Uri x = Uri.parse(u);
            String h = x.getHost();
            if (h == null) return false;
            for (String d : AD_HOSTS) if (h.equals(d) || h.endsWith("." + d)) return true;
            String path = x.getPath() == null ? "" : x.getPath();
            if (h.endsWith("youtube.com")) {
                if (path.startsWith("/pagead/") || path.startsWith("/api/stats/ads") || path.contains("/ptracking") || path.startsWith("/get_midroll_")) return true;
            }
        } catch (Throwable ignored) {}
        return false;
    }
    private static void applyKeepAlive() {
        if (web == null) return;
        web.evaluateJavascript("(function(){if(window.__lpka)return;window.__lpka=1;try{"
            + "Object.defineProperty(document,'hidden',{get:function(){return false}});"
            + "Object.defineProperty(document,'visibilityState',{get:function(){return 'visible'}});"
            + "document.addEventListener('visibilitychange',function(e){e.stopImmediatePropagation()},true);"
            + "window.addEventListener('blur',function(e){e.stopImmediatePropagation()},true);}catch(e){}})()", null);
    }

    private static void applyAdJs() {
        if (web == null || !adBlock) return;
        String u = web.getUrl();
        if (u == null || !u.startsWith("http") || (u.contains("levi-call.app") || u.contains("levi-music.app") || u.contains("levi-imagine.app") || u.contains("levi-gothic.app") || u.contains("levi-skins.app") || u.contains("levi-store.app"))) return;
        web.evaluateJavascript("(function(){if(window.__lpad)return;window.__lpad=1;"
            + "var st=document.createElement('style');st.textContent=\"" + AD_CSS.replace("\"", "\\\"") + "\";(document.head||document.documentElement).appendChild(st);"
            + "if(/youtube\\.com$/.test(location.hostname)){setInterval(function(){try{"
            + "var pl=document.querySelector('.html5-video-player,#movie_player,.html5-video-player');"
            + "if(pl&&(pl.classList.contains('ad-showing')||pl.classList.contains('ad-interrupting'))){var v=document.querySelector('video');"
            + "if(v&&isFinite(v.duration)&&v.duration>0){v.muted=true;v.currentTime=v.duration;v.playbackRate=16;}}"
            + "var b=document.querySelector('.ytp-skip-ad-button,.ytp-ad-skip-button,.ytp-ad-skip-button-modern,.ytp-skip-ad-button__text,.ytp-ad-skip-button-container button');if(b)b.click();"
            + "var c=document.querySelector('.ytp-ad-overlay-close-button');if(c)c.click();"
            + "}catch(e){}},400);}"
            + "})()", null);
    }

    private static int vw = 380;
    private static LinearLayout zoomBox;
    private static boolean callOnly;
    private static View tbRow, wBtn;
    private static boolean built, rootAttached, bubbleAttached, minimized, winFocusable, webShown, desktop;
    private static int sizeIdx = 1, wallIdx = 4, wallV = 0;
    private static String appsPath = "";
    private static volatile String status = "idle";
    private static File dataDir;

    private PhoneOverlay() {}

    // ------------------------------------------------------------ public API (any thread)
    public static String status() { return status; }

    /** Toggle the separate "Virtual Phone Pro" app (real apps via Shizuku): localhost trigger first, then a service intent. */
    public static void openPro() {
        if (!ensureCtx()) return;
        new Thread(new Runnable() { @Override public void run() {
            try {
                java.net.Socket sk = new java.net.Socket();
                sk.connect(new java.net.InetSocketAddress("127.0.0.1", 47831), 600);
                sk.getOutputStream().write("TOGGLE\n".getBytes("UTF-8"));
                sk.getOutputStream().flush();
                sk.close();
                return;
            } catch (Throwable ignored) {}
            try {
                Intent i = new Intent("levi.TOGGLE");
                i.setClassName("com.levi.vphone", "com.levi.vphone.PhoneService");
                if (Build.VERSION.SDK_INT >= 26) ctx.startForegroundService(i); else ctx.startService(i);
            } catch (Throwable t) { toast("Open the Virtual Phone Pro app once (Open the phone), then use this button"); }
        } }).start();
    }

    /** Show the phone (builds it the first time). */
    public static void show(final String appsFile) { ui(new Runnable() { @Override public void run() { doShow(appsFile); } }); }
    public static void hide() { ui(new Runnable() { @Override public void run() { doHide(); } }); }
    public static void toggle(final String appsFile) {
        ui(new Runnable() {
            @Override public void run() {
                if (built && rootAttached && !rootHidden && !minimized) doHide(); else doShow(appsFile);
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
            try {
                ((android.app.Application) ctx).registerActivityLifecycleCallbacks(new android.app.Application.ActivityLifecycleCallbacks() {
                    @Override public void onActivityCreated(android.app.Activity a, android.os.Bundle b) {}
                    @Override public void onActivityStarted(android.app.Activity a) {}
                    @Override public void onActivityResumed(android.app.Activity a) {}
                    @Override public void onActivityPaused(android.app.Activity a) {}
                    @Override public void onActivityStopped(android.app.Activity a) {}
                    @Override public void onActivitySaveInstanceState(android.app.Activity a, android.os.Bundle b) {}
                    @Override public void onActivityDestroyed(android.app.Activity a) {
                        /* the game is being closed: stop everything the phone started so nothing keeps the process alive */
                        try {
                            if (a.isFinishing()) { sharing = false; micOn = false; destroy(); }
                        } catch (Throwable ignored) {}
                    }
                });
            } catch (Throwable ignored) {}
            return ctx != null && wm != null;
        } catch (Throwable t) {
            status = "error: no app context " + t;
            return false;
        }
    }

    private static int[] realSize() {
        DisplayMetrics dm = new DisplayMetrics();
        try { wm.getDefaultDisplay().getRealMetrics(dm); } catch (Throwable t) { dm = ctx.getResources().getDisplayMetrics(); }
        return new int[]{Math.max(dm.widthPixels, dm.heightPixels), Math.min(dm.widthPixels, dm.heightPixels)};
    }

    private static void loadPrefs() {
        try {
            File f = new File(dataDir, "phone_prefs.txt");
            if (!f.exists()) return;
            BufferedReader r = new BufferedReader(new FileReader(f));
            String l;
            while ((l = r.readLine()) != null) {
                if (l.startsWith("size=")) sizeIdx = Math.max(0, Math.min(3, Integer.parseInt(l.substring(5).trim())));
                if (l.startsWith("wall=")) wallIdx = Math.max(0, Math.min(4, Integer.parseInt(l.substring(5).trim())));
                else if (l.startsWith("wallv=")) wallV = Integer.parseInt(l.substring(6).trim());
            }
            r.close();
            if (wallV < 2) wallIdx = 4;   // new animated gothic-girl wallpaper becomes the default once
        } catch (Throwable ignored) {}
    }
    private static void savePrefs() {
        try {
            Writer w = new OutputStreamWriter(new FileOutputStream(new File(dataDir, "phone_prefs.txt")), "UTF-8");
            w.write("size=" + sizeIdx + "\nwall=" + wallIdx + "\nwallv=2\n");
            w.close();
        } catch (Throwable ignored) {}
    }

    private static boolean canOverlay() {
        try { return Build.VERSION.SDK_INT < 23 || Settings.canDrawOverlays(ctx); } catch (Throwable t) { return false; }
    }

    private static long lastAsk;
    private static void askPermission() {
        status = "need-permission";
        String app = ctx.getPackageName();
        try { app = ctx.getPackageManager().getApplicationLabel(ctx.getApplicationInfo()) + " (" + ctx.getPackageName() + ")"; } catch (Throwable ignored) {}
        long now = System.currentTimeMillis();
        long prev = lastAsk;
        try {
            File f = dataDir != null ? new File(dataDir, "perm_ask.txt") : null;
            if (f != null && f.exists()) prev = Math.max(prev, Long.parseLong(readAll(f).trim()));
        } catch (Throwable ignored) {}
        if (now - prev < 10 * 60 * 1000L) {
            toast("Virtual Phone needs 'Display over other apps' for " + app + ". Turn it on in Android Settings > Apps, then switch the module off and on.");
            return;
        }
        lastAsk = now;
        try { if (dataDir != null) { FileOutputStream o = new FileOutputStream(new File(dataDir, "perm_ask.txt")); o.write(String.valueOf(now).getBytes("UTF-8")); o.close(); } } catch (Throwable ignored) {}
        toast("Allow 'Display over other apps' for " + app + ", then come back and turn Virtual Phone off and on again.");
        try {
            Intent i = new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + ctx.getPackageName()));
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(i);
        } catch (Throwable t) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION);
                i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                ctx.startActivity(i);
            } catch (Throwable t2) { status = "error: " + t2; }
        }
    }

    // ------------------------------------------------------------ show / hide
    private static void doShow(String appsFile) {
        try {
            if (!ensureCtx()) return;
            if (appsFile != null && !appsFile.isEmpty()) appsPath = appsFile;
            if (dataDir == null && !appsPath.isEmpty()) { dataDir = new File(appsPath).getParentFile(); loadPrefs(); }
            if (!canOverlay()) { askPermission(); return; }
            callOnly = dataDir != null && new File(dataDir, "call_only.flag").exists();
            skinOnly = dataDir != null && new File(dataDir, "skin_only.flag").exists();
            if (!built) build();
            if (skinOnly) { if (titleTv != null && !onSkinPage() && !webShown) titleTv.setText("Levionic"); if (minBtn != null) minBtn.setVisibility(View.GONE); if (sBtn != null) sBtn.setVisibility(View.GONE); if (homeFrame != null && !webShown) homeFrame.setVisibility(View.GONE); }
            if (callOnly) { if (tbRow != null) tbRow.setVisibility(View.GONE); if (wBtn != null) wBtn.setVisibility(View.GONE); }
            if (skinOnly) { if (tbRow != null) tbRow.setVisibility(View.GONE); if (wBtn != null) wBtn.setVisibility(View.GONE); try { if (skinIndex().optBoolean("watch", true) && !watching) watchSet(true); } catch (Throwable ignored) {} }
            if (bubbleAttached) { wm.removeView(bubble); bubbleAttached = false; }
            minimized = false;
            if (!rootAttached) { wm.addView(root, lp); rootAttached = true; }
            showRoot();
            status = "ready";
            ui(new Runnable() { @Override public void run() { try {
                ensureWeb();
                if (skinOnly) { if (!onSkinPage() && !webShown) openSkin(); else if (!webShown) showWeb(true); }
                if (callOnly) { String cu = web != null ? web.getUrl() : null; if (cu == null || !cu.startsWith("https://levi-call.app")) openCall(); }
            } catch (Throwable ignored) {} } });   // warm up the browser so apps open faster
        } catch (Throwable t) {
            status = "error: " + t;
            toast("Phone error: " + t);
        }
    }

    private static void doHide() {
        try {
            setWinFocusable(false);
            hideRoot();   // invisible + click-through but still alive, so music keeps playing
            if (bubble != null && bubbleAttached) { wm.removeView(bubble); bubbleAttached = false; }
        } catch (Throwable t) { status = "error: " + t; }
    }

    private static void hideRoot() {
        if (root == null || !rootAttached) return;
        rootHidden = true;
        LiveWall.paused = true;
        lp.alpha = 0f;
        lp.flags |= WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
        try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
    }

    private static void showRoot() {
        if (root == null) return;
        rootHidden = false;
        LiveWall.paused = false;
        lp.alpha = 1f;
        lp.flags &= ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE;
        root.setVisibility(View.VISIBLE);
        try {
            root.setPivotX(root.getWidth() * 0.5f); root.setPivotY(root.getHeight());
            root.setAlpha(0f); root.setScaleX(0.92f); root.setScaleY(0.92f);
            root.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(240).setInterpolator(new android.view.animation.OvershootInterpolator(1.1f)).start();
        } catch (Throwable ignored) {}
        if (rootAttached) { try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {} }
        if (wall != null) wall.invalidate();
    }

    private static void minimize() {
        try {
            setWinFocusable(false);
            hideRoot();
            minimized = true;
            if (bubble == null) buildBubble();
            if (!bubbleAttached) { wm.addView(bubble, blp); bubbleAttached = true; }
        } catch (Throwable t) { status = "error: " + t; }
    }

    private static void restore() {
        try {
            if (bubbleAttached) { wm.removeView(bubble); bubbleAttached = false; }
            minimized = false;
            showRoot();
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
        v.setBackground(rounded(0x33FFFFFF, 8));
        v.setOnClickListener(c);
        return v;
    }

    private static LinearLayout.LayoutParams wrap(int l, int t, int r, int b) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(px(l), px(t), px(r), px(b));
        return p;
    }

    private static void computeSize() {
        int[] sz = realSize();
        int longSide = sz[0], shortSide = sz[1];
        float[] frac = {0.80f, 0.92f, 0.98f, 0.92f};
        int h = Math.round(shortSide * frac[sizeIdx]);
        h = Math.min(h, shortSide - px(16));
        int w = Math.round(h * (sizeIdx == 3 ? 1.65f : 0.58f));   // size 3 = PC-style wide window
        w = Math.min(w, longSide - px(16));
        lp.width = w;
        lp.height = h;
        if (lp.x == 0 && lp.y == 0) {
            lp.x = longSide - w - px(18);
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
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        lp.softInputMode = WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN;
        if (Build.VERSION.SDK_INT >= 28) lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        computeSize();

        root = new FrameLayout(ctx);
        GradientDrawable body = new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[]{0xB30B1B3A, 0xB3050A1A});
        body.setCornerRadius(22 * dp);
        body.setStroke(px(2), 0xFF4DA3FF);
        root.setBackground(body);
        root.setPadding(px(4), px(4), px(4), px(4));

        LinearLayout col = new LinearLayout(ctx);
        col.setOrientation(LinearLayout.VERTICAL);
        root.addView(col, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // title bar = drag handle
        LinearLayout bar = new LinearLayout(ctx);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        GradientDrawable barBg = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[]{0x992563EB, 0x996366F1});
        barBg.setCornerRadius(14 * dp);
        bar.setBackground(barBg);
        bar.setPadding(px(8), px(3), px(4), px(3));
        titleTv = label("Virtual Phone", 12, 0xFFFFFFFF);
        titleTv.setSingleLine(true);
        titleTv.setEllipsize(TextUtils.TruncateAt.END);
        bar.addView(titleTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        minBtn = button("\u2013", new View.OnClickListener() { @Override public void onClick(View v) { minimize(); } });
        bar.addView(minBtn, wrap(2, 0, 2, 0));
        wBtn = button("W", new View.OnClickListener() { @Override public void onClick(View v) { wallIdx = (wallIdx + 1) % 5; savePrefs(); applyWall(); } });
        bar.addView(wBtn, wrap(2, 0, 2, 0));
        sBtn = button("S", new View.OnClickListener() { @Override public void onClick(View v) { cycleSize(); } });
        bar.addView(sBtn, wrap(2, 0, 2, 0));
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
        tbRow = tb;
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
        urlBox.setBackground(rounded(0x55000000, 10));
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
        progBar = new ProgressBar(ctx, null, android.R.attr.progressBarStyleHorizontal);
        progBar.setMax(100);
        progBar.setVisibility(View.INVISIBLE);
        col.addView(progBar, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(3)));

        // content: home grid or web page
        content = new FrameLayout(ctx);
        content.setBackground(rounded(0x33000000, 14));
        homeFrame = new FrameLayout(ctx);
        wall = new LiveWall(ctx);
        homeFrame.addView(wall, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        View dim = new View(ctx);
        dim.setBackgroundColor(0x22000000);
        homeFrame.addView(dim, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        ScrollView sv = new ScrollView(ctx);
        sv.setVerticalScrollBarEnabled(false);
        homeBox = new LinearLayout(ctx);
        homeBox.setOrientation(LinearLayout.VERTICAL);
        homeBox.setPadding(px(8), px(8), px(8), px(10));
        sv.addView(homeBox, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        homeFrame.addView(sv, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        content.addView(homeFrame, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        col.addView(content, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        applyWall();
        buildHome();
        built = true;
    }

    private static void applyWall() {
        try {
            Bitmap b = null;
            int mode;
            if (wallIdx <= 1 && dataDir != null) b = BitmapFactory.decodeFile(new File(dataDir, wallIdx == 0 ? "phone_wall.jpg" : "phone_wall2.jpg").getPath());
            mode = wallIdx == 0 ? 0 : wallIdx == 1 ? 3 : wallIdx == 2 ? 1 : wallIdx == 3 ? 2 : 4;   // 0 girl+petals, 3 close-up, 1 aurora, 2 sunset, 4 gothic girl
            if ((mode == 0 || mode == 3) && b == null) mode = 1;
            wall.set(mode, b);
        } catch (Throwable t) { status = "wallpaper: " + t; }
    }

    /** Animated home wallpaper: slow-moving art + falling petals / aurora + bubbles / sunset + twinkling stars. */
    private static final class LiveWall extends View {
        static boolean paused;
        int mode;
        Bitmap bmp;
        final long t0 = System.currentTimeMillis();
        final float[] fx = new float[34], fy = new float[34], fs = new float[34], fp = new float[34];
        final android.graphics.Paint p = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
        final android.graphics.Matrix m = new android.graphics.Matrix();
        final android.graphics.RectF rf = new android.graphics.RectF();
        LiveWall(Context c) {
            super(c);
            java.util.Random r = new java.util.Random(7);
            for (int i = 0; i < fx.length; i++) { fx[i] = r.nextFloat(); fy[i] = r.nextFloat(); fs[i] = 0.5f + r.nextFloat(); fp[i] = r.nextFloat() * 6.28f; }
        }
        void set(int md, Bitmap b) { mode = md; bmp = b; invalidate(); }

        // ---------- animated cute gothic girl (all drawn in code, original art) ----------
        private void fillOval(android.graphics.Canvas c, float cx, float cy, float rx, float ry, int col) {
            p.setShader(null); p.setStyle(android.graphics.Paint.Style.FILL); p.setColor(col);
            rf.set(cx - rx, cy - ry, cx + rx, cy + ry); c.drawOval(rf, p);
        }
        private void heart(android.graphics.Canvas c, float x, float y, float s2, int col) {
            p.setShader(null); p.setStyle(android.graphics.Paint.Style.FILL); p.setColor(col);
            android.graphics.Path hp = new android.graphics.Path();
            hp.moveTo(x, y + s2 * 0.9f);
            hp.cubicTo(x - s2 * 1.5f, y - s2 * 0.1f, x - s2 * 0.7f, y - s2 * 1.1f, x, y - s2 * 0.35f);
            hp.cubicTo(x + s2 * 0.7f, y - s2 * 1.1f, x + s2 * 1.5f, y - s2 * 0.1f, x, y + s2 * 0.9f);
            c.drawPath(hp, p);
        }
        private void sparkle(android.graphics.Canvas c, float x, float y, float s2, int col) {
            p.setShader(null); p.setStyle(android.graphics.Paint.Style.FILL); p.setColor(col);
            android.graphics.Path sp = new android.graphics.Path();
            sp.moveTo(x, y - s2); sp.quadTo(x, y, x + s2, y); sp.quadTo(x, y, x, y + s2); sp.quadTo(x, y, x - s2, y); sp.quadTo(x, y, x, y - s2);
            c.drawPath(sp, p);
        }
        private void bat(android.graphics.Canvas c, float x, float y, float s2, float ph, int col) {
            float f = (float) Math.sin(ph);
            p.setShader(null); p.setStyle(android.graphics.Paint.Style.FILL); p.setColor(col);
            for (int side = -1; side <= 1; side += 2) {
                android.graphics.Path wp = new android.graphics.Path();
                wp.moveTo(x, y);
                wp.quadTo(x + side * s2 * 0.6f, y - s2 * (0.5f + 0.9f * f), x + side * s2 * 1.5f, y - s2 * 0.15f * f - s2 * 0.1f);
                wp.quadTo(x + side * s2 * 1.1f, y + s2 * 0.15f, x + side * s2 * 0.85f, y + s2 * 0.05f);
                wp.quadTo(x + side * s2 * 0.55f, y + s2 * 0.35f, x + side * s2 * 0.3f, y + s2 * 0.12f);
                wp.quadTo(x + side * s2 * 0.1f, y + s2 * 0.3f, x, y + s2 * 0.18f);
                wp.close();
                c.drawPath(wp, p);
            }
            fillOval(c, x, y + s2 * 0.05f, s2 * 0.2f, s2 * 0.32f, col);
            p.setColor(0xFFFF4D8D);
            c.drawCircle(x - s2 * 0.07f, y - s2 * 0.12f, s2 * 0.035f, p);
            c.drawCircle(x + s2 * 0.07f, y - s2 * 0.12f, s2 * 0.035f, p);
        }
        private void drawGoth(android.graphics.Canvas c, int w, int h, float t) {
            // night sky
            p.setStyle(android.graphics.Paint.Style.FILL);
            p.setShader(new android.graphics.LinearGradient(0, 0, 0, h, new int[]{0xFF0E0820, 0xFF2B1246, 0xFF160A24}, new float[]{0f, 0.55f, 1f}, android.graphics.Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, h, p);
            // moon
            float mx = w * 0.5f, my = h * 0.27f, mr = w * 0.32f * (1f + 0.018f * (float) Math.sin(t * 0.9f));
            p.setShader(new android.graphics.RadialGradient(mx, my, mr * 2.4f, 0x77C4B5FD, 0x00C4B5FD, android.graphics.Shader.TileMode.CLAMP));
            c.drawCircle(mx, my, mr * 2.4f, p);
            fillOval(c, mx, my, mr, mr, 0xFFEDE9FE);
            fillOval(c, mx - mr * 0.32f, my - mr * 0.2f, mr * 0.17f, mr * 0.17f, 0x33A78BFA);
            fillOval(c, mx + mr * 0.36f, my + mr * 0.3f, mr * 0.11f, mr * 0.11f, 0x33A78BFA);
            fillOval(c, mx + mr * 0.15f, my - mr * 0.45f, mr * 0.08f, mr * 0.08f, 0x2AA78BFA);
            // stars
            for (int i = 0; i < fx.length; i++) {
                float a = 0.5f + 0.5f * (float) Math.sin(t * 2f * fs[i] + fp[i]);
                p.setShader(null); p.setColor(((int) (0x40 + 0xB0 * a) << 24) | 0xFFFFFF);
                c.drawCircle(fx[i] * w, fy[i] * h * 0.7f, (0.9f + fs[i] * 0.8f) * dp, p);
            }
            // drifting clouds
            for (int i = 0; i < 3; i++) {
                float cx = ((t * 0.012f * (1f + i * 0.4f) + i * 0.37f) % 1.5f - 0.25f) * w;
                fillOval(c, cx, h * (0.2f + i * 0.09f), w * 0.34f, h * 0.014f, 0x22B9A4F0);
            }
            // bats
            for (int b = 0; b < 4; b++) {
                float x = ((t * 0.045f * (1f + b * 0.25f) + b * 0.29f) % 1.3f - 0.15f) * w;
                float y = h * (0.11f + 0.075f * b) + (float) Math.sin(t * 1.7f + b) * h * 0.018f;
                bat(c, x, y, w * (0.045f + 0.008f * b), t * 9f + b * 1.7f, 0xFF0A0614);
            }
            // floating hearts + sparkles
            for (int i = 0; i < 9; i++) {
                float x = fx[i] * w + (float) Math.sin(t * fs[i] * 0.9f + fp[i]) * 0.05f * w;
                float y = (1f - ((fy[i] + t * 0.035f * fs[i]) % 1f)) * h;
                int al = (int) (0x70 + 0x60 * Math.sin(t * 2f * fs[i] + fp[i]));
                heart(c, x, y, (2.5f + 3f * fs[i]) * dp, (al << 24) | (i % 2 == 0 ? 0xFF6FA8 : 0xC084FC));
            }
            for (int i = 9; i < 15; i++) {
                float a = 0.5f + 0.5f * (float) Math.sin(t * 2.4f * fs[i] + fp[i]);
                sparkle(c, fx[i] * w, fy[i] * h * 0.9f, (2f + 4f * a) * dp, ((int) (0x40 + 0xC0 * a) << 24) | 0xF5D0FE);
            }

            // ---- the girl ----
            float R = w * 0.165f;
            float bob = (float) Math.sin(t * 1.6f) * h * 0.007f;
            float baseY = h * 0.83f + bob;
            c.save();
            c.translate(w * 0.5f, baseY);
            c.rotate((float) Math.sin(t * 1.1f) * 1.6f);
            int HAIR = 0xFF1A0F2E, HAIR2 = 0xFF3B1F66, SKIN = 0xFFFFE6EC, DRESS = 0xFF15102A, FRILL = 0xFF8B5CF6, PINK = 0xFFE11D74;
            p.setShader(null);
            // legs (striped stockings) + boots
            for (int side = -1; side <= 1; side += 2) {
                float lx = side * R * 0.3f;
                fillOval(c, lx, -R * 0.5f, R * 0.13f, R * 0.5f, 0xFF120C20);
                for (int k = 0; k < 4; k++) fillOval(c, lx, -R * (0.95f - k * 0.24f), R * 0.13f, R * 0.045f, 0xFF9333EA);
                fillOval(c, lx + side * R * 0.03f, -R * 0.06f, R * 0.2f, R * 0.12f, 0xFF0B0714);
                fillOval(c, lx + side * R * 0.03f, -R * 0.16f, R * 0.12f, R * 0.05f, 0xFFE11D74);
            }
            // skirt
            android.graphics.Path sk = new android.graphics.Path();
            sk.moveTo(-R * 0.5f, -R * 2.05f);
            sk.lineTo(R * 0.5f, -R * 2.05f);
            sk.lineTo(R * 1.05f, -R * 0.95f);
            sk.lineTo(-R * 1.05f, -R * 0.95f);
            sk.close();
            p.setColor(DRESS); p.setStyle(android.graphics.Paint.Style.FILL); c.drawPath(sk, p);
            float sway = (float) Math.sin(t * 2.2f) * R * 0.03f;
            for (int k = 0; k < 7; k++) fillOval(c, -R * 0.9f + k * R * 0.3f + sway, -R * 0.95f, R * 0.17f, R * 0.13f, FRILL);
            for (int k = 0; k < 6; k++) fillOval(c, -R * 0.75f + k * R * 0.3f - sway, -R * 1.05f, R * 0.15f, R * 0.07f, 0xFF1F1438);
            // bodice + collar + bow
            android.graphics.Path bd = new android.graphics.Path();
            bd.moveTo(-R * 0.42f, -R * 2.55f); bd.lineTo(R * 0.42f, -R * 2.55f); bd.lineTo(R * 0.5f, -R * 2.0f); bd.lineTo(-R * 0.5f, -R * 2.0f); bd.close();
            p.setColor(0xFF120D24); c.drawPath(bd, p);
            android.graphics.Path col = new android.graphics.Path();
            col.moveTo(-R * 0.3f, -R * 2.58f); col.lineTo(0, -R * 2.2f); col.lineTo(R * 0.3f, -R * 2.58f); col.close();
            p.setColor(0xFFF8EFFF); c.drawPath(col, p);
            heart(c, 0, -R * 2.18f, R * 0.14f, PINK);
            // arms
            p.setStyle(android.graphics.Paint.Style.STROKE); p.setStrokeCap(android.graphics.Paint.Cap.ROUND);
            p.setStrokeWidth(R * 0.2f); p.setColor(0xFF120D24);
            c.drawLine(-R * 0.45f, -R * 2.45f, -R * 0.78f, -R * 1.75f, p);
            float wa = (float) Math.toRadians(52 + Math.sin(t * 5f) * 16);
            float hx = R * 0.45f + (float) Math.cos(wa) * R * 0.85f, hy = -R * 2.45f - (float) Math.sin(wa) * R * 0.85f;
            c.drawLine(R * 0.45f, -R * 2.45f, hx, hy, p);
            p.setStyle(android.graphics.Paint.Style.FILL);
            fillOval(c, -R * 0.8f, -R * 1.68f, R * 0.11f, R * 0.11f, SKIN);
            fillOval(c, hx, hy, R * 0.12f, R * 0.12f, SKIN);
            // head position
            float hcy = -R * 3.4f;
            // back hair
            fillOval(c, 0, hcy + R * 0.1f, R * 1.22f, R * 1.38f, HAIR);
            // twin tails
            for (int side = -1; side <= 1; side += 2) {
                float ax = side * R * 1.0f, ay = hcy - R * 0.3f;
                c.save();
                c.rotate(side * (14f + (float) Math.sin(t * 2.1f + side) * 7f), ax, ay);
                fillOval(c, ax + side * R * 0.2f, ay + R * 1.05f, R * 0.36f, R * 1.25f, HAIR);
                fillOval(c, ax + side * R * 0.2f, ay + R * 1.75f, R * 0.27f, R * 0.55f, HAIR2);
                c.restore();
            }
            // neck + head
            fillOval(c, 0, hcy + R * 0.95f, R * 0.2f, R * 0.25f, SKIN);
            fillOval(c, 0, hcy, R, R * 0.95f, SKIN);
            // blush
            fillOval(c, -R * 0.58f, hcy + R * 0.3f, R * 0.2f, R * 0.11f, 0x77FF7AA8);
            fillOval(c, R * 0.58f, hcy + R * 0.3f, R * 0.2f, R * 0.11f, 0x77FF7AA8);
            // eyes
            float bl = t % 3.7f;
            float open = bl > 3.55f ? Math.min(1f, Math.max(0.08f, Math.abs((bl - 3.625f) / 0.075f))) : 1f;
            for (int side = -1; side <= 1; side += 2) {
                float ex = side * R * 0.4f, ey = hcy + R * 0.12f;
                if (open > 0.3f) {
                    fillOval(c, ex, ey, R * 0.24f, R * 0.3f * open, 0xFFFFFFFF);
                    p.setShader(new android.graphics.RadialGradient(ex, ey, R * 0.3f, 0xFFD8B4FE, 0xFF6D28D9, android.graphics.Shader.TileMode.CLAMP));
                    rf.set(ex - R * 0.2f, ey - R * 0.27f * open, ex + R * 0.2f, ey + R * 0.27f * open); c.drawOval(rf, p);
                    p.setShader(null);
                    fillOval(c, ex, ey + R * 0.02f, R * 0.1f, R * 0.14f * open, 0xFF1E1033);
                    fillOval(c, ex - R * 0.07f, ey - R * 0.11f * open, R * 0.065f, R * 0.075f * open, 0xFFFFFFFF);
                    fillOval(c, ex + R * 0.07f, ey + R * 0.1f * open, R * 0.03f, R * 0.03f * open, 0xCCFFFFFF);
                }
                p.setStyle(android.graphics.Paint.Style.STROKE); p.setColor(0xFF160B26); p.setStrokeWidth(R * 0.07f); p.setStrokeCap(android.graphics.Paint.Cap.ROUND);
                if (open > 0.3f) { rf.set(ex - R * 0.26f, ey - R * 0.32f * open, ex + R * 0.26f, ey + R * 0.32f * open); c.drawArc(rf, 195, 150, false, p); }
                else { rf.set(ex - R * 0.22f, ey - R * 0.1f, ex + R * 0.22f, ey + R * 0.1f); c.drawArc(rf, 20, 140, false, p); }
                c.drawLine(ex + side * R * 0.24f, ey - R * 0.06f * open, ex + side * R * 0.36f, ey - R * 0.16f, p);   // wing lash
                p.setStyle(android.graphics.Paint.Style.FILL);
            }
            // mouth + tiny fang
            p.setStyle(android.graphics.Paint.Style.STROKE); p.setColor(0xFF9D2B5E); p.setStrokeWidth(R * 0.05f);
            android.graphics.Path mo = new android.graphics.Path();
            float mo2 = 0.1f + 0.04f * (float) Math.sin(t * 3f);
            mo.moveTo(-R * 0.14f, hcy + R * 0.6f); mo.quadTo(0, hcy + R * (0.6f + mo2 + 0.08f), R * 0.14f, hcy + R * 0.6f);
            c.drawPath(mo, p);
            p.setStyle(android.graphics.Paint.Style.FILL);
            android.graphics.Path fg = new android.graphics.Path();
            fg.moveTo(R * 0.07f, hcy + R * 0.62f); fg.lineTo(R * 0.13f, hcy + R * 0.62f); fg.lineTo(R * 0.1f, hcy + R * 0.72f); fg.close();
            p.setColor(0xFFFFFFFF); c.drawPath(fg, p);
            // bangs
            fillOval(c, 0, hcy - R * 0.55f, R * 1.07f, R * 0.62f, HAIR);
            for (int k = -3; k <= 3; k++) {
                float bx = k * R * 0.29f, tip = R * 0.05f * (float) Math.sin(k * 1.7f + t * 1.5f);
                c.save(); c.rotate(-k * 5f, bx, hcy - R * 0.7f);
                fillOval(c, bx, hcy - R * 0.62f + tip, R * 0.17f, R * 0.46f, HAIR);
                c.restore();
            }
            p.setStyle(android.graphics.Paint.Style.STROKE); p.setColor(0x66C084FC); p.setStrokeWidth(R * 0.06f); p.setStrokeCap(android.graphics.Paint.Cap.ROUND);
            rf.set(-R * 0.8f, hcy - R * 1.05f, R * 0.2f, hcy - R * 0.2f);
            c.drawArc(rf, 200, 70, false, p);
            p.setStyle(android.graphics.Paint.Style.FILL);
            // hair bows + bat clip + choker
            for (int side = -1; side <= 1; side += 2) {
                float bx = side * R * 1.0f, by = hcy - R * 0.3f;
                android.graphics.Path bw = new android.graphics.Path();
                bw.moveTo(bx, by); bw.lineTo(bx + side * R * 0.32f, by - R * 0.2f); bw.lineTo(bx + side * R * 0.32f, by + R * 0.2f); bw.close();
                bw.moveTo(bx, by); bw.lineTo(bx - side * R * 0.05f, by - R * 0.22f); bw.lineTo(bx - side * R * 0.05f, by + R * 0.22f); bw.close();
                p.setColor(PINK); c.drawPath(bw, p);
                fillOval(c, bx, by, R * 0.07f, R * 0.07f, 0xFFFFA6CF);
            }
            bat(c, -R * 0.62f, hcy - R * 0.9f, R * 0.26f, t * 6f, 0xFF0A0614);
            fillOval(c, 0, hcy + R * 0.97f, R * 0.3f, R * 0.05f, 0xFF120C20);
            heart(c, 0, hcy + R * 1.06f, R * 0.07f, PINK);
            c.restore();

            // low fog + vignette
            p.setShader(new android.graphics.LinearGradient(0, h * 0.72f, 0, h, 0x00311B5E, 0xAA311B5E, android.graphics.Shader.TileMode.CLAMP));
            c.drawRect(0, h * 0.72f, w, h, p);
            p.setShader(new android.graphics.RadialGradient(w / 2f, h / 2f, Math.max(w, h) * 0.8f, 0x00000000, 0x77000000, android.graphics.Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, h, p);
            p.setShader(null);
        }
        @Override protected void onDraw(android.graphics.Canvas c) {
            int w = getWidth(), h = getHeight();
            if (w == 0 || h == 0) return;
            float t = (System.currentTimeMillis() - t0) / 1000f;
            if (mode == 4) { drawGoth(c, w, h, t); if (!paused) postInvalidateDelayed(33); return; }
            if ((mode == 0 || mode == 3) && bmp != null) {
                float sc = Math.max(w / (float) bmp.getWidth(), h / (float) bmp.getHeight()) * (1.10f + 0.05f * (float) Math.sin(t * 0.25f));
                m.reset();
                m.postScale(sc, sc);
                m.postTranslate((w - bmp.getWidth() * sc) / 2f + (float) Math.sin(t * 0.3f) * w * 0.025f,
                                (h - bmp.getHeight() * sc) / 2f + (float) Math.cos(t * 0.23f) * h * 0.015f);
                p.setShader(null);
                c.drawBitmap(bmp, m, p);
            } else {
                int c0 = mode == 2 ? 0xFF2A0F3D : 0xFF061A33, c2 = mode == 2 ? 0xFF1E1B4B : 0xFF0A1530;
                p.setShader(new android.graphics.LinearGradient(0, 0, w * 0.4f, h, c0, c2, android.graphics.Shader.TileMode.CLAMP));
                c.drawRect(0, 0, w, h, p);
                int[] blob = mode == 2 ? new int[]{0xBE185D, 0x7C3AED, 0xF97316} : new int[]{0x3B82F6, 0x06B6D4, 0x6366F1};
                for (int i = 0; i < 3; i++) {
                    float cx = w * (0.5f + 0.4f * (float) Math.sin(t * 0.35f + i * 2.1f));
                    float cy = h * (0.5f + 0.35f * (float) Math.cos(t * 0.27f + i * 1.7f));
                    float r = Math.max(w, h) * 0.55f;
                    p.setShader(new android.graphics.RadialGradient(cx, cy, r, 0x88000000 | blob[i], blob[i], android.graphics.Shader.TileMode.CLAMP));
                    c.drawRect(0, 0, w, h, p);
                }
            }
            p.setShader(null);
            if (mode == 0 || mode == 3) {   // soft moving light sweep + slight vignette
                float sx = (((t * 0.12f) % 1.6f) - 0.3f) * w;
                p.setShader(new android.graphics.LinearGradient(sx - w * 0.25f, 0, sx + w * 0.25f, h * 0.6f, 0x00FFFFFF, 0x22BFE9FF, android.graphics.Shader.TileMode.MIRROR));
                c.drawRect(0, 0, w, h, p);
                p.setShader(new android.graphics.RadialGradient(w / 2f, h / 2f, Math.max(w, h) * 0.75f, 0x00000000, 0x66000000, android.graphics.Shader.TileMode.CLAMP));
                c.drawRect(0, 0, w, h, p);
                p.setShader(null);
            }
            for (int i = 0; i < fx.length; i++) {
                if (mode == 3) {            // glowing orbs drifting up
                    float x = fx[i] * w + (float) Math.sin(t * fs[i] * 0.8f + fp[i]) * 0.05f * w;
                    float y = (1f - ((fy[i] + t * 0.03f * fs[i]) % 1f)) * h;
                    float a2 = 0.5f + 0.5f * (float) Math.sin(t * 1.5f * fs[i] + fp[i]);
                    p.setColor(((int) (0x30 + 0x60 * a2) << 24) | 0x9AF2BD);
                    c.drawCircle(x, y, (2f + 2.5f * fs[i]) * dp, p);
                } else if (mode == 0) {     // sakura petals
                    float x = fx[i] * w + (float) Math.sin(t * fs[i] + fp[i]) * 0.04f * w;
                    float y = ((fy[i] + t * 0.05f * fs[i]) % 1f) * h;
                    p.setColor(0xCCFFB7D5);
                    c.save();
                    c.rotate(t * 40f * fs[i] + fp[i] * 20f, x, y);
                    rf.set(x - 5 * dp, y - 3 * dp, x + 5 * dp, y + 3 * dp);
                    c.drawOval(rf, p);
                    c.restore();
                } else if (mode == 1) {     // bubbles rising
                    float x = fx[i] * w + (float) Math.sin(t * fs[i] + fp[i]) * 0.03f * w;
                    float y = (1f - ((fy[i] + t * 0.04f * fs[i]) % 1f)) * h;
                    p.setColor(0x44FFFFFF);
                    c.drawCircle(x, y, (2 + 3 * fs[i]) * dp, p);
                } else {                    // twinkling stars
                    float a = 0.5f + 0.5f * (float) Math.sin(t * 2f * fs[i] + fp[i]);
                    p.setColor(((int) (0x40 + 0xB0 * a) << 24) | 0xFFFFFF);
                    c.drawCircle(fx[i] * w, fy[i] * h * 0.85f, 1.6f * dp, p);
                }
            }
            if (!paused) postInvalidateDelayed(40);
        }
    }

    private static void buildBubble() {
        bubble = label("P", 20, Color.WHITE);
        bubble.setGravity(Gravity.CENTER);
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(0xCC2563EB);
        g.setStroke(px(2), 0xFF4DA3FF);
        bubble.setBackground(g);
        try {
            Bitmap ib = BitmapFactory.decodeFile(new File(dataDir, "phone_icon.png").getPath());
            if (ib != null) { bubble.setBackground(new android.graphics.drawable.BitmapDrawable(ctx.getResources(), ib)); bubble.setText(""); }
        } catch (Throwable ignored) {}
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
        int[] sz = realSize();
        int longSide = sz[0], shortSide = sz[1];
        lp.x = Math.max(0, Math.min(lp.x, longSide - lp.width));
        lp.y = Math.max(0, Math.min(lp.y, shortSide - lp.height));
    }

    private static void cycleSize() {
        sizeIdx = (sizeIdx + 1) % 4;
        if (sizeIdx == 3) { vw = 1100; } 
        lp.x = 0; lp.y = 0;   // recentre on the right edge
        computeSize();
        try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
        savePrefs();
        buildHome();
        toast(new String[]{"Small phone", "Medium phone", "Large phone", "PC window"}[sizeIdx]);
        if (web != null && webShown) {
            String cu = null;
            try { cu = web.getUrl(); } catch (Throwable ignored) {}
            boolean local = cu != null && cu.startsWith("https://levi-");
            if (!local) { applyUa(sizeIdx == 3); web.reload(); }   // never reload Levi Call / music / store: it would drop the call
        }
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

    /** WebView.getUrl() may only run on the UI thread, but JavaScript bridge methods run on another thread. */
    private static String urlOnUi() {
        try {
            if (web == null) return null;
            if (android.os.Looper.myLooper() == android.os.Looper.getMainLooper()) return web.getUrl();
            final java.util.concurrent.FutureTask<String> ft = new java.util.concurrent.FutureTask<String>(new java.util.concurrent.Callable<String>() {
                @Override public String call() { try { return web != null ? web.getUrl() : null; } catch (Throwable t) { return null; } } });
            ui(ft);
            return ft.get(1500, java.util.concurrent.TimeUnit.MILLISECONDS);
        } catch (Throwable t) { return null; }
    }

    /** Called from page JavaScript when a text field gains / loses focus. */
    // ------------------------------------------------------------ Levionic (skin builder / importer)
    private static boolean skinOnly;
    private static View minBtn, sBtn;
    private static final String SK_BASE = "https://levi-skins.app/";
    private static final String PACK_UUID = "5b1f6c0e-3a6e-4c1d-9a55-2f7d3c9e11a1";
    private static final String MOD_UUID = "c7a2e8d4-81b0-4f3a-b6a9-0d4e5f6a7b82";

    private static void openSkin() {
        try {
            File f = new File(dataDir, "phone_skins.html");
            if (!f.exists()) { toast("Levionic page missing"); return; }
            showWeb(true);
            applyUa(false);
            if (zoomBox != null) zoomBox.setVisibility(View.GONE);
            titleTv.setText("Levionic");
            urlBox.setText("");
            if (tbRow != null) tbRow.setVisibility(View.GONE);
            web.loadDataWithBaseURL(SK_BASE, readAll(f), "text/html", "UTF-8", SK_BASE);
        } catch (Throwable t) { toast("Levionic error: " + t); }
    }

    private static boolean onSkinPage() {
        try { String u = web != null ? web.getUrl() : null; return u != null && u.startsWith("https://levi-skins.app"); } catch (Throwable t) { return false; }
    }

    private static void skinBack() {
        try {
            if (onSkinPage()) return;
            if (web != null && web.canGoBack()) {
                android.webkit.WebBackForwardList l = web.copyBackForwardList();
                int i = l.getCurrentIndex() - 1;
                String pu = i >= 0 ? l.getItemAtIndex(i).getUrl() : null;
                if (pu != null && pu.startsWith("http") && !pu.startsWith("https://levi-skins.app")) { web.goBack(); return; }
            }
            openSkin();
        } catch (Throwable t) { openSkin(); }
    }

    private static File skinStore() { File d = new File(dataDir, "levionic"); d.mkdirs(); return d; }

    private static org.json.JSONObject skinIndex() {
        try { File f = new File(skinStore(), "index.json"); if (f.exists()) return new org.json.JSONObject(readAll(f)); } catch (Throwable ignored) {}
        try { return new org.json.JSONObject().put("ver", 0).put("skins", new org.json.JSONArray()); } catch (Throwable t) { return new org.json.JSONObject(); }
    }

    private static void skinIndexSave(org.json.JSONObject o) {
        try { writeBytes(new File(skinStore(), "index.json"), o.toString().getBytes("UTF-8")); } catch (Throwable ignored) {}
    }

    private static void writeBytes(File f, byte[] b) throws Exception {
        File p = f.getParentFile(); if (p != null) p.mkdirs();
        FileOutputStream o = new FileOutputStream(f);
        try { o.write(b); } finally { o.close(); }
    }

    private static byte[] readBytes(File f) throws Exception {
        java.io.FileInputStream in = new java.io.FileInputStream(f);
        try { return readStream(in, 64 << 20); } finally { in.close(); }
    }

    private static byte[] readStream(InputStream in, int cap) throws Exception {
        java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[16384]; int n;
        while ((n = in.read(buf)) > 0) { bo.write(buf, 0, n); if (bo.size() > cap) throw new java.io.IOException("file too big"); }
        return bo.toByteArray();
    }

    private static String skinNote = "";

    private static void zipDir(java.util.zip.ZipOutputStream z, File d, String pre) throws Exception {
        File[] fs = d.listFiles();
        if (fs == null) return;
        for (File f : fs) {
            if (f.isDirectory()) zipDir(z, f, pre + f.getName() + "/");
            else { z.putNextEntry(new java.util.zip.ZipEntry(pre + f.getName())); z.write(readBytes(f)); z.closeEntry(); }
        }
    }

    /** The game's com.mojang folder (version isolation in the launcher moves it, so look in a few places). */
    private static File mojangDir() {
        List<File> c = new ArrayList<File>();
        try { File e = ctx.getExternalFilesDir(null); if (e != null) c.add(new File(e, "games/com.mojang")); } catch (Throwable ignored) {}
        File sd = android.os.Environment.getExternalStorageDirectory();
        c.add(new File(sd, "games/com.mojang"));
        try { scanMojang(new File(sd, "games"), 0, c); } catch (Throwable ignored) {}
        for (File d : c) if (new File(d, "minecraftWorlds").isDirectory()) return d;
        for (File d : c) if (d.isDirectory() && d.canWrite()) return d;
        return c.isEmpty() ? null : c.get(0);
    }

    private static void scanMojang(File d, int depth, List<File> out) {
        if (depth > 5 || d == null) return;
        File[] fs = d.listFiles();
        if (fs == null) return;
        for (File f : fs) {
            if (!f.isDirectory()) continue;
            if (f.getName().equals("com.mojang")) out.add(f); else scanMojang(f, depth + 1, out);
        }
    }

    private static String safeName(String s) {
        if (s == null) s = "";
        s = s.replaceAll("[\\r\\n=\\\\\"]", " ").replaceAll("\\s+", " ").trim();
        if (s.length() > 24) s = s.substring(0, 24).trim();
        return s.isEmpty() ? "Skin" : s;
    }

    private static Bitmap normSkin(byte[] data) {
        try {
            Bitmap b = BitmapFactory.decodeByteArray(data, 0, data.length);
            if (b == null) return null;
            if (b.getWidth() == 64 && b.getHeight() == 64) return b;
            if (b.getWidth() == 64 && b.getHeight() == 32) {
                Bitmap o = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888);
                android.graphics.Canvas c = new android.graphics.Canvas(o);
                c.drawBitmap(b, 0, 0, null);
                android.graphics.Rect s1 = new android.graphics.Rect(0, 16, 16, 32), s2 = new android.graphics.Rect(40, 16, 56, 32);
                c.drawBitmap(b, s1, new android.graphics.Rect(16, 48, 32, 64), null);
                c.drawBitmap(b, s2, new android.graphics.Rect(32, 48, 48, 64), null);
                return o;
            }
            if (b.getWidth() == b.getHeight() && b.getWidth() % 64 == 0 && b.getWidth() <= 512) return Bitmap.createScaledBitmap(b, 64, 64, false);
        } catch (Throwable ignored) {}
        return null;
    }

    /** returns the skin id, or null when the bytes are not a usable skin picture */
    private static String skinAdd(String id, String name, boolean slim, byte[] png) throws Exception {
        Bitmap b = normSkin(png);
        if (b == null) return null;
        java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
        b.compress(Bitmap.CompressFormat.PNG, 100, bo);
        org.json.JSONObject idx = skinIndex();
        org.json.JSONArray arr = idx.optJSONArray("skins");
        if (arr == null) { arr = new org.json.JSONArray(); idx.put("skins", arr); }
        int at = -1;
        if (id != null && !id.isEmpty()) for (int i = 0; i < arr.length(); i++) if (id.equals(arr.getJSONObject(i).optString("id"))) at = i;
        if (at < 0) id = "s" + Long.toString(System.currentTimeMillis(), 36) + Integer.toString((int) (Math.random() * 1296), 36);
        org.json.JSONObject e = new org.json.JSONObject().put("id", id).put("name", safeName(name)).put("slim", slim);
        if (at >= 0) arr.put(at, e); else arr.put(e);
        writeBytes(new File(skinStore(), id + ".png"), bo.toByteArray());
        skinIndexSave(idx);
        return id;
    }

    /** write / refresh the "Levionic Skins" skin pack inside the game folder; returns "" on success else the problem */
    private static String skinPackWrite() {
        try {
            org.json.JSONObject idx = skinIndex();
            org.json.JSONArray arr = idx.optJSONArray("skins");
            if (arr == null) arr = new org.json.JSONArray();
            idx.put("ver", idx.optInt("ver", 0) + 1);
            skinIndexSave(idx);
            boolean live = !"folder".equals(idx.optString("mode", "live"));
            File pack;
            if (live) pack = new File(skinStore(), "pack");
            else {
                File m = mojangDir();
                if (m == null) return "game folder not found";
                pack = new File(new File(m, "skin_packs"), "Levionic");
            }
            pack.mkdirs();
            if (!pack.isDirectory()) return "cannot create " + pack.getPath();
            File[] old = pack.listFiles();
            if (old != null) for (File f : old) if (f.getName().endsWith(".png")) f.delete();
            StringBuilder lang = new StringBuilder("skinpack.Levionic=Levionic Skins\n");
            org.json.JSONArray sj = new org.json.JSONArray();
            for (int i = 0; i < arr.length(); i++) {
                org.json.JSONObject s = arr.getJSONObject(i);
                String id = s.getString("id");
                File src = new File(skinStore(), id + ".png");
                if (!src.exists()) continue;
                writeBytes(new File(pack, id + ".png"), readBytes(src));
                sj.put(new org.json.JSONObject().put("localization_name", id).put("geometry", s.optBoolean("slim") ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom").put("texture", id + ".png").put("type", "free"));
                lang.append("skin.Levionic.").append(id).append('=').append(safeName(s.optString("name"))).append('\n');
            }
            int v = idx.optInt("ver", 1);
            org.json.JSONObject man = new org.json.JSONObject()
                .put("format_version", 1)
                .put("header", new org.json.JSONObject().put("name", "Levionic Skins").put("description", "Made with Levionic").put("uuid", PACK_UUID).put("version", new org.json.JSONArray().put(1).put(0).put(v)))
                .put("modules", new org.json.JSONArray().put(new org.json.JSONObject().put("type", "skin_pack").put("uuid", MOD_UUID).put("version", new org.json.JSONArray().put(1).put(0).put(0))));
            writeBytes(new File(pack, "manifest.json"), man.toString().getBytes("UTF-8"));
            writeBytes(new File(pack, "skins.json"), new org.json.JSONObject().put("serialize_name", "Levionic").put("localization_name", "Levionic").put("skins", sj).toString().getBytes("UTF-8"));
            writeBytes(new File(new File(pack, "texts"), "en_US.lang"), lang.toString().getBytes("UTF-8"));
            writeBytes(new File(new File(pack, "texts"), "languages.json"), "[\"en_US\"]".getBytes("UTF-8"));
            skinNote = "";
            if (live) {
                File mp = new File(skinStore(), "Levionic.mcpack");
                java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(new FileOutputStream(mp));
                zipDir(z, pack, "");
                z.close();
                return skinFire(mp);
            }
            return "";
        } catch (Throwable t) {
            return String.valueOf(t.getMessage() != null ? t.getMessage() : t);
        }
    }


    /** Hand a .mcpack/.mcaddon/.mcworld file to the RUNNING game, exactly like opening it from a file manager: Minecraft imports it live. */
    private static String skinFire(final File f) {
        try {
            final android.app.Activity a = gameActivity();
            if (a == null) return "game window not found";
            ui(new Runnable() { @Override public void run() {
                try {
                    try { android.os.StrictMode.setVmPolicy(new android.os.StrictMode.VmPolicy.Builder().build()); } catch (Throwable ignored) {}
                    Intent i = new Intent(Intent.ACTION_VIEW);
                    i.setDataAndType(Uri.fromFile(f), "application/octet-stream");
                    i.setComponent(new android.content.ComponentName(a.getPackageName(), a.getClass().getName()));
                    i.addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
                    a.startActivity(i);
                    if (skinOnly && !onSkinPage()) openSkin();   // leave the heavy website so the game stays smooth
                } catch (Throwable t) { toast("Send to Minecraft failed: " + t); }
            } });
            return "";
        } catch (Throwable t) { return String.valueOf(t); }
    }

    private static String extOf(String n) {
        if (n == null) return "";
        int q = n.indexOf('?'); if (q >= 0) n = n.substring(0, q);
        int d = n.lastIndexOf('.');
        return d < 0 ? "" : n.substring(d + 1).toLowerCase();
    }

    private static boolean packExt(String e) { return e.equals("mcpack") || e.equals("mcaddon") || e.equals("mcworld") || e.equals("mctemplate"); }


    private static final Object histLock = new Object();
    private static boolean isFail(String m) {
        if (m == null) return true;
        return m.startsWith("Could not") || m.startsWith("Download failed") || m.startsWith("Failed") || m.startsWith("That ") || m.startsWith("No ") || m.startsWith("Big file") || m.contains("saved, but") || m.startsWith("Unsupported");
    }
    private static void histAdd(String name, String msg, String file) {
        try {
            synchronized (histLock) {
                File f = new File(skinStore(), "history.json");
                org.json.JSONArray a = f.exists() ? new org.json.JSONArray(readAll(f)) : new org.json.JSONArray();
                org.json.JSONArray n = new org.json.JSONArray();
                org.json.JSONObject e = new org.json.JSONObject().put("t", System.currentTimeMillis()).put("name", name == null ? "Download" : name).put("msg", msg).put("ok", !isFail(msg));
                if (file != null) e.put("file", file);
                n.put(e);
                for (int i = 0; i < a.length() && i < 59; i++) n.put(a.get(i));
                writeBytes(f, n.toString().getBytes("UTF-8"));
            }
        } catch (Throwable ignored) {}
    }
    private static void report(String name, String msg, String file) { histAdd(name, msg, file); logJs(msg); }

    private static void logJs(String m) { try { skinJs(new org.json.JSONObject().put("t", "log").put("msg", m).toString()); } catch (Throwable ignored) {} }

    /** Any downloaded thing: skin picture, skin zip, or a Minecraft pack/world. Returns a short human message. */
    private static String contentHandle(byte[] d, String fname, String srcUrl, int depth) throws Exception {
        String ext = extOf(fname);
        String base = fname == null ? "Pack" : fname.replaceAll("\\?.*$", "").replaceAll("\\.[A-Za-z0-9]{2,8}$", "");
        if (base.isEmpty()) base = "Pack";
        base = base.replaceAll("[^A-Za-z0-9 _.-]", "_");
        if (isPng(d)) {
            int[] r = skinImportBytes(d, fname, 0);
            if (r[0] == 0) return "That picture is not a Minecraft skin (needs 64x64)";
            String err = skinPackWrite();
            return err.isEmpty() ? "Skin imported into Minecraft" : "Skin saved, but: " + err;
        }
        if (isZip(d)) {
            boolean hasManifest = false, hasSkins = false;
            java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(new java.io.ByteArrayInputStream(d));
            java.util.zip.ZipEntry ze; int c = 0;
            while ((ze = z.getNextEntry()) != null && c++ < 400) {
                String n = ze.getName().toLowerCase();
                if (n.equals("manifest.json") || n.endsWith("/manifest.json")) hasManifest = true;
                if (n.equals("skins.json") || n.endsWith("/skins.json")) hasSkins = true;
            }
            z.close();
            if (packExt(ext) || hasManifest) {
                String e2 = packExt(ext) ? ext : "mcpack";
                File dl = new File(new File(skinStore(), "dl"), base + "." + e2);
                writeBytes(dl, d);
                String err = skinFire(dl);
                return err.isEmpty() ? "Sent to Minecraft" : "Could not send: " + err;
            }
            int[] r = skinImportBytes(d, fname, 0);
            if (r[0] == 0) return "No skins or pack found inside that zip";
            String err = skinPackWrite();
            return err.isEmpty() ? r[0] + " skin(s) imported into Minecraft" : "Skins saved, but: " + err;
        }
        // not a file: maybe a web page, look for download links on it
        if (depth == 0 && srcUrl != null) {
            String html = new String(d, 0, Math.min(d.length, 2 << 20), "UTF-8");
            java.util.regex.Matcher m = java.util.regex.Pattern.compile("(?:href|src|content)=[\"']([^\"']+?\\.(?:mcpack|mcaddon|mcworld|mctemplate)[^\"']*)[\"']", java.util.regex.Pattern.CASE_INSENSITIVE).matcher(html);
            if (!m.find()) m = java.util.regex.Pattern.compile("(?:href|content)=[\"']([^\"']+?\\.(?:png|zip)(?:\\?[^\"']*)?)[\"']", java.util.regex.Pattern.CASE_INSENSITIVE).matcher(html);
            if (m.find()) {
                String link = new URL(new URL(srcUrl), m.group(1).replace("&amp;", "&")).toString();
                logJs("Found file on that page, downloading...");
                String nm = link.substring(link.lastIndexOf('/') + 1);
                return contentHandle(httpGet(link, null, null), nm, link, 1);
            }
        }
        return "That link has no downloadable Minecraft file";
    }

    private static void linkAsync(final String url) {
        new Thread(new Runnable() { @Override public void run() {
            try {
                logJs("Downloading...");
                String nm = url.substring(url.lastIndexOf('/') + 1);
                if (nm.length() > 40 || nm.isEmpty()) nm = "link";
                report(nm, contentHandle(httpGet(url, null, null), nm, url, 0), null);
            } catch (Throwable t) { report("link", "Failed: " + t.getMessage(), null); }
        } }).start();
    }

    // ---- watch the Downloads folder: whatever the player downloads (Chrome, Telegram...) is imported while the game keeps running
    private static volatile boolean watching;
    private static Thread watchTh;
    private static final java.util.HashSet<String> seen = new java.util.HashSet<String>();

    private static void watchSet(boolean on) {
        try { org.json.JSONObject i = skinIndex(); i.put("watch", on); skinIndexSave(i); } catch (Throwable ignored) {}
        if (on && !watching) {
            watching = true;
            watchTh = new Thread(new Runnable() { @Override public void run() {
                File dir = android.os.Environment.getExternalStoragePublicDirectory(android.os.Environment.DIRECTORY_DOWNLOADS);
                boolean first = true;
                while (watching) {
                    try {
                        File[] fs = dir.listFiles();
                        if (fs != null) {
                            for (File f : fs) {
                                if (!f.isFile()) continue;
                                String e = extOf(f.getName());
                                if (!(packExt(e) || e.equals("png") || e.equals("zip"))) continue;
                                String key = f.getName() + "|" + f.lastModified() + "|" + f.length();
                                if (seen.contains(key)) continue;
                                seen.add(key);
                                if (first) continue;   // files that were already there are ignored
                                if (System.currentTimeMillis() - f.lastModified() < 1500) { seen.remove(key); continue; }   // still being written
                                if (f.length() < 200 || f.length() > 120L * 1024 * 1024) continue;
                                try {
                                    byte[] d = readBytes(f);
                                    if (e.equals("png") && normSkin(d) == null) continue;
                                    if (e.equals("zip") && !isZip(d)) continue;
                                    report(f.getName(), contentHandle(d, f.getName(), null, 1), null);
                                } catch (Throwable t) { report(f.getName(), "Could not import: " + t.getMessage(), null); }
                            }
                        }
                        first = false;
                    } catch (Throwable ignored) {}
                    try { Thread.sleep(2500); } catch (InterruptedException ie) { return; }
                }
            } });
            watchTh.setDaemon(true);
            watchTh.start();
        } else if (!on) watching = false;
    }


    private static void skinNav(final boolean external) {
        ui(new Runnable() { @Override public void run() { if (tbRow != null) tbRow.setVisibility(external ? View.VISIBLE : View.GONE); } });
    }

    private static void httpToFile(String url, String ua, String cookie, File out) throws Exception {
        String cur = url;
        for (int hop = 0; hop < 8; hop++) {
            HttpURLConnection c = (HttpURLConnection) new URL(cur).openConnection();
            c.setInstanceFollowRedirects(false);
            c.setConnectTimeout(15000);
            c.setReadTimeout(40000);
            c.setRequestProperty("User-Agent", ua != null ? ua : UA);
            if (cookie != null && hop == 0) c.setRequestProperty("Cookie", cookie);
            int code = c.getResponseCode();
            if (code >= 300 && code < 400 && c.getHeaderField("Location") != null) { cur = new URL(new URL(cur), c.getHeaderField("Location")).toString(); continue; }
            if (code != 200) throw new java.io.IOException("HTTP " + code);
            File p = out.getParentFile(); if (p != null) p.mkdirs();
            InputStream in = c.getInputStream();
            FileOutputStream o = new FileOutputStream(out);
            try {
                byte[] buf = new byte[32768]; int n; long tot = 0, last = 0;
                while ((n = in.read(buf)) > 0) { o.write(buf, 0, n); tot += n; if (tot - last > 8L * 1024 * 1024) { last = tot; logJs("Downloaded " + (tot >> 20) + " MB..."); } if (tot > 600L * 1024 * 1024) throw new java.io.IOException("file too big"); }
            } finally { in.close(); o.close(); }
            return;
        }
        throw new java.io.IOException("too many redirects");
    }

    /** a download started inside Levionic's site browser: save it, then hand it to Minecraft / the skin library */
    private static void dlAsync(final String url, final String ua, final String cookie, final String fname0) {
        new Thread(new Runnable() { @Override public void run() {
            try {
                String fname = fname0 == null || fname0.isEmpty() ? "download.bin" : fname0.replaceAll("[^A-Za-z0-9 _.()-]", "_");
                File dl = new File(new File(skinStore(), "dl"), fname);
                httpToFile(url, ua, cookie, dl);
                String e = extOf(fname);
                if (packExt(e)) {
                    String err = skinFire(dl);
                    report(fname, err.isEmpty() ? "Sent to Minecraft" : "Could not send: " + err, fname);
                } else if (e.equals("jar")) {
                    report(fname, "That is a Java mod (.jar). Bedrock cannot use it.", null);
                } else if (dl.length() > (60L << 20)) {
                    report(fname, "Big file with an unknown type, not imported", null);
                } else {
                    report(fname, contentHandle(readBytes(dl), fname, null, 1), fname);
                }
            } catch (Throwable t) { report(fname0, "Download failed: " + t.getMessage(), null); }
        } }).start();
    }

    private static File outDir() {
        try {
            File d = new File(android.os.Environment.getExternalStoragePublicDirectory(android.os.Environment.DIRECTORY_DOWNLOADS), "Levionic");
            d.mkdirs();
            File t = new File(d, ".t"); FileOutputStream o = new FileOutputStream(t); o.close(); t.delete();
            return d;
        } catch (Throwable ignored) {}
        File e = ctx.getExternalFilesDir("Levionic");
        if (e != null) e.mkdirs();
        return e;
    }

    private static void skinJs(final String json) {
        ui(new Runnable() { @Override public void run() {
            try {
                if (onSkinPage()) web.evaluateJavascript("window.__lv&&window.__lv(" + org.json.JSONObject.quote(json) + ")", null);
                else { org.json.JSONObject o = new org.json.JSONObject(json); String m = o.optString("msg"); if (m.isEmpty() && o.optInt("n") > 0) m = "Imported " + o.optInt("n") + " skin(s) into Levionic"; if (!m.isEmpty()) toast(m); }
            } catch (Throwable ignored) {}
        } });
    }

    private static void skinReport(int n, int skipped, String why) {
        try {
            String err = n > 0 ? skinPackWrite() : "";
            org.json.JSONObject o = new org.json.JSONObject().put("t", "imp").put("n", n);
            String msg = "";
            if (n == 0) msg = why != null && !why.isEmpty() ? why : "No usable skin found in that file";
            else {
                if (skipped > 0) msg += skipped + " skipped (custom shape). ";
                if (!err.isEmpty()) msg += "Saved in Levionic, but could not write to game: " + err;
                else msg += "Imported " + n + " skin" + (n > 1 ? "s" : "") + " into Levionic" + ("folder".equals(skinIndex().optString("mode", "live")) ? ". Restart Minecraft to see them." : " and sent to Minecraft.");
            }
            o.put("msg", msg);
            histAdd("Skin", msg, null);
            skinJs(o.toString());
        } catch (Throwable ignored) {}
    }

    private static byte[] httpGet(String url, String ua, String cookie) throws Exception {
        String cur = url;
        for (int hop = 0; hop < 6; hop++) {
            HttpURLConnection c = (HttpURLConnection) new URL(cur).openConnection();
            c.setInstanceFollowRedirects(false);
            c.setConnectTimeout(15000);
            c.setReadTimeout(30000);
            c.setRequestProperty("User-Agent", ua != null ? ua : UA);
            if (cookie != null && hop == 0) c.setRequestProperty("Cookie", cookie);
            int code = c.getResponseCode();
            if (code >= 300 && code < 400 && c.getHeaderField("Location") != null) {
                cur = new URL(new URL(cur), c.getHeaderField("Location")).toString();
                continue;
            }
            if (code != 200) throw new java.io.IOException("HTTP " + code);
            InputStream in = c.getInputStream();
            try { return readStream(in, 60 << 20); } finally { in.close(); }
        }
        throw new java.io.IOException("too many redirects");
    }

    private static boolean isPng(byte[] b) { return b != null && b.length > 8 && (b[0] & 255) == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G'; }
    private static boolean isZip(byte[] b) { return b != null && b.length > 4 && b[0] == 'P' && b[1] == 'K'; }

    /** @return {imported, skipped} */
    private static int[] skinImportBytes(byte[] d, String name, int depth) throws Exception {
        int[] r = new int[2];
        if (isPng(d)) {
            String base = name == null ? "Skin" : name.replaceAll("\\.[A-Za-z0-9]{2,8}$", "");
            if (skinAdd(null, base, false, d) != null) r[0]++;
            return r;
        }
        if (!isZip(d) || depth > 2) return r;
        java.util.LinkedHashMap<String, byte[]> files = new java.util.LinkedHashMap<String, byte[]>();
        java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(new java.io.ByteArrayInputStream(d));
        java.util.zip.ZipEntry ze; int cnt = 0;
        while ((ze = z.getNextEntry()) != null && cnt++ < 800) {
            if (ze.isDirectory()) continue;
            String n = ze.getName().replace('\\', '/');
            if (n.contains("..")) continue;
            String ln = n.toLowerCase();
            if (!(ln.endsWith(".png") || ln.endsWith(".json") || ln.endsWith(".lang") || ln.endsWith(".mcpack") || ln.endsWith(".zip") || ln.endsWith(".mcaddon"))) continue;
            try { files.put(n, readStream(z, 24 << 20)); } catch (Throwable ignored) {}
        }
        z.close();
        String sjPath = null;
        for (String k : files.keySet()) if (k.equals("skins.json") || k.endsWith("/skins.json")) { sjPath = k; break; }
        if (sjPath != null) {
            String dir = sjPath.substring(0, sjPath.length() - "skins.json".length());
            org.json.JSONObject sj = new org.json.JSONObject(new String(files.get(sjPath), "UTF-8"));
            String ser = sj.optString("serialize_name", "");
            java.util.HashMap<String, String> lang = new java.util.HashMap<String, String>();
            byte[] lb = files.get(dir + "texts/en_US.lang");
            if (lb != null) for (String ln : new String(lb, "UTF-8").split("\n")) { int q = ln.indexOf('='); if (q > 0) lang.put(ln.substring(0, q).trim(), ln.substring(q + 1).split("##")[0].trim()); }
            org.json.JSONArray arr = sj.optJSONArray("skins");
            for (int i = 0; arr != null && i < arr.length() && r[0] < 80; i++) {
                org.json.JSONObject s = arr.getJSONObject(i);
                String geo = s.optString("geometry", "geometry.humanoid.custom");
                boolean slim = geo.toLowerCase().contains("slim");
                if (!geo.startsWith("geometry.humanoid.custom")) { r[1]++; continue; }
                byte[] tx = files.get(dir + s.optString("texture"));
                if (tx == null) continue;
                String loc = s.optString("localization_name", "Skin " + (i + 1));
                String nm = lang.get("skin." + ser + "." + loc);
                if (skinAdd(null, nm != null ? nm : loc, slim, tx) != null) r[0]++;
            }
            return r;
        }
        for (java.util.Map.Entry<String, byte[]> e : files.entrySet()) {
            String ln = e.getKey().toLowerCase();
            if (ln.endsWith(".mcpack") || ln.endsWith(".zip") || ln.endsWith(".mcaddon")) { int[] x = skinImportBytes(e.getValue(), null, depth + 1); r[0] += x[0]; r[1] += x[1]; }
        }
        for (java.util.Map.Entry<String, byte[]> e : files.entrySet()) {
            String k = e.getKey(), ln = k.toLowerCase();
            if (!ln.endsWith(".png") || ln.contains("pack_icon") || ln.contains("/textures/blocks") || ln.contains("/textures/items") || r[0] >= 80) continue;
            Bitmap b = null;
            try { b = BitmapFactory.decodeByteArray(e.getValue(), 0, e.getValue().length); } catch (Throwable ignored) {}
            if (b == null || b.getWidth() != 64 || (b.getHeight() != 64 && b.getHeight() != 32)) continue;
            String nm = k.substring(k.lastIndexOf('/') + 1).replaceAll("\\.png$", "");
            if (skinAdd(null, nm, nm.toLowerCase().contains("slim"), e.getValue()) != null) r[0]++;
        }
        return r;
    }

    private static void skinImportAsync(final String url, final String ua, final String cookie, final String fname) {
        new Thread(new Runnable() { @Override public void run() {
            try {
                byte[] d = httpGet(url, ua, cookie);
                int[] r = skinImportBytes(d, fname, 0);
                skinReport(r[0], r[1], isPng(d) || isZip(d) ? "No usable skin in that file" : "That link is not a skin or skin pack");
            } catch (Throwable t) { skinReport(0, 0, "Download failed: " + t.getMessage()); }
        } }).start();
    }

    private static void skinFetchName(final String name) {
        new Thread(new Runnable() { @Override public void run() {
            try {
                if (name == null || !name.matches("[A-Za-z0-9_]{1,16}")) { skinReport(0, 0, "That is not a valid player name"); return; }
                byte[] png = null; boolean slim = false; String real = name;
                try {
                    org.json.JSONObject p = new org.json.JSONObject(new String(httpGet("https://api.mojang.com/users/profiles/minecraft/" + name, null, null), "UTF-8"));
                    real = p.optString("name", name);
                    org.json.JSONObject prof = new org.json.JSONObject(new String(httpGet("https://sessionserver.mojang.com/session/minecraft/profile/" + p.getString("id"), null, null), "UTF-8"));
                    String val = prof.getJSONArray("properties").getJSONObject(0).getString("value");
                    org.json.JSONObject sk = new org.json.JSONObject(new String(android.util.Base64.decode(val, android.util.Base64.DEFAULT), "UTF-8")).getJSONObject("textures").getJSONObject("SKIN");
                    slim = sk.has("metadata") && "slim".equals(sk.getJSONObject("metadata").optString("model"));
                    png = httpGet(sk.getString("url").replace("http://", "https://"), null, null);
                } catch (Throwable first) {
                    try { png = httpGet("https://minotar.net/skin/" + name, null, null); } catch (Throwable second) { skinReport(0, 0, "Could not find skin for " + name); return; }
                }
                int n = skinAdd(null, real, slim, png) != null ? 1 : 0;
                skinReport(n, 0, "Could not read that skin");
            } catch (Throwable t) { skinReport(0, 0, "Lookup failed: " + t.getMessage()); }
        } }).start();
    }

    public static final class Bridge {
        private boolean skinPage() { String u = urlOnUi(); return u != null && u.startsWith("https://levi-skins.app"); }
        @JavascriptInterface public void lvOpen(final String url) {
            if (!skinPage() || url == null || !url.startsWith("https://")) return;
            ui(new Runnable() { @Override public void run() {
                try { if (tbRow != null) tbRow.setVisibility(View.VISIBLE); applyUa(false); titleTv.setText("Levionic"); urlBox.setText(url); web.loadUrl(url); toast("Tap a download button. It imports itself. H = back to Levionic"); }
                catch (Throwable t) { toast("Open failed: " + t); }
            } });
        }
        @JavascriptInterface public String lvHistory() {
            if (!skinPage()) return "[]";
            try { File f = new File(skinStore(), "history.json"); return f.exists() ? readAll(f) : "[]"; } catch (Throwable t) { return "[]"; }
        }
        @JavascriptInterface public void lvHistClear() {
            if (!skinPage()) return;
            try { new File(skinStore(), "history.json").delete(); } catch (Throwable ignored) {}
        }
        @JavascriptInterface public String lvReimport(String name) {
            if (!skinPage() || name == null || !name.matches("[A-Za-z0-9 _.()-]{1,80}")) return "Not allowed";
            File f = new File(new File(skinStore(), "dl"), name);
            if (!f.isFile()) return "The file is gone";
            String err = skinFire(f);
            histAdd(name, err.isEmpty() ? "Sent to Minecraft again" : "Could not send: " + err, name);
            return err.isEmpty() ? "Sent to Minecraft" : err;
        }
        @JavascriptInterface public void lvLink(String u) {
            if (!skinPage() || u == null) return;
            u = u.trim();
            if (u.startsWith("http")) linkAsync(u); else logJs("Paste a full link starting with http");
        }
        @JavascriptInterface public String lvPaste() {
            if (!skinPage()) return "";
            try {
                final java.util.concurrent.FutureTask<String> ft = new java.util.concurrent.FutureTask<String>(new java.util.concurrent.Callable<String>() { @Override public String call() {
                    try { android.content.ClipboardManager cm = (android.content.ClipboardManager) ctx.getSystemService(Context.CLIPBOARD_SERVICE);
                        if (cm != null && cm.hasPrimaryClip() && cm.getPrimaryClip().getItemCount() > 0) { CharSequence s = cm.getPrimaryClip().getItemAt(0).coerceToText(ctx); return s == null ? "" : s.toString(); } } catch (Throwable ignored) {}
                    return "";
                } });
                ui(ft);
                return ft.get(2, java.util.concurrent.TimeUnit.SECONDS);
            } catch (Throwable t) { return ""; }
        }
        @JavascriptInterface public void lvSetMode(String m) {
            if (!skinPage()) return;
            try { org.json.JSONObject i = skinIndex(); i.put("mode", "folder".equals(m) ? "folder" : "live"); skinIndexSave(i); } catch (Throwable ignored) {}
        }
        @JavascriptInterface public void lvWatch(boolean on) { if (skinPage()) watchSet(on); }
        @JavascriptInterface public String lvOpts() {
            if (!skinPage()) return "{}";
            try { org.json.JSONObject i = skinIndex(); File[] t = android.os.Environment.getExternalStoragePublicDirectory(android.os.Environment.DIRECTORY_DOWNLOADS).listFiles();
                return new org.json.JSONObject().put("mode", i.optString("mode", "live")).put("watch", watching).put("dlAccess", t != null).toString(); } catch (Throwable t) { return "{}"; }
        }
        @JavascriptInterface public String lvList() {
            if (!skinPage()) return "[]";
            try {
                org.json.JSONArray arr = skinIndex().optJSONArray("skins"), out = new org.json.JSONArray();
                for (int i = 0; arr != null && i < arr.length(); i++) {
                    org.json.JSONObject s = arr.getJSONObject(i);
                    File f = new File(skinStore(), s.getString("id") + ".png");
                    if (!f.exists()) continue;
                    s.put("png", android.util.Base64.encodeToString(readBytes(f), android.util.Base64.NO_WRAP));
                    out.put(s);
                }
                return out.toString();
            } catch (Throwable t) { return "[]"; }
        }
        @JavascriptInterface public String lvSave(String id, String name, boolean slim, String b64) {
            if (!skinPage()) return "{\"ok\":false,\"msg\":\"not allowed\"}";
            try {
                String nid = skinAdd(id, name, slim, android.util.Base64.decode(b64, android.util.Base64.DEFAULT));
                if (nid == null) return "{\"ok\":false,\"msg\":\"Skin picture is not valid\"}";
                String err = skinPackWrite();
                org.json.JSONObject o = new org.json.JSONObject().put("ok", err.isEmpty()).put("id", nid);
                if (!err.isEmpty()) o.put("msg", "Saved in Levionic, but the game folder is not writable (" + err + "). Use Export .mcpack in Library.");
                return o.toString();
            } catch (Throwable t) { return "{\"ok\":false,\"msg\":" + org.json.JSONObject.quote(String.valueOf(t)) + "}"; }
        }
        @JavascriptInterface public void lvDelete(String id) {
            if (!skinPage() || id == null || !id.matches("[a-z0-9]{3,24}")) return;
            try {
                org.json.JSONObject idx = skinIndex();
                org.json.JSONArray arr = idx.optJSONArray("skins"), n = new org.json.JSONArray();
                for (int i = 0; arr != null && i < arr.length(); i++) if (!id.equals(arr.getJSONObject(i).optString("id"))) n.put(arr.getJSONObject(i));
                idx.put("skins", n); skinIndexSave(idx);
                new File(skinStore(), id + ".png").delete();
                skinPackWrite();
            } catch (Throwable ignored) {}
        }
        @JavascriptInterface public String lvInfo() {
            if (!skinPage()) return "{}";
            try {
                org.json.JSONObject idx = skinIndex();
                File m = mojangDir();
                org.json.JSONObject o = new org.json.JSONObject().put("count", idx.optJSONArray("skins") != null ? idx.optJSONArray("skins").length() : 0).put("ver", idx.optInt("ver", 0));
                if (m != null) o.put("path", new File(new File(m, "skin_packs"), "Levionic").getPath());
                return o.toString();
            } catch (Throwable t) { return "{}"; }
        }
        @JavascriptInterface public String lvExport() {
            if (!skinPage()) return "not allowed";
            try {
                String err = skinPackWrite();
                File m = mojangDir();
                File pack = new File(new File(m, "skin_packs"), "Levionic");
                File out = new File(outDir(), "Levionic.mcpack");
                java.util.zip.ZipOutputStream z = new java.util.zip.ZipOutputStream(new FileOutputStream(out));
                zipDir(z, pack, "");
                z.close();
                return "Saved " + out.getPath();
            } catch (Throwable t) { return "Export failed: " + t.getMessage(); }
        }
        @JavascriptInterface public String lvDownload(String name, String b64) {
            if (!skinPage()) return "not allowed";
            try {
                File out = new File(outDir(), safeName(name).replace('/', '_') + ".png");
                writeBytes(out, android.util.Base64.decode(b64, android.util.Base64.DEFAULT));
                return "Saved " + out.getPath();
            } catch (Throwable t) { return "Save failed: " + t.getMessage(); }
        }
        @JavascriptInterface public void lvFetchName(String n) { if (skinPage()) skinFetchName(n); }
        @JavascriptInterface public void lvFetchUrl(String u) { if (skinPage() && u != null && u.startsWith("http")) skinImportAsync(u, null, null, "Skin"); }
        @JavascriptInterface public String micStatus() {
            try { return ctx.checkSelfPermission("android.permission.RECORD_AUDIO") == PackageManager.PERMISSION_GRANTED ? "granted" : "NOT granted to the game app"; }
            catch (Throwable t) { return "unknown"; }
        }
        @JavascriptInterface public void askMic() { ui(new Runnable() { @Override public void run() { askMic(); } }); }
        private boolean callPage() { String u = urlOnUi(); return u != null && u.startsWith("https://levi-call.app"); }
        @JavascriptInterface public String shareStart() { if (!callPage()) return "not allowed"; return startShare(); }
        @JavascriptInterface public void shareStop() { stopShare(); }
        @JavascriptInterface public String micStart() { if (!callPage()) return "not allowed"; return startNativeMic(); }
        @JavascriptInterface public void micStop() { stopNativeMic(); }
        @JavascriptInterface public void notifyUser(final String title, final String text, final boolean ring) {
            if (!callPage()) return;
            ui(new Runnable() { @Override public void run() { postNote(title, text, ring); } });
        }
        @JavascriptInterface public void webMedia(final String kind, final String id) {
            if (kind == null || id == null || !id.matches("r[0-9]{1,6}") || !(kind.equals("mic") || kind.equals("screen"))) return;
            new Thread(new Runnable() { @Override public void run() { handleWebMedia(kind, id); } }).start();
        }
        @JavascriptInterface public void webMediaStop(String kind) {
            if ("mic".equals(kind)) stopNativeMic(); else if ("screen".equals(kind)) stopShare();
        }
        private boolean trusted() { String u = urlOnUi(); return u != null && u.startsWith("https://levi-store.app"); }
        @JavascriptInterface public void getApp(final String pkg) {
            if (!trusted() || pkg == null || !pkg.matches("[A-Za-z0-9_.]{3,80}")) return;
            ui(new Runnable() { @Override public void run() { playStore("market://details?id=" + pkg, "https://play.google.com/store/apps/details?id=" + pkg); } });
        }
        @JavascriptInterface public void searchPlay(final String q) {
            if (!trusted() || q == null) return;
            final String e = Uri.encode(q);
            ui(new Runnable() { @Override public void run() { playStore("market://search?q=" + e + "&c=apps", "https://play.google.com/store/search?q=" + e + "&c=apps"); } });
        }
        @JavascriptInterface public void openDownloads() {
            if (!trusted()) return;
            ui(new Runnable() { @Override public void run() {
                try { Intent i = new Intent(android.app.DownloadManager.ACTION_VIEW_DOWNLOADS); i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | 0x00001000); ctx.startActivity(i); }
                catch (Throwable t) { toast("Open your Files app > Downloads"); } } });
        }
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
    private static final class AppItem { String name, link; int color; boolean desktop; }

    private static List<AppItem> parseApps(String text) {
        List<AppItem> out = new ArrayList<AppItem>();
        for (String line : text.split("\n")) {
            line = line.trim();
            if (line.isEmpty() || line.startsWith("#")) continue;
            String[] p = line.split("\\|");
            if (p.length < 2) continue;
            AppItem a = new AppItem();
            a.name = p[0].trim();
            a.link = p[1].trim();
            a.color = PALETTE[Math.abs(a.name.hashCode()) % PALETTE.length];
            for (int i = 2; i < p.length; i++) {
                String q = p[i].trim();
                if (q.equalsIgnoreCase("desktop")) a.desktop = true;
                else { try { a.color = Color.parseColor(q); } catch (Throwable ignored) {} }
            }
            out.add(a);
        }
        return out;
    }

    private static String readAll(File f) throws Exception {
        BufferedReader r = new BufferedReader(new FileReader(f));
        StringBuilder sb = new StringBuilder();
        String l;
        while ((l = r.readLine()) != null) sb.append(l).append('\n');
        r.close();
        return sb.toString();
    }

    private static void writeText(File f, String t) throws Exception {
        File p = f.getParentFile();
        if (p != null) p.mkdirs();
        Writer w = new OutputStreamWriter(new FileOutputStream(f), "UTF-8");
        w.write(t);
        w.close();
    }

    private static List<AppItem> readApps() {
        try {
            File f = new File(appsPath);
            String text = f.exists() ? readAll(f) : "";
            if (!text.contains(MARK)) {   // first run, or an older default list: write the new defaults and keep the user's own extras
                StringBuilder sb = new StringBuilder(DEFAULT_APPS);
                List<AppItem> defs = parseApps(DEFAULT_APPS);
                for (AppItem o : parseApps(text)) {
                    boolean dup = o.link.equals("https://discord.com/app") || o.link.equals("setup:") || o.link.equals("app:com.instagram.android") || o.link.equals("app:com.google.android.youtube")
                            || o.link.equals("app:com.whatsapp") || o.link.equals("app:com.spotify.music") || o.link.equals("app:org.telegram.messenger");   // removed tiles
                    for (AppItem d : defs) if (d.name.equalsIgnoreCase(o.name) || d.link.equals(o.link)) dup = true;
                    if (!dup) sb.append(o.name).append('|').append(o.link).append('|').append(String.format("#%06X", o.color & 0xFFFFFF)).append(o.desktop ? "|desktop" : "").append('\n');
                }
                text = sb.toString();
                writeText(f, text);
            }
            return parseApps(text);
        } catch (Throwable t) {
            status = "apps file: " + t;
            return parseApps(DEFAULT_APPS);
        }
    }

    private static void writeApps(List<AppItem> items) {
        try {
            StringBuilder sb = new StringBuilder();
            for (String h : DEFAULT_APPS.split("\n")) if (h.startsWith("#")) sb.append(h).append('\n');
            for (AppItem a : items) sb.append(a.name).append('|').append(a.link).append('|').append(String.format("#%06X", a.color & 0xFFFFFF)).append(a.desktop ? "|desktop" : "").append('\n');
            writeText(new File(appsPath), sb.toString());
        } catch (Throwable t) { status = "apps file: " + t; }
    }

    private static String hostOf(String link) {
        try { String h = Uri.parse(link).getHost(); return h == null ? "" : h; } catch (Throwable t) { return ""; }
    }

    /** Real icons: installed apps use their own icon, websites use their favicon (downloaded once, then cached on disk). */
    private static void loadIcon(final AppItem a, final ImageView iv, final TextView letter) {
        new Thread(new Runnable() {
            @Override public void run() {
                Bitmap bm = null;
                try {
                    if (a.link.startsWith("app:")) {
                        android.graphics.drawable.Drawable d = ctx.getPackageManager().getApplicationIcon(a.link.substring(4).trim());
                        bm = Bitmap.createBitmap(96, 96, Bitmap.Config.ARGB_8888);
                        android.graphics.Canvas c = new android.graphics.Canvas(bm);
                        d.setBounds(0, 0, 96, 96);
                        d.draw(c);
                    } else if (a.link.startsWith("http")) {
                        String host = hostOf(a.link);
                        File dir = new File(dataDir, "icons");
                        dir.mkdirs();
                        File f = new File(dir, host + ".png");
                        if (!f.exists() || f.length() < 200) {
                            HttpURLConnection c = (HttpURLConnection) new URL("https://www.google.com/s2/favicons?domain=" + host + "&sz=128").openConnection();
                            c.setConnectTimeout(8000);
                            c.setReadTimeout(8000);
                            InputStream in = c.getInputStream();
                            FileOutputStream out = new FileOutputStream(f);
                            byte[] buf = new byte[8192];
                            int n;
                            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                            out.close();
                            in.close();
                        }
                        bm = BitmapFactory.decodeFile(f.getPath());
                    }
                } catch (Throwable ignored) {}
                if (bm == null || bm.getWidth() < 24) return;
                final Bitmap fin = bm;
                ui(new Runnable() {
                    @Override public void run() {
                        iv.setImageBitmap(fin);
                        iv.setVisibility(View.VISIBLE);
                        letter.setVisibility(View.GONE);
                    }
                });
            }
        }).start();
    }

    private static void buildHome() {
        homeBox.removeAllViews();
        // clock widget
        TextClock clk = new TextClock(ctx);
        clk.setFormat12Hour("h:mm");
        clk.setFormat24Hour("HH:mm");
        clk.setTextSize(36);
        clk.setTextColor(Color.WHITE);
        clk.setShadowLayer(6, 0, 2, 0xFF000000);
        clk.setGravity(Gravity.CENTER);
        homeBox.addView(clk, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        TextClock dt = new TextClock(ctx);
        dt.setFormat12Hour("EEEE, d MMM");
        dt.setFormat24Hour("EEEE, d MMM");
        dt.setTextSize(11);
        dt.setTextColor(0xFFE2E8F0);
        dt.setShadowLayer(4, 0, 1, 0xFF000000);
        dt.setGravity(Gravity.CENTER);
        homeBox.addView(dt, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        View gap = new View(ctx);
        homeBox.addView(gap, new LinearLayout.LayoutParams(1, px(10)));

        final List<AppItem> apps = readApps();
        final int cols = Math.max(3, lp.width / px(96));
        final int tileW = Math.max(px(60), (lp.width - px(24)) / cols);
        final int icon = Math.min(px(54), tileW - px(16));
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
            FrameLayout ic = new FrameLayout(ctx);
            ic.setBackground(rounded(0xCCFFFFFF, 15));
            TextView letter = label(a.name.isEmpty() ? "?" : a.name.substring(0, 1).toUpperCase(), 22, Color.WHITE);
            letter.setGravity(Gravity.CENTER);
            letter.setBackground(rounded(a.color, 15));
            ic.addView(letter, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            ImageView iv = new ImageView(ctx);
            iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
            iv.setPadding(px(8), px(8), px(8), px(8));
            iv.setVisibility(View.GONE);
            ic.addView(iv, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            tile.addView(ic, new LinearLayout.LayoutParams(icon, icon));
            TextView nm = label(a.name, 10, Color.WHITE);
            nm.setGravity(Gravity.CENTER);
            nm.setSingleLine(true);
            nm.setEllipsize(TextUtils.TruncateAt.END);
            nm.setShadowLayer(4, 0, 1, 0xFF000000);
            LinearLayout.LayoutParams nlp = new LinearLayout.LayoutParams(tileW - px(4), ViewGroup.LayoutParams.WRAP_CONTENT);
            nlp.topMargin = px(3);
            tile.addView(nm, nlp);
            if (a.link.startsWith("call:")) { letter.setText("\u260E"); letter.setTextSize(24); }
            else if (a.link.startsWith("gothic:")) { letter.setText("\uD83E\uDD87"); letter.setTextSize(24); }
            else if (a.link.startsWith("imagine:")) { letter.setText("\u2728"); letter.setTextSize(24); }
            else if (a.link.startsWith("music:")) { letter.setText("\u266B"); letter.setTextSize(24); }
            else if (a.link.startsWith("store:")) { letter.setText("\u2B07"); letter.setTextSize(24); }
            else loadIcon(a, iv, letter);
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
            tile.setOnTouchListener(new View.OnTouchListener() {
                @Override public boolean onTouch(View v, MotionEvent e) {
                    int ac = e.getActionMasked();
                    if (ac == MotionEvent.ACTION_DOWN) v.animate().scaleX(0.88f).scaleY(0.88f).setDuration(90).start();
                    else if (ac == MotionEvent.ACTION_UP || ac == MotionEvent.ACTION_CANCEL) v.animate().scaleX(1f).scaleY(1f).setDuration(140).setInterpolator(new android.view.animation.OvershootInterpolator(2.2f)).start();
                    return false;
                }
            });
            tile.setAlpha(0f);
            tile.setTranslationY(px(16));
            tile.animate().alpha(1f).translationY(0f).setStartDelay(50L * i).setDuration(280).setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
            row.addView(tile, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        if (row != null) {
            int rem = apps.size() % cols;
            if (rem != 0) for (int k = rem; k < cols; k++) row.addView(new View(ctx), new LinearLayout.LayoutParams(0, 1, 1f));
        }
        TextView hint = label("Long-press removes a tile. Open a site and tap * to add it. Edit phone_apps.txt for more.", 9, 0xFFCBD5E1);
        hint.setShadowLayer(3, 0, 1, 0xFF000000);
        hint.setPadding(px(6), px(10), px(6), 0);
        homeBox.addView(hint);
    }

    private static void launch(AppItem a) {
        if (a.link.startsWith("app:")) { launchPackage(a.link.substring(4).trim(), a.name); return; }
        if (a.link.startsWith("call:")) { openCall(); return; }
        if (a.link.startsWith("imagine:")) { openImagine(); return; }
        if (a.link.startsWith("gothic:")) { openGothic(); return; }
        if (a.link.startsWith("music:")) { openMusic(); return; }
        if (a.link.startsWith("store:")) { openStore(); return; }
        openUrl(a.link, a.desktop);
    }

    /** WebView getUserMedia fails (NotReadableError) unless the host app really holds RECORD_AUDIO, so ask for it through the game's activity. */
    private static void askMic() {
        try {
            if (Build.VERSION.SDK_INT < 23) return;
            final java.util.ArrayList<String> need = new java.util.ArrayList<String>();
            if (ctx.checkSelfPermission("android.permission.RECORD_AUDIO") != PackageManager.PERMISSION_GRANTED) need.add("android.permission.RECORD_AUDIO");
            if (need.isEmpty()) return;
            Class<?> at = Class.forName("android.app.ActivityThread");
            Object cur = at.getMethod("currentActivityThread").invoke(null);
            java.lang.reflect.Field f = at.getDeclaredField("mActivities");
            f.setAccessible(true);
            java.util.Map<?, ?> m = (java.util.Map<?, ?>) f.get(cur);
            for (Object rec : m.values()) {
                java.lang.reflect.Field af = rec.getClass().getDeclaredField("activity");
                af.setAccessible(true);
                final android.app.Activity act = (android.app.Activity) af.get(rec);
                if (act == null) continue;
                act.runOnUiThread(new Runnable() { @Override public void run() {
                    try { act.requestPermissions(need.toArray(new String[0]), 7731); } catch (Throwable ignored) {} } });
                toast("Allow the microphone, then try the call again");
                return;
            }
        } catch (Throwable t) { toast("Mic permission: " + t); }
    }

    /* ---------- live game screen share (frames of the game window, sent to call friends) ---------- */
    private static volatile boolean sharing;
    private static android.os.HandlerThread shThread;
    private static android.os.Handler shH;
    private static android.graphics.Bitmap shBmp;

    private static android.app.Activity gameActivity() {
        try {
            Class<?> at = Class.forName("android.app.ActivityThread");
            Object cur = at.getMethod("currentActivityThread").invoke(null);
            java.lang.reflect.Field f = at.getDeclaredField("mActivities");
            f.setAccessible(true);
            java.util.Map<?, ?> m = (java.util.Map<?, ?>) f.get(cur);
            android.app.Activity first = null;
            for (Object rec : m.values()) {
                java.lang.reflect.Field af = rec.getClass().getDeclaredField("activity");
                af.setAccessible(true);
                android.app.Activity act = (android.app.Activity) af.get(rec);
                if (act == null) continue;
                if (first == null) first = act;
                try {
                    java.lang.reflect.Field pf = rec.getClass().getDeclaredField("paused");
                    pf.setAccessible(true);
                    if (!pf.getBoolean(rec)) return act;
                } catch (Throwable ignored) {}
            }
            return first;
        } catch (Throwable t) { return null; }
    }

    private static android.view.SurfaceView findSv(View v) {
        if (v instanceof android.view.SurfaceView) return (android.view.SurfaceView) v;
        if (v instanceof android.view.ViewGroup) {
            android.view.ViewGroup g = (android.view.ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) {
                android.view.SurfaceView r = findSv(g.getChildAt(i));
                if (r != null) return r;
            }
        }
        return null;
    }

    private static final android.graphics.Bitmap[] shBmps = new android.graphics.Bitmap[2];
    private static final java.util.concurrent.atomic.AtomicBoolean[] shBusy = { new java.util.concurrent.atomic.AtomicBoolean(), new java.util.concurrent.atomic.AtomicBoolean() };
    private static int shIdx;
    private static android.os.Handler shEnc;
    private static android.os.HandlerThread shEncThread;
    private static final java.util.concurrent.atomic.AtomicInteger shInFlight = new java.util.concurrent.atomic.AtomicInteger();

    private static final Runnable shTick = new Runnable() {
        @Override public void run() {
            if (!sharing) return;
            final long t0 = android.os.SystemClock.uptimeMillis();
            try {
                android.app.Activity a = gameActivity();
                if (a == null) { shH.postDelayed(this, 700); return; }
                android.view.SurfaceView sv = findSv(a.getWindow().getDecorView());
                int vw = sv != null ? sv.getWidth() : a.getWindow().getDecorView().getWidth();
                int vh = sv != null ? sv.getHeight() : a.getWindow().getDecorView().getHeight();
                if (vw <= 0 || vh <= 0) { shH.postDelayed(this, 700); return; }
                final int k = shIdx;
                if (shBusy[k].get()) { shH.postDelayed(this, 8); return; }   // encoder still on this buffer: wait a moment
                int w = 576, h = Math.max(2, w * vh / vw);
                if (shBmps[k] == null || shBmps[k].getWidth() != w || shBmps[k].getHeight() != h)
                    shBmps[k] = android.graphics.Bitmap.createBitmap(w, h, android.graphics.Bitmap.Config.ARGB_8888);
                final android.graphics.Bitmap bmp = shBmps[k];
                shBusy[k].set(true);
                shIdx = 1 - k;
                android.view.PixelCopy.OnPixelCopyFinishedListener l = new android.view.PixelCopy.OnPixelCopyFinishedListener() {
                    @Override public void onPixelCopyFinished(int res) {
                        if (res == android.view.PixelCopy.SUCCESS && sharing && shInFlight.get() < 2) {
                            shInFlight.incrementAndGet();
                            shEnc.post(new Runnable() { @Override public void run() {
                                try {
                                    java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream(48000);
                                    bmp.compress(android.graphics.Bitmap.CompressFormat.JPEG, 62, bo);
                                    shBusy[k].set(false);
                                    final String b64 = android.util.Base64.encodeToString(bo.toByteArray(), android.util.Base64.NO_WRAP);
                                    ui(new Runnable() { @Override public void run() {
                                        try {
                                            if (web == null || web.getUrl() == null || !(webMediaOn || web.getUrl().startsWith("https://levi-call.app"))) { sharing = false; return; }
                                            web.evaluateJavascript("window.__gf&&window.__gf('" + b64 + "')", null);
                                        } catch (Throwable ignored) {} finally { shInFlight.decrementAndGet(); }
                                    } });
                                } catch (Throwable t) { shBusy[k].set(false); shInFlight.decrementAndGet(); }
                            } });
                        } else shBusy[k].set(false);
                        if (sharing) {
                            long spent = android.os.SystemClock.uptimeMillis() - t0;
                            shH.postDelayed(shTick, res == android.view.PixelCopy.SUCCESS ? Math.max(0L, 33L - spent) : 600);
                        }
                    }
                };
                if (sv != null) android.view.PixelCopy.request(sv, bmp, l, shH);
                else if (Build.VERSION.SDK_INT >= 26) android.view.PixelCopy.request(a.getWindow(), bmp, l, shH);
                else { shBusy[k].set(false); shH.postDelayed(this, 1000); }
            } catch (Throwable t) { if (sharing) shH.postDelayed(this, 800); }
        }
    };

    /* ---------- native microphone (used when the WebView cannot open the mic) ---------- */
    private static volatile boolean micOn;
    private static android.media.AudioRecord micRec;
    private static Thread micTh;

    private static byte mulaw(short pcm) {
        int s = pcm; int sign = (s >> 8) & 0x80; if (sign != 0) s = -s;
        if (s > 32635) s = 32635; s += 0x84;
        int exp = 7; for (int m = 0x4000; (s & m) == 0 && exp > 0; m >>= 1) exp--;
        int man = (s >> (exp + 3)) & 0x0F;
        return (byte) ~(sign | (exp << 4) | man);
    }

    private static String startNativeMic() {
        if (Build.VERSION.SDK_INT < 23) return "needs Android 6+";
        if (micOn) return "ok";
        if (ctx.checkSelfPermission("android.permission.RECORD_AUDIO") != PackageManager.PERMISSION_GRANTED) return "game app has no mic permission";
        int min = android.media.AudioRecord.getMinBufferSize(16000, android.media.AudioFormat.CHANNEL_IN_MONO, android.media.AudioFormat.ENCODING_PCM_16BIT);
        int[] srcs = { android.media.MediaRecorder.AudioSource.VOICE_COMMUNICATION, android.media.MediaRecorder.AudioSource.MIC,
                       android.media.MediaRecorder.AudioSource.VOICE_RECOGNITION, android.media.MediaRecorder.AudioSource.DEFAULT };
        StringBuilder why = new StringBuilder();
        for (int src : srcs) {
            android.media.AudioRecord r = null;
            try {
                r = new android.media.AudioRecord(src, 16000, android.media.AudioFormat.CHANNEL_IN_MONO,
                        android.media.AudioFormat.ENCODING_PCM_16BIT, Math.max(min, 3840) * 2);
                if (r.getState() != android.media.AudioRecord.STATE_INITIALIZED) { why.append("src" + src + " not initialized; "); r.release(); continue; }
                r.startRecording();
                if (r.getRecordingState() != android.media.AudioRecord.RECORDSTATE_RECORDING) { why.append("src" + src + " would not start; "); r.release(); continue; }
                try { if (android.media.audiofx.AcousticEchoCanceler.isAvailable()) android.media.audiofx.AcousticEchoCanceler.create(r.getAudioSessionId()).setEnabled(true); } catch (Throwable ignored) {}
                try { if (android.media.audiofx.NoiseSuppressor.isAvailable()) android.media.audiofx.NoiseSuppressor.create(r.getAudioSessionId()).setEnabled(true); } catch (Throwable ignored) {}
                micRec = r; micOn = true;
                final android.media.AudioRecord rec = r;
                micTh = new Thread(new Runnable() { @Override public void run() {
                    short[] buf = new short[960];
                    byte[] enc = new byte[960];
                    while (micOn) {
                        int n = rec.read(buf, 0, buf.length);
                        if (n <= 0) { if (n < 0) break; continue; }
                        double sum = 0;
                        for (int i = 0; i < n; i++) { sum += (double) buf[i] * buf[i]; enc[i] = mulaw(buf[i]); }
                        final double lvl = Math.sqrt(sum / n) / 32768.0;
                        final String b64 = android.util.Base64.encodeToString(enc, 0, n, android.util.Base64.NO_WRAP);
                        final String lv = String.format(java.util.Locale.US, "%.4f", lvl);
                        ui(new Runnable() { @Override public void run() {
                            try {
                                if (web == null || web.getUrl() == null || !(webMediaOn || web.getUrl().startsWith("https://levi-call.app"))) { micOn = false; return; }
                                web.evaluateJavascript("window.__am&&window.__am('" + b64 + "'," + lv + ")", null);
                            } catch (Throwable ignored) {}
                        } });
                    }
                    try { rec.stop(); } catch (Throwable ignored) {}
                    try { rec.release(); } catch (Throwable ignored) {}
                    micOn = false;
                } }, "lv-mic");
                micTh.setDaemon(true);
                micTh.start();
                return "ok";
            } catch (Throwable t) {
                why.append("src" + src + ": " + t + "; ");
                try { if (r != null) r.release(); } catch (Throwable ignored) {}
            }
        }
        String extra = "";
        try {
            android.media.AudioManager am = (android.media.AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
            if (Build.VERSION.SDK_INT >= 24) extra += " other apps recording now: " + am.getActiveRecordingConfigurations().size() + ";";
            extra += " mic muted by system: " + am.isMicrophoneMute() + "; audio mode: " + am.getMode() + "; android " + Build.VERSION.SDK_INT;
        } catch (Throwable ignored) {}
        return "cannot open mic: " + why + extra;
    }

    private static void stopNativeMic() { micOn = false; }

    private static String startShare() {
        if (Build.VERSION.SDK_INT < 24) return "Needs Android 7 or newer";
        if (sharing) return "ok";
        if (gameActivity() == null) return "Game window not found";
        sharing = true;
        try {
            if (shThread == null) { shThread = new android.os.HandlerThread("lv-share"); shThread.setDaemon(true); shThread.start(); shH = new android.os.Handler(shThread.getLooper()); }
            if (shEncThread == null) { shEncThread = new android.os.HandlerThread("lv-share-enc"); shEncThread.setDaemon(true); shEncThread.start(); shEnc = new android.os.Handler(shEncThread.getLooper()); }
            shBusy[0].set(false); shBusy[1].set(false); shInFlight.set(0);
            shH.post(shTick);
        } catch (Throwable t) { sharing = false; return "Share error: " + t; }
        return "ok";
    }

    private static void stopShare() { sharing = false; }

    /* ---------- Android notifications (friend requests, calls, messages) ---------- */
    private static int noteId = 100;
    private static void postNote(String title, String text, boolean ring) {
        try {
            boolean seen = built && rootAttached && !rootHidden && !minimized && webShown && web != null && web.getUrl() != null && web.getUrl().startsWith("https://levi-call.app");
            if (ring && (rootHidden || minimized || !rootAttached)) { try { doShow(appsPath); } catch (Throwable ignored) {} }
            if (seen) return;
            if (title == null) title = "Levi Call";
            if (text == null) text = "";
            if (title.length() > 80) title = title.substring(0, 80);
            if (text.length() > 160) text = text.substring(0, 160);
            if (Build.VERSION.SDK_INT >= 33 && ctx.checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED) {
                askPerm("android.permission.POST_NOTIFICATIONS", 7732);
                toast(title + (text.isEmpty() ? "" : ": " + text));
                return;
            }
            android.app.NotificationManager nm = (android.app.NotificationManager) ctx.getSystemService(Context.NOTIFICATION_SERVICE);
            android.app.Notification.Builder b;
            if (Build.VERSION.SDK_INT >= 26) {
                android.app.NotificationChannel ch = new android.app.NotificationChannel("levi_call", "Levi Call", android.app.NotificationManager.IMPORTANCE_HIGH);
                nm.createNotificationChannel(ch);
                b = new android.app.Notification.Builder(ctx, "levi_call");
            } else b = new android.app.Notification.Builder(ctx);
            int ic = ctx.getApplicationInfo().icon;
            b.setSmallIcon(ic != 0 ? ic : android.R.drawable.stat_notify_chat).setContentTitle(title).setContentText(text).setAutoCancel(true);
            try {
                Intent li = ctx.getPackageManager().getLaunchIntentForPackage(ctx.getPackageName());
                if (li != null) b.setContentIntent(android.app.PendingIntent.getActivity(ctx, 0, li, android.app.PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 23 ? android.app.PendingIntent.FLAG_IMMUTABLE : 0)));
            } catch (Throwable ignored) {}
            nm.notify(noteId++ % 40 + 100, b.build());
        } catch (Throwable t) { toast(String.valueOf(title)); }
    }

    private static void askPerm(final String perm, final int code) {
        try {
            if (Build.VERSION.SDK_INT < 23) return;
            final android.app.Activity act = gameActivity();
            if (act == null) return;
            act.runOnUiThread(new Runnable() { @Override public void run() { try { act.requestPermissions(new String[]{perm}, code); } catch (Throwable ignored) {} } });
        } catch (Throwable ignored) {}
    }

    private static void openCall() {
        try {
            File f = new File(dataDir, "phone_call.html");
            if (!f.exists()) { toast("Call page missing"); return; }
            showWeb(true);
            applyUa(false);
            if (zoomBox != null) zoomBox.setVisibility(View.GONE);
            askMic();
            titleTv.setText("Levi Call");
            urlBox.setText("");
            web.loadDataWithBaseURL("https://levi-call.app/", readAll(f), "text/html", "UTF-8", "https://levi-call.app/");
        } catch (Throwable t) { toast("Call error: " + t); }
    }

    private static void playStore(String market, String web) {
        try {
            Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(market));
            i.setPackage("com.android.vending");
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | 0x00001000);
            ctx.startActivity(i);
        } catch (Throwable t) {
            try {
                Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(web));
                i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | 0x00001000);
                ctx.startActivity(i);
            } catch (Throwable t2) { toast("Play Store not available"); }
        }
    }

    private static void openStore() {
        try {
            File f = new File(dataDir, "phone_store.html");
            if (!f.exists()) { toast("Store page missing"); return; }
            showWeb(true);
            applyUa(false);
            if (zoomBox != null) zoomBox.setVisibility(View.GONE);
            titleTv.setText("App Store");
            urlBox.setText("");
            web.loadDataWithBaseURL("https://levi-store.app/", readAll(f), "text/html", "UTF-8", "https://levi-store.app/");
        } catch (Throwable t) { toast("Store error: " + t); }
    }

    /* ---------- camera / mic for ordinary websites (camera = your Minecraft screen) ---------- */
    private static volatile boolean webMediaOn;
    private static final java.util.HashSet<String> mediaOk = new java.util.HashSet<String>();
    private static LinearLayout permBar;
    private static TextView permTv;
    private interface Ans { void done(boolean ok); }
    private static Ans permAns;

    private static void answerWeb(final String id, final String r) {
        ui(new Runnable() { @Override public void run() {
            try { if (web != null) web.evaluateJavascript("window.__lvres&&window.__lvres('" + id + "','" + r.replace("\\", " ").replace("'", " ") + "')", null); } catch (Throwable ignored) {}
        } });
    }

    private static void handleWebMedia(final String kind, final String id) {
        final String u = urlOnUi();
        if (u == null || !(u.startsWith("http://") || u.startsWith("https://")) || u.contains("levi-call.app")) { answerWeb(id, "denied"); return; }
        String h = "this page";
        try { String hh = Uri.parse(u).getHost(); if (hh != null) h = hh; } catch (Throwable ignored) {}
        final String host = h, key = h + "|" + kind;
        boolean known; synchronized (mediaOk) { known = mediaOk.contains(key); }
        boolean ok = known;
        if (!known) {
            final java.util.concurrent.CountDownLatch latch = new java.util.concurrent.CountDownLatch(1);
            final boolean[] res = new boolean[1];
            ui(new Runnable() { @Override public void run() {
                askMedia(host, kind, new Ans() { @Override public void done(boolean a) { res[0] = a; latch.countDown(); } });
            } });
            try { latch.await(40, java.util.concurrent.TimeUnit.SECONDS); } catch (Throwable ignored) {}
            ok = res[0];
            if (ok) synchronized (mediaOk) { mediaOk.add(key); }
        }
        if (!ok) { answerWeb(id, "denied"); return; }
        webMediaOn = true;
        String r = kind.equals("mic") ? startNativeMic() : startShare();
        answerWeb(id, r);
    }

    private static void askMedia(String host, String kind, Ans a) {
        if (content == null) { a.done(false); return; }
        if (permBar == null) {
            permBar = new LinearLayout(ctx);
            permBar.setOrientation(LinearLayout.HORIZONTAL);
            permBar.setGravity(Gravity.CENTER_VERTICAL);
            permBar.setPadding(px(8), px(6), px(8), px(6));
            permBar.setBackground(rounded(0xEE0B1B3A, 10));
            permTv = label("", 12, Color.WHITE);
            permBar.addView(permTv, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            permBar.addView(button("Allow", new View.OnClickListener() { @Override public void onClick(View v) { finishAsk(true); } }), wrap(4, 0, 0, 0));
            permBar.addView(button("Block", new View.OnClickListener() { @Override public void onClick(View v) { finishAsk(false); } }), wrap(4, 0, 0, 0));
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM);
            lp.setMargins(px(6), 0, px(6), px(6));
            content.addView(permBar, lp);
        }
        if (permAns != null) { Ans old = permAns; permAns = null; old.done(false); }
        permAns = a;
        permTv.setText(host + (kind.equals("mic") ? " wants to use your microphone" : " wants your Minecraft screen as its camera / screen share"));
        permBar.setVisibility(View.VISIBLE);
        permBar.bringToFront();
    }

    private static void finishAsk(boolean ok) {
        Ans a = permAns; permAns = null;
        if (permBar != null) permBar.setVisibility(View.GONE);
        if (a != null) a.done(ok);
    }

    private static String mediaJs;
    private static void applyMedia() {
        if (web == null) return;
        String u = web.getUrl();
        if (u == null || !u.startsWith("http") || u.contains("levi-call.app") || u.contains("levi-music.app") || u.contains("levi-imagine.app") || u.contains("levi-gothic.app") || u.contains("levi-skins.app") || u.contains("levi-store.app")) return;
        try {
            if (mediaJs == null) { File f = new File(dataDir, "phone_media.js"); if (f.exists()) mediaJs = readAll(f); }
            if (mediaJs != null) web.evaluateJavascript(mediaJs, null);
        } catch (Throwable ignored) {}
    }

    private static void openImagine() {
        try {
            File f = new File(dataDir, "phone_imagine.html");
            if (!f.exists()) { toast("Imagine page missing"); return; }
            showWeb(true);
            applyUa(false);
            if (zoomBox != null) zoomBox.setVisibility(View.GONE);
            titleTv.setText("AI Imagine");
            urlBox.setText("");
            web.loadDataWithBaseURL("https://levi-imagine.app/", readAll(f), "text/html", "UTF-8", "https://levi-imagine.app/");
        } catch (Throwable t) { toast("Imagine error: " + t); }
    }

    private static void openGothic() {
        try {
            File f = new File(dataDir, "phone_gothic.html");
            if (!f.exists()) { toast("Raven page missing"); return; }
            showWeb(true);
            applyUa(false);
            if (zoomBox != null) zoomBox.setVisibility(View.GONE);
            titleTv.setText("Raven AI");
            urlBox.setText("");
            web.loadDataWithBaseURL("https://levi-gothic.app/", readAll(f), "text/html", "UTF-8", "https://levi-gothic.app/");
        } catch (Throwable t) { toast("Raven error: " + t); }
    }

    private static void openMusic() {
        try {
            File f = new File(dataDir, "phone_music.html");
            if (!f.exists()) { toast("Music page missing"); return; }
            showWeb(true);
            applyUa(false);
            if (zoomBox != null) zoomBox.setVisibility(View.GONE);
            titleTv.setText("SpotyMusic");
            urlBox.setText("");
            web.loadDataWithBaseURL("https://levi-music.app/", readAll(f), "text/html", "UTF-8", "https://levi-music.app/");
        } catch (Throwable t) { toast("Music error: " + t); }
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
        if (skinOnly) { openSkin(); return; }
        setWinFocusable(false);
        hideIme();
        showWeb(false);
        titleTv.setText("Virtual Phone");
        urlBox.setText("");
        if (progBar != null) progBar.setVisibility(View.INVISIBLE);
    }

    private static void goBack() {
        if (skinOnly) { skinBack(); return; }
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
        web.setBackgroundColor(0x00000000);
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
        s.setJavaScriptCanOpenWindowsAutomatically(true);
        s.setSupportMultipleWindows(true);
        s.setCacheMode(WebSettings.LOAD_DEFAULT);
        s.setLoadsImagesAutomatically(true);
        s.setAllowFileAccess(false);
        CookieManager cm = CookieManager.getInstance();
        cm.setAcceptCookie(true);
        cm.setAcceptThirdPartyCookies(web, true);
        web.addJavascriptInterface(new Bridge(), "LeviPhone");
        web.setDownloadListener(new android.webkit.DownloadListener() {
            @Override public void onDownloadStart(String url, String ua, String cd, String mime, long len) {
                try {
                    if (skinOnly) {
                        String lfn = android.webkit.URLUtil.guessFileName(url, cd, mime);
                        toast("Importing " + lfn + " ...");
                        dlAsync(url, ua, CookieManager.getInstance().getCookie(url), lfn);
                        return;
                    }
                    String fn = android.webkit.URLUtil.guessFileName(url, cd, mime);
                    android.app.DownloadManager.Request r = new android.app.DownloadManager.Request(Uri.parse(url));
                    if (mime != null) r.setMimeType(mime);
                    String ck = CookieManager.getInstance().getCookie(url);
                    if (ck != null) r.addRequestHeader("cookie", ck);
                    if (ua != null) r.addRequestHeader("User-Agent", ua);
                    r.setTitle(fn);
                    r.setNotificationVisibility(android.app.DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
                    r.setDestinationInExternalPublicDir(android.os.Environment.DIRECTORY_DOWNLOADS, fn);
                    ((android.app.DownloadManager) ctx.getSystemService(Context.DOWNLOAD_SERVICE)).enqueue(r);
                    toast("Downloading " + fn + " (Downloads folder)");
                } catch (Throwable t) { toast("Download failed: " + t); }
            }
        });
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, String u) {
                return u == null || !(u.startsWith("http://") || u.startsWith("https://") || u.startsWith("about:"));
            }
            @Override public android.webkit.WebResourceResponse shouldInterceptRequest(WebView v, android.webkit.WebResourceRequest r) {
                if (adBlock && r != null && r.getUrl() != null && isAdUrl(r.getUrl().toString()))
                    return new android.webkit.WebResourceResponse("text/plain", "UTF-8", new java.io.ByteArrayInputStream(new byte[0]));
                return null;
            }
            @Override public void onPageStarted(WebView v, String u, Bitmap fav) {
                if (webMediaOn) { webMediaOn = false; stopNativeMic(); stopShare(); }
                if (v != null) v.evaluateJavascript("window.__lpad=0;window.__lpka=0;window.__lpvo=0;", null);
            }
            @Override public void onPageCommitVisible(WebView v, String u) { applyVw(); }
            @Override public void onPageFinished(WebView v, String u) {
                applyVw();
                fitSoon();
                applyAdJs();
                applyKeepAlive();
                applyMedia();
                if (u != null && !u.startsWith("about:") && !winFocusable) urlBox.setText(u);
                v.evaluateJavascript(
                        "(function(){if(window.__lp)return;window.__lp=1;"
                        + "function ed(e){var t=e&&e.tagName;return t==='INPUT'||t==='TEXTAREA'||(e&&e.isContentEditable);}"
                        + "document.addEventListener('focusin',function(e){if(ed(e.target))LeviPhone.focus(true);},true);"
                        + "document.addEventListener('focusout',function(){setTimeout(function(){if(!ed(document.activeElement))LeviPhone.focus(false);},250);},true);})()", null);
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override public void onReceivedTitle(WebView v, String t) { if (webShown && t != null && !t.startsWith("about:")) titleTv.setText(t); }
            @Override public void onProgressChanged(WebView v, int p) {
                if (progBar == null) return;
                progBar.setProgress(p);
                if (p >= 25) { applyVw(); applyAdJs(); applyKeepAlive(); applyMedia(); }
                progBar.setVisibility(p < 100 && webShown ? View.VISIBLE : View.INVISIBLE);
            }
            @Override public void onPermissionRequest(final PermissionRequest req) {
                ui(new Runnable() { @Override public void run() { try { req.grant(req.getResources()); } catch (Throwable ignored) {} } });
            }
            @Override public boolean onCreateWindow(WebView v, boolean dialog, boolean gesture, android.os.Message msg) {
                try {
                    WebView tmp = new WebView(ctx);
                    tmp.setWebViewClient(new WebViewClient() {
                        @Override public boolean shouldOverrideUrlLoading(WebView w, String u) {
                            if (u != null && (u.startsWith("http://") || u.startsWith("https://"))) web.loadUrl(u);
                            return true;
                        }
                    });
                    ((WebView.WebViewTransport) msg.obj).setWebView(tmp);
                    msg.sendToTarget();
                    return true;
                } catch (Throwable t) { return false; }
            }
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
        zoomBox = new LinearLayout(ctx);
        zoomBox.setOrientation(LinearLayout.VERTICAL);
        zoomBox.addView(button("+", new View.OnClickListener() { @Override public void onClick(View v) { zoom(1); } }), wrap(0, 0, 0, 4));
        zoomBox.addView(button("AD", new View.OnClickListener() { @Override public void onClick(View v) {
            adBlock = !adBlock; ((TextView) v).setAlpha(adBlock ? 1f : 0.45f);
            toast(adBlock ? "Ad block ON" : "Ad block OFF"); if (web != null) web.reload(); } }), wrap(0, 0, 0, 4));
        zoomBox.addView(button("-", new View.OnClickListener() { @Override public void onClick(View v) { zoom(-1); } }), wrap(0, 0, 0, 0));
        for (int i = 0; i < zoomBox.getChildCount(); i++) { View zb = zoomBox.getChildAt(i); zb.setBackground(rounded(0xCC111827, 10)); zb.setPadding(px(12), px(6), px(12), px(6)); ((TextView) zb).setTextSize(16); }
        zoomBox.setAlpha(0.85f);
        FrameLayout.LayoutParams zl = new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.END);
        zl.setMargins(0, 0, px(8), px(14));
        zoomBox.setVisibility(View.GONE);
    }

    private static void showWeb(boolean on) {
        webShown = on;
        if (on) ensureWeb();
        if (web != null) web.setVisibility(on ? View.VISIBLE : View.GONE);
        if (zoomBox != null) zoomBox.setVisibility(on ? View.VISIBLE : View.GONE);
        homeFrame.setVisibility(on ? View.GONE : View.VISIBLE);
        try {
            View v = on ? (View) web : (View) homeFrame;
            if (v != null) {
                v.setAlpha(0f);
                v.setScaleX(on ? 0.93f : 1.05f);
                v.setScaleY(on ? 0.93f : 1.05f);
                v.animate().alpha(1f).scaleX(1f).scaleY(1f).setDuration(230).setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
            }
        } catch (Throwable ignored) {}
    }

    private static String normalize(String s) {
        if (s == null) return null;
        s = s.trim();
        if (s.isEmpty()) return null;
        if (s.startsWith("http://") || s.startsWith("https://")) return s;
        if (s.indexOf(' ') < 0 && s.indexOf('.') > 0) return "https://" + s;
        try { return "https://www.google.com/search?q=" + URLEncoder.encode(s, "UTF-8"); } catch (Exception e) { return null; }
    }

    private static void applyVw() {
        if (web == null) return;
        String u = web.getUrl();
        if (u == null || !u.startsWith("http") || (u.contains("levi-call.app") || u.contains("levi-music.app") || u.contains("levi-imagine.app") || u.contains("levi-gothic.app") || u.contains("levi-skins.app") || u.contains("levi-store.app"))) return;
        web.evaluateJavascript("(function(){window.__lpvw=" + vw + ";function f(){var m=document.querySelector('meta[name=viewport]');"
                + "if(!m){m=document.createElement('meta');m.name='viewport';(document.head||document.documentElement).appendChild(m)}"
                + "var c='width='+window.__lpvw+',initial-scale=1,user-scalable=yes';if(m.getAttribute('content')!==c)m.setAttribute('content',c);}"
                + "f();if(!window.__lpvo){window.__lpvo=1;try{new MutationObserver(f).observe(document.documentElement,{childList:true,subtree:true,attributes:true,attributeFilter:['content']})}catch(e){}}})()", null);
    }

    /** Re-apply the fit a few times while the page is still building itself. */
    private static void fitSoon() {
        if (web == null) return;
        int[] d = {250, 900, 2200};
        for (int i = 0; i < d.length; i++) web.postDelayed(new Runnable() { @Override public void run() { applyVw(); } }, d[i]);
    }

    private static void zoom(int dir) {
        int base = desktop ? 1100 : 380;
        vw = dir > 0 ? Math.max(180, Math.round(vw / 1.2f)) : Math.min(2400, Math.round(vw * 1.2f));
        applyVw();
        toast("Zoom " + Math.round(base * 100f / vw) + "%");
    }

    private static void applyUa(boolean pc) {
        desktop = pc;
        vw = pc ? 1100 : 380;
        if (web != null) web.getSettings().setUserAgentString(pc ? UA_DESKTOP : UA);
    }

    private static void openUrl(String u) { openUrl(u, false); }

    private static void openUrl(String u, boolean pc) {
        String n = normalize(u);
        if (n == null) return;
        if (sizeIdx == 3) pc = true;
        showWeb(true);
        applyUa(pc);
        if (zoomBox != null) zoomBox.setVisibility(View.VISIBLE);
        urlBox.setText(n);
        web.loadUrl(n);
    }

    private static void toggleDesktop() {
        if (web == null) { toast("Open a website first"); return; }
        applyUa(!desktop);
        web.reload();
        toast(desktop ? "Desktop site" : "Mobile site");
    }
}
