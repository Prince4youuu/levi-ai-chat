package com.levi.vphone;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.SurfaceTexture;
import android.graphics.drawable.GradientDrawable;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.text.InputType;
import android.util.DisplayMetrics;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import rikka.shizuku.Shizuku;

/** Floating phone window. Real apps run on a hidden VirtualDisplay and are mirrored into a TextureView here. */
public class PhoneService extends Service {
    private static final int VW = 720, VH = 1440, VDPI = 320;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private WindowManager wm;
    private WindowManager.LayoutParams lp;
    private float dp;
    private FrameLayout root, content;
    private ScrollView gridScroll;
    private TextureView tv;
    private LinearLayout kbBar;
    private EditText kbEt;
    private Surface surface;
    private VirtualDisplay vd;
    private int displayId = -1;
    private IShellService sh;
    private String pendingPkg;
    private boolean winFocusable, resizableSet;
    private int sizeIdx = 1;
    private long downTime;
    private int dragX, dragY;
    private float dragRX, dragRY;
    private int tvW, tvH;

    private final ServiceConnection conn = new ServiceConnection() {
        @Override public void onServiceConnected(ComponentName n, IBinder b) {
            sh = IShellService.Stub.asInterface(b);
            if (pendingPkg != null) startOnDisplay(pendingPkg);
        }
        @Override public void onServiceDisconnected(ComponentName n) { sh = null; }
    };

    @Override public IBinder onBind(Intent i) { return null; }

    private boolean hidden;
    private java.net.ServerSocket server;

    private void toggleVisible() {
        ui.post(new Runnable() { @Override public void run() {
            if (root == null) return;
            hidden = !hidden;
            root.setVisibility(hidden ? View.INVISIBLE : View.VISIBLE);
            lp.flags = hidden ? (lp.flags | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE) : (lp.flags & ~WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE);
            try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
        } });
    }

    /** Lets the Levi mod menu button toggle the phone: it connects to 127.0.0.1:47831 and sends TOGGLE. */
    private void startTrigger() {
        new Thread(new Runnable() { @Override public void run() {
            try {
                server = new java.net.ServerSocket(47831, 4, java.net.InetAddress.getByName("127.0.0.1"));
                while (!server.isClosed()) {
                    java.net.Socket c = server.accept();
                    try {
                        java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(c.getInputStream()));
                        String l = r.readLine();
                        if (l != null && l.startsWith("TOGGLE")) toggleVisible();
                    } catch (Throwable ignored) {}
                    try { c.close(); } catch (Throwable ignored) {}
                }
            } catch (Throwable ignored) {}
        } }).start();
    }

    @Override public int onStartCommand(Intent i, int f, int id) {
        if (root != null) {
            if (i != null && "levi.TOGGLE".equals(i.getAction())) toggleVisible();
            return START_STICKY;
        }
        startFg();
        if (!android.provider.Settings.canDrawOverlays(this)) { toast("Allow Display over other apps first"); stopSelf(); return START_NOT_STICKY; }
        dp = getResources().getDisplayMetrics().density;
        wm = (WindowManager) getSystemService(Context.WINDOW_SERVICE);
        build();
        bindShell();
        startTrigger();
        return START_STICKY;
    }

    private void startFg() {
        try {
            NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
            if (Build.VERSION.SDK_INT >= 26) nm.createNotificationChannel(new NotificationChannel("vphone", "Virtual Phone", NotificationManager.IMPORTANCE_LOW));
            Notification n = new Notification.Builder(this, "vphone").setContentTitle("Virtual Phone is open").setContentText("Tap the app, then Close the phone to stop")
                    .setSmallIcon(android.R.drawable.ic_menu_call).build();
            startForeground(7, n);
        } catch (Throwable ignored) {}
    }

    private void bindShell() {
        try {
            if (!Shizuku.pingBinder() || Shizuku.checkSelfPermission() != PackageManager.PERMISSION_GRANTED) { toast("Shizuku is not ready: open the app and finish steps 1-2"); return; }
            Shizuku.UserServiceArgs a = new Shizuku.UserServiceArgs(new ComponentName(getPackageName(), ShellService.class.getName()))
                    .daemon(false).processNameSuffix("shell").debuggable(false).version(1);
            Shizuku.bindUserService(a, conn);
        } catch (Throwable t) { toast("Shizuku bind failed: " + t); }
    }

    private int px(float v) { return Math.round(v * dp); }
    private void toast(final String s) { ui.post(new Runnable() { @Override public void run() { Toast.makeText(PhoneService.this, s, Toast.LENGTH_LONG).show(); } }); }

    private GradientDrawable rounded(int c, float r) { GradientDrawable g = new GradientDrawable(); g.setColor(c); g.setCornerRadius(r * dp); return g; }

    private TextView button(String t, View.OnClickListener c) {
        TextView v = new TextView(this);
        v.setText(t);
        v.setTextColor(Color.WHITE);
        v.setTextSize(14);
        v.setGravity(Gravity.CENTER);
        v.setPadding(px(10), px(4), px(10), px(4));
        v.setBackground(rounded(0x33FFFFFF, 8));
        v.setOnClickListener(c);
        return v;
    }

    private LinearLayout.LayoutParams wrap(int l, int r) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p.setMargins(px(l), 0, px(r), 0);
        return p;
    }

    private int[] realSize() {
        DisplayMetrics m = new DisplayMetrics();
        wm.getDefaultDisplay().getRealMetrics(m);
        return new int[]{Math.max(m.widthPixels, m.heightPixels), Math.min(m.widthPixels, m.heightPixels)};
    }

    private void computeSize() {
        int[] sz = realSize();
        float[] frac = {0.80f, 0.92f, 0.98f};
        int h = Math.min(Math.round(sz[1] * frac[sizeIdx]), sz[1] - px(16));
        lp.width = Math.round(h * 0.56f);
        lp.height = h;
        if (lp.x == 0 && lp.y == 0) { lp.x = sz[0] - lp.width - px(18); lp.y = Math.max(0, (sz[1] - h) / 2); }
        lp.x = Math.max(0, Math.min(lp.x, sz[0] - lp.width));
        lp.y = Math.max(0, Math.min(lp.y, sz[1] - lp.height));
    }

    private void build() {
        lp = new WindowManager.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Build.VERSION.SDK_INT >= 26 ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY : 2002,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                        | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                        | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        if (Build.VERSION.SDK_INT >= 28) lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        computeSize();

        root = new FrameLayout(this);
        GradientDrawable body = new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[]{0xFF153D32, 0xFF071B20});
        body.setCornerRadius(22 * dp);
        body.setStroke(px(2), 0xFF9AF2BD);
        root.setBackground(body);
        root.setPadding(px(4), px(4), px(4), px(4));

        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        root.addView(col, new FrameLayout.LayoutParams(-1, -1));

        // title bar (drag handle)
        LinearLayout bar = new LinearLayout(this);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        GradientDrawable bb = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[]{0xFF1F6B55, 0xFF2C9C75});
        bb.setCornerRadius(14 * dp);
        bar.setBackground(bb);
        bar.setPadding(px(6), px(3), px(4), px(3));
        TextView title = new TextView(this);
        title.setText("Phone");
        title.setTextColor(Color.WHITE);
        title.setTextSize(13);
        bar.addView(title, new LinearLayout.LayoutParams(0, -2, 1f));
        bar.addView(button("\u2302", new View.OnClickListener() { @Override public void onClick(View v) { showGrid(true); } }), wrap(2, 0));
        bar.addView(button("\u25C0", new View.OnClickListener() { @Override public void onClick(View v) { sendKey(KeyEvent.KEYCODE_BACK); } }), wrap(2, 0));
        bar.addView(button("\u2328", new View.OnClickListener() { @Override public void onClick(View v) { toggleKb(); } }), wrap(2, 0));
        bar.addView(button("S", new View.OnClickListener() { @Override public void onClick(View v) { sizeIdx = (sizeIdx + 1) % 3; lp.x = 0; lp.y = 0; computeSize(); try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {} } }), wrap(2, 0));
        bar.addView(button("x", new View.OnClickListener() { @Override public void onClick(View v) { toggleVisible(); } }), wrap(2, 0));
        bar.setOnTouchListener(new View.OnTouchListener() {
            @Override public boolean onTouch(View v, MotionEvent e) {
                if (e.getActionMasked() == MotionEvent.ACTION_DOWN) { dragX = lp.x; dragY = lp.y; dragRX = e.getRawX(); dragRY = e.getRawY(); }
                else if (e.getActionMasked() == MotionEvent.ACTION_MOVE) {
                    lp.x = dragX + Math.round(e.getRawX() - dragRX);
                    lp.y = dragY + Math.round(e.getRawY() - dragRY);
                    try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
                }
                return true;
            }
        });
        col.addView(bar, new LinearLayout.LayoutParams(-1, -2));

        content = new FrameLayout(this);
        content.setBackground(rounded(0xFF000000, 14));
        col.addView(content, new LinearLayout.LayoutParams(-1, 0, 1f));

        // mirror of the virtual display
        tv = new TextureView(this);
        tv.setSurfaceTextureListener(new TextureView.SurfaceTextureListener() {
            @Override public void onSurfaceTextureAvailable(SurfaceTexture st, int w, int h) {
                st.setDefaultBufferSize(VW, VH);
                surface = new Surface(st);
                ensureDisplay();
                if (pendingPkg != null && sh != null) startOnDisplay(pendingPkg);
            }
            @Override public void onSurfaceTextureSizeChanged(SurfaceTexture st, int w, int h) { st.setDefaultBufferSize(VW, VH); }
            @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture st) { releaseDisplay(); return true; }
            @Override public void onSurfaceTextureUpdated(SurfaceTexture st) {}
        });
        tv.setOnTouchListener(new View.OnTouchListener() {
            @Override public boolean onTouch(View v, MotionEvent e) {
                if (sh == null || displayId < 0 || tvW == 0) return true;
                final int a = e.getActionMasked();
                if (a == MotionEvent.ACTION_DOWN) downTime = android.os.SystemClock.uptimeMillis();
                if (a != MotionEvent.ACTION_DOWN && a != MotionEvent.ACTION_MOVE && a != MotionEvent.ACTION_UP && a != MotionEvent.ACTION_CANCEL) return true;
                final float x = e.getX() * VW / tvW, y = e.getY() * VH / tvH;
                final long dt = downTime;
                final int did = displayId;
                io.execute(new Runnable() { @Override public void run() { try { sh.touch(a == MotionEvent.ACTION_CANCEL ? MotionEvent.ACTION_UP : a, x, y, dt, did); } catch (Throwable ignored) {} } });
                return true;
            }
        });
        content.addView(tv, new FrameLayout.LayoutParams(10, 10, Gravity.CENTER));
        content.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override public void onLayoutChange(View v, int l, int t, int r, int b, int ol, int ot, int or, int ob) {
                int cw = r - l, ch = b - t;
                if (cw <= 0 || ch <= 0) return;
                int w = Math.min(cw, ch / 2), h = w * 2;
                if (w == tvW && h == tvH) return;
                tvW = w; tvH = h;
                FrameLayout.LayoutParams p = (FrameLayout.LayoutParams) tv.getLayoutParams();
                p.width = w; p.height = h; p.gravity = Gravity.CENTER;
                tv.setLayoutParams(p);
            }
        });

        // app grid (installed apps) drawn on top of the mirror
        gridScroll = new ScrollView(this);
        gridScroll.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[]{0xFF0F766E, 0xFF065F46, 0xFF0B2A25}));
        gridScroll.setVerticalScrollBarEnabled(false);
        gridScroll.addView(buildGrid(), new ViewGroup.LayoutParams(-1, -2));
        content.addView(gridScroll, new FrameLayout.LayoutParams(-1, -1));

        // keyboard bar
        kbBar = new LinearLayout(this);
        kbBar.setBackgroundColor(0xEE0B1020);
        kbBar.setPadding(px(4), px(4), px(4), px(4));
        kbEt = new EditText(this);
        kbEt.setSingleLine(true);
        kbEt.setTextSize(13);
        kbEt.setTextColor(Color.WHITE);
        kbEt.setHint("Type here, press Send");
        kbEt.setHintTextColor(0xFF94A3B8);
        kbEt.setInputType(InputType.TYPE_CLASS_TEXT);
        kbBar.addView(kbEt, new LinearLayout.LayoutParams(0, -2, 1f));
        kbBar.addView(button("Send", new View.OnClickListener() { @Override public void onClick(View v) { sendText(); } }), wrap(3, 0));
        kbBar.addView(button("\u232B", new View.OnClickListener() { @Override public void onClick(View v) { sendKey(KeyEvent.KEYCODE_DEL); } }), wrap(3, 0));
        kbBar.addView(button("\u21B5", new View.OnClickListener() { @Override public void onClick(View v) { sendKey(KeyEvent.KEYCODE_ENTER); } }), wrap(3, 0));
        kbBar.setVisibility(View.GONE);
        content.addView(kbBar, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM));

        wm.addView(root, lp);
    }

    private View buildGrid() {
        final int cols = 3;
        final int tileW = Math.max(px(60), (lp.width - px(28)) / cols);
        PackageManager pm = getPackageManager();
        Intent q = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
        List<ResolveInfo> apps = new ArrayList<ResolveInfo>(pm.queryIntentActivities(q, 0));
        final PackageManager fpm = pm;
        Collections.sort(apps, new Comparator<ResolveInfo>() {
            @Override public int compare(ResolveInfo a, ResolveInfo b) { return a.loadLabel(fpm).toString().compareToIgnoreCase(b.loadLabel(fpm).toString()); }
        });
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(px(6), px(8), px(6), px(10));
        LinearLayout row = null;
        int i = 0;
        for (ResolveInfo ri : apps) {
            if (ri.activityInfo.packageName.equals(getPackageName())) continue;
            if (i % cols == 0) { row = new LinearLayout(this); row.setOrientation(LinearLayout.HORIZONTAL); box.addView(row); }
            i++;
            final String pkg = ri.activityInfo.packageName;
            LinearLayout tile = new LinearLayout(this);
            tile.setOrientation(LinearLayout.VERTICAL);
            tile.setGravity(Gravity.CENTER_HORIZONTAL);
            tile.setPadding(px(2), px(6), px(2), px(6));
            ImageView iv = new ImageView(this);
            iv.setImageDrawable(ri.loadIcon(pm));
            int is = Math.min(px(48), tileW - px(16));
            tile.addView(iv, new LinearLayout.LayoutParams(is, is));
            TextView nm = new TextView(this);
            nm.setText(ri.loadLabel(pm));
            nm.setTextColor(Color.WHITE);
            nm.setTextSize(10);
            nm.setGravity(Gravity.CENTER);
            nm.setMaxLines(1);
            nm.setEllipsize(android.text.TextUtils.TruncateAt.END);
            nm.setShadowLayer(4, 0, 1, 0xFF000000);
            tile.addView(nm, new LinearLayout.LayoutParams(tileW - px(4), -2));
            tile.setOnClickListener(new View.OnClickListener() { @Override public void onClick(View v) { launchApp(pkg); } });
            row.addView(tile, new LinearLayout.LayoutParams(tileW, -2));
        }
        return box;
    }

    // ---------------------------------------------------------------- virtual display
    private void ensureDisplay() {
        if (vd != null || surface == null) return;
        try {
            DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
            int flags = DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC | DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY | (1 << 6) /* SUPPORTS_TOUCH */;
            vd = dm.createVirtualDisplay("vphone", VW, VH, VDPI, surface, flags);
            displayId = vd.getDisplay().getDisplayId();
        } catch (Throwable t) { toast("Virtual display failed: " + t); }
    }

    private void releaseDisplay() {
        try { if (vd != null) vd.release(); } catch (Throwable ignored) {}
        vd = null;
        displayId = -1;
        surface = null;
    }

    private void launchApp(String pkg) {
        if (sh == null) { toast("Shizuku not connected. Open Virtual Phone Pro app, finish steps 1-2, and open the phone again."); bindShell(); return; }
        pendingPkg = pkg;
        showGrid(false);
        ensureDisplay();
        if (displayId >= 0) startOnDisplay(pkg);
    }

    private void startOnDisplay(final String pkg) {
        final IShellService s = sh;
        final int did = displayId;
        if (s == null || did < 0) return;
        pendingPkg = null;
        final Intent li = getPackageManager().getLaunchIntentForPackage(pkg);
        if (li == null || li.getComponent() == null) { toast("Cannot open " + pkg); return; }
        final String comp = li.getComponent().flattenToShortString();
        io.execute(new Runnable() { @Override public void run() {
            try {
                if (!resizableSet) { s.exec("settings put global force_resizable_activities 1"); resizableSet = true; }
                String out = s.exec("am start --display " + did + " -f 0x10000000 -n " + comp);
                if (out != null && (out.contains("Error") || out.contains("Exception") || out.contains("ERR"))) toast("Launch: " + out.trim());
            } catch (Throwable t) { toast("Launch failed: " + t); }
        } });
    }

    private void showGrid(boolean on) { gridScroll.setVisibility(on ? View.VISIBLE : View.GONE); }

    private void sendKey(final int code) {
        final IShellService s = sh;
        final int did = displayId;
        if (s == null || did < 0) return;
        if (code == KeyEvent.KEYCODE_BACK && gridScroll.getVisibility() == View.VISIBLE) return;
        io.execute(new Runnable() { @Override public void run() { try { s.key(code, did); } catch (Throwable ignored) {} } });
    }

    // ---------------------------------------------------------------- keyboard
    private void setFocusable(boolean f) {
        if (winFocusable == f) return;
        winFocusable = f;
        if (f) lp.flags &= ~WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE; else lp.flags |= WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE;
        try { wm.updateViewLayout(root, lp); } catch (Throwable ignored) {}
    }

    private void toggleKb() {
        boolean show = kbBar.getVisibility() != View.VISIBLE;
        kbBar.setVisibility(show ? View.VISIBLE : View.GONE);
        setFocusable(show);
        if (show) {
            kbEt.postDelayed(new Runnable() { @Override public void run() {
                kbEt.requestFocus();
                try { ((InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE)).showSoftInput(kbEt, InputMethodManager.SHOW_IMPLICIT); } catch (Throwable ignored) {}
            } }, 150);
        } else {
            try { ((InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE)).hideSoftInputFromWindow(root.getWindowToken(), 0); } catch (Throwable ignored) {}
        }
    }

    private void sendText() {
        final IShellService s = sh;
        final int did = displayId;
        String t = kbEt.getText().toString();
        if (s == null || did < 0 || t.isEmpty()) return;
        kbEt.setText("");
        final String esc = t.replace(" ", "%s").replaceAll("([^A-Za-z0-9%._@:/+=,-])", "\\\\$1");
        io.execute(new Runnable() { @Override public void run() { try { s.exec("input -d " + did + " text " + esc); } catch (Throwable ignored) {} } });
    }

    @Override public void onDestroy() {
        super.onDestroy();
        try { if (server != null) server.close(); } catch (Throwable ignored) {}
        try { if (root != null) wm.removeView(root); } catch (Throwable ignored) {}
        root = null;
        releaseDisplay();
        try { Shizuku.unbindUserService(new Shizuku.UserServiceArgs(new ComponentName(getPackageName(), ShellService.class.getName())).daemon(false).processNameSuffix("shell").debuggable(false).version(1), conn, true); } catch (Throwable ignored) {}
        io.shutdownNow();
    }
}
