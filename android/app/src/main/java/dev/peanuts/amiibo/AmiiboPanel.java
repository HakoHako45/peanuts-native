package dev.peanuts.amiibo;

import android.app.Activity;
import android.app.DatePickerDialog;
import android.app.TimePickerDialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import dev.peanuts.Bridge;

import java.util.Calendar;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * The "Amiibo" tab inside SidePanel / Rail: live Switch clock manipulation + 1-tap virtual Amiibo shelf scanning.
 */
public final class AmiiboPanel {
    private AmiiboPanel() {}

    private static final String TAG_CLOCK = "pn_amiibo_clock";
    private static final String TAG_STATUS = "pn_amiibo_status";

    public static void onGameStart(Activity a) {
        byte[] keys = AmiiboStore.loadKeys(a);
        if (keys != null) Bridge.amiiboSetKeysSafe(keys);
        Bridge.amiiboSetAutoRemoveSafe(AmiiboStore.autoRemoveAfterScan(a));
    }

    public static void flushDirty(Activity a) {
        String[] pathOut = new String[1];
        byte[] dirty = Bridge.amiiboTakeDirtySafe(pathOut);
        if (dirty != null && pathOut[0] != null && !pathOut[0].isEmpty()) {
            AmiiboStore.writeBack(pathOut[0], dirty);
        }
    }

    public static void build(Activity a, LinearLayout box, Runnable closePanel, Runnable restyle) {
        float dp = a.getResources().getDisplayMetrics().density;

        TextView clkHead = heading(a, box, "Switch clock", dp);
        clkHead.setPadding(0, 0, 0, 0);
        TextView clkReadout = note(a, box, "");
        clkReadout.setTag(TAG_CLOCK);
        updateClockLabel(a, clkReadout);

        LinearLayout row1 = new LinearLayout(a);
        row1.setOrientation(LinearLayout.HORIZONTAL);
        addSmallBtn(a, row1, "-1d", () -> { shiftClock(a, -86400L); updateClockLabel(a, clkReadout); });
        addSmallBtn(a, row1, "+1h", () -> { shiftClock(a, 3600L); updateClockLabel(a, clkReadout); });
        addSmallBtn(a, row1, "+1d", () -> { shiftClock(a, 86400L); updateClockLabel(a, clkReadout); });
        addSmallBtn(a, row1, "Set…", () -> pickDateTime(a, () -> updateClockLabel(a, clkReadout)));
        addSmallBtn(a, row1, "Sync", () -> { setClock(a, 0L); updateClockLabel(a, clkReadout); });
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rlp.topMargin = Math.round(6 * dp);
        box.addView(row1, rlp);

        heading(a, box, "Virtual Amiibo", dp);
        TextView stView = note(a, box, "");
        stView.setTag(TAG_STATUS);
        updateStatus(a, stView);

        if (!AmiiboStore.hasKeys(a)) {
            note(a, box, "key_retail.bin is not imported yet. Tap Manage shelf to load it.");
        }

        LinearLayout actions = new LinearLayout(a);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        Button rm = new Button(a);
        rm.setText("Remove tag");
        rm.setAllCaps(false);
        rm.setOnClickListener(v -> {
            flushDirty(a);
            Bridge.amiiboRemoveSafe();
            updateStatus(a, stView);
            Toast.makeText(a, "Amiibo removed", Toast.LENGTH_SHORT).show();
        });
        actions.addView(rm, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        Button mgr = new Button(a);
        mgr.setText("Manage / Import…");
        mgr.setAllCaps(false);
        mgr.setOnClickListener(v -> AmiiboActivity.open(a));
        actions.addView(mgr, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        box.addView(actions);

        CheckBox autoClose = new CheckBox(a);
        autoClose.setText("Close panel when an amiibo is tapped");
        autoClose.setChecked(AmiiboStore.closeOnTap(a));
        autoClose.setOnCheckedChangeListener((b, on) -> AmiiboStore.closeOnTap(a, on));
        box.addView(autoClose);

        CheckBox autoRemove = new CheckBox(a);
        autoRemove.setText("Put amiibo away after scan (tap once)");
        autoRemove.setChecked(AmiiboStore.autoRemoveAfterScan(a));
        autoRemove.setOnCheckedChangeListener((b, on) -> {
            AmiiboStore.autoRemoveAfterScan(a, on);
            Bridge.amiiboSetAutoRemoveSafe(on);
        });
        box.addView(autoRemove);

        heading(a, box, "Shelf", dp);
        List<AmiiboStore.Entry> list = AmiiboStore.list(a);
        if (list.isEmpty()) {
            note(a, box, "Your shelf is empty. Tap Manage / Import… to add .bin files.");
            return;
        }
        for (AmiiboStore.Entry e : list) {
            Button b = new Button(a);
            b.setAllCaps(false);
            b.setText(e.name + "\n" + e.series);
            b.setGravity(android.view.Gravity.START | android.view.Gravity.CENTER_VERTICAL);
            b.setOnClickListener(v -> placeAmiibo(a, e, stView, closePanel));
            box.addView(b, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
    }

    public static void tick(Activity a, LinearLayout box) {
        flushDirty(a);
        TextView clk = box.findViewWithTag(TAG_CLOCK);
        if (clk != null) updateClockLabel(a, clk);
        TextView st = box.findViewWithTag(TAG_STATUS);
        if (st != null) updateStatus(a, st);
    }

    private static void placeAmiibo(Activity a, AmiiboStore.Entry e, TextView stView, Runnable closePanel) {
        byte[] keys = AmiiboStore.loadKeys(a);
        if (keys == null) {
            Toast.makeText(a, "Import key_retail.bin first (Manage / Import…)", Toast.LENGTH_LONG).show();
            return;
        }
        Bridge.amiiboSetKeysSafe(keys);
        Bridge.amiiboSetAutoRemoveSafe(AmiiboStore.autoRemoveAfterScan(a));
        byte[] bin = AmiiboStore.readTag(a, e);
        if (bin == null) {
            Toast.makeText(a, "Could not read " + e.name, Toast.LENGTH_SHORT).show();
            return;
        }
        flushDirty(a);
        int rc = Bridge.amiiboPlaceSafe(bin, AmiiboStore.tagFile(a, e.id).getPath());
        updateStatus(a, stView);
        if (rc == 0) {
            Toast.makeText(a, "Placed: " + e.name, Toast.LENGTH_SHORT).show();
            if (AmiiboStore.closeOnTap(a) && closePanel != null) closePanel.run();
        } else if (rc == -3) {
            Toast.makeText(a, "HMAC mismatch: wrong key_retail.bin or corrupt .bin", Toast.LENGTH_LONG).show();
        } else {
            Toast.makeText(a, "Failed to place amiibo (code " + rc + ")", Toast.LENGTH_LONG).show();
        }
    }

    private static void shiftClock(Activity a, long delta) { setClock(a, AmiiboStore.timeOffsetSec(a) + delta); }

    private static void setClock(Activity a, long offSec) {
        AmiiboStore.timeOffsetSec(a, offSec);
        Bridge.timeOffsetSetSafe(offSec);
    }

    private static void pickDateTime(Activity a, Runnable onDone) {
        Calendar cal = Calendar.getInstance();
        cal.setTimeInMillis(System.currentTimeMillis() + AmiiboStore.timeOffsetSec(a) * 1000L);
        new DatePickerDialog(a, (dp, y, m, d) -> {
            new TimePickerDialog(a, (tp, hh, mm) -> {
                Calendar target = Calendar.getInstance();
                target.set(y, m, d, hh, mm, 0);
                setClock(a, (target.getTimeInMillis() - System.currentTimeMillis()) / 1000L);
                if (onDone != null) onDone.run();
            }, cal.get(Calendar.HOUR_OF_DAY), cal.get(Calendar.MINUTE), true).show();
        }, cal.get(Calendar.YEAR), cal.get(Calendar.MONTH), cal.get(Calendar.DAY_OF_MONTH)).show();
    }

    private static void updateClockLabel(Activity a, TextView tv) {
        long off = AmiiboStore.timeOffsetSec(a);
        tv.setText(AmiiboStore.formatSwitchClock(off) + " (" + AmiiboStore.formatOffset(off) + ")");
    }

    private static void updateStatus(Activity a, TextView tv) {
        String raw = Bridge.amiiboStatusSafe();
        if (raw.isEmpty()) { tv.setText("Host not running"); return; }
        Map<String, String> m = new LinkedHashMap<>();
        for (String line : raw.split("\n")) {
            int eq = line.indexOf('=');
            if (eq > 0) m.put(line.substring(0, eq), line.substring(eq + 1));
        }
        String st = m.getOrDefault("state", "idle");
        String hasTag = "1".equals(m.get("has_tag")) ? "Tag placed" : "No tag";
        String keys = "1".equals(m.get("keys")) ? "Keys ok" : "No key_retail.bin";
        tv.setText(dev.peanuts.ui.PUi.joined("NFC: " + st, hasTag, keys));
    }

    private static TextView heading(Activity a, LinearLayout box, String text, float dp) {
        TextView h = new TextView(a);
        h.setText(text);
        h.setTypeface(Typeface.DEFAULT_BOLD);
        h.setTextSize(15);
        h.setPadding(0, Math.round(14 * dp), 0, 0);
        box.addView(h);
        return h;
    }

    private static TextView note(Activity a, LinearLayout box, String text) {
        TextView n = new TextView(a);
        n.setText(text);
        n.setTextSize(12);
        n.setTextColor(Color.LTGRAY);
        box.addView(n);
        return n;
    }

    private static void addSmallBtn(Activity a, LinearLayout row, String label, Runnable onClick) {
        Button b = new Button(a);
        b.setText(label);
        b.setAllCaps(false);
        b.setPadding(4, 4, 4, 4);
        b.setMinimumWidth(0);
        b.setMinWidth(0);
        b.setOnClickListener(v -> onClick.run());
        row.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
    }
}
