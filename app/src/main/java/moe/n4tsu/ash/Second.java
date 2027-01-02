package moe.n4tsu.ash;
import android.app.Presentation; import android.graphics.Point; import android.graphics.drawable.ColorDrawable; import android.hardware.display.DisplayManager; import android.os.*; import android.view.*; import java.io.*;

/** HarmonyOS' second screen (a computer's HarmonyOS, or that of a tablet which turns into one): a monitor on the phone shows it, with the monitor's own size, while the phone goes on showing the first one.
    A Presentation: some phones (Xiaomi) keep monitors for mirroring and let no activity start there. Where Android has a desktop of its own on the monitor (Samsung DeX), it is one of the windows there (Desktop), and HarmonyOS' screen is as large as the window. */
final class Second implements SurfaceHolder.Callback, View.OnTouchListener {
  static Second now; static int wide, high, dots, closed = -1; // the size HarmonyOS knows; 0: no screen
  static FileDescriptor touch; int down; SurfaceView view; final Runnable later = this::fit; droidmony.Panel panel; final Main main; final Display screen; final int display; Presentation shown; Desktop desktop; boolean bars;

  /** Opens it where there is a monitor, closes it where there is none any more. On the main thread. */
  static void follow(Main m) { if (!m.two) return; Display d = !m.isFinishing() && !m.refused && Main.frames() > 0 && m.conf.on("pc.external") && (m.rec == null || !m.rec.official) ? found(m) : null; Second s = now; if (d == null || d.getDisplayId() != closed) closed = -1; else return;
    if (s != null && (d == null || d.getDisplayId() != s.display)) { s.gone(); s = null; }
    if (s == null && d != null) { s = now = new Second(m, d); if (s.show()) android.util.Log.i("msh", "monitor " + d.getDisplayId()); else now = null; } }
  /** A display that is meant for showing something else than the phone's own screen. Other apps' private ones are none. */
  static Display found(Main m) { for (Display d : m.getSystemService(DisplayManager.class).getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) if (d.getDisplayId() != Display.DEFAULT_DISPLAY && d.isValid() && (d.getFlags() & Display.FLAG_PRIVATE) == 0 && d.getMode().getPhysicalWidth() >= 640) return d; return null; }
  /** Dots per inch, from which HarmonyOS chooses its scale: the monitor's own, or those of one with 24 inches if it does not tell. */
  static int dots() { return dots; }
  private static int dots(Display d, int w, int h) { android.util.DisplayMetrics m = new android.util.DisplayMetrics(); d.getRealMetrics(m); double inches = m.xdpi > 0 && m.ydpi > 0 ? Math.hypot(w / m.xdpi, h / m.ydpi) : 0; return inches >= 7 && inches <= 120 ? Math.max(20, Math.round(m.xdpi)) : Math.round(Math.min(w, h) * 92f / 1080); }

  Second(Main m, Display d) { main = m; screen = d; display = d.getDisplayId(); }

  boolean show() { Presentation p = new Presentation(main.getApplicationContext(), screen); p.setCancelable(false);
    // Android closes it when the monitor goes, and when its size changes
    p.setOnDismissListener(x -> { if (shown == p) gone(); });
    // the keys and the mouse stay with the window on the phone, which hands them to HarmonyOS for both screens
    Window w = p.getWindow(); w.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE); p.setContentView(fill(p.getContext(), w));
    view.setOnApplyWindowInsetsListener((v, i) -> { if (!bars && !i.getInsets(WindowInsets.Type.systemBars()).equals(android.graphics.Insets.NONE)) { bars = true; main.h.post(this::over); } return i; });
    try { shown = p; p.show(); return true; } catch (RuntimeException e) { shown = null; android.util.Log.w("msh", "monitor " + display, e); return false; } }
  /** Android has a desktop of its own here: HarmonyOS becomes a window on it. Not below the Presentation, where Android stops activities. */
  void over() { if (now != this || shown == null) return; Presentation p = shown; shown = null; p.dismiss(); unplug();
    try { main.startActivity(new android.content.Intent(main, Desktop.class).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK | android.content.Intent.FLAG_ACTIVITY_NO_ANIMATION), android.app.ActivityOptions.makeBasic().setLaunchDisplayId(display).toBundle()); } catch (RuntimeException e) { android.util.Log.w("msh", "monitor " + display, e); }
    main.h.postDelayed(() -> { if (now == this && desktop == null && shown == null && !show()) gone(); }, 3000); }
  SurfaceView fill(android.content.Context c, Window w) { view = new SurfaceView(c); view.getHolder().addCallback(this); view.setOnTouchListener(this); view.setPointerIcon(PointerIcon.getSystemIcon(c, PointerIcon.TYPE_NULL)); /* HarmonyOS draws its own */
    view.setOnGenericMotionListener((v, e) -> panel != null && e.isFromSource(InputDevice.SOURCE_MOUSE) && mouse(e)); view.setOnCapturedPointerListener((v, e) -> steps(e));
    w.setBackgroundDrawable(new ColorDrawable(0xff000000)); if (main.conf.on("screen.awake")) w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); if (desktop != null) return view;
    w.setLayout(-1, -1); w.setDecorFitsSystemWindows(false); WindowManager.LayoutParams p = w.getAttributes(); p.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS; w.setAttributes(p); return view; }
  /** The window or the monitor is gone. If only the window is, it comes again. */
  void gone() { if (now != this) return; now = null; Presentation p = shown; shown = null; if (p != null) p.dismiss(); Desktop u = desktop; desktop = null; if (u != null) u.finishAndRemoveTask(); unplug(); main.grip(); main.syncBackground(); main.h.postDelayed(() -> follow(main), 1500); }

  public void surfaceCreated(SurfaceHolder h) { }
  public void surfaceChanged(SurfaceHolder h, int format, int w, int ht) { if (w <= 0 || ht <= 0) return;
    boolean first = wide == 0; if (first) { Point s = new Point(); screen.getRealSize(s); dots = dots(screen, s.x, s.y); if (desktop != null) s = size(w, ht); wide = s.x & ~1; high = s.y & ~1; }
    draw(w, ht); if (first) plug(hz()); else if (desktop != null) { main.h.removeCallbacks(later); main.h.postDelayed(later, 400); } }
  int hz() { return Math.max(30, Math.round(screen.getMode().getRefreshRate())); }
  void draw(int w, int h) { panel = new droidmony.Panel(wide, high, w, h, 0); Main.surface(2, view.getHolder().getSurface(), w, h, hz(), dots(), wide, high, 0); }
  /** HarmonyOS' screen in a window of this size: as large, in a small one larger, as its desktop needs some room. */
  static Point size(int w, int h) { double k = Math.max(1, Math.max(960.0 / w, 600.0 / h)); return new Point((int) Math.round(w * k) & ~1, (int) Math.round(h * k) & ~1); }
  /** The window has another size and keeps it: for HarmonyOS the monitor is changed for another one. */
  void fit() { int w = view.getWidth(), h = view.getHeight(); if (now != this || desktop == null || wide == 0 || w <= 0 || h <= 0 || !view.getHolder().getSurface().isValid()) return; Point s = size(w, h); if (s.x == wide && s.y == high) return;
    if (touch != null) main.away(4); shut(); down = 0; wide = s.x; high = s.y; plug(hz()); }
  public void surfaceDestroyed(SurfaceHolder h) { if (view == null || h != view.getHolder()) return; Main.surface(2, null, 0, 0, 0, 0, 0, 0, 0); }

  /** Its touch panel first: HarmonyOS looks for it when the screen comes (input_device_name.cfg, Main.panels()). */
  void plug(int hz) { panel(main); int w = wide, h = high; main.h.postDelayed(() -> { if (now != this || wide != w || high != h) return; double gain = droidmony.Mouse.INSTANCE.gain(w, h, dots(), Main.standard); Main.desk.external(w, h, gain); Main.stride = (float) (h / 1080.0 / gain); if (desktop != null && view.getWidth() > 0) { Main.surface(2, null, 0, 0, 0, 0, 0, 0, 0); draw(view.getWidth(), view.getHeight()); /* the new size only with a surface that is new */ } Main.plug(w, h, hz, dots()); Main.lost = SystemClock.uptimeMillis() + 8000; main.grip(); main.syncBackground(); }, 800); }
  static void panel(Main m) { if (wide == 0 || touch != null) return; try { File f = new File(m.root, "sys/devices/virtual/input/input4"); f.mkdirs(); Main.put(new File(f, "size"), wide + " " + high); touch = m.device(4, "msh touch screen 2", Main.PANEL); } catch (Exception e) { android.util.Log.w("msh", "second touch panel", e); } }
  /** HarmonyOS starts again: the old panel went with it. The screen itself is told to its display driver when that connects (native/screen.cc). */
  static void again(Main m) { shut(); panel(m); }
  static void shut() { FileDescriptor t = touch; touch = null; if (t != null) try { android.system.Os.close(t); } catch (android.system.ErrnoException e) { } }
  void unplug() { if (wide == 0) return; wide = high = 0; Main.plug(0, 0, 0, 0); Main.desk.external(0, 0, 1); if (touch != null) main.away(4); shut(); }

  /** In a window the mouse is Android's. At the left edge of the monitor, behind which HarmonyOS has the phone's screen, the window takes it, moves HarmonyOS' pointer there, and gives it back when that comes over the same edge again. */
  boolean beyond, armed; double x, y; final Runnable refused = () -> { if (view != null && !view.hasPointerCapture()) beyond = false; };
  /** A tablet that is no computer now repeats the phone's screen here, as large as it fits, in the middle. When it becomes one, HarmonyOS keeps that one's scale and place for the monitor: it is connected anew. */
  static boolean same; final Runnable anew = this::renew; void renew() { if (now != this || wide == 0 || same) return; Main.plug(0, 0, 0, 0); if (touch != null) main.away(4); shut(); down = 0; plug(hz()); }
  static void mode(Main m, boolean desk) { boolean was = same; same = !desk; Second s = now; if (s == null || was == same) return; m.h.removeCallbacks(s.anew); if (desk) m.h.postDelayed(s.anew, 4000); }
  boolean mouse(MotionEvent e) { if (beyond) return true;
    if (same) { int w = main.touchW(), h = main.touchH(); float k = Math.min(view.getWidth() / (float) w, view.getHeight() / (float) h), x = (e.getX() - (view.getWidth() - w * k) / 2) / k, y = (e.getY() - (view.getHeight() - h * k) / 2) / k;
      FileDescriptor d = main.have(false, true); main.point(d, 0, Math.round(Math.max(0, Math.min(w - 1, x))), Math.round(Math.max(0, Math.min(h - 1, y)))); return main.clicks(e, d); }
    if (e.getRawX() > 8) armed = true;
    if (desktop != null && armed && e.getRawX() < 1 && e.getActionMasked() == MotionEvent.ACTION_HOVER_MOVE && Main.buttons == 0 && view.hasWindowFocus() && (e.getDevice() == null || !e.getDevice().supportsSource(InputDevice.SOURCE_TOUCHPAD))) {
      beyond = true; armed = false; x = main.touchW() - 1; y = Math.min(panel.row(e.getY()), main.touchH() - 1); view.setFocusableInTouchMode(true); view.setDefaultFocusHighlightEnabled(false); view.requestFocus(); view.requestPointerCapture(); main.h.postDelayed(refused, 500); return true; }
    return main.mouse(e, 1, panel); }
  boolean steps(MotionEvent e) { if (!beyond || !e.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE)) return false; float dx = e.getX(), dy = e.getY(); for (int i = 0; i < e.getHistorySize(); i++) { dx += e.getHistoricalX(i); dy += e.getHistoricalY(i); }
    if (e.getActionMasked() == MotionEvent.ACTION_SCROLL) dx = dy = 0; int w = main.touchW(), h = main.touchH(); x = Math.max(0, x + dx); y = Math.max(0, Math.min(h - 1, y + dy)); if (x > w - 1) { if (Main.buttons == 0) { beyond = false; view.releasePointerCapture(); return true; } x = w - 1; }
    FileDescriptor d = main.have(false, true); main.point(d, 0, (int) x, (int) y); return main.clicks(e, d); }
  /** Android took the mouse back, as when another window gets the focus. */
  void captured(boolean on) { if (!on) { if (beyond) main.release(); beyond = false; } else if (!beyond) view.releasePointerCapture(); }

  public boolean onTouch(View v, MotionEvent e) { if (panel == null) return true; if (e.getActionMasked() == MotionEvent.ACTION_DOWN && !panel.contains(e.getX(), e.getY())) return false;
    if (e.isFromSource(InputDevice.SOURCE_MOUSE)) return mouse(e); if (touch == null) return true;
    int a = e.getActionMasked(), n = e.getPointerCount(), ai = e.getActionIndex(), before = down; if (a == MotionEvent.ACTION_DOWN) v.requestUnbufferedDispatch(e);
    java.nio.ByteBuffer o = java.nio.ByteBuffer.allocate(24 * 64).order(java.nio.ByteOrder.LITTLE_ENDIAN); long t = SystemClock.uptimeMillis() * 1000000;
    for (int i = 0; i < n; i++) { int s = e.getPointerId(i); if (s > 9) continue; boolean up = a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL || a == MotionEvent.ACTION_POINTER_UP && i == ai, first = (down >> s & 1) == 0; if (up && first) continue;
      Main.ev(o, t, 3, 0x2f, s); if (up) { Main.ev(o, t, 3, 0x39, -1); down &= ~(1 << s); continue; } if (first) { Main.ev(o, t, 3, 0x39, ++Main.track & 0xffff); down |= 1 << s; } Main.place(o, t, panel.x(e.getX(i), e.getY(i)), panel.y(e.getX(i), e.getY(i)), i == 0); }
    if ((before == 0) != (down == 0)) Main.ev(o, t, 1, 0x14a, down == 0 ? 0 : 1); Main.ev(o, t, 0, 0, 0); try { android.system.Os.write(touch, o.array(), 0, o.position()); } catch (Exception x) { } return true; }
}
