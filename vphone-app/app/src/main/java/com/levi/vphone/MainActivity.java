package com.levi.vphone;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import rikka.shizuku.Shizuku;

public class MainActivity extends Activity {
    private TextView s1, s2, s3;

    private final Shizuku.OnBinderReceivedListener binderListener = new Shizuku.OnBinderReceivedListener() { @Override public void onBinderReceived() { runOnUiThread(new Runnable() { @Override public void run() { refresh(); } }); } };
    private final Shizuku.OnBinderDeadListener deadListener = new Shizuku.OnBinderDeadListener() { @Override public void onBinderDead() { runOnUiThread(new Runnable() { @Override public void run() { refresh(); } }); } };
    private final Shizuku.OnRequestPermissionResultListener permListener = new Shizuku.OnRequestPermissionResultListener() {
        @Override public void onRequestPermissionResult(int requestCode, int grantResult) { runOnUiThread(new Runnable() { @Override public void run() { refresh(); } }); } };

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    private Button btn(String t, View.OnClickListener c) {
        Button b = new Button(this);
        b.setText(t);
        b.setAllCaps(false);
        b.setOnClickListener(c);
        return b;
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        ScrollView sv = new ScrollView(this);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(18), dp(28), dp(18), dp(18));
        col.setBackgroundColor(0xFF071B20);
        sv.addView(col);
        TextView h = new TextView(this);
        h.setText("Virtual Phone Pro");
        h.setTextSize(24);
        h.setTextColor(0xFF9AF2BD);
        col.addView(h);
        TextView sub = new TextView(this);
        sub.setText("Real apps inside a floating phone window, on top of Minecraft.\nThree one-time steps:");
        sub.setTextColor(0xFFCBD5E1);
        sub.setPadding(0, dp(6), 0, dp(14));
        col.addView(sub);

        s1 = status(col);
        col.addView(btn("1. Allow Shizuku (start Shizuku first)", new View.OnClickListener() { @Override public void onClick(View v) {
            try {
                if (!Shizuku.pingBinder()) { toast("Shizuku is not running. Open Shizuku and press Start."); return; }
                if (Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED) { toast("Already allowed"); return; }
                Shizuku.requestPermission(100);
            } catch (Throwable t) { toast("Shizuku error: " + t); }
        } }));
        s2 = status(col);
        col.addView(btn("2. Allow Display over other apps", new View.OnClickListener() { @Override public void onClick(View v) {
            startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName())));
        } }));
        s3 = status(col);
        col.addView(btn("3. Open the phone", new View.OnClickListener() { @Override public void onClick(View v) {
            if (!Settings.canDrawOverlays(MainActivity.this)) { toast("Do step 2 first"); return; }
            Intent i = new Intent(MainActivity.this, PhoneService.class);
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(i); else startService(i);
            toast("Phone opened. Switch to Minecraft.");
        } }));
        col.addView(btn("Close the phone", new View.OnClickListener() { @Override public void onClick(View v) { stopService(new Intent(MainActivity.this, PhoneService.class)); } }));
        TextView note = new TextView(this);
        note.setText("\nHow it works: the app runs on a hidden virtual screen and is shown live inside the phone window. Touch and keyboard are sent to it through Shizuku. Needs Shizuku running (Wireless debugging) after every phone restart.");
        note.setTextColor(0xFF94A3B8);
        note.setTextSize(12);
        col.addView(note);
        setContentView(sv);
        try {
            Shizuku.addBinderReceivedListenerSticky(binderListener);
            Shizuku.addBinderDeadListener(deadListener);
            Shizuku.addRequestPermissionResultListener(permListener);
        } catch (Throwable ignored) {}
    }

    private TextView status(LinearLayout col) {
        TextView t = new TextView(this);
        t.setTextSize(13);
        t.setPadding(0, dp(12), 0, 0);
        col.addView(t);
        return t;
    }

    private void toast(String s) { android.widget.Toast.makeText(this, s, android.widget.Toast.LENGTH_LONG).show(); }

    @Override protected void onResume() { super.onResume(); refresh(); }

    @Override protected void onDestroy() {
        super.onDestroy();
        try {
            Shizuku.removeBinderReceivedListener(binderListener);
            Shizuku.removeBinderDeadListener(deadListener);
            Shizuku.removeRequestPermissionResultListener(permListener);
        } catch (Throwable ignored) {}
    }

    private void set(TextView t, boolean ok, String yes, String no) {
        t.setText((ok ? "\u2705 " : "\u274C ") + (ok ? yes : no));
        t.setTextColor(ok ? 0xFF6EE7B7 : 0xFFFCA5A5);
    }

    private void refresh() {
        boolean run = false, perm = false;
        try { run = Shizuku.pingBinder(); perm = run && Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED; } catch (Throwable ignored) {}
        set(s1, perm, "Shizuku allowed", run ? "Shizuku running, not allowed yet" : "Shizuku not running");
        set(s2, Settings.canDrawOverlays(this), "Overlay allowed", "Overlay not allowed");
        set(s3, perm && Settings.canDrawOverlays(this), "Ready", "Finish steps 1 and 2");
    }
}
