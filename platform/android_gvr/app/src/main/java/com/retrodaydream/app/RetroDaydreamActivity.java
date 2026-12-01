package com.retrodaydream.app;

import android.Manifest;
import android.app.Activity;
import android.bluetooth.BluetoothDevice;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import com.google.vr.ndk.base.AndroidCompat;
import com.google.vr.ndk.base.GvrLayout;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class RetroDaydreamActivity extends Activity {
    static {
        System.loadLibrary("gvr");
        System.loadLibrary("retro_daydream_jni");
    }

    // Libretro RETRO_DEVICE_ID_JOYPAD_* bit indices
    private static final int BIT_B = 0;
    private static final int BIT_Y = 1;
    private static final int BIT_SELECT = 2;
    private static final int BIT_START = 3;
    private static final int BIT_UP = 4;
    private static final int BIT_DOWN = 5;
    private static final int BIT_LEFT = 6;
    private static final int BIT_RIGHT = 7;
    private static final int BIT_A = 8;
    private static final int BIT_X = 9;
    private static final int BIT_L = 10;
    private static final int BIT_R = 11;
    private static final int BIT_L2 = 12;
    private static final int BIT_R2 = 13;
    private static final int BIT_L3 = 14;
    private static final int BIT_R3 = 15;

    private static final int REQ_STORAGE_PERMISSIONS = 1001;

    private long nativeApp;
    private GvrLayout gvrLayout;
    private GLSurfaceView surfaceView;

    private int keyMask = 0;
    private int axisMask = 0;

    private final BroadcastReceiver btReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (nativeApp == 0 || intent == null) return;
            String action = intent.getAction();
            BluetoothDevice dev = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
            String name = (dev != null && dev.getName() != null && !dev.getName().isEmpty())
                    ? dev.getName()
                    : "Bluetooth Device";
            if (BluetoothDevice.ACTION_ACL_CONNECTED.equals(action)) {
                nativeShowToast(nativeApp, "BT Connected: " + name);
            } else if (BluetoothDevice.ACTION_ACL_DISCONNECTED.equals(action)) {
                nativeShowToast(nativeApp, "BT Disconnected: " + name);
            }
        }
    };

    private final Runnable pauseNativeRunnable = new Runnable() {
        @Override
        public void run() {
            nativeOnPause(nativeApp);
        }
    };

    private final Runnable resumeNativeRunnable = new Runnable() {
        @Override
        public void run() {
            nativeOnResume(nativeApp);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        setImmersiveSticky();
        getWindow().getDecorView().setOnSystemUiVisibilityChangeListener(
                new View.OnSystemUiVisibilityChangeListener() {
                    @Override
                    public void onSystemUiVisibilityChange(int visibility) {
                        if ((visibility & View.SYSTEM_UI_FLAG_FULLSCREEN) == 0) {
                            setImmersiveSticky();
                        }
                    }
                });

        gvrLayout = new GvrLayout(this);
        String nativeLibDir = getApplicationInfo().nativeLibraryDir;
        nativeApp = nativeOnCreate(
                getClass().getClassLoader(),
                getApplicationContext(),
                gvrLayout.getGvrApi().getNativeGvrContext(),
                nativeLibDir);

        surfaceView = new GLSurfaceView(this);
        surfaceView.setEGLContextClientVersion(3);
        surfaceView.setEGLConfigChooser(8, 8, 8, 8, 0, 0);
        surfaceView.setPreserveEGLContextOnPause(true);
        surfaceView.setRenderer(new GLSurfaceView.Renderer() {
            @Override
            public void onSurfaceCreated(GL10 gl, EGLConfig config) {
                nativeOnSurfaceCreated(nativeApp);
            }

            @Override
            public void onSurfaceChanged(GL10 gl, int width, int height) {}

            @Override
            public void onDrawFrame(GL10 gl) {
                nativeOnDrawFrame(nativeApp);
            }
        });

        gvrLayout.setPresentationView(surfaceView);
        gvrLayout.setAsyncReprojectionEnabled(true);
        setContentView(gvrLayout);

        AndroidCompat.setVrModeEnabled(this, true);
        AndroidCompat.setSustainedPerformanceMode(this, true);

        IntentFilter btFilter = new IntentFilter();
        btFilter.addAction(BluetoothDevice.ACTION_ACL_CONNECTED);
        btFilter.addAction(BluetoothDevice.ACTION_ACL_DISCONNECTED);
        registerReceiver(btReceiver, btFilter);

        ensureStoragePermissions();
    }

    private void ensureStoragePermissions() {
        boolean readGranted = checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
        boolean writeGranted = checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
        if (!readGranted || !writeGranted) {
            requestPermissions(
                    new String[] {
                        Manifest.permission.READ_EXTERNAL_STORAGE,
                        Manifest.permission.WRITE_EXTERNAL_STORAGE
                    },
                    REQ_STORAGE_PERMISSIONS);
        }
    }

    @Override
    public void onRequestPermissionsResult(
            int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_STORAGE_PERMISSIONS && nativeApp != 0) {
            boolean allGranted = grantResults.length > 0;
            for (int result : grantResults) {
                if (result != PackageManager.PERMISSION_GRANTED) {
                    allGranted = false;
                    break;
                }
            }
            if (allGranted) {
                surfaceView.queueEvent(new Runnable() {
                    @Override
                    public void run() {
                        if (nativeApp != 0) {
                            nativeRescanRoms(nativeApp);
                        }
                    }
                });
            } else {
                nativeShowToast(
                        nativeApp,
                        "Storage permission needed for /sdcard/RetroDaydream");
            }
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int bit = mapKeyCodeToBit(event.getKeyCode());
        if (bit >= 0 && isGamepadOrDpad(event)) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                keyMask |= (1 << bit);
                nativeSetGamepadMask(nativeApp, keyMask | axisMask);
                return true;
            } else if (event.getAction() == KeyEvent.ACTION_UP) {
                keyMask &= ~(1 << bit);
                nativeSetGamepadMask(nativeApp, keyMask | axisMask);
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK &&
                event.getAction() == MotionEvent.ACTION_MOVE) {
            float x = event.getAxisValue(MotionEvent.AXIS_X);
            float y = event.getAxisValue(MotionEvent.AXIS_Y);
            float hx = event.getAxisValue(MotionEvent.AXIS_HAT_X);
            float hy = event.getAxisValue(MotionEvent.AXIS_HAT_Y);

            int nextAxis = 0;
            if (x < -0.45f || hx < -0.5f) nextAxis |= (1 << BIT_LEFT);
            if (x > 0.45f || hx > 0.5f) nextAxis |= (1 << BIT_RIGHT);
            if (y < -0.45f || hy < -0.5f) nextAxis |= (1 << BIT_UP);
            if (y > 0.45f || hy > 0.5f) nextAxis |= (1 << BIT_DOWN);

            if (nextAxis != axisMask) {
                axisMask = nextAxis;
                nativeSetGamepadMask(nativeApp, keyMask | axisMask);
            }
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private static boolean isGamepadOrDpad(KeyEvent event) {
        int src = event.getSource();
        if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD) {
            return true;
        }
        InputDevice dev = event.getDevice();
        return dev != null && (dev.getSources() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
    }

    private static int mapKeyCodeToBit(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A: return BIT_B;
            case KeyEvent.KEYCODE_BUTTON_B: return BIT_A;
            case KeyEvent.KEYCODE_BUTTON_X: return BIT_Y;
            case KeyEvent.KEYCODE_BUTTON_Y: return BIT_X;
            case KeyEvent.KEYCODE_BACK:
            case KeyEvent.KEYCODE_BUTTON_SELECT: return BIT_SELECT;
            case KeyEvent.KEYCODE_BUTTON_START: return BIT_START;
            case KeyEvent.KEYCODE_DPAD_UP: return BIT_UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return BIT_DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return BIT_LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return BIT_RIGHT;
            case KeyEvent.KEYCODE_BUTTON_L1: return BIT_L;
            case KeyEvent.KEYCODE_BUTTON_R1: return BIT_R;
            case KeyEvent.KEYCODE_BUTTON_L2: return BIT_L2;
            case KeyEvent.KEYCODE_BUTTON_R2: return BIT_R2;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return BIT_L3;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return BIT_R3;
            default: return -1;
        }
    }

    @Override
    protected void onPause() {
        surfaceView.queueEvent(pauseNativeRunnable);
        surfaceView.onPause();
        gvrLayout.onPause();
        super.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        gvrLayout.onResume();
        surfaceView.onResume();
        surfaceView.queueEvent(resumeNativeRunnable);
    }

    @Override
    protected void onDestroy() {
        try {
            unregisterReceiver(btReceiver);
        } catch (IllegalArgumentException ignored) {}
        super.onDestroy();
        gvrLayout.shutdown();
        nativeOnDestroy(nativeApp);
        nativeApp = 0;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            setImmersiveSticky();
        }
    }

    private void setImmersiveSticky() {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }

    private native long nativeOnCreate(
            ClassLoader classLoader,
            android.content.Context context,
            long nativeGvrContext,
            String nativeLibDir);
    private native void nativeOnResume(long nativeApp);
    private native void nativeOnPause(long nativeApp);
    private native void nativeOnDestroy(long nativeApp);
    private native void nativeOnSurfaceCreated(long nativeApp);
    private native void nativeOnDrawFrame(long nativeApp);
    private native void nativeSetGamepadMask(long nativeApp, int mask);
    private native void nativeShowToast(long nativeApp, String message);
    private native void nativeRescanRoms(long nativeApp);
}
