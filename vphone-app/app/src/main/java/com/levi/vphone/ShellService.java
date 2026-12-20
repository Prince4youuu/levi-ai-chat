package com.levi.vphone;

import android.os.IBinder;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.lang.reflect.Method;

/** Runs inside the Shizuku "shell" process: launches apps on the virtual display and injects touch / keys into it. */
public class ShellService extends IShellService.Stub {
    private Object im;
    private Method mInject, mSetDisplay;
    private float downX, downY, lastX, lastY;

    public ShellService() {}

    @Override public void destroy() { System.exit(0); }

    @Override public String exec(String cmd) {
        StringBuilder sb = new StringBuilder();
        try {
            Process p = Runtime.getRuntime().exec(new String[]{"sh", "-c", cmd});
            BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()));
            BufferedReader e = new BufferedReader(new InputStreamReader(p.getErrorStream()));
            String l;
            while ((l = r.readLine()) != null) sb.append(l).append('\n');
            while ((l = e.readLine()) != null) sb.append(l).append('\n');
            p.waitFor();
        } catch (Throwable t) { sb.append("ERR ").append(t); }
        return sb.toString();
    }

    private boolean initInput() {
        if (im != null) return true;
        try {
            Class<?> sm = Class.forName("android.os.ServiceManager");
            IBinder b = (IBinder) sm.getMethod("getService", String.class).invoke(null, "input");
            Class<?> stub = Class.forName("android.hardware.input.IInputManager$Stub");
            Object o = stub.getMethod("asInterface", IBinder.class).invoke(null, b);
            Class<?> iface = Class.forName("android.hardware.input.IInputManager");
            mInject = iface.getMethod("injectInputEvent", InputEvent.class, int.class);
            mSetDisplay = InputEvent.class.getMethod("setDisplayId", int.class);
            im = o;
            return true;
        } catch (Throwable t) { im = null; return false; }
    }

    private boolean inject(InputEvent ev, int displayId) {
        try {
            mSetDisplay.invoke(ev, displayId);
            return (Boolean) mInject.invoke(im, ev, 0);
        } catch (Throwable t) { return false; }
    }

    @Override public void touch(int action, float x, float y, long downTime, int displayId) {
        if (initInput()) {
            MotionEvent ev = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, x, y, 1.0f, 1.0f, 0, 1.0f, 1.0f, 0, 0);
            ev.setSource(InputDevice.SOURCE_TOUCHSCREEN);
            inject(ev, displayId);
            ev.recycle();
            return;
        }
        // fallback: shell "input" command (slower, taps and swipes only)
        if (action == MotionEvent.ACTION_DOWN) { downX = x; downY = y; }
        lastX = x; lastY = y;
        if (action == MotionEvent.ACTION_UP) {
            if (Math.abs(lastX - downX) < 12 && Math.abs(lastY - downY) < 12)
                exec("input -d " + displayId + " tap " + (int) downX + " " + (int) downY);
            else
                exec("input -d " + displayId + " swipe " + (int) downX + " " + (int) downY + " " + (int) lastX + " " + (int) lastY + " 200");
        }
    }

    @Override public void key(int keyCode, int displayId) {
        if (initInput()) {
            long now = SystemClock.uptimeMillis();
            inject(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0), displayId);
            inject(new KeyEvent(now, SystemClock.uptimeMillis(), KeyEvent.ACTION_UP, keyCode, 0), displayId);
        } else {
            exec("input -d " + displayId + " keyevent " + keyCode);
        }
    }
}
