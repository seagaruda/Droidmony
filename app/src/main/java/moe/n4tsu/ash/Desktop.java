package moe.n4tsu.ash;
import android.app.Activity; import android.content.res.Configuration; import android.os.Bundle; import android.view.*;

/** HarmonyOS' second screen on a monitor that has Android's own desktop (Samsung DeX): a window there like any other, see Second.
    When it has the focus, keys go to HarmonyOS as they do from the window on the phone. The mouse stays Android's: HarmonyOS gets it only over this window, and while it is on HarmonyOS' other screen (Second.mouse()). */
public final class Desktop extends Activity {
  Second second;

  protected void onCreate(Bundle b) { super.onCreate(b); Second s = Second.now; if (s == null || s.shown != null || s.desktop != null || !here(s)) { finishAndRemoveTask(); return; }
    second = s; s.desktop = this; android.widget.FrameLayout f = new android.widget.FrameLayout(this); f.addView(s.fill(this, getWindow())); setContentView(f);
    f.setOnApplyWindowInsetsListener((v, i) -> { android.graphics.Insets n = i.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.captionBar()); v.setPadding(n.left, n.top, n.right, n.bottom); return WindowInsets.CONSUMED; }); }
  boolean here(Second s) { return getDisplay() != null && getDisplay().getDisplayId() == s.display; }
  /** Without its monitor Android moves it to the phone. */
  void stay() { if (second != null && !here(second)) second.gone(); }
  protected void onResume() { super.onResume(); stay(); }
  public void onConfigurationChanged(Configuration c) { super.onConfigurationChanged(c); stay(); }
  /** Closed by the user it stays closed, until HarmonyOS is opened again in Droidmony or the monitor comes again. */
  protected void onDestroy() { if (second != null && second.desktop == this) { if (isFinishing() && getSystemService(android.hardware.display.DisplayManager.class).getDisplay(second.display) != null) Second.closed = second.display; second.gone(); } super.onDestroy(); }

  public boolean dispatchKeyEvent(KeyEvent e) { return second != null && second.main.dispatchKeyEvent(e); }
  public void onPointerCaptureChanged(boolean on) { if (second != null && second.desktop == this) second.captured(on); }
  public void onBackPressed() { }
  public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (second == null) return; if (f) { Main.desk.forget(); second.main.grip(); } else second.main.release(); }
}
