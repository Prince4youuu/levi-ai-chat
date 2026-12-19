package levi.phone;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.os.Handler;
import android.os.Looper;
import android.webkit.CookieManager;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import java.net.URLEncoder;
import java.nio.ByteBuffer;

/**
 * Off-screen browser for the Virtual Phone mod.
 * A WebView lives on the main thread, is drawn into a Bitmap about 10 times a second, and the pixels are
 * copied into a direct ByteBuffer that native code reads. Taps / scrolls / typing arrive as JavaScript so
 * they work even though the WebView is not attached to a window. Everything is static so JNI stays simple.
 */
public final class PhoneBrowser {
    private static final String UA_MOBILE =
            "Mozilla/5.0 (Linux; Android 13; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Mobile Safari/537.36";
    private static final String UA_DESKTOP =
            "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36";

    private static Handler main;
    private static WebView web;
    private static Bitmap bmp;
    private static Canvas canvas;
    private static ByteBuffer buf;
    private static int w, h;
    private static boolean started, desktop;

    private static volatile long frame;
    private static volatile boolean active;
    private static volatile String title = "", url = "", status = "starting";
    private static volatile int progress;

    private PhoneBrowser() {}

    // ------------------------------------------------------------ lifecycle
    public static void start(final int width, final int height) {
        if (started) return;
        started = true;
        w = width;
        h = height;
        main = new Handler(Looper.getMainLooper());
        main.post(new Runnable() {
            @Override public void run() {
                try {
                    setup();
                    status = "ready";
                } catch (Throwable t) {
                    status = "error: " + t;
                }
            }
        });
    }

    private static void setup() throws Exception {
        Object app = Class.forName("android.app.ActivityThread").getMethod("currentApplication").invoke(null);
        android.content.Context ctx = (android.content.Context) app;
        buf = ByteBuffer.allocateDirect(w * h * 4);
        bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        canvas = new Canvas(bmp);
        web = new WebView(ctx);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setUserAgentString(UA_MOBILE);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(false);
        s.setBuiltInZoomControls(false);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_ALWAYS_ALLOW);
        CookieManager cm = CookieManager.getInstance();
        cm.setAcceptCookie(true);
        cm.setAcceptThirdPartyCookies(web, true);
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, String u) {
                return u == null || !(u.startsWith("http://") || u.startsWith("https://") || u.startsWith("about:"));
            }
            @Override public void onPageStarted(WebView v, String u, Bitmap favicon) { url = u == null ? "" : u; }
            @Override public void onPageFinished(WebView v, String u) { url = u == null ? "" : u; }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override public void onProgressChanged(WebView v, int p) { progress = p; }
            @Override public void onReceivedTitle(WebView v, String t) { title = t == null ? "" : t; }
        });
        layoutWeb();
        web.onResume();
        web.resumeTimers();
        web.loadUrl("https://www.google.com");
        main.post(ticker);
    }

    private static void layoutWeb() {
        web.measure(android.view.View.MeasureSpec.makeMeasureSpec(w, android.view.View.MeasureSpec.EXACTLY),
                android.view.View.MeasureSpec.makeMeasureSpec(h, android.view.View.MeasureSpec.EXACTLY));
        web.layout(0, 0, w, h);
    }

    private static final Runnable ticker = new Runnable() {
        @Override public void run() {
            try {
                if (web != null && active) {
                    layoutWeb();
                    canvas.drawColor(Color.WHITE);
                    web.draw(canvas);
                    buf.rewind();
                    bmp.copyPixelsToBuffer(buf);
                    buf.rewind();
                    frame++;
                }
            } catch (Throwable t) {
                status = "draw error: " + t;
            }
            main.postDelayed(this, active ? 90 : 400);
        }
    };

    public static void shutdown() {
        if (main == null) return;
        main.post(new Runnable() {
            @Override public void run() {
                try {
                    active = false;
                    if (web != null) { web.loadUrl("about:blank"); web.onPause(); web.destroy(); web = null; }
                } catch (Throwable ignored) {}
                started = false;
            }
        });
    }

    // ------------------------------------------------------------ getters (any thread)
    public static ByteBuffer buffer() { return buf; }
    public static long frame() { return frame; }
    public static String status() { return status; }
    public static String title() { return title; }
    public static String url() { return url; }
    public static int progress() { return progress; }
    public static void setActive(boolean a) { active = a; }

    // ------------------------------------------------------------ actions (posted to the main thread)
    private static void post(Runnable r) { if (main != null) main.post(r); }

    private static String normalize(String s) {
        if (s == null) return null;
        s = s.trim();
        if (s.isEmpty()) return null;
        if (s.startsWith("http://") || s.startsWith("https://")) return s;
        if (s.indexOf(' ') < 0 && s.indexOf('.') > 0) return "https://" + s;
        try { return "https://www.google.com/search?q=" + URLEncoder.encode(s, "UTF-8"); } catch (Exception e) { return null; }
    }

    public static void load(final String u) {
        final String n = normalize(u);
        if (n == null) return;
        post(new Runnable() { @Override public void run() { if (web != null) web.loadUrl(n); } });
    }
    public static void back() { post(new Runnable() { @Override public void run() { if (web != null && web.canGoBack()) web.goBack(); } }); }
    public static void forward() { post(new Runnable() { @Override public void run() { if (web != null && web.canGoForward()) web.goForward(); } }); }
    public static void reload() { post(new Runnable() { @Override public void run() { if (web != null) web.reload(); } }); }

    public static void setDesktop(final boolean on) {
        post(new Runnable() {
            @Override public void run() {
                if (web == null) return;
                desktop = on;
                web.getSettings().setUserAgentString(on ? UA_DESKTOP : UA_MOBILE);
                web.reload();
            }
        });
    }

    private static void js(final String code) {
        post(new Runnable() { @Override public void run() { if (web != null) web.evaluateJavascript(code, null); } });
    }

    private static String q(String s) {
        StringBuilder b = new StringBuilder("\"");
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            switch (c) {
                case '\\': b.append("\\\\"); break;
                case '"': b.append("\\\""); break;
                case '\n': b.append("\\n"); break;
                case '\r': b.append("\\r"); break;
                case '\u2028': b.append("\\u2028"); break;
                case '\u2029': b.append("\\u2029"); break;
                default: b.append(c);
            }
        }
        return b.append('"').toString();
    }

    /** Tap at page pixel (x, y). */
    public static void tap(int x, int y) {
        js("(function(x,y){var e=document.elementFromPoint(x,y);if(!e)return;"
                + "function m(t,C){try{e.dispatchEvent(new C(t,{bubbles:true,cancelable:true,clientX:x,clientY:y,view:window,pointerType:'touch',isPrimary:true}));}catch(_){}}"
                + "if(window.PointerEvent)m('pointerdown',PointerEvent);m('mousedown',MouseEvent);"
                + "if(e.focus)e.focus();"
                + "if(window.PointerEvent)m('pointerup',PointerEvent);m('mouseup',MouseEvent);"
                + "if(e.click)e.click();})(" + x + "," + y + ")");
    }

    /** Scroll the scrollable thing under (x, y) by (dx, dy) page pixels. */
    public static void scroll(int x, int y, int dx, int dy) {
        js("(function(x,y,dx,dy){var e=document.elementFromPoint(x,y);"
                + "while(e&&e!==document.body&&e!==document.documentElement){var cs=getComputedStyle(e);"
                + "var oy=cs.overflowY,ox=cs.overflowX;"
                + "if((dy!==0&&(oy==='auto'||oy==='scroll')&&e.scrollHeight>e.clientHeight)||(dx!==0&&(ox==='auto'||ox==='scroll')&&e.scrollWidth>e.clientWidth)){e.scrollBy(dx,dy);return;}"
                + "e=e.parentElement;}window.scrollBy(dx,dy);})(" + x + "," + y + "," + dx + "," + dy + ")");
    }

    public static void typeText(String t) {
        js("(function(t){var e=document.activeElement;if(!e)return;"
                + "if(document.execCommand&&document.execCommand('insertText',false,t))return;"
                + "if('value' in e){var s=e.selectionStart==null?e.value.length:e.selectionStart,f=e.selectionEnd==null?s:e.selectionEnd;"
                + "e.value=e.value.slice(0,s)+t+e.value.slice(f);e.dispatchEvent(new Event('input',{bubbles:true}));}})(" + q(t) + ")");
    }

    public static void backspace() {
        js("(function(){var e=document.activeElement;if(!e)return;"
                + "if(document.execCommand&&document.execCommand('delete'))return;"
                + "if('value' in e&&e.value.length){e.value=e.value.slice(0,-1);e.dispatchEvent(new Event('input',{bubbles:true}));}})()");
    }

    public static void enter() {
        js("(function(){var e=document.activeElement;if(!e)return;"
                + "['keydown','keypress','keyup'].forEach(function(t){e.dispatchEvent(new KeyboardEvent(t,{key:'Enter',code:'Enter',keyCode:13,which:13,bubbles:true,cancelable:true}));});"
                + "if(e.form&&e.tagName==='INPUT'){if(e.form.requestSubmit)e.form.requestSubmit();else e.form.submit();}})()");
    }
}
